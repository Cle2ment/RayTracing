use std::ops::Range;

use anyhow::{Context, Result, bail, ensure};
use gltf::accessor::{DataType, Dimensions};
use gltf::buffer::Target;
use gltf::mesh::{Mode, Semantic};

use crate::index::rebase;

const MAX_VERTICES: usize = 4_000_000;
const MAX_TRIANGLES: usize = 4_000_000;

#[derive(Debug)]
pub struct Mesh {
    pub positions: Vec<[f32; 3]>,
    pub triangles: Vec<[u32; 3]>,
    pub primitives: Vec<Primitive>,
    pub min: [f32; 3],
    pub max: [f32; 3],
}

#[derive(Debug)]
pub struct Primitive {
    pub vertices: Range<usize>,
    pub triangles: Range<usize>,
    pub material: Option<usize>,
    pub normals: Option<Vec<[f32; 3]>>,
    pub tangents: Option<Vec<[f32; 4]>>,
    pub uvs: Option<Vec<[f32; 2]>>,
}

/// Reads from a document whose indices and enums have already been validated.
/// Bounds come from the decoded positions, not the accessor's JSON metadata.
pub(crate) fn read_mesh(
    mesh: gltf::Mesh<'_>,
    buffers: &[impl AsRef<[u8]>],
    warnings: &mut Vec<String>,
) -> Result<Mesh> {
    let mesh_index = mesh.index();
    ensure!(
        mesh.weights().is_none(),
        "mesh {mesh_index}: morph weights are unsupported"
    );
    ensure!(
        mesh.primitives().len() != 0,
        "mesh {mesh_index} has no primitives"
    );

    let mut output = Mesh {
        positions: Vec::new(),
        triangles: Vec::new(),
        primitives: Vec::new(),
        min: [f32::INFINITY; 3],
        max: [f32::NEG_INFINITY; 3],
    };
    let mut notes = [false; 5];
    for primitive in mesh.primitives() {
        read_primitive(&primitive, buffers, &mut output, &mut notes)
            .with_context(|| format!("mesh {mesh_index} primitive {}", primitive.index()))?;
    }
    for (report, message) in notes.into_iter().zip([
        "missing NORMAL; normals not generated",
        "missing TANGENT; tangents not generated",
        "missing TEXCOORD_0; UVs not generated",
        "COLOR_n is ignored",
        "TEXCOORD_n above set 0 is ignored",
    ]) {
        if report {
            warnings.push(format!(
                "mesh {mesh_index}: {message} for applicable primitives"
            ));
        }
    }
    Ok(output)
}

