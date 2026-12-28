//! Small filesystem helpers for background workers and cache publication.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// Read a regular file while enforcing an upper byte limit before allocation.
pub fn read_file_limited(path: &Path, max_bytes: u64) -> io::Result<Vec<u8>> {
    let metadata = fs::metadata(path)?;
    if !metadata.is_file() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "path is not a regular file",
        ));
    }
    if metadata.len() > max_bytes {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "file exceeds size limit",
        ));
    }
    let mut file = File::open(path)?;
    let mut data = Vec::with_capacity(metadata.len() as usize);
    (&mut file)
        .take(max_bytes.saturating_add(1))
        .read_to_end(&mut data)?;
    if data.len() as u64 > max_bytes {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "file exceeds size limit",
        ));
    }
    Ok(data)
}

/// Write bytes to a sibling temporary file, run an optional validator against
/// the temp path, then atomically rename it over `path`.
///
/// On any failure the temporary file is removed and an existing destination is
/// left untouched. The temporary name includes the process id and a monotonic
/// counter, and is opened with `create_new` to avoid clobbering unrelated
/// files.
pub fn write_atomic_validated<F>(path: &Path, data: &[u8], validate: F) -> io::Result<()>
where
    F: FnOnce(&Path) -> io::Result<()>,
{
    let file_name = path.file_name().ok_or_else(|| {
        io::Error::new(io::ErrorKind::InvalidInput, "destination has no filename")
    })?;
    let parent = path
        .parent()
        .filter(|parent| !parent.as_os_str().is_empty());
    let mut last_error = None;
    for _ in 0..64 {
        let counter = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let mut temp_name = file_name.to_os_string();
        temp_name.push(format!(".{}.{}.tmp", std::process::id(), counter));
        let temp_path = match parent {
            Some(parent) => parent.join(&temp_name),
            None => PathBuf::from(&temp_name),
        };
        let mut file = match OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temp_path)
        {
            Ok(file) => file,
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {
                last_error = Some(error);
                continue;
            }
            Err(error) => return Err(error),
        };

        let result = (|| -> io::Result<()> {
            file.write_all(data)?;
            file.flush()?;
            drop(file);
            validate(&temp_path)?;
            fs::rename(&temp_path, path)
        })();
        match result {
            Ok(()) => return Ok(()),
            Err(error) => {
                let _ = fs::remove_file(&temp_path);
                return Err(error);
            }
        }
    }
    Err(last_error.unwrap_or_else(|| {
        io::Error::new(
            io::ErrorKind::AlreadyExists,
            "unable to allocate a temporary file",
        )
    }))
}

/// Write bytes atomically without an extra validation step.
pub fn write_atomic(path: &Path, data: &[u8]) -> io::Result<()> {
    write_atomic_validated(path, data, |_| Ok(()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            static NEXT: AtomicU64 = AtomicU64::new(0);
            let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .ancestors()
                .nth(3)
                .expect("workspace root")
                .join("target");
            let path = root.join(format!(
                "qm_rank_ghost_test_{}_{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn atomic_write_replaces_existing_file() {
        let root = TestDir::new();
        let path = root.path().join("target.bin");
        fs::write(&path, b"old").unwrap();
        write_atomic(&path, b"new bytes").unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"new bytes");
        let leftovers: Vec<_> = fs::read_dir(root.path())
            .unwrap()
            .map(|entry| entry.unwrap().file_name())
            .collect();
        assert_eq!(leftovers, vec![path.file_name().unwrap().to_os_string()]);
    }

    #[test]
    fn validation_failure_preserves_existing_file_and_cleans_temp() {
        let root = TestDir::new();
        let path = root.path().join("target.bin");
        fs::write(&path, b"keep").unwrap();
        let error = write_atomic_validated(&path, b"candidate", |temp| {
            assert_eq!(fs::read(temp).unwrap(), b"candidate");
            Err(io::Error::other("validation failed"))
        })
        .unwrap_err();
        assert_eq!(error.to_string(), "validation failed");
        assert_eq!(fs::read(&path).unwrap(), b"keep");
        let leftovers: Vec<_> = fs::read_dir(root.path()).unwrap().collect();
        assert_eq!(leftovers.len(), 1);
    }

    #[test]
    fn validation_can_inspect_temp_and_missing_parent_fails() {
        let root = TestDir::new();
        let path = root.path().join("validated.bin");
        write_atomic_validated(&path, b"ok", |temp| {
            assert!(temp.exists());
            assert_ne!(temp, path);
            Ok(())
        })
        .unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"ok");

        let missing = root.path().join("missing").join("x.bin");
        assert!(write_atomic(&missing, b"x").is_err());
    }

    #[test]
    fn read_file_limited_enforces_regular_file_and_size() {
        let root = TestDir::new();
        let path = root.path().join("data.bin");
        fs::write(&path, b"12345").unwrap();
        assert_eq!(read_file_limited(&path, 5).unwrap(), b"12345");
        assert!(read_file_limited(&path, 4).is_err());
        assert!(read_file_limited(root.path(), 100).is_err());
        assert!(read_file_limited(&root.path().join("missing"), 100).is_err());
    }

    #[test]
    fn concurrent_writes_do_not_share_temp_names() {
        let root = TestDir::new();
        let path = root.path().join("target.bin");
        let mut handles = Vec::new();
        for index in 0..8u32 {
            let path = path.clone();
            handles.push(std::thread::spawn(move || {
                write_atomic(&path, format!("value-{index}").as_bytes())
            }));
        }
        for handle in handles {
            assert!(handle.join().unwrap().is_ok());
        }
        let content = fs::read_to_string(&path).unwrap();
        assert!(content.starts_with("value-"));
    }
}
