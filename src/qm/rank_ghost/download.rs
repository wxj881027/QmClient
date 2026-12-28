//! 并行回放下载的纯策略部分：并发上限与一次性候选文件名。
//!
//! 网络请求与存储回调仍由 C++ 引擎接口驱动，Rust 侧保证并发任务不会拿到相同临时路径。

use std::sync::atomic::{AtomicU64, Ordering};

pub const MAX_CONCURRENT_DOWNLOADS: usize = 4;

static NEXT_CANDIDATE: AtomicU64 = AtomicU64::new(0);

pub fn next_candidate_path(cache_dir: &str, process_id: u32) -> Option<String> {
    if cache_dir.is_empty() || cache_dir.as_bytes().contains(&0) {
        return None;
    }
    let counter = NEXT_CANDIDATE.fetch_add(1, Ordering::Relaxed);
    Some(format!("{cache_dir}/.r{process_id:x}-{counter:x}"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashSet;

    #[test]
    fn candidate_paths_are_unique_and_bounded_by_counter() {
        let first = next_candidate_path("qmclient/cache/rank1/demos", 42).unwrap();
        let second = next_candidate_path("qmclient/cache/rank1/demos", 42).unwrap();
        assert_ne!(first, second);
        assert!(first.starts_with("qmclient/cache/rank1/demos/.r2a-"));
        assert!(second.starts_with("qmclient/cache/rank1/demos/.r2a-"));
        assert!(next_candidate_path("", 42).is_none());
    }

    #[test]
    fn concurrent_candidates_do_not_collide() {
        let mut handles = Vec::new();
        for _ in 0..8 {
            handles.push(std::thread::spawn(|| {
                (0..64)
                    .map(|_| next_candidate_path("demos", 7).unwrap())
                    .collect::<Vec<_>>()
            }));
        }
        let mut seen = HashSet::new();
        for handle in handles {
            for path in handle.join().unwrap() {
                assert!(seen.insert(path), "duplicate candidate path");
            }
        }
    }
}