fn read_primitive(
    primitive: &gltf::Primitive<'_>,
    buffers: &[impl AsRef<[u8]>],
    output: &mut Mesh,
    notes: &mut [bool; 5],
) -> Result<()> {
    use DataType::{F32, U8, U16, U32};
    use Dimensions::{Scalar, Vec2, Vec3, Vec4};

    ensure!(
        primitive.mode() == Mode::Triangles,
        "only TRIANGLES mode is supported"
    );
    ensure!(
        primitive.morph_targets().len() == 0,
        "morph targets are unsupported"
    );

    let position = primitive
        .get(&Semantic::Positions)
        .context("missing POSITION")?;
    let count = position.count();
    let base = output.positions.len();
    let vertex_end = count
        .checked_add(base)
        .filter(|&end| end <= MAX_VERTICES)
        .context("mesh vertex limit exceeded")?;
    ensure!(count > 0, "POSITION accessor has zero elements");

    let indices = primitive.indices();
    let index_count = indices.as_ref().map_or(count, gltf::Accessor::count);
    ensure!(
        index_count != 0 && index_count.is_multiple_of(3),
        "TRIANGLES requires a positive multiple of three indices or vertices"
    );
    let triangle_base = output.triangles.len();
    let triangle_end = (index_count / 3)
        .checked_add(triangle_base)
        .filter(|&end| end <= MAX_TRIANGLES)
        .context("mesh triangle limit exceeded")?;
    if let Some(accessor) = &indices {
        ensure!(
            accessor.dimensions() == Scalar
                && matches!(accessor.data_type(), U8 | U16 | U32)
                && !accessor.normalized(),
            "indices must be non-normalized unsigned SCALAR values"
        );
        check_layout(accessor, buffers, Target::ElementArrayBuffer).context("indices")?;
    }

    for (semantic, accessor) in primitive.attributes() {
        let (dimension, format) = (accessor.dimensions(), accessor.data_type());
        let float = format == F32 && !accessor.normalized();
        let unorm = matches!(format, U8 | U16) && accessor.normalized();
        let valid = match semantic {
            Semantic::Positions | Semantic::Normals => dimension == Vec3 && float,
            Semantic::Tangents => dimension == Vec4 && float,
            Semantic::TexCoords(_) => dimension == Vec2 && (float || unorm),
            Semantic::Colors(_) => matches!(dimension, Vec3 | Vec4) && (float || unorm),
            Semantic::Joints(_) | Semantic::Weights(_) => {
                bail!("skinning attributes are unsupported")
            }
        };
        let label = semantic.to_string();
        ensure!(
            valid,
            "{label}: invalid dimensions, component type or normalization"
        );
        ensure!(
            accessor.count() == count,
            "{label}: count does not match POSITION"
        );
        let (bytes, stride) =
            check_layout(&accessor, buffers, Target::ArrayBuffer).with_context(|| label.clone())?;
        // Ignored attributes still have to be valid. Normalized integers are
        // finite by construction; avoid expanding every component to f32.
        let (name, note) = match semantic {
            Semantic::Colors(_) => ("COLOR_n", 3),
            Semantic::TexCoords(set) if set != 0 => ("TEXCOORD_n", 4),
            _ => continue,
        };
        if float {
            check_discarded_floats(bytes, accessor.size(), stride, name)?;
        }
        notes[note] = true;
    }

    let reader = primitive.reader(|buffer| buffers.get(buffer.index()).map(AsRef::as_ref));
    output.positions.try_reserve(count)?;
    let positions = reader.read_positions().context("could not read POSITION")?;
    check_finite(positions, count, "POSITION", |position| {
        for (axis, component) in position.into_iter().enumerate() {
            output.min[axis] = output.min[axis].min(component);
            output.max[axis] = output.max[axis].max(component);
        }
        output.positions.push(position);
        Ok(())
    })?;

    let normals = read_optional(reader.read_normals(), count, "NORMAL", |xyz| {
        check_unit_vector("NORMAL", xyz)
    })?;
    let tangents = read_optional(reader.read_tangents(), count, "TANGENT", |[x, y, z, w]| {
        ensure!(matches!(w, -1.0 | 1.0), "TANGENT.w must be -1 or 1");
        check_unit_vector("TANGENT.xyz", [x, y, z])
    })?;
    let uvs = read_optional(
        reader.read_tex_coords(0).map(|values| values.into_f32()),
        count,
        "TEXCOORD_0",
        |_| Ok(()),
    )?;
    notes[0] |= normals.is_none();
    notes[1] |= tangents.is_none();
    notes[2] |= uvs.is_none();

    output.triangles.try_reserve(index_count / 3)?;
    let base_u32 = u32::try_from(base)?;
    let count_u32 = u32::try_from(count)?;
    if let Some(accessor) = indices {
        let restart = match accessor.data_type() {
            U8 => u32::from(u8::MAX),
            U16 => u32::from(u16::MAX),
            _ => u32::MAX,
        };
        let values = reader.read_indices().context("could not read indices")?;
        append_triangles(
            &mut output.triangles,
            values.into_u32(),
            base_u32,
            count_u32,
            index_count,
            Some(restart),
        )?;
    } else {
        append_triangles(
            &mut output.triangles,
            0..count_u32,
            base_u32,
            count_u32,
            index_count,
            None,
        )?;
    }

    output.primitives.try_reserve(1)?;
    output.primitives.push(Primitive {
        vertices: base..vertex_end,
        triangles: triangle_base..triangle_end,
        // Document validation checks the explicit reference. The default material is unindexed.
        material: primitive.material().index(),
        normals,
        tangents,
        uvs,
    });
    Ok(())
}

