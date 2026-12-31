//! Opt-in local cache for the editor packet of a byte-identical, self-contained import.
use std::fmt;
use std::fs::{self, File};
use std::io::{self, BufWriter, Read, Write};
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, ensure};
use sha2::{Digest, Sha256};

use crate::{dependencies, dependencies::Dependencies, packet, scene::Scene, source};

const MAGIC: &[u8; 8] = b"PNCACHE1";
const HEADER_LEN: usize = 8 + 32 + 4 + 32;
const MAX_PACKET: usize = 64 << 20;
const MAX_COMPILER: usize = 64 << 20;

fn diagnostic_to(mut sink: impl Write, message: fmt::Arguments<'_>) {
    let _ = writeln!(sink, "{message}");
}

fn diagnostic(message: fmt::Arguments<'_>) {
    diagnostic_to(io::stderr().lock(), message);
}

// The low nibble chooses one of 16 fixed slots. Slots are never overwritten.
// Only this tool's complete entries (and at most one staging file per slot) are bounded.
struct Slot {
    path: PathBuf,
    key: [u8; 32],
}

enum Lookup {
    Empty,
    Occupied,
    Hit(Vec<u8>),
}

impl Slot {
    fn new(dir: &Path, source_digest: &[u8; 32]) -> Result<Self> {
        #[cfg(target_os = "linux")]
        let executable = PathBuf::from("/proc/self/exe");
        #[cfg(not(target_os = "linux"))]
        let executable = std::env::current_exe()?;

        let compiler = File::open(&executable).context("open running compiler")?;
        let mut executable_bytes = Vec::new();
        compiler
            .take(MAX_COMPILER as u64 + 1)
            .read_to_end(&mut executable_bytes)
            .context("read running compiler")?;
        ensure!(
            !executable_bytes.is_empty() && executable_bytes.len() <= MAX_COMPILER,
            "compiler must be nonempty and no larger than 64 MiB"
        );

        let mut hash = Sha256::new();
        hash.update(MAGIC);
        hash.update(packet::MAGIC);
        hash.update(packet::EDITOR_VERSION.to_le_bytes());
        hash.update(dependencies::MAGIC);
        hash.update(Sha256::digest(&executable_bytes));
        hash.update(source_digest);
        let key: [u8; 32] = hash.finalize().into();
        let path = dir.join(format!("peanut-assets-v1-{:x}.pncache", key[0] & 15));
        Ok(Self { path, key })
    }

    fn checksum(&self, bytes: &[u8]) -> [u8; 32] {
        let mut hash = Sha256::new();
        hash.update(self.key);
        hash.update(bytes);
        hash.finalize().into()
    }

    fn read(&self) -> Result<Lookup> {
        let metadata = match self.path.symlink_metadata() {
            Ok(metadata) => metadata,
            Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(Lookup::Empty),
            Err(err) => return Err(err.into()),
        };
        ensure!(metadata.is_file(), "cache slot is not a regular file");
        let mut file = File::open(&self.path)?;
        let size = file.metadata()?.len();
        ensure!(
            (HEADER_LEN as u64..=(HEADER_LEN + MAX_PACKET) as u64).contains(&size),
            "invalid cache entry size"
        );

        let mut header = [0; HEADER_LEN];
        file.read_exact(&mut header)?;
        ensure!(&header[..8] == MAGIC, "invalid cache entry signature");
        let len = u32::from_le_bytes(header[40..44].try_into()?) as usize;
        ensure!(
            (12..=MAX_PACKET).contains(&len) && size == (HEADER_LEN + len) as u64,
            "invalid cache payload length"
        );
        if header[8..40] != self.key {
            return Ok(Lookup::Occupied);
        }

        let mut bytes = vec![0; len];
        file.read_exact(&mut bytes)?;
        ensure!(file.read(&mut [0])? == 0, "trailing cache data");
        ensure!(
            bytes.starts_with(packet::MAGIC)
                && bytes[8..12] == packet::EDITOR_VERSION.to_le_bytes(),
            "invalid cached editor packet header"
        );
        ensure!(
            header[44..] == self.checksum(&bytes),
            "cache checksum mismatch"
        );
        Ok(Lookup::Hit(bytes))
    }

    fn publish(&self, bytes: &[u8]) -> Result<()> {
        fs::create_dir_all(self.path.parent().context("cache directory is missing")?)?;
        let staged = self.path.with_extension("pending");
        // Unique ownership of this slot's one staging name. Contenders or stale
        // staging files are bypassed rather than erased or waited on.
        let file = File::create_new(&staged).context("create cache staging file")?;
        let result = (|| {
            let mut file = file;
            file.write_all(MAGIC)?;
            file.write_all(&self.key)?;
            file.write_all(&u32::try_from(bytes.len())?.to_le_bytes())?;
            file.write_all(&self.checksum(bytes))?;
            file.write_all(bytes)?;
            // A power loss may discard this expendable entry. Readers verify
            // its entire length and checksum before using any cached bytes.
            drop(file);
            // One same-directory publication, never replacing any existing path.
            fs::hard_link(&staged, &self.path).context("publish cache entry")
        })();
        let cleanup = fs::remove_file(&staged).context("remove cache staging file");
        result.and(cleanup)
    }
}

