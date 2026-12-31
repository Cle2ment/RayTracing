use std::fs;
use std::io::Read;
use std::ops::Range;
use std::path::{Component, Path, PathBuf};

use anyhow::{Context, Result, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use gltf::{Document, binary::Glb, json};
use serde_json::Value;

use crate::dependencies::Dependencies;

const MAX_BYTES: usize = 256 * 1024 * 1024;
const MAX_JSON: usize = 32 * 1024 * 1024;

fn read_file(path: &Path) -> Result<Vec<u8>> {
    let meta = path
        .metadata()
        .with_context(|| format!("open {}", path.display()))?;
    ensure!(
        meta.is_file() && meta.len() <= MAX_BYTES as u64,
        "expected a regular file up to 256 MiB: {}",
        path.display()
    );
    let file = fs::File::open(path).with_context(|| format!("read {}", path.display()))?;
    let mut bytes = Vec::with_capacity(meta.len() as usize + 1);
    file.take(MAX_BYTES as u64 + 1)
        .read_to_end(&mut bytes)
        .with_context(|| format!("read {}", path.display()))?;
    ensure!(
        bytes.len() <= MAX_BYTES,
        "file exceeds 256 MiB: {}",
        path.display()
    );
    Ok(bytes)
}

pub(crate) fn read_main(path: &Path) -> Result<(PathBuf, Vec<u8>)> {
    let path = path
        .canonicalize()
        .with_context(|| format!("resolve {}", path.display()))?;
    // Report a root path as missing its asset directory before attempting I/O.
    path.parent().context("asset has no parent directory")?;
    let bytes = read_file(&path)?;
    Ok((path, bytes))
}

fn decode_path(uri: &str) -> Result<String> {
    let mut bytes = uri.bytes();
    let mut out = Vec::new();
    while let Some(b) = bytes.next() {
        if b == b'%' {
            let mut digit = || {
                bytes
                    .next()
                    .and_then(|b| (b as char).to_digit(16))
                    .context("invalid percent escape in resource path")
            };
            out.push((digit()? * 16 + digit()?) as u8);
        } else {
            out.push(b);
        }
    }
    Ok(String::from_utf8(out)?)
}

pub(crate) fn read_uri(
    root: &Path,
    uri: &str,
    dependencies: Option<&mut Dependencies>,
) -> Result<Vec<u8>> {
    if let Some(data) = uri.strip_prefix("data:") {
        let (header, payload) = data.split_once(',').context("missing data URI payload")?;
        ensure!(
            header.ends_with(";base64"),
            "only base64 data URIs are supported"
        );
        return STANDARD.decode(payload).context("invalid base64 data");
    }
    ensure!(
        !uri.contains(['?', '#']),
        "resource URI must not contain a query or fragment"
    );
    let resource = decode_path(uri)?;
    ensure!(
        !resource.is_empty()
            && !resource.contains([':', '\\', '\0'])
            && Path::new(&resource)
                .components()
                .all(|part| matches!(part, Component::Normal(_) | Component::CurDir)),
        "expected a relative local URI: {resource}"
    );
    let path = root
        .join(&resource)
        .canonicalize()
        .with_context(|| format!("resolve {resource}"))?;
    ensure!(
        path.starts_with(root),
        "resource outside asset directory: {resource}"
    );
    let bytes = read_file(&path)?;
    if let Some(dependencies) = dependencies {
        // Keep the decoded logical URI, not the canonical filesystem spelling.
        let path = resource
            .split('/')
            .filter(|part| !matches!(*part, "" | "."))
            .collect::<Vec<_>>()
            .join("/");
        ensure!(!path.is_empty(), "empty dependency path: {resource}");
        dependencies.record(path, &bytes)?;
    }
    Ok(bytes)
}

// gltf-json 1.4 narrows unsigned index tokens with `as u32`. Reject them
// before deserialization, excluding arbitrary application metadata.
fn check_numbers(value: &Value) -> Result<()> {
    match value {
        Value::Object(fields) => {
            for (key, item) in fields {
                if key != "extras" {
                    check_numbers(item).with_context(|| key.clone())?;
                }
            }
        }
        Value::Array(items) => {
            for item in items {
                check_numbers(item)?;
            }
        }
        Value::Number(n) => ensure!(
            n.as_u64().is_none_or(|x| u32::try_from(x).is_ok()),
            "unsigned integer outside the 32-bit asset format: {n}"
        ),
        _ => {}
    }
    Ok(())
}

fn parse(bytes: &[u8]) -> Result<(Document, Option<Range<usize>>)> {
    let (text, bin) = if bytes.starts_with(b"glTF") {
        ensure!(
            bytes.len() >= 12 && bytes[8..12] == (bytes.len() as u32).to_le_bytes(),
            "incorrect GLB length"
        );
        let glb = Glb::from_slice(bytes)?;
        // Glb::from_slice validates the recognized chunks but ignores trailing
        // data after BIN. Only complete, aligned extension chunks may follow.
        let json_len = glb.json.len();
        let bin_len = glb.bin.as_ref().map_or(0, |data| 8 + data.len());
        ensure!(
            json_len.is_multiple_of(4) && bin_len.is_multiple_of(4),
            "unaligned GLB chunk"
        );
        let mut tail = &bytes[20 + json_len + bin_len..];
        while !tail.is_empty() {
            let header = tail.get(..8).context("truncated GLB chunk header")?;
            let size = u32::from_le_bytes(header[..4].try_into()?) as usize;
            ensure!(
                &header[4..] != b"JSON" && &header[4..] != b"BIN\0",
                "duplicate GLB chunk"
            );
            ensure!(size.is_multiple_of(4), "unaligned GLB extension chunk");
            tail = tail[8..]
                .get(size..)
                .context("truncated GLB extension chunk")?;
        }
        let bin = glb
            .bin
            .as_ref()
            .map(|_| 28 + json_len..20 + json_len + bin_len);
        (glb.json, bin)
    } else {
        (bytes.into(), None)
    };
    ensure!(text.len() <= MAX_JSON, "glTF JSON exceeds 32 MiB");
    check_numbers(&serde_json::from_slice(&text)?)?;
    let root = json::Root::from_slice(&text)?;
    ensure!(
        root.asset.version == "2.0" && root.asset.min_version.as_deref().is_none_or(|v| v == "2.0"),
        "expected glTF 2.0"
    );
    ensure!(
        root.extensions_required.is_empty(),
        "unsupported required extensions: {:?}",
        root.extensions_required
    );
    ensure!(
        root.animations.is_empty() && root.skins.is_empty(),
        "only static scenes are supported"
    );

    // gltf-json's POSITION validation hook dereferences the index before
    // reporting other validation errors. Never invoke it with a dangling index.
    let mut vertices = 0u64;
    let mut indices = 0u64;
    for (m, mesh) in root.meshes.iter().enumerate() {
        for (p, primitive) in mesh.primitives.iter().enumerate() {
            let key = json::validation::Checked::Valid(json::mesh::Semantic::Positions);
            let pos = primitive
                .attributes
                .get(&key)
                .and_then(|id| root.accessors.get(id.value()))
                .with_context(|| format!("mesh {m} primitive {p}: invalid POSITION accessor"))?;
            vertices += pos.count.0;
            indices += primitive
                .indices
                .and_then(|id| root.accessors.get(id.value()))
                .map_or(pos.count.0, |a| a.count.0);
            ensure!(
                vertices <= 4_000_000 && indices <= 12_000_000,
                "mesh {m} primitive {p}: geometry exceeds the import budget"
            );
        }
    }
    for (i, image) in root.images.iter().enumerate() {
        ensure!(
            image.uri.is_some() != image.buffer_view.is_some(),
            "image {i}: expected exactly one URI or bufferView"
        );
    }
    Ok((Document::from_json(root)?, bin))
}

pub(crate) struct Buffer(Vec<u8>, Range<usize>);

impl AsRef<[u8]> for Buffer {
    fn as_ref(&self) -> &[u8] {
        &self.0[self.1.clone()]
    }
}

pub(crate) fn load(
    bytes: Vec<u8>,
    root: &Path,
    mut dependencies: Option<&mut Dependencies>,
) -> Result<(Document, Vec<Buffer>)> {
    let (doc, bin) = parse(&bytes)?;
    let mut bin = bin.map(|range| (bytes, range));
    let mut buffers = Vec::new();
    let mut remaining = MAX_BYTES;
    for buffer in doc.buffers() {
        let id = buffer.index();
        let len = buffer.length();
        ensure!(
            len > 0 && len <= remaining,
            "buffer {id}: invalid length or total exceeds 256 MiB"
        );
        let data = match buffer.source() {
            gltf::buffer::Source::Bin => {
                ensure!(id == 0, "buffer {id}: BIN must be first");
                let (bytes, range) = bin.take().context("missing GLB BIN chunk")?;
                let actual = range.len();
                ensure!(actual <= len + 3, "unexpected GLB BIN padding");
                ensure!(
                    actual >= len,
                    "buffer {id}: expected {len} bytes, got {actual}"
                );
                let payload = range.start..range.start + len;
                // Reuse the already loaded container for the usual case. Do not
                // keep a large unrelated JSON/extension chunk live during decode.
                if bytes.capacity() - len <= 1 << 20 {
                    Buffer(bytes, payload)
                } else {
                    Buffer(bytes[payload].to_vec(), 0..len)
                }
            }
            gltf::buffer::Source::Uri(uri) => {
                // An external first buffer leaves BIN unused. Release the GLB before I/O.
                drop(bin.take());
                let mut data = read_uri(root, uri, dependencies.as_deref_mut())
                    .with_context(|| format!("buffer {id}"))?;
                ensure!(
                    data.len() >= len,
                    "buffer {id}: expected {len} bytes, got {}",
                    data.len()
                );
                data.truncate(len);
                data.shrink_to_fit();
                Buffer(data, 0..len)
            }
        };
        buffers.push(data);
        remaining -= len;
    }
    for view in doc.views() {
        let size = view.buffer().length();
        ensure!(
            view.length() != 0
                && view
                    .offset()
                    .checked_add(view.length())
                    .is_some_and(|end| end <= size),
            "bufferView {} outside buffer {}",
            view.index(),
            view.buffer().index()
        );
    }
    Ok((doc, buffers))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn glb(declared: usize, bin: Option<&[u8]>, extension_len: usize) -> Vec<u8> {
        let mut json =
            format!(r#"{{"asset":{{"version":"2.0"}},"buffers":[{{"byteLength":{declared}}}]}}"#)
                .into_bytes();
        json.resize(json.len().next_multiple_of(4), b' ');
        let mut bytes = b"glTF".to_vec();
        bytes.extend_from_slice(&2_u32.to_le_bytes());
        bytes.extend_from_slice(&[0; 4]); // Total length is filled in after the chunks.
        bytes.extend_from_slice(&u32::try_from(json.len()).unwrap().to_le_bytes());
        bytes.extend_from_slice(b"JSON");
        bytes.extend_from_slice(&json);
        if let Some(bin) = bin {
            bytes.extend_from_slice(&u32::try_from(bin.len()).unwrap().to_le_bytes());
            bytes.extend_from_slice(b"BIN\0");
            bytes.extend_from_slice(bin);
        }
        if extension_len != 0 {
            bytes.extend_from_slice(&u32::try_from(extension_len).unwrap().to_le_bytes());
            bytes.extend_from_slice(b"TEST");
            bytes.resize(bytes.len() + extension_len, 0xcc);
        }
        let len = u32::try_from(bytes.len()).unwrap();
        bytes[8..12].copy_from_slice(&len.to_le_bytes());
        bytes
    }

    #[test]
    fn glb_bin_reuses_container_and_hides_padding() -> Result<()> {
        let bytes = glb(3, Some(&[1, 2, 3, 0]), 0);
        let allocation = bytes.as_ptr();
        let (_, buffers) = load(bytes, Path::new("."), None)?;
        assert_eq!(buffers.len(), 1);
        assert_eq!(buffers[0].0.as_ptr(), allocation);
        assert_eq!(buffers[0].as_ref(), &[1, 2, 3]);
        Ok(())
    }

    #[test]
    fn glb_bin_does_not_keep_a_large_extension_or_expose_padding() -> Result<()> {
        let bytes = glb(3, Some(&[1, 2, 3, 0]), (1 << 20) + 4);
        let (_, buffers) = load(bytes, Path::new("."), None)?;
        assert_eq!(buffers.len(), 1);
        assert_eq!(buffers[0].0.len(), 3);
        assert_eq!(buffers[0].as_ref(), &[1, 2, 3]);
        Ok(())
    }

    #[test]
    fn glb_bin_rejects_missing_short_and_excess_data() {
        for (declared, bin, expected) in [
            (3, None, "missing GLB BIN chunk"),
            (
                5,
                Some(&[1, 2, 3, 4][..]),
                "buffer 0: expected 5 bytes, got 4",
            ),
            (
                3,
                Some(&[1, 2, 3, 0, 0, 0, 0, 0][..]),
                "unexpected GLB BIN padding",
            ),
        ] {
            let Err(error) = load(glb(declared, bin, 0), Path::new("."), None) else {
                panic!("expected import to fail: {expected}");
            };
            assert_eq!(error.to_string(), expected);
        }
    }
}