fn check_layout<'a>(
    accessor: &gltf::Accessor<'_>,
    buffers: &'a [impl AsRef<[u8]>],
    target: Target,
) -> Result<(&'a [u8], usize)> {
    ensure!(
        accessor.sparse().is_none(),
        "sparse accessors are unsupported"
    );
    let view = accessor.view().context("accessor has no bufferView")?;
    ensure!(
        view.target().is_none_or(|actual| actual == target),
        "bufferView target does not match accessor use"
    );
    let component = accessor.data_type().size();
    let element = accessor.size();
    let relative = accessor.offset();
    let absolute = view
        .offset()
        .checked_add(relative)
        .context("accessor offset overflow")?;
    ensure!(
        relative.is_multiple_of(component) && absolute.is_multiple_of(component),
        "accessor offset is not aligned to its component size"
    );
    if let Some(stride) = view.stride() {
        ensure!(
            target == Target::ArrayBuffer,
            "indices must not have a byteStride"
        );
        ensure!(
            (4..=252).contains(&stride) && stride.is_multiple_of(4) && stride >= element,
            "invalid byteStride for element size {element}"
        );
    }
    let stride = view.stride().unwrap_or(element);
    if target == Target::ArrayBuffer {
        ensure!(
            relative.is_multiple_of(4) && stride.is_multiple_of(4),
            "vertex attribute elements must be 4-byte aligned"
        );
    }
    let end = accessor
        .count()
        .checked_sub(1)
        .and_then(|last| last.checked_mul(stride))
        .and_then(|offset| offset.checked_add(relative))
        .and_then(|offset| offset.checked_add(element))
        .context("accessor has zero elements or its byte range overflows")?;
    ensure!(end <= view.length(), "accessor extends beyond bufferView");

    let parent = view.buffer();
    let data = buffers
        .get(parent.index())
        .context("buffer data is missing")?
        .as_ref();
    let view_end = view
        .offset()
        .checked_add(view.length())
        .context("bufferView range overflow")?;
    ensure!(
        view_end <= parent.length() && view_end <= data.len(),
        "bufferView extends beyond declared or actual buffer data"
    );
    Ok((&data[absolute..view.offset() + end], stride))
}

// Only inspect the attribute itself, never padding or adjacent vertex fields.
fn check_discarded_floats(bytes: &[u8], element: usize, stride: usize, label: &str) -> Result<()> {
    if stride == element {
        if let Some(i) = bytes
            .as_chunks::<4>()
            .0
            .iter()
            .position(|&word| !f32::from_le_bytes(word).is_finite())
        {
            bail!("{label}[{}] is not finite", i / (element / 4));
        }
    } else {
        for (i, record) in bytes.chunks(stride).enumerate() {
            ensure!(
                record[..element]
                    .as_chunks::<4>()
                    .0
                    .iter()
                    .all(|&word| f32::from_le_bytes(word).is_finite()),
                "{label}[{i}] is not finite"
            );
        }
    }
    Ok(())
}

fn check_finite<const N: usize>(
    values: impl Iterator<Item = [f32; N]>,
    count: usize,
    label: &str,
    mut visit: impl FnMut([f32; N]) -> Result<()>,
) -> Result<()> {
    let mut values = values;
    for i in 0..count {
        let value = values
            .next()
            .with_context(|| format!("{label}: expected {count} elements"))?;
        ensure!(
            value.iter().all(|component| component.is_finite()),
            "{label}[{i}] is not finite"
        );
        visit(value)?;
    }
    ensure!(
        values.next().is_none(),
        "{label}: expected {count} elements"
    );
    Ok(())
}

fn check_unit_vector(label: &str, xyz: [f32; 3]) -> Result<()> {
    const LENGTH_TOLERANCE: f64 = 5e-4;
    let [x, y, z] = xyz.map(f64::from);
    let length = (x * x + y * y + z * z).sqrt();
    ensure!(
        (length - 1.0).abs() <= LENGTH_TOLERANCE,
        "{label} must be a unit vector (length {length}; tolerance {LENGTH_TOLERANCE})"
    );
    Ok(())
}