enum Packet {
    Cached(Vec<u8>),
    Imported(Box<Scene>),
}

/// A validated cached packet or an imported scene ready for serialization.
pub struct PreparedPacket {
    packet: Packet,
    capture: Option<(Slot, Vec<u8>)>,
}

impl PreparedPacket {
    pub fn prepare(input: &Path, dir: &Path) -> Result<(Self, Dependencies)> {
        // Identical main-file validation and bytes to the normal importer. Only a
        // prior successful import with a single main-file dependency can seed a hit.
        let (path, bytes) = source::read_main(input)?;
        let (mut dependencies, digest) = Dependencies::from_main(&bytes);
        let mut missed = None;
        match Slot::new(dir, &digest) {
            Ok(slot) => match slot.read() {
                Ok(Lookup::Hit(bytes)) => {
                    diagnostic(format_args!("asset cache hit: {}", slot.path.display()));
                    return Ok((
                        Self {
                            packet: Packet::Cached(bytes),
                            capture: None,
                        },
                        dependencies,
                    ));
                }
                Ok(Lookup::Empty) => missed = Some(slot),
                Ok(Lookup::Occupied) => {
                    diagnostic(format_args!(
                        "asset cache miss: slot occupied: {}",
                        slot.path.display()
                    ));
                }
                Err(err) => diagnostic(format_args!(
                    "asset cache entry rejected: {}: {err:#}; compiling without it",
                    slot.path.display()
                )),
            },
            Err(err) => diagnostic(format_args!(
                "asset cache unavailable: {err:#}; compiling without it"
            )),
        }
        let scene = Scene::load_impl(path, bytes, Some(&mut dependencies))?;
        let capture = if dependencies.is_self_contained() {
            missed.map(|slot| {
                diagnostic(format_args!("asset cache miss: {}", slot.path.display()));
                (slot, Vec::new())
            })
        } else {
            diagnostic(format_args!("asset cache bypass: external dependencies"));
            None
        };
        Ok((
            Self {
                packet: Packet::Imported(Box::new(scene)),
                capture,
            },
            dependencies,
        ))
    }

    pub fn write_packet(&mut self, mut out: impl Write) -> Result<()> {
        match &self.packet {
            Packet::Cached(bytes) => {
                out.write_all(bytes)?;
                Ok(out.flush()?)
            }
            Packet::Imported(scene) => {
                let mut capture = self.capture.take();
                if let Some((_, bytes)) = &mut capture {
                    bytes.clear();
                }
                // Packet fields are written in small pieces. Buffer upstream
                // of Capture so it sees blocks rather than individual fields.
                {
                    let mut writer = BufWriter::new(Capture {
                        out,
                        capture: &mut capture,
                        diagnostics: io::stderr(),
                        limit: MAX_PACKET,
                    });
                    packet::write_editor(scene, &mut writer)?;
                    writer.flush()?;
                }
                self.capture = capture;
                Ok(())
            }
        }
    }

    /// Call only after both requested outputs have been written successfully.
    pub fn publish(self) {
        if let Some((slot, bytes)) = self.capture
            && !bytes.is_empty()
            && let Err(err) = slot.publish(&bytes)
        {
            diagnostic(format_args!(
                "asset cache not stored: {}: {err:#}",
                slot.path.display()
            ));
        }
    }
}

struct Capture<'a, W, D> {
    out: W,
    capture: &'a mut Option<(Slot, Vec<u8>)>,
    diagnostics: D,
    limit: usize,
}

impl<W: Write, D: Write> Write for Capture<'_, W, D> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        let written = self.out.write(bytes)?;
        if let Some((_, captured)) = self.capture {
            if written <= self.limit - captured.len() {
                captured.extend_from_slice(&bytes[..written]);
            } else {
                *self.capture = None;
                diagnostic_to(
                    &mut self.diagnostics,
                    format_args!("asset cache bypass: packet exceeds 64 MiB"),
                );
            }
        }
        Ok(written)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.out.flush()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cache_capture_diagnostic_failure_does_not_interrupt_packet() -> io::Result<()> {
        #[derive(Default)]
        struct ClosedPipe(bool);
        impl Write for ClosedPipe {
            fn write(&mut self, _: &[u8]) -> io::Result<usize> {
                self.0 = true;
                Err(io::ErrorKind::BrokenPipe.into())
            }

            fn flush(&mut self) -> io::Result<()> {
                Err(io::ErrorKind::BrokenPipe.into())
            }
        }

        let mut cached = Some((
            Slot {
                path: PathBuf::new(),
                key: [0; 32],
            },
            Vec::new(),
        ));
        let mut writer = Capture {
            out: Vec::new(),
            capture: &mut cached,
            diagnostics: ClosedPipe::default(),
            limit: 1,
        };
        writer.write_all(b"a")?;
        writer.write_all(b"b")?;
        writer.write_all(b"c")?;
        assert!(writer.diagnostics.0);
        assert!(writer.capture.is_none());
        assert_eq!(writer.out, b"abc");
        Ok(())
    }
}
