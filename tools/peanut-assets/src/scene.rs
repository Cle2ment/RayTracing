//! Right-handed metres, +Y up. Column vectors: world = parent * local.
//! Imported cameras look down local -Z. UV (0, 0) is the upper left.
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail, ensure};
use glam::Mat4;
use gltf::json::{camera::Type, validation::Checked::Valid};

use crate::dependencies::Dependencies;
use crate::geometry::{Mesh, read_mesh};
use crate::material::{Materials, read_materials_with_dependencies};
use crate::source;

pub type ObjectId = u64;

#[derive(Debug)]
pub struct Asset {
    pub source: PathBuf,
    pub meshes: Vec<Mesh>,
    pub materials: Materials,
    pub warnings: Vec<String>,
}

impl Asset {
    fn validate_slot(&self, mesh: usize, slot: usize, material: usize) -> Result<()> {
        let primitive = self.meshes[mesh]
            .primitives
            .get(slot)
            .with_context(|| format!("mesh {mesh}: invalid primitive {slot}"))?;
        let binding = self.materials.materials.get(material).with_context(|| {
            format!("mesh {mesh} primitive {slot}: invalid material {material}")
        })?;
        ensure!(
            !binding.has_texture() || primitive.uvs.is_some(),
            "mesh {mesh} primitive {slot}: material {material} requires TEXCOORD_0"
        );
        Ok(())
    }
}

#[derive(Clone, Debug)]
pub enum Camera {
    Perspective {
        yfov: f32,
        aspect: Option<f32>,
        near: f32,
        far: Option<f32>,
    },
    Orthographic {
        xmag: f32,
        ymag: f32,
        near: f32,
        far: f32,
    },
}

impl Camera {
    fn validate(&self) -> Result<()> {
        match *self {
            Self::Perspective {
                yfov,
                aspect,
                near,
                far,
            } => ensure!(
                near.is_finite()
                    && near > 0.0
                    && far.is_none_or(|z| z.is_finite() && z > near)
                    && aspect.is_none_or(|a| a.is_finite() && a > 0.0)
                    && yfov > 0.0
                    && yfov < std::f32::consts::PI,
                "invalid perspective"
            ),
            Self::Orthographic {
                xmag,
                ymag,
                near,
                far,
            } => ensure!(
                [xmag, ymag, near, far].into_iter().all(f32::is_finite)
                    && xmag > 0.0
                    && ymag > 0.0
                    && near >= 0.0
                    && far > near,
                "invalid orthographic projection"
            ),
        }
        Ok(())
    }
}

fn camera(c: &gltf::json::Camera) -> Result<Camera> {
    let camera = match (&c.type_, &c.perspective, &c.orthographic) {
        (Valid(Type::Perspective), Some(p), None) => Camera::Perspective {
            yfov: p.yfov,
            aspect: p.aspect_ratio,
            near: p.znear,
            far: p.zfar,
        },
        (Valid(Type::Orthographic), None, Some(o)) => Camera::Orthographic {
            xmag: o.xmag,
            ymag: o.ymag,
            near: o.znear,
            far: o.zfar,
        },
        _ => bail!("projection does not match camera type"),
    };
    camera.validate()?;
    Ok(camera)
}

#[derive(Clone, Debug)]
pub struct Node {
    pub name: String,
    pub parent: Option<ObjectId>,
    pub local: Mat4,
    pub mesh: Option<usize>,
    pub camera: Option<Camera>,
    /// Primitive number to asset material index, never shared between instances.
    pub overrides: BTreeMap<usize, usize>,
}

#[derive(Clone, Debug)]
pub struct Document {
    nodes: BTreeMap<ObjectId, Node>,
    next_id: ObjectId,
    pub environment: Option<PathBuf>,
}

#[derive(Debug)]
pub struct Instance {
    pub object: ObjectId,
    pub mesh: usize,
    pub world: Mat4,
    pub mirrored: bool,
    pub overrides: BTreeMap<usize, usize>,
}

#[derive(Debug)]
pub struct Snapshot {
    pub instances: Vec<Instance>,
    pub worlds: BTreeMap<ObjectId, Mat4>,
}

#[derive(Debug)]
pub struct Scene {
    asset: Asset,
    document: Document,
    snapshot: Snapshot,
}

fn validate_transform(world: Mat4, id: ObjectId) -> Result<f64> {
    let message = || format!("node {id}: non-finite, singular or non-affine transform");
    ensure!(
        world.is_finite() && world.row(3) == glam::Vec4::W,
        message()
    );
    // Match the packet reader's row expansion and relative singularity check.
    let [a, b, c, _] = world.row(0).to_array().map(f64::from);
    let [d, e, f, _] = world.row(1).to_array().map(f64::from);
    let [g, h, i, _] = world.row(2).to_array().map(f64::from);
    let det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    let scale = (a * a + b * b + c * c).sqrt()
        * (d * d + e * e + f * f).sqrt()
        * (g * g + h * h + i * i).sqrt();
    ensure!(
        det.abs() > 1e-12 * scale && det.abs() <= f64::from(f32::MAX) && det as f32 != 0.0,
        message()
    );
    Ok(det)
}