fn read_optional<const N: usize>(
    values: Option<impl Iterator<Item = [f32; N]>>,
    count: usize,
    label: &str,
    mut check: impl FnMut([f32; N]) -> Result<()>,
) -> Result<Option<Vec<[f32; N]>>> {
    let Some(values) = values else {
        return Ok(None);
    };
    let mut output = Vec::new();
    output.try_reserve_exact(count)?;
    check_finite(values, count, label, |value| {
        check(value)?;
        output.push(value);
        Ok(())
    })?;
    Ok(Some(output))
}

fn append_triangles(
    triangles: &mut Vec<[u32; 3]>,
    mut locals: impl Iterator<Item = u32>,
    base: u32,
    count: u32,
    index_count: usize,
    restart: Option<u32>,
) -> Result<()> {
    for _ in 0..(index_count / 3) {
        let mut triangle = [0; 3];
        for index in &mut triangle {
            let local = locals.next().context("index stream ended early")?;
            ensure!(
                restart != Some(local),
                "index {local} is a reserved primitive restart value"
            );
            *index = rebase(base, count, local)
                .with_context(|| format!("index {local} is out of range for {count} vertices"))?;
        }
        triangles.push(triangle);
    }
    ensure!(
        locals.next().is_none(),
        "index stream contains unexpected extra entries"
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};

    fn triangle_document() -> (Value, Vec<u8>) {
        let positions: [[f32; 3]; 3] = [[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]];
        let bytes = positions
            .into_iter()
            .flatten()
            .flat_map(f32::to_le_bytes)
            .collect();
        let doc = json!({
            "asset": {"version": "2.0"},
            "buffers": [{"byteLength": 36}],
            "bufferViews": [{"buffer": 0, "byteLength": 36}],
            "accessors": [{
                "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                "min": [0,0,0], "max": [1,1,0]
            }],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}]
        });
        (doc, bytes)
    }

    fn decode(doc: Value, bytes: Vec<u8>) -> Result<(Mesh, Vec<String>)> {
        let root = serde_json::from_value(doc)?;
        let document = gltf::Document::from_json(root)?;
        let mut warnings = Vec::new();
        let mesh = read_mesh(document.meshes().next().unwrap(), &[bytes], &mut warnings)?;
        Ok((mesh, warnings))
    }

    fn interleaved_document() -> (Value, Vec<u8>) {
        let mut bytes = vec![0; 4];
        for (position, uv) in [
            ([0.0f32, 0.0, 0.0], [0, 0]),
            ([1.0, 0.0, 0.0], [255, 0]),
            ([0.0, 1.0, 0.0], [128, 255]),
        ] {
            for value in position
                .into_iter()
                .chain([0.0, 0.0, 1.0])
                .chain([1.0, 0.0, 0.0, -1.0])
            {
                bytes.extend(value.to_le_bytes());
            }
            bytes.extend(uv);
            bytes.extend([0, 0]); // Pad UV to four bytes per vertex.
        }
        bytes.extend([0, 0]); // Nonzero accessor byteOffset within the index bufferView.
        for index in [2u16, 0, 1] {
            bytes.extend(index.to_le_bytes());
        }
        let doc = json!({
            "asset": {"version": "2.0"},
            "buffers": [{"byteLength": bytes.len()}],
            "bufferViews": [
                {"buffer": 0, "byteOffset": 4, "byteLength": 130, "byteStride": 44, "target": 34962},
                {"buffer": 0, "byteOffset": 136, "byteLength": 8, "target": 34963}
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                    "min": [0,0,0], "max": [1,1,0]},
                {"bufferView": 0, "byteOffset": 12, "componentType": 5126, "count": 3, "type": "VEC3"},
                {"bufferView": 0, "byteOffset": 24, "componentType": 5126, "count": 3, "type": "VEC4"},
                {"bufferView": 0, "byteOffset": 40, "componentType": 5121, "normalized": true,
                    "count": 3, "type": "VEC2"},
                {"bufferView": 1, "byteOffset": 2, "componentType": 5123, "count": 3, "type": "SCALAR"}
            ],
            "materials": [{}],
            "meshes": [{"primitives": [
                {"attributes": {"POSITION": 0, "NORMAL": 1, "TANGENT": 2, "TEXCOORD_0": 3},
                    "indices": 4, "material": 0},
                {"attributes": {"POSITION": 0}}
            ]}]
        });
        (doc, bytes)
    }

    #[test]
    fn rebases_mixed_primitives_with_interleaved_normal_tangent_and_uv() {
        let (doc, bytes) = interleaved_document();
        let (mesh, warnings) = decode(doc, bytes).unwrap();

        assert_eq!(mesh.positions.len(), 6);
        assert_eq!(&mesh.positions[..3], &mesh.positions[3..]);
        assert_eq!(mesh.triangles, [[2, 0, 1], [3, 4, 5]]);
        assert_eq!(mesh.min, [0.0, 0.0, 0.0]);
        assert_eq!(mesh.max, [1.0, 1.0, 0.0]);
        let a = &mesh.primitives[0];
        assert_eq!(a.vertices, 0..3);
        assert_eq!(a.triangles, 0..1);
        assert_eq!(a.material, Some(0));
        assert_eq!(a.normals.as_deref(), Some(&[[0.0, 0.0, 1.0]; 3][..]));
        assert_eq!(a.tangents.as_deref(), Some(&[[1.0, 0.0, 0.0, -1.0]; 3][..]));
        assert_eq!(
            a.uvs.as_deref(),
            Some(&[[0.0, 0.0], [1.0, 0.0], [128.0 / 255.0, 1.0]][..])
        );
        let b = &mesh.primitives[1];
        assert_eq!(b.vertices, 3..6);
        assert_eq!(b.triangles, 1..2);
        assert_eq!(b.material, None);
        assert!(b.normals.is_none() && b.tangents.is_none() && b.uvs.is_none());
        assert_eq!(warnings.len(), 3);
    }

    #[test]
    fn validates_normal_and_tangent_unit_lengths_and_tangent_sign() {
        // First vertex component byte offsets in interleaved_document().
        const NORMAL_Z: usize = 24;
        const TANGENT_X: usize = 28;
        const TANGENT_W: usize = 40;
        for (offset, value, expected) in [
            (NORMAL_Z, 0.0f32, "NORMAL must be a unit vector"),
            (NORMAL_Z, 1.001, "NORMAL must be a unit vector"),
            (TANGENT_X, 0.0, "TANGENT.xyz must be a unit vector"),
            (TANGENT_X, 0.999, "TANGENT.xyz must be a unit vector"),
            (TANGENT_W, 0.0, "TANGENT.w must be -1 or 1"),
        ] {
            let (doc, mut bytes) = interleaved_document();
            bytes[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
            assert_rejected(doc, bytes, expected);
        }

        let (doc, mut bytes) = interleaved_document();
        bytes[NORMAL_Z..NORMAL_Z + 4].copy_from_slice(&1.0004f32.to_le_bytes());
        bytes[TANGENT_X..TANGENT_X + 4].copy_from_slice(&0.9996f32.to_le_bytes());
        assert!(decode(doc, bytes).is_ok());
    }

    fn with_u8_indices(indices: [u8; 3]) -> (Value, Vec<u8>) {
        let (mut doc, mut bytes) = triangle_document();
        bytes.extend(indices);
        doc["buffers"][0]["byteLength"] = json!(39);
        doc["bufferViews"].as_array_mut().unwrap().push(json!({
            "buffer": 0, "byteOffset": 36, "byteLength": 3, "target": 34963
        }));
        doc["accessors"].as_array_mut().unwrap().push(json!({
            "bufferView": 1, "componentType": 5121, "count": 3, "type": "SCALAR"
        }));
        doc["meshes"][0]["primitives"][0]["indices"] = json!(1);
        (doc, bytes)
    }

    fn assert_rejected(doc: Value, bytes: Vec<u8>, expected: &str) {
        let message = format!("{:#}", decode(doc, bytes).unwrap_err());
        assert!(
            message.contains(expected),
            "{message:?} did not contain {expected:?}"
        );
    }

    fn with_discarded_attribute(
        semantic: &str,
        data: &[u8],
        mut accessor: Value,
        stride: Option<usize>,
    ) -> (Value, Vec<u8>) {
        let (mut doc, mut bytes) = triangle_document();
        let mut view = json!({"buffer": 0, "byteOffset": bytes.len(), "byteLength": data.len()});
        if let Some(stride) = stride {
            view["byteStride"] = json!(stride);
        }
        bytes.extend_from_slice(data);
        doc["buffers"][0]["byteLength"] = json!(bytes.len());
        doc["bufferViews"].as_array_mut().unwrap().push(view);
        accessor["bufferView"] = json!(1);
        accessor["count"] = json!(3);
        doc["accessors"].as_array_mut().unwrap().push(accessor);
        doc["meshes"][0]["primitives"][0]["attributes"][semantic] = json!(1);
        (doc, bytes)
    }

    #[test]
    fn rejects_nonfinite_last_components_of_packed_discarded_colors() {
        for (semantic, shape, components) in [("COLOR_0", "VEC3", 3), ("COLOR_1", "VEC4", 4)] {
            for invalid in [f32::NAN, f32::INFINITY] {
                let mut values = vec![0.5_f32; 3 * components];
                values[2 * components - 1] = invalid; // Last component of record 1.
                let data: Vec<_> = values.into_iter().flat_map(f32::to_le_bytes).collect();
                let (doc, bytes) = with_discarded_attribute(
                    semantic,
                    &data,
                    json!({"componentType": 5126, "type": shape}),
                    None,
                );
                assert_rejected(doc, bytes, "COLOR_n[1] is not finite");
            }
        }
    }

    #[test]
    fn validates_strided_discarded_texcoords_without_reading_padding() -> Result<()> {
        // A four-byte accessor offset and padding between records, but no trailing padding.
        let data: Vec<_> = [f32::NAN, 0.0, 0.0, f32::NAN, 1.0, 0.0, f32::NAN, 0.0, 1.0]
            .into_iter()
            .flat_map(f32::to_le_bytes)
            .collect();
        let (doc, mut bytes) = with_discarded_attribute(
            "TEXCOORD_1",
            &data,
            json!({"byteOffset": 4, "componentType": 5126, "type": "VEC2"}),
            Some(12),
        );
        let (mesh, warnings) = decode(doc.clone(), bytes.clone())?;
        assert!(mesh.primitives[0].uvs.is_none());
        let (base_doc, base_bytes) = triangle_document();
        let (_, mut expected) = decode(base_doc, base_bytes)?;
        expected.push("mesh 0: TEXCOORD_n above set 0 is ignored for applicable primitives".into());
        assert_eq!(warnings, expected);

        let last_component = bytes.len() - 4;
        bytes[last_component..].copy_from_slice(&f32::NEG_INFINITY.to_le_bytes());
        assert_rejected(doc, bytes, "TEXCOORD_n[2] is not finite");
        Ok(())
    }

    #[test]
    fn validates_discarded_normalized_integer_layout_and_length() -> Result<()> {
        for (semantic, shape, component_type) in
            [("COLOR_0", "VEC4", 5121), ("TEXCOORD_1", "VEC2", 5123)]
        {
            let (doc, mut bytes) = with_discarded_attribute(
                semantic,
                &[0xff; 12],
                json!({"componentType": component_type, "type": shape, "normalized": true}),
                None,
            );
            decode(doc.clone(), bytes.clone())?;

            let mut misaligned = doc.clone();
            misaligned["accessors"][1]["byteOffset"] = json!(2);
            assert_rejected(
                misaligned,
                bytes.clone(),
                &format!("{semantic}: vertex attribute elements must be 4-byte aligned"),
            );
            let mut short_count = doc.clone();
            short_count["accessors"][1]["count"] = json!(2);
            assert_rejected(
                short_count,
                bytes.clone(),
                &format!("{semantic}: count does not match POSITION"),
            );
            bytes.pop();
            assert_rejected(
                doc,
                bytes,
                &format!("{semantic}: bufferView extends beyond declared or actual buffer data"),
            );
        }
        Ok(())
    }

    #[test]
    fn rejects_bad_index_streams() {
        let (doc, bytes) = with_u8_indices([0, 1, 3]);
        assert_rejected(doc, bytes, "index 3 is out of range");
        let (doc, bytes) = with_u8_indices([0, 1, 255]);
        assert_rejected(doc, bytes, "primitive restart");
        let (mut doc, bytes) = with_u8_indices([0, 1, 2]);
        doc["accessors"][1]["normalized"] = json!(true);
        assert_rejected(doc, bytes, "non-normalized unsigned SCALAR");
        let (mut doc, bytes) = with_u8_indices([0, 1, 2]);
        doc["accessors"][1]["count"] = json!(2);
        assert_rejected(doc, bytes, "multiple of three");
        let (mut doc, bytes) = with_u8_indices([0, 1, 2]);
        doc["bufferViews"][1]["byteStride"] = json!(4);
        assert_rejected(doc, bytes, "indices must not have a byteStride");
    }

    #[test]
    fn rejects_bad_accessor_layouts() {
        let (doc, mut bytes) = triangle_document();
        bytes.pop();
        assert_rejected(doc, bytes, "actual buffer data");
        let (mut doc, bytes) = triangle_document();
        doc["bufferViews"][0]["byteLength"] = json!(35);
        assert_rejected(doc, bytes, "extends beyond bufferView");
        let (mut doc, bytes) = triangle_document();
        doc["bufferViews"][0]["byteStride"] = json!(8);
        assert_rejected(doc, bytes, "invalid byteStride");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["byteOffset"] = json!(1);
        assert_rejected(doc, bytes, "offset is not aligned");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["byteOffset"] = json!(u64::MAX - 3);
        assert_rejected(doc, bytes, "range overflows");
    }

    #[test]
    fn rejects_nonfinite_values_and_illegal_attribute_formats() {
        let (doc, mut bytes) = triangle_document();
        bytes[..4].copy_from_slice(&f32::NAN.to_le_bytes());
        assert_rejected(doc, bytes, "POSITION[0] is not finite");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["type"] = json!("VEC4");
        assert_rejected(doc, bytes, "POSITION: invalid dimensions");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["componentType"] = json!(5123);
        assert_rejected(doc, bytes, "POSITION: invalid dimensions");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["normalized"] = json!(true);
        assert_rejected(doc, bytes, "POSITION: invalid dimensions");
        let (mut doc, bytes) = triangle_document();
        let mut normal = doc["accessors"][0].clone();
        normal["count"] = json!(2);
        doc["accessors"].as_array_mut().unwrap().push(normal);
        doc["meshes"][0]["primitives"][0]["attributes"]["NORMAL"] = json!(1);
        assert_rejected(doc, bytes, "NORMAL: count does not match");
    }

    #[test]
    fn rejects_unsupported_geometry_and_counts_before_allocation() {
        let (mut doc, bytes) = triangle_document();
        doc["meshes"][0]["primitives"][0]["mode"] = json!(5);
        assert_rejected(doc, bytes, "only TRIANGLES");
        let (mut doc, bytes) = triangle_document();
        doc["meshes"][0]["primitives"][0]["targets"] = json!([{"POSITION": 0}]);
        assert_rejected(doc, bytes, "morph targets");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["sparse"] = json!({
            "count": 1, "indices": {"bufferView": 0, "componentType": 5121},
            "values": {"bufferView": 0}
        });
        assert_rejected(doc, bytes, "sparse accessors");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["count"] = json!(0);
        assert_rejected(doc, bytes, "zero elements");
        let (mut doc, bytes) = triangle_document();
        doc["accessors"][0]["count"] = json!(MAX_VERTICES + 1);
        assert_rejected(doc, bytes, "mesh vertex limit");
        let (mut doc, bytes) = with_u8_indices([0, 1, 2]);
        doc["accessors"][1]["count"] = json!(3 * (MAX_TRIANGLES + 1));
        assert_rejected(doc, bytes, "mesh triangle limit");
    }
}
