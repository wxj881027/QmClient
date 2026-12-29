use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use qm_rank_ghost::{
    browser_demo_file_name, collect_rank_entries, decode_ghost, encode_ghost, find_latest,
    format_manifest_meta, load_manifest_cache, manifest_cache_sha256, parse_manifest,
    parse_manifest_meta, parse_team_metadata, read_view_timeline, unpack_demo,
    validate_demo_timeline, write_view_timeline, DemoError, DemoInfo, GhostHeader, GhostItem,
    ManifestError, ManifestMeta, RankEntry, TimelineError, ViewEvent, ViewMessage, ViewMessageType,
    ViewSwitchState, ViewTimeline, MAX_MANIFEST_CACHE_BYTES, MAX_MANIFEST_META_BYTES,
};

static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

struct TestDir(PathBuf);

impl TestDir {
    fn new() -> Self {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .ancestors()
            .nth(3)
            .expect("workspace root")
            .join("target");
        let path = root.join(format!(
            "qm_rank_ghost_integration_{}_{}",
            std::process::id(),
            NEXT_DIR.fetch_add(1, Ordering::Relaxed)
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

fn sample_manifest() -> Vec<RankEntry> {
    let data = [
        r#"{"status":"ok","map":"Apex","rank":1,"time":"1m 2s","demo":"team.demo","names":["Bob"],"kind":"team","finishers":[1],"ts":20}"#,
        r#"{"status":"ok","map":"apex","rank":1,"time":"1m 1s","demo":"solo.demo","names":["Alice"],"kind":"solo","ts":10}"#,
        r#"{"status":"ok","map":"APEX","rank":1,"time":"1m 0s","demo":"team.demo","names":["Cara"],"kind":"team","finishers":[2,1],"ts":30}"#,
        r#"{"status":"error","map":"Apex","rank":1,"demo":"bad"}"#,
    ]
    .join("\n");
    parse_manifest(data.as_bytes()).unwrap()
}

#[test]
fn manifest_selection_browser_name_and_ghost_group_are_coherent() {
    let entries = sample_manifest();
    let latest = find_latest(&entries, "APEX", 1).unwrap();
    assert_eq!(latest.demo, "team.demo");

    let collected = collect_rank_entries(&entries, "apex", 1, 1);
    assert_eq!(collected.len(), 2);
    assert_eq!(collected[0].demo, "solo.demo");
    assert_eq!(collected[1].demo, "team.demo");
    assert_eq!(collected[1].names, "Bob, Cara");
    assert_eq!(collected[1].ts, 30);

    let file_name = browser_demo_file_name("Apex", "team.demo.GZ", collected[1].ts, 1).unwrap();
    assert_eq!(file_name, "Apex_rank1_30_team.demo");
}

#[test]
fn ghost_cache_publication_validates_before_replacing_existing_file() {
    let dir = TestDir::new();
    let path = dir.path().join("Apex_rank1_solo.gho");
    let header = GhostHeader {
        version: 6,
        owner: "Alice".into(),
        map: "Apex".into(),
        legacy_crc: [0; 4],
        num_ticks: 2,
        time: 2000,
        map_sha256: [3; 32],
    };
    let items = vec![
        GhostItem {
            item_type: qm_rank_ghost::ghost::GHOST_DATA_TYPE_START_TICK,
            data: 10i32.to_le_bytes().to_vec(),
        },
        GhostItem {
            item_type: qm_rank_ghost::ghost::GHOST_DATA_TYPE_SKIN,
            data: vec![0x11; 36],
        },
        GhostItem {
            item_type: qm_rank_ghost::ghost::GHOST_DATA_TYPE_CHARACTER,
            data: vec![0x22; 48],
        },
    ];
    let bytes = encode_ghost(&header, &items).unwrap();
    qm_rank_ghost::fs_util::write_atomic_validated(&path, &bytes, |temp| {
        let data = qm_rank_ghost::fs_util::read_file_limited(temp, 1024 * 1024)?;
        let decoded = decode_ghost(&data)
            .map_err(|error| std::io::Error::new(std::io::ErrorKind::InvalidData, error))?;
        if decoded.header.map != "Apex" || decoded.items.len() != 3 {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "unexpected ghost contents",
            ));
        }
        Ok(())
    })
    .unwrap();

    let stored = qm_rank_ghost::fs_util::read_file_limited(&path, 1024 * 1024).unwrap();
    let decoded = decode_ghost(&stored).unwrap();
    assert_eq!(decoded.header, header);
    assert_eq!(decoded.items, items);
    assert!(decoded.header.matches_map("Apex", &[3; 32], 0, true));

    // Reject a candidate for the wrong map and keep the published file intact.
    let mut wrong_header = header.clone();
    wrong_header.map = "Other".into();
    let wrong = encode_ghost(&wrong_header, &items).unwrap();
    let result = qm_rank_ghost::fs_util::write_atomic_validated(&path, &wrong, |temp| {
        let data = qm_rank_ghost::fs_util::read_file_limited(temp, 1024 * 1024)?;
        let decoded = decode_ghost(&data)
            .map_err(|error| std::io::Error::new(std::io::ErrorKind::InvalidData, error))?;
        if !decoded.header.matches_map("Apex", &[3; 32], 0, true) {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "wrong map",
            ));
        }
        Ok(())
    });
    assert!(result.is_err());
    assert_eq!(fs::read(&path).unwrap(), stored);
}

