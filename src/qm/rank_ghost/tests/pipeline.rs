use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use qm_rank_ghost::{
    browser_demo_file_name, collect_rank_entries, decode_ghost, encode_ghost, find_latest,
    parse_manifest, read_view_timeline, write_view_timeline, DemoInfo, GhostHeader, GhostItem,
    RankEntry, ViewEvent, ViewMessage, ViewMessageType, ViewSwitchState, ViewTimeline,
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

    let collected = collect_rank_entries(&entries, "apex", 1);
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

#[test]
fn demo_validation_public_api_accepts_minimal_demo_and_rejects_truncation() {
    // Minimal v4 demo: 176-byte header + 260-byte timeline markers = 436
    // bytes, then one keyframe tick marker with an uncompressed 4-byte tick.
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
