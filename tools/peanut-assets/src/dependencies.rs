use std::{collections::BTreeMap, io::Write};

use anyhow::{Result, ensure};
use sha2::{Digest, Sha256};

pub(crate) const MAGIC: &[u8; 8] = b"PNDEPS01";

/// SHA-256 digests of the bytes read by a successful scene import.
pub struct Dependencies(pub(crate) BTreeMap<String, [u8; 32]>);

impl Dependencies {
    pub(crate) fn from_main(bytes: &[u8]) -> (Self, [u8; 32]) {
        let digest = Sha256::digest(bytes).into();
        (Self(BTreeMap::from([(String::new(), digest)])), digest)
    }

    pub(crate) fn is_self_contained(&self) -> bool {
        self.0.len() == 1 && self.0.contains_key("")
    }

    pub(crate) fn record(&mut self, path: String, bytes: &[u8]) -> Result<()> {
        let digest = Sha256::digest(bytes).into();
        let entry = self.0.entry(path);
        use std::collections::btree_map::Entry;
        match entry {
            Entry::Occupied(previous) => ensure!(
                previous.get() == &digest,
                "dependency changed during import: {}",
                previous.key()
            ),
            Entry::Vacant(entry) => {
                entry.insert(digest);
            }
        }
        Ok(())
    }

    /// Write PNDEPS01, with the empty main-file path first, then sorted URI paths.
    pub fn write(&self, mut writer: impl Write) -> Result<()> {
        writer.write_all(MAGIC)?;
        writer.write_all(&u32::try_from(self.0.len())?.to_le_bytes())?;
        for (path, digest) in &self.0 {
            writer.write_all(&u32::try_from(path.len())?.to_le_bytes())?;
            writer.write_all(path.as_bytes())?;
            writer.write_all(digest)?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dependencies_reject_conflicting_bytes_for_same_path() -> Result<()> {
        let mut dependencies = Dependencies(BTreeMap::new());
        dependencies.record("mesh.bin".into(), b"first")?;
        dependencies.record("mesh.bin".into(), b"first")?;
        assert_eq!(dependencies.0.len(), 1);
        assert!(
            dependencies
                .record("mesh.bin".into(), b"second")
                .unwrap_err()
                .to_string()
                .contains("mesh.bin")
        );
        Ok(())
    }
}