#[test]
fn view_timeline_cache_round_trips_and_rejects_corruption() {
    let dir = TestDir::new();
    let path = dir.path().join("events.qmevt");
    let timeline = ViewTimeline {
        events: vec![ViewEvent {
            rel_tick: 10,
            event_type: qm_rank_ghost::view_timeline::view_event_type::FINISH,
            data: [1, 2, 3],
        }],
        switch_states: vec![ViewSwitchState {
            rel_tick: 12,
            highest_switch_number: 7,
            team: 2,
            status: [0; 8],
        }],
        messages: vec![ViewMessage {
            rel_tick: 13,
            message_type: ViewMessageType::RaceTime,
            data: [100, 0, 0, 0, 0],
        }],
    };
    let bytes = write_view_timeline(&timeline).unwrap();
    qm_rank_ghost::fs_util::write_atomic_validated(&path, &bytes, |temp| {
        let data = qm_rank_ghost::fs_util::read_file_limited(temp, 128 * 1024 * 1024)?;
        let decoded = read_view_timeline(&data)
            .map_err(|error| std::io::Error::new(std::io::ErrorKind::InvalidData, error))?;
        if decoded != timeline {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "timeline mismatch",
            ));
        }
        Ok(())
    })
    .unwrap();
    assert_eq!(
        read_view_timeline(&fs::read(&path).unwrap()).unwrap(),
        timeline
    );

    let mut corrupt = bytes;
    corrupt.truncate(corrupt.len() - 3);
    assert!(read_view_timeline(&corrupt).is_err());
}

// 最小 v4 demo：176 字节头 + 260 字节时间线标记 + 一个关键帧 tick 标记。
fn minimal_demo() -> Vec<u8> {
    let mut demo = vec![0u8; 176];
    demo[..7].copy_from_slice(b"TWDEMO\0");
    demo[7] = 4;
    demo[8..12].copy_from_slice(b"0.6\0");
    demo[72..77].copy_from_slice(b"test\0");
    demo[144..149].copy_from_slice(b"race\0");
    demo[156..160].copy_from_slice(b"2026");
    demo.extend_from_slice(&[0u8; 260]);
    demo.push(0x80 | 0x40); // tick marker + keyframe
    demo.extend_from_slice(&42u32.to_be_bytes());
    demo
}

#[test]
fn demo_validation_public_api_accepts_minimal_demo_and_rejects_truncation() {
    let demo = minimal_demo();
    let info: DemoInfo = qm_rank_ghost::validate_demo_timeline(&demo).unwrap();
    assert_eq!(info.first_tick, 42);
    assert_eq!(info.last_tick, 42);
    assert_eq!(info.keyframes.len(), 1);
    assert_eq!(info.header.map_name, "test");
    assert!(qm_rank_ghost::validate_demo_timeline(&demo[..demo.len() - 1]).is_err());
}

#[test]
fn team_metadata_public_api_round_trips() {
    let entries = vec![
        qm_rank_ghost::TeamEntry {
            filename: "00.gho".into(),
            team: 3,
        },
        qm_rank_ghost::TeamEntry {
            filename: "skip.gho".into(),
            team: -1,
        },
    ];
    let bytes = qm_rank_ghost::team_metadata::write_team_metadata(&entries);
    let parsed = qm_rank_ghost::parse_team_metadata(&bytes).unwrap();
    assert_eq!(parsed.len(), 1);
    assert_eq!(
        qm_rank_ghost::team_metadata::find_team(&parsed, "00.GHO"),
        Some(3)
    );
}