impl Document {
    fn import(doc: &gltf::Document) -> Result<Self> {
        let json = doc.as_json();
        let count = json.nodes.len();
        let mut parents = vec![None; count];
        let cameras = json
            .cameras
            .iter()
            .enumerate()
            .map(|(i, c)| camera(c).with_context(|| format!("camera {i}")))
            .collect::<Result<Vec<_>>>()?;
        let mut locals = Vec::with_capacity(count);
        for node in doc.nodes() {
            let i = node.index();
            let raw = &json.nodes[i];
            ensure!(
                raw.matrix.is_none()
                    || (raw.rotation.is_none() && raw.translation.is_none() && raw.scale.is_none()),
                "node {i}: matrix and TRS cannot coexist"
            );
            if let Some(q) = &raw.rotation {
                ensure!(
                    (glam::Quat::from_array(q.0).length_squared() - 1.0).abs() <= 1e-4,
                    "node {i}: rotation is not a unit quaternion"
                );
            }
            ensure!(
                raw.weights.is_none(),
                "node {i}: morph weights are unsupported"
            );
            let local = Mat4::from_cols_array_2d(&node.transform().matrix());
            validate_transform(local, i as ObjectId)?;
            if raw.matrix.is_some() {
                // Only local glTF matrices must be decomposable into TRS. A parent
                // with non-uniform scale can legitimately shear the world matrix.
                let [x, y, z] = [local.x_axis, local.y_axis, local.z_axis]
                    .map(|v| v.truncate().as_dvec3().normalize());
                ensure!(
                    [x.dot(y), x.dot(z), y.dot(z)]
                        .into_iter()
                        .all(|d| d.abs() <= 1e-5),
                    "node {i}: local matrix contains shear"
                );
            }
            locals.push(local);
            for child in node.children() {
                ensure!(
                    parents[child.index()].replace(node.index()).is_none(),
                    "node {}: multiple parent links",
                    child.index()
                );
            }
        }
        // Validate the entire forest, not just the default scene. A cycle can be
        // disconnected from every root. Iterative traversal also handles deep assets.
        let roots: Vec<_> = (0..count).filter(|&i| parents[i].is_none()).collect();
        let mut pending = roots.clone();
        let mut visited = 0;
        while let Some(i) = pending.pop() {
            visited += 1;
            pending.extend(
                json.nodes[i]
                    .children
                    .iter()
                    .flatten()
                    .map(|node| node.value()),
            );
        }
        ensure!(visited == count, "cycle in node hierarchy");
        for scene in doc.scenes() {
            let mut seen = BTreeSet::new();
            for node in scene.nodes() {
                ensure!(
                    parents[node.index()].is_none() && seen.insert(node.index()),
                    "scene {}: invalid or repeated root {}",
                    scene.index(),
                    node.index()
                );
            }
        }

        let mut selected = doc
            .default_scene()
            .or_else(|| doc.scenes().next())
            .map_or(roots, |s| s.nodes().map(|node| node.index()).collect());
        let mut nodes = BTreeMap::new();
        let id = |i: usize| i as ObjectId + 1;
        while let Some(i) = selected.pop() {
            let raw = &json.nodes[i];
            let node = doc.nodes().nth(i).context("invalid node")?;
            let local = locals[i];
            let camera = raw.camera.map(|c| cameras[c.value()].clone());
            nodes.insert(
                id(i),
                Node {
                    name: node.name().unwrap_or_default().to_owned(),
                    parent: parents[i].map(id),
                    local,
                    mesh: raw.mesh.map(|m| m.value()),
                    camera,
                    overrides: BTreeMap::new(),
                },
            );
            selected.extend(node.children().map(|child| child.index()));
        }
        Ok(Self {
            nodes,
            next_id: id(count),
            environment: None,
        })
    }

    pub fn nodes(&self) -> &BTreeMap<ObjectId, Node> {
        &self.nodes
    }

    pub fn node_mut(&mut self, id: ObjectId) -> Result<&mut Node> {
        self.nodes
            .get_mut(&id)
            .with_context(|| format!("unknown object {id}"))
    }

    /// Copy one object under the same parent, not its descendants or mesh data.
    pub fn duplicate(&mut self, source: ObjectId) -> Result<ObjectId> {
        let copy = self.node_mut(source)?.clone();
        let id = self.next_id;
        self.next_id = id.checked_add(1).context("object IDs exhausted")?;
        self.nodes.insert(id, copy);
        Ok(id)
    }

