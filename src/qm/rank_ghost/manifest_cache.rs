//! watchable.jsonl 磁盘缓存与元数据校验。
//!
//! 缓存正文、元数据读取、JSON 解析、sha256 计算全部留在 Rust 侧；
//! C++ 只负责后台任务调度和把解析结果复制到现有列表结构。

use std::io;
use std::path::Path;

use sha2::{Digest, Sha256};

use crate::fs_util::read_file_limited;
use crate::manifest::{parse_manifest, RankEntry, MAX_MANIFEST_BYTES};

/// 缓存正文大小上限，与网络响应上限一致。
pub const MAX_MANIFEST_CACHE_BYTES: u64 = MAX_MANIFEST_BYTES as u64;
pub const MAX_MANIFEST_META_BYTES: u64 = 256;
pub const MANIFEST_META_PREFIX: &str = "QMWM1";
pub const SHA256_BYTES: usize = 32;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ManifestMeta {
    pub last_modified: i64,
    pub sha256: [u8; SHA256_BYTES],
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ManifestCache {
    pub entries: Vec<RankEntry>,
    pub sha256: [u8; SHA256_BYTES],
    pub remote_last_modified: Option<i64>,
}

/// 格式：`QMWM1 <last-modified> <sha256>`。
pub fn parse_manifest_meta(data: &[u8]) -> Option<ManifestMeta> {
    if data.is_empty() || data.len() as u64 > MAX_MANIFEST_META_BYTES {
        return None;
    }
    let text = std::str::from_utf8(data).ok()?;
    let mut parts = text.split_whitespace();
    let prefix = parts.next()?;
    let last_modified = parts.next()?.parse::<i64>().ok()?;
    let hash = parts.next()?;
    if prefix != MANIFEST_META_PREFIX || last_modified < 0 || hash.len() != SHA256_BYTES * 2 {
        return None;
    }
    let mut sha256 = [0u8; SHA256_BYTES];
    for (index, byte) in sha256.iter_mut().enumerate() {
        let high = hex_value(hash.as_bytes()[index * 2])?;
        let low = hex_value(hash.as_bytes()[index * 2 + 1])?;
        *byte = (high << 4) | low;
    }
    Some(ManifestMeta {
        last_modified,
        sha256,
    })
}

fn hex_value(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

/// 格式化元数据文件；`last_modified` 为负数时返回 `None`。
pub fn format_manifest_meta(last_modified: i64, sha256: &[u8; SHA256_BYTES]) -> Option<String> {
    if last_modified < 0 {
        return None;
    }
    let mut hash = String::with_capacity(SHA256_BYTES * 2);
    for byte in sha256 {
        use std::fmt::Write;
        let _ = write!(&mut hash, "{byte:02x}");
    }
    Some(format!("{MANIFEST_META_PREFIX} {last_modified} {hash}\n"))
}

pub fn manifest_cache_sha256(data: &[u8]) -> [u8; SHA256_BYTES] {
    Sha256::digest(data).into()
}

/// 读取并解析磁盘清单缓存与元数据。
///
/// 正文不存在、超大或 JSON 无效时返回错误；元数据缺失、损坏或摘要与正文不一致时
/// 仍返回清单，只是不信任其中的 Last-Modified。
pub fn load_manifest_cache(manifest_path: &Path, meta_path: &Path) -> io::Result<ManifestCache> {
    let data = read_file_limited(manifest_path, MAX_MANIFEST_CACHE_BYTES)?;
    let entries = parse_manifest(&data)
        .map_err(|error| io::Error::new(io::ErrorKind::InvalidData, error.to_string()))?;
    let sha256 = manifest_cache_sha256(&data);

    let mut remote_last_modified = None;
    if let Ok(meta_data) = read_file_limited(meta_path, MAX_MANIFEST_META_BYTES) {
        if let Some(meta) = parse_manifest_meta(&meta_data) {
            if meta.sha256 == sha256 && meta.last_modified > 0 {
                remote_last_modified = Some(meta.last_modified);
            }
        }
    }

    Ok(ManifestCache {
        entries,
        sha256,
        remote_last_modified,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;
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
                "qm_rank_manifest_cache_test_{}_{}",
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

    fn manifest_line(demo: &str) -> String {
        format!(
            r#"{{"status":"ok","map":"Apex","rank":1,"time":"1m 2s","demo":"{demo}","names":["Alice"]}}"#
        )
    }

    #[test]
    fn meta_round_trips_and_rejects_garbage() {
        let digest = [0xabu8; 32];
        let text = format_manifest_meta(1_700_000_000, &digest).unwrap();
        let parsed = parse_manifest_meta(text.as_bytes()).unwrap();
        assert_eq!(parsed.last_modified, 1_700_000_000);
        assert_eq!(parsed.sha256, digest);
        assert!(parse_manifest_meta(b"QMWM1 1 not-a-hash").is_none());
        assert!(parse_manifest_meta(b"QMWM1 -1 00").is_none());
        assert!(parse_manifest_meta(&vec![b'x'; 257]).is_none());
        assert!(format_manifest_meta(-1, &digest).is_none());
    }

    #[test]
    fn loads_matching_cache_and_trusts_matching_meta() {
        let root = TestDir::new();
        let manifest_path = root.path().join("watchable.jsonl");
        let meta_path = root.path().join("watchable.meta");
        let bytes = manifest_line("a.demo").into_bytes();
        fs::write(&manifest_path, &bytes).unwrap();
        let digest = manifest_cache_sha256(&bytes);
        fs::write(
            &meta_path,
            format_manifest_meta(12345, &digest).unwrap().as_bytes(),
        )
        .unwrap();

        let cache = load_manifest_cache(&manifest_path, &meta_path).unwrap();
        assert_eq!(cache.entries.len(), 1);
        assert_eq!(cache.entries[0].demo, "a.demo");
        assert_eq!(cache.sha256, digest);
        assert_eq!(cache.remote_last_modified, Some(12345));
    }

    #[test]
    fn rejects_meta_digest_mismatch_but_keeps_manifest() {
        let root = TestDir::new();
        let manifest_path = root.path().join("watchable.jsonl");
        let meta_path = root.path().join("watchable.meta");
        fs::write(&manifest_path, manifest_line("a.demo")).unwrap();
        fs::write(
            &meta_path,
            format_manifest_meta(999, &[0u8; 32]).unwrap().as_bytes(),
        )
        .unwrap();

        let cache = load_manifest_cache(&manifest_path, &meta_path).unwrap();
        assert_eq!(cache.entries.len(), 1);
        assert_eq!(cache.remote_last_modified, None);
    }

    #[test]
    fn rejects_missing_and_corrupt_manifest_cache() {
        let root = TestDir::new();
        let manifest_path = root.path().join("watchable.jsonl");
        let meta_path = root.path().join("watchable.meta");
        assert!(load_manifest_cache(&manifest_path, &meta_path).is_err());
        fs::write(&manifest_path, b"not json").unwrap();
        assert!(load_manifest_cache(&manifest_path, &meta_path).is_err());
    }
}