#[test]
fn public_parsers_reject_empty_truncated_and_oversized_inputs() {
    assert_eq!(parse_manifest(b""), Err(ManifestError::Empty));
    assert_eq!(parse_manifest(b"  \n\t\r\n"), Err(ManifestError::NoEntries));
    // 截断的 JSON 行按坏行跳过，不能产生任何条目。
    assert_eq!(
        parse_manifest(br#"{"status":"ok","map":"Apex","rank":1"#),
        Err(ManifestError::NoEntries)
    );
    assert_eq!(
        parse_manifest(&vec![
            b'x';
            qm_rank_ghost::manifest::MAX_MANIFEST_BYTES + 1
        ]),
        Err(ManifestError::TooLarge)
    );

    use qm_rank_ghost::team_metadata::TeamMetadataError;
    assert_eq!(parse_team_metadata(b""), Err(TeamMetadataError::InvalidSize));
    assert_eq!(
        parse_team_metadata(b"QMGTEAM"),
        Err(TeamMetadataError::MissingHeader)
    );
    assert_eq!(
        parse_team_metadata(b"QMGTEAM 1\n00.gho\t2\n\xff"),
        Err(TeamMetadataError::InvalidUtf8)
    );
    assert_eq!(
        parse_team_metadata(&vec![
            b' ';
            qm_rank_ghost::team_metadata::MAX_TEAM_METADATA_BYTES + 1
        ]),
        Err(TeamMetadataError::InvalidSize)
    );

    assert_eq!(read_view_timeline(b""), Err(TimelineError::TruncatedMagic));
    assert_eq!(
        read_view_timeline(b"QMGHEVT"),
        Err(TimelineError::TruncatedMagic)
    );
    assert_eq!(
        read_view_timeline(b"QMGHEVT1"),
        Err(TimelineError::InvalidMagic)
    );

    assert_eq!(
        validate_demo_timeline(b"").unwrap_err(),
        DemoError::InvalidHeader
    );
    assert_eq!(unpack_demo(b"").unwrap_err(), DemoError::NotDemo);
    assert_eq!(unpack_demo(b"TWDEMO").unwrap_err(), DemoError::NotDemo);
    // 截断的 gzip 流不能当成合法 demo 通过。
    assert_eq!(
        unpack_demo(&[0x1f, 0x8b, 0x08]).unwrap_err(),
        DemoError::InvalidGzip
    );
}

#[test]
fn demo_validation_rejects_every_truncated_prefix() {
    let demo = minimal_demo();
    assert!(validate_demo_timeline(&demo).is_ok());
    for end in 0..demo.len() {
        assert!(
            validate_demo_timeline(&demo[..end]).is_err(),
            "end={end}"
        );
    }
}

#[test]
fn ghost_header_and_file_reject_truncation_and_garbage() {
    let header = GhostHeader {
        version: 6,
        owner: "Alice".into(),
        map: "Apex".into(),
        legacy_crc: [0; 4],
        num_ticks: 1,
        time: 1000,
        map_sha256: [7; 32],
    };
    let header_bytes = qm_rank_ghost::encode_ghost_header(&header).unwrap();
    assert!(qm_rank_ghost::parse_ghost_header(&header_bytes).is_ok());
    for end in 0..header_bytes.len() {
        assert!(
            qm_rank_ghost::parse_ghost_header_with_size(&header_bytes[..end], header_bytes.len())
                .is_err(),
            "end={end}"
        );
    }

    let file_bytes = encode_ghost(&header, &[]).unwrap();
    assert_eq!(decode_ghost(&file_bytes).unwrap().header, header);
    for end in 0..file_bytes.len() {
        assert!(decode_ghost(&file_bytes[..end]).is_err(), "end={end}");
    }
    assert!(decode_ghost(&[]).is_err());
    assert!(decode_ghost(&[0u8; 32]).is_err());
}

fn hex_digest(digest: &[u8; 32]) -> String {
    use std::fmt::Write;
    let mut text = String::with_capacity(64);
    for byte in digest {
        let _ = write!(&mut text, "{byte:02x}");
    }
    text
}

#[test]
fn manifest_cache_sha256_and_metadata_edge_cases() {
    // sha256("abc") 的标准向量，防止摘要实现被替换成错误算法。
    assert_eq!(
        manifest_cache_sha256(b"abc"),
        [
            0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae,
            0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61,
            0xf2, 0x00, 0x15, 0xad,
        ]
    );

    let dir = TestDir::new();
    let manifest_path = dir.path().join("watchable.jsonl");
    let meta_path = dir.path().join("watchable.meta");
    let body = br#"{"status":"ok","map":"Apex","rank":1,"time":"1m 2s","demo":"a.demo","names":["Alice"]}"#;
    fs::write(&manifest_path, body).unwrap();
    let digest = manifest_cache_sha256(body);

    // 缺少元数据时清单仍可解析，但不信任 Last-Modified。
    let cache = load_manifest_cache(&manifest_path, &meta_path).unwrap();
    assert_eq!(cache.entries.len(), 1);
    assert_eq!(cache.sha256, digest);
    assert_eq!(cache.remote_last_modified, None);

    // 摘要与正文匹配且时间戳为正时信任。
    fs::write(
        &meta_path,
        format_manifest_meta(1_700_000_000, &digest).unwrap(),
    )
    .unwrap();
    let cache = load_manifest_cache(&manifest_path, &meta_path).unwrap();
    assert_eq!(cache.remote_last_modified, Some(1_700_000_000));

    // 大写十六进制摘要按同一字节值解析。
    fs::write(
        &meta_path,
        format!("QMWM1 1700000000 {}\n", hex_digest(&digest).to_uppercase()),
    )
    .unwrap();
    assert_eq!(
        load_manifest_cache(&manifest_path, &meta_path)
            .unwrap()
            .remote_last_modified,
        Some(1_700_000_000)
    );

    // 0 是“无值”哨兵，负数非法，两者都不能被信任。
    fs::write(
        &meta_path,
        format_manifest_meta(0, &digest).unwrap(),
    )
    .unwrap();
    assert_eq!(
        load_manifest_cache(&manifest_path, &meta_path)
            .unwrap()
            .remote_last_modified,
        None
    );
    fs::write(
        &meta_path,
        format!("QMWM1 -5 {}\n", hex_digest(&digest)),
    )
    .unwrap();
    assert_eq!(
        load_manifest_cache(&manifest_path, &meta_path)
            .unwrap()
            .remote_last_modified,
        None
    );

    // 摘要不匹配、损坏或超长元数据都只丢弃 Last-Modified，清单条目仍返回。
    fs::write(
        &meta_path,
        format_manifest_meta(99, &[0u8; 32]).unwrap(),
    )
    .unwrap();
    let cache = load_manifest_cache(&manifest_path, &meta_path).unwrap();
    assert_eq!(cache.entries.len(), 1);
    assert_eq!(cache.remote_last_modified, None);

    fs::write(&meta_path, b"garbage").unwrap();
    assert_eq!(
        load_manifest_cache(&manifest_path, &meta_path)
            .unwrap()
            .remote_last_modified,
        None
    );

    fs::write(
        &meta_path,
        vec![b' '; MAX_MANIFEST_META_BYTES as usize + 1],
    )
    .unwrap();
    assert_eq!(
        load_manifest_cache(&manifest_path, &meta_path)
            .unwrap()
            .remote_last_modified,
        None
    );

    // 正文缺失、空、损坏或超限时整个缓存读取失败。
    let missing = dir.path().join("missing.jsonl");
    assert!(load_manifest_cache(&missing, &meta_path).is_err());
    let empty = dir.path().join("empty.jsonl");
    fs::write(&empty, b"").unwrap();
    assert!(load_manifest_cache(&empty, &meta_path).is_err());
    let invalid = dir.path().join("invalid.jsonl");
    fs::write(&invalid, b"not json").unwrap();
    assert!(load_manifest_cache(&invalid, &meta_path).is_err());
    let huge = dir.path().join("huge.jsonl");
    fs::write(
        &huge,
        vec![b'x'; MAX_MANIFEST_CACHE_BYTES as usize + 1],
    )
    .unwrap();
    assert!(load_manifest_cache(&huge, &meta_path).is_err());
}

#[test]
fn manifest_meta_parser_and_formatter_enforce_boundaries() {
    let digest: [u8; 32] = core::array::from_fn(|index| index as u8);
    let text = format_manifest_meta(0, &digest).unwrap();
    assert_eq!(
        parse_manifest_meta(text.as_bytes()),
        Some(ManifestMeta {
            last_modified: 0,
            sha256: digest,
        })
    );

    assert_eq!(parse_manifest_meta(b""), None);
    assert_eq!(parse_manifest_meta(b"   \n"), None);
    assert_eq!(parse_manifest_meta(&[0xff; 3]), None);

    let valid_hash = "0".repeat(64);
    for malformed in [
        "QMWM1 1".to_owned(),
        format!("QMWM2 1 {valid_hash}"),
        format!("QMWM1 -1 {valid_hash}"),
        format!("QMWM1 nope {valid_hash}"),
        format!("QMWM1 999999999999999999999999 {valid_hash}"),
        format!("QMWM1 1 {}", "0".repeat(63)),
        format!("QMWM1 1 {}", "0".repeat(65)),
        format!("QMWM1 1 {}g", "0".repeat(63)),
    ] {
        assert_eq!(parse_manifest_meta(malformed.as_bytes()), None, "{malformed}");
    }

    let uppercase = format!("QMWM1 7 {}", "A".repeat(64));
    let parsed = parse_manifest_meta(uppercase.as_bytes()).unwrap();
    assert_eq!(parsed.last_modified, 7);
    assert_eq!(parsed.sha256, [0xaa; 32]);

    let oversized = format!(
        "QMWM1 1 {valid_hash}{}",
        " ".repeat(MAX_MANIFEST_META_BYTES as usize)
    );
    assert!(oversized.len() > MAX_MANIFEST_META_BYTES as usize);
    assert_eq!(parse_manifest_meta(oversized.as_bytes()), None);

    assert!(format_manifest_meta(-1, &digest).is_none());
    assert!(format_manifest_meta(i64::MIN, &digest).is_none());
}