    fn compile(&self, asset: &Asset) -> Result<Snapshot> {
        let mut children: BTreeMap<_, Vec<_>> = BTreeMap::new();
        let mut pending = Vec::new();
        for (&id, node) in &self.nodes {
            if let Some(camera) = &node.camera {
                camera
                    .validate()
                    .with_context(|| format!("object {id} camera"))?;
            }
            match node.parent {
                Some(parent) => {
                    ensure!(
                        self.nodes.contains_key(&parent),
                        "object {id}: missing parent {parent}"
                    );
                    children.entry(parent).or_default().push(id);
                }
                None => pending.push((id, Mat4::IDENTITY)),
            }
        }
        let mut worlds = BTreeMap::new();
        let mut instances = Vec::new();
        while let Some((id, parent)) = pending.pop() {
            let node = &self.nodes[&id];
            let world = parent * node.local;
            let det = validate_transform(world, id)?;
            worlds.insert(id, world);
            if let Some(mesh) = node.mesh {
                ensure!(
                    mesh < asset.meshes.len(),
                    "object {id}: missing mesh {mesh}"
                );
                for (&slot, &material) in &node.overrides {
                    asset
                        .validate_slot(mesh, slot, material)
                        .with_context(|| format!("object {id}"))?;
                }
                instances.push(Instance {
                    object: id,
                    mesh,
                    world,
                    mirrored: det < 0.0,
                    overrides: node.overrides.clone(),
                });
            } else {
                ensure!(
                    node.overrides.is_empty(),
                    "object {id}: no mesh for material override"
                );
            }
            if let Some(ids) = children.get(&id) {
                pending.extend(ids.iter().map(|&child| (child, world)));
            }
        }
        ensure!(
            worlds.len() == self.nodes.len(),
            "cycle in document hierarchy"
        );
        ensure!(
            !instances.is_empty(),
            "selected scene has no mesh instances"
        );
        instances.sort_unstable_by_key(|i| i.object);
        Ok(Snapshot { worlds, instances })
    }
}

impl Scene {
    pub fn load(path: &Path) -> Result<Self> {
        let (path, bytes) = source::read_main(path)?;
        Self::load_impl(path, bytes, None)
    }

    pub fn load_with_dependencies(path: &Path) -> Result<(Self, Dependencies)> {
        let (path, bytes) = source::read_main(path)?;
        let (mut dependencies, _) = Dependencies::from_main(&bytes);
        let scene = Self::load_impl(path, bytes, Some(&mut dependencies))?;
        Ok((scene, dependencies))
    }

    pub(crate) fn load_impl(
        path: PathBuf,
        bytes: Vec<u8>,
        mut dependencies: Option<&mut Dependencies>,
    ) -> Result<Self> {
        let root = path.parent().context("asset has no parent directory")?;
        let (doc, buffers) = source::load(bytes, root, dependencies.as_deref_mut())?;
        let document = Document::import(&doc)?;
        let mut warnings = Vec::new();
        let meshes = doc
            .meshes()
            .map(|mesh| {
                let id = mesh.index();
                read_mesh(mesh, &buffers, &mut warnings).with_context(|| format!("mesh {id}"))
            })
            .collect::<Result<Vec<_>>>()?;
        let materials = read_materials_with_dependencies(&doc, &buffers, root, dependencies)?;
        let asset = Asset {
            source: path,
            meshes,
            materials,
            warnings,
        };
        for (mesh, geometry) in asset.meshes.iter().enumerate() {
            for (slot, primitive) in geometry.primitives.iter().enumerate() {
                if let Some(material) = primitive.material {
                    asset.validate_slot(mesh, slot, material)?;
                }
            }
        }
        let snapshot = document.compile(&asset)?;
        Ok(Self {
            asset,
            document,
            snapshot,
        })
    }

    pub fn asset(&self) -> &Asset {
        &self.asset
    }
    pub fn document(&self) -> &Document {
        &self.document
    }
    pub fn snapshot(&self) -> &Snapshot {
        &self.snapshot
    }

    pub fn replace(&mut self, path: &Path) -> Result<()> {
        *self = Self::load(path)?;
        Ok(())
    }

    /// Validate a detached candidate before publishing either representation.
    pub fn edit<T>(&mut self, change: impl FnOnce(&mut Document) -> Result<T>) -> Result<T> {
        let mut candidate = self.document.clone();
        let result = change(&mut candidate)?;
        let snapshot = candidate.compile(&self.asset)?;
        self.document = candidate;
        self.snapshot = snapshot;
        Ok(result)
    }
}
