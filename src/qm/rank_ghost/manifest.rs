//! Parser and selection helpers for `watchable.jsonl`.
//!
//! The C++ implementation in `rank_demo_manifest.h` is permissive: malformed
//! lines and malformed entries are skipped rather than aborting the whole
//! manifest. This module preserves that behavior for valid legacy data while
//! rejecting NUL bytes and oversized input at the API boundary.

use std::collections::{HashMap, HashSet};
use std::fmt;
use std::str;

use serde_json::Value;

/// Maximum accepted manifest size, matching the C++ fetcher.
pub const MAX_MANIFEST_BYTES: usize = 16 * 1024 * 1024;
/// Maximum number of playable ghost client ids, matching `MAX_CLIENTS`.
pub const MAX_CLIENTS: i64 = 128;
/// Maximum number of finisher ids accepted in an entry.
const MAX_FINISHER_ID: i64 = 63;
/// Maximum nick length inside a manifest entry.
const MAX_NAME_BYTES: usize = 64;
/// Maximum accumulated display-names length before appending another name.
const MAX_NAMES_BYTES: usize = 256;
/// Maximum demo file name length accepted by a manifest entry.
const MAX_DEMO_NAME_BYTES: usize = 256;
/// Maximum map name length accepted by a manifest entry.
const MAX_MAP_NAME_BYTES: usize = 128;

/// Errors returned by [`parse_manifest`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ManifestError {
    /// Input buffer is empty.
    Empty,
    /// Input exceeds [`MAX_MANIFEST_BYTES`].
    TooLarge,
    /// No valid `status: "ok"` entry was found.
    NoEntries,
}

impl fmt::Display for ManifestError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Empty => f.write_str("manifest is empty"),
            Self::TooLarge => f.write_str("manifest exceeds the size limit"),
            Self::NoEntries => f.write_str("manifest contains no valid entries"),
        }
    }
}

impl std::error::Error for ManifestError {}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RankEntry {
    pub map: String,
    /// 1..=9999.
    pub rank: i32,
    /// 历史保留场次标记；缺失或非布尔值时为 false。
    pub kept: bool,
    pub time: String,
    /// Guaranteed to be a safe single file name.
    pub demo: String,
    pub names: String,
    /// 0..=63 when present.
    pub cid: i32,
    /// `i64::MIN` when absent/invalid.
    pub ts: i64,
    pub kind: String,
    /// 0..=255 when present.
    pub team: i32,
    /// Invalid elements are skipped.
    pub finishers: Vec<i32>,
    /// Whether the source entry explicitly contained a `ghosts` array.
    pub has_ghosts: bool,
    /// Deduplicated playable client ids.
    pub ghosts: Vec<i32>,
    pub uuid: String,
    pub rev: String,
}

impl Default for RankEntry {
    fn default() -> Self {
        Self {
            map: String::new(),
            rank: 0,
            kept: false,
            time: String::new(),
            demo: String::new(),
            names: String::new(),
            cid: 0,
            ts: i64::MIN,
            kind: String::new(),
            team: 0,
            finishers: Vec::new(),
            has_ghosts: false,
            ghosts: Vec::new(),
            uuid: String::new(),
            rev: String::new(),
        }
    }
}

impl RankEntry {
    /// Team records have `kind == "team"`, or legacy multiple finishers.
    pub fn is_team(&self) -> bool {
        if self.kind.is_empty() {
            self.finishers.len() > 1
        } else {
            self.kind == "team"
        }
    }
}

/// Parse a `watchable.jsonl` byte stream.
///
/// * A UTF-8 BOM is accepted only at the beginning.
/// * Blank lines and lines not beginning with `{` are skipped.
/// * Invalid JSON lines and invalid entries are skipped individually.
/// * If at least one valid entry exists, all valid entries are returned even
///   when other lines are malformed.
pub fn parse_manifest(data: &[u8]) -> Result<Vec<RankEntry>, ManifestError> {
    if data.is_empty() {
        return Err(ManifestError::Empty);
    }
    if data.len() > MAX_MANIFEST_BYTES {
        return Err(ManifestError::TooLarge);
    }

    let mut data = data;
    if data.starts_with(&[0xef, 0xbb, 0xbf]) {
        data = &data[3..];
    }

    let mut entries = Vec::new();
    for raw_line in data.split(|byte| *byte == b'\n') {
        let line = trim_line(raw_line);
        if line.len() <= 1 || line.first() != Some(&b'{') {
            continue;
        }
        let Ok(value) = serde_json::from_slice::<Value>(line) else {
            continue;
        };
        if let Some(entry) = parse_entry(&value) {
            entries.push(entry);
        }
    }

    if entries.is_empty() {
        return Err(ManifestError::NoEntries);
    }
    Ok(entries)
}

fn trim_line(mut line: &[u8]) -> &[u8] {
    while matches!(line.first(), Some(b' ' | b'\t' | b'\r')) {
        line = &line[1..];
    }
    while matches!(line.last(), Some(b' ' | b'\t' | b'\r')) {
        line = &line[..line.len() - 1];
    }
    line
}

fn field<'a>(value: &'a Value, name: &str) -> Option<&'a Value> {
    value.as_object()?.get(name)
}

fn valid_utf8_no_nul(raw: &str) -> bool {
    !raw.as_bytes().contains(&0)
}

fn read_string(value: &Value, name: &str, max_bytes: usize) -> Option<String> {
    let raw = field(value, name)?.as_str()?;
    if raw.is_empty() || raw.len() > max_bytes || !valid_utf8_no_nul(raw) {
        return None;
    }
    Some(raw.to_owned())
}

fn read_int(value: &Value, name: &str) -> Option<i64> {
    field(value, name)?.as_i64()
}

fn read_time(value: &Value) -> Option<String> {
    let field = field(value, "time")?;
    match field {
        Value::String(text) => {
            if text.is_empty() || text.len() > 32 || !valid_utf8_no_nul(text) {
                None
            } else {
                Some(text.clone())
            }
        }
        Value::Number(number) => {
            if let Some(integer) = number.as_i64() {
                Some(integer.to_string())
            } else if number.as_u64().is_some() {
                // C++ json parser represents values above i64 as a double.
                number
                    .as_f64()
                    .filter(|value| value.is_finite())
                    .map(|value| format!("{value:.2}"))
            } else {
                number
                    .as_f64()
                    .filter(|value| value.is_finite())
                    .map(|value| format!("{value:.2}"))
            }
        }
        _ => None,
    }
}

fn parse_entry(value: &Value) -> Option<RankEntry> {
    value.as_object()?;
    let status = read_string(value, "status", 16)?;
    if status != "ok" {
        return None;
    }
    let map = read_string(value, "map", MAX_MAP_NAME_BYTES)?;
    let demo = read_string(value, "demo", MAX_DEMO_NAME_BYTES)?;
    if !is_safe_demo_name(&demo) {
        return None;
    }
    let rank = read_int(value, "rank")?;
    if !(1..=9999).contains(&rank) {
        return None;
    }

    let mut entry = RankEntry {
        map,
        rank: rank as i32,
        demo,
        ..RankEntry::default()
    };
    entry.kept = field(value, "kept")
        .and_then(Value::as_bool)
        .unwrap_or(false);
    entry.time = read_time(value).unwrap_or_default();

    if let Some(cid) = read_int(value, "cid") {
        if (0..=63).contains(&cid) {
            entry.cid = cid as i32;
        }
    }
    if let Some(team) = read_int(value, "team") {
        if (0..=255).contains(&team) {
            entry.team = team as i32;
        }
    }
    if let Some(ts) = read_int(value, "ts") {
        entry.ts = ts;
    }
    if let Some(kind) = read_string(value, "kind", 16) {
        entry.kind = kind;
    }
    if let Some(uuid) = read_string(value, "uuid", 64) {
        entry.uuid = uuid;
    }
    if let Some(rev) = read_string(value, "rev", 32) {
        entry.rev = rev;
    }

    if let Some(finishers) = field(value, "finishers").and_then(Value::as_array) {
        for finisher in finishers {
            let Some(cid) = finisher.as_i64() else {
                continue;
            };
            if (0..=MAX_FINISHER_ID).contains(&cid) {
                entry.finishers.push(cid as i32);
            }
        }
    }

    if let Some(names) = field(value, "names").and_then(Value::as_array) {
        for name in names {
            if entry.names.len() >= MAX_NAMES_BYTES {
                break;
            }
            let Some(name) = name.as_str() else {
                continue;
            };
            if name.is_empty() || name.len() > MAX_NAME_BYTES || !valid_utf8_no_nul(name) {
                continue;
            }
            if !entry.names.is_empty() {
                entry.names.push_str(", ");
            }
            entry.names.push_str(name);
        }
    }

    if let Some(ghosts) = field(value, "ghosts").and_then(Value::as_array) {
        entry.has_ghosts = true;
        for ghost in ghosts {
            let Some(cid) = ghost.as_i64() else {
                continue;
            };
            if !(0..MAX_CLIENTS).contains(&cid) {
                continue;
            }
            let cid = cid as i32;
            if !entry.ghosts.contains(&cid) {
                entry.ghosts.push(cid);
            }
        }
    }

    Some(entry)
}

pub fn is_safe_demo_name(demo: &str) -> bool {
    if demo.is_empty() || demo.len() > MAX_DEMO_NAME_BYTES {
        return false;
    }
    demo.bytes()
        .all(|byte| byte >= 0x20 && !matches!(byte, b'/' | b'\\' | b'?' | b'#'))
}

pub fn strip_demo_suffix_nocase(name: &mut String, suffix: &str) {
    if suffix.is_empty() || name.len() <= suffix.len() {
        return;
    }
    let start = name.len() - suffix.len();
    if name.is_char_boundary(start) && name[start..].eq_ignore_ascii_case(suffix) {
        name.truncate(start);
    }
}

fn truncate_utf8(value: &str, max_bytes: usize) -> &str {
    if value.len() <= max_bytes {
        return value;
    }
    let mut end = max_bytes;
    while end > 0 && !value.is_char_boundary(end) {
        end -= 1;
    }
    &value[..end]
}

fn sanitize_filename(value: &str) -> String {
    let mut bytes = value.as_bytes().to_vec();
    for byte in &mut bytes {
        if *byte <= 0x1f
            || *byte == 0x7f
            || matches!(
                *byte,
                b'\\' | b'/' | b'|' | b':' | b'*' | b'?' | b'<' | b'>' | b'"'
            )
        {
            *byte = b' ';
        }
    }
    String::from_utf8(bytes).expect("ASCII replacement preserves UTF-8")
}

/// Construct the canonical demo-browser cache file name for a rank entry.
///
/// Mirrors `BrowserDemoFileName` in C++, including `i64::MIN` timestamp
/// normalization and `.gz`/`.demo` stripping. Returns `None` when inputs are
/// empty or when the joined name exceeds the 512-byte C++ buffer.
pub fn browser_demo_file_name(map: &str, demo: &str, ts: i64, rank: i32) -> Option<String> {
    if map.is_empty() || demo.is_empty() {
        return None;
    }
    let safe_map = sanitize_filename(truncate_utf8(map, 127));
    let mut demo_name = demo.to_owned();
    strip_demo_suffix_nocase(&mut demo_name, ".gz");
    strip_demo_suffix_nocase(&mut demo_name, ".demo");
    let safe_demo = sanitize_filename(truncate_utf8(&demo_name, 255));
    let safe_ts = if ts == i64::MIN { 0 } else { ts };
    let name = format!("{safe_map}_rank{rank}_{safe_ts}_{safe_demo}.demo");
    if name.len() >= 512 {
        None
    } else {
        Some(name)
    }
}

/// Map names compare ASCII case-insensitively.
pub fn find_latest<'a>(entries: &'a [RankEntry], map: &str, rank: i32) -> Option<&'a RankEntry> {
    let mut best: Option<&RankEntry> = None;
    for entry in entries {
        if entry.rank != rank || !entry.map.eq_ignore_ascii_case(map) {
            continue;
        }
        if best.is_none_or(|current| entry.ts >= current.ts) {
            best = Some(entry);
        }
    }
    best
}

/// Outcome of [`append_unique_name`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AppendNameResult {
    /// Name was empty or already present.
    Unchanged,
    /// Name was appended to the list.
    Appended,
}

/// Append a name to a comma-separated list when it is not already an exact
/// member. Existing list entries and case are preserved.
pub fn append_unique_name(names: &mut String, name: &str) -> AppendNameResult {
    if name.is_empty() || names == name {
        return AppendNameResult::Unchanged;
    }
    for part in names.split(", ") {
        if part == name {
            return AppendNameResult::Unchanged;
        }
    }
    if !names.is_empty() {
        names.push_str(", ");
    }
    names.push_str(name);
    AppendNameResult::Appended
}

/// Collect entries for one map/rank, merging entries that reference the same
/// demo. Solo records sort before team records, then newest timestamp first.
pub fn collect_rank_entries(entries: &[RankEntry], map: &str, rank: i32) -> Vec<RankEntry> {
    let mut out: Vec<RankEntry> = Vec::new();
    if map.is_empty() {
        return out;
    }
    let mut demo_to_index: HashMap<String, usize> = HashMap::new();
    for entry in entries {
        if entry.rank != rank || !entry.map.eq_ignore_ascii_case(map) {
            continue;
        }
        if let Some(&index) = demo_to_index.get(&entry.demo) {
            let existing = &mut out[index];
            for part in entry.names.split(", ") {
                if !part.is_empty() {
                    append_unique_name(&mut existing.names, part);
                }
            }
            for finisher in &entry.finishers {
                if !existing.finishers.contains(finisher) {
                    existing.finishers.push(*finisher);
                }
            }
            if entry.ts > existing.ts {
                existing.ts = entry.ts;
            }
            continue;
        }
        demo_to_index.insert(entry.demo.clone(), out.len());
        out.push(entry.clone());
    }

    out.sort_by(|left, right| {
        let left_team = left.is_team();
        let right_team = right.is_team();
        if left_team != right_team {
            left_team.cmp(&right_team) // false (solo) first
        } else {
            right.ts.cmp(&left.ts)
        }
    });
    out
}

/// Full-manifest search by ASCII case-insensitive map substring, deduplicated
/// by demo name. Callers sort/truncate after this returns all matches.
pub fn collect_search_entries(entries: &[RankEntry], query: &str, rank: i32) -> Vec<RankEntry> {
    let mut out = Vec::new();
    if query.is_empty() {
        return out;
    }
    let mut seen = HashSet::new();
    for entry in entries {
        if entry.rank != rank {
            continue;
        }
        if !contains_ignore_ascii_case(&entry.map, query) {
            continue;
        }
        if !seen.insert(entry.demo.clone()) {
            continue;
        }
        out.push(entry.clone());
    }
    out
}

fn contains_ignore_ascii_case(haystack: &str, needle: &str) -> bool {
    if needle.is_empty() {
        return true;
    }
    haystack
        .as_bytes()
        .windows(needle.len())
        .any(|window| window.eq_ignore_ascii_case(needle.as_bytes()))
}

pub fn parse_entry_line(line: &[u8]) -> Option<RankEntry> {
    let trimmed = trim_line(line);
    if trimmed.first() != Some(&b'{') {
        return None;
    }
    let value = serde_json::from_slice::<Value>(trimmed).ok()?;
    parse_entry(&value)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn line(extra: &str) -> String {
        format!(
            r#"{{"status":"ok","map":"Apex","rank":1,"time":"1m 2s","demo":"a.demo","names":["Alice","Bob"]{extra}}}"#
        )
    }

    #[test]
    fn parses_valid_lines_and_skips_bad_lines() {
        let data = format!(
            "\u{feff}  \n{}\nnot json\n{}\r\n",
            line(""),
            r#"{"status":"error","map":"Apex","rank":1,"demo":"bad"}"#
        );
        let entries = parse_manifest(data.as_bytes()).unwrap();
        assert_eq!(entries.len(), 1);
        assert_eq!(entries[0].map, "Apex");
        assert_eq!(entries[0].rank, 1);
        assert_eq!(entries[0].names, "Alice, Bob");
        assert_eq!(entries[0].ts, i64::MIN);
    }

    #[test]
    fn accepts_manifest_without_trailing_newline_and_with_bom() {
        let data = format!("\u{feff}{}", line(""));
        let entries = parse_manifest(data.as_bytes()).unwrap();
        assert_eq!(entries.len(), 1);
        assert_eq!(entries[0].demo, "a.demo");
    }

    #[test]
    fn empty_and_oversized_inputs_error() {
        assert_eq!(parse_manifest(b""), Err(ManifestError::Empty));
        let too_large = vec![b' '; MAX_MANIFEST_BYTES + 1];
        assert_eq!(parse_manifest(&too_large), Err(ManifestError::TooLarge));
    }

    #[test]
    fn rejects_non_ok_entries_and_unsafe_demo_names() {
        for demo in [
            "",
            "dir/a.demo",
            "dir\\a.demo",
            "a?.demo",
            "a#.demo",
            "a\n.demo",
            &"a".repeat(MAX_DEMO_NAME_BYTES + 1),
        ] {
            let text = format!(
                r#"{{"status":"ok","map":"Apex","rank":1,"demo":{}}}"#,
                serde_json::to_string(demo).unwrap()
            );
            assert_eq!(
                parse_manifest(text.as_bytes()),
                Err(ManifestError::NoEntries)
            );
        }
        let error = r#"{"status":"err","map":"Apex","rank":1,"demo":"a.demo"}"#;
        assert_eq!(
            parse_manifest(error.as_bytes()),
            Err(ManifestError::NoEntries)
        );
    }

    #[test]
    fn rejects_nul_inside_strings() {
        let text = r#"{"status":"ok","map":"Apex\u0000bad","rank":1,"demo":"a.demo"}"#;
        assert_eq!(
            parse_manifest(text.as_bytes()),
            Err(ManifestError::NoEntries)
        );
    }

    #[test]
    fn parses_optional_fields_and_bounds() {
        let text = format!(
            r#"{{"status":"ok","map":"Apex","rank":9999,"time":12.5,"demo":"x.demo","cid":63,"team":255,"ts":1700000000,"kind":"team","uuid":"u","rev":"r","finishers":[0,63,64,-1,"x"],"ghosts":[0,127,128,-1,0],"names":["A","A", "{}","ok"]}}"#,
            "x".repeat(65)
        );
        let entry = parse_entry_line(text.as_bytes()).unwrap();
        assert_eq!(entry.rank, 9999);
        assert_eq!(entry.time, "12.50");
        assert_eq!(entry.cid, 63);
        assert_eq!(entry.team, 255);
        assert_eq!(entry.ts, 1700000000);
        assert!(entry.is_team());
        assert_eq!(entry.finishers, vec![0, 63]);
        assert!(entry.has_ghosts);
        assert_eq!(entry.ghosts, vec![0, 127]);
        assert_eq!(entry.names, "A, A, ok");
    }

    #[test]
    fn integer_time_uses_decimal_text_and_bad_time_is_dropped() {
        let entry = parse_entry_line(br#"{"status":"ok","map":"M","rank":1,"time":42,"demo":"x"}"#)
            .unwrap();
        assert_eq!(entry.time, "42");
        let entry =
            parse_entry_line(br#"{"status":"ok","map":"M","rank":1,"time":true,"demo":"x"}"#)
                .unwrap();
        assert!(entry.time.is_empty());
    }

    #[test]
    fn kept_flag_only_accepts_boolean_true() {
        let kept =
            parse_entry_line(br#"{"status":"ok","map":"M","rank":2,"kept":true,"demo":"x"}"#)
                .unwrap();
        assert!(kept.kept);
        for text in [
            br#"{"status":"ok","map":"M","rank":2,"kept":false,"demo":"x"}"#.as_slice(),
            br#"{"status":"ok","map":"M","rank":2,"kept":1,"demo":"x"}"#.as_slice(),
            br#"{"status":"ok","map":"M","rank":2,"demo":"x"}"#.as_slice(),
        ] {
            assert!(!parse_entry_line(text).unwrap().kept);
        }
    }

    #[test]
    fn ghosts_preserve_legacy_absent_flag_and_empty_present_array() {
        let absent = parse_entry_line(br#"{"status":"ok","map":"M","rank":1,"demo":"x"}"#).unwrap();
        assert!(!absent.has_ghosts);
        let present =
            parse_entry_line(br#"{"status":"ok","map":"M","rank":1,"demo":"x","ghosts":[]}"#)
                .unwrap();
        assert!(present.has_ghosts);
        assert!(present.ghosts.is_empty());
    }

    #[test]
    fn name_list_stops_before_exceeding_256_bytes() {
        let names = vec!["abcd"; 100];
        let text = format!(
            r#"{{"status":"ok","map":"M","rank":1,"demo":"x","names":{}}}"#,
            serde_json::to_string(&names).unwrap()
        );
        let entry = parse_entry_line(text.as_bytes()).unwrap();
        assert!(entry.names.len() >= 256);
        assert!(entry.names.len() < 300);
    }

    #[test]
    fn selects_latest_rank_one_entry_case_insensitively() {
        let entries = vec![
            RankEntry {
                map: "Apex".into(),
                rank: 1,
                ts: 10,
                demo: "a".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "apex".into(),
                rank: 1,
                ts: 20,
                demo: "b".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "Apex".into(),
                rank: 2,
                ts: 99,
                demo: "c".into(),
                ..RankEntry::default()
            },
        ];
        assert_eq!(find_latest(&entries, "APEX", 1).unwrap().demo, "b");
        assert!(find_latest(&entries, "missing", 1).is_none());
    }

    #[test]
    fn collect_rank_entries_merges_members_and_sorts_solo_first() {
        let mut solo = RankEntry {
            map: "Apex".into(),
            rank: 1,
            ts: 10,
            demo: "solo".into(),
            names: "Alice".into(),
            ..RankEntry::default()
        };
        solo.kind = "solo".into();
        let team_new = RankEntry {
            map: "apex".into(),
            rank: 1,
            ts: 20,
            demo: "team".into(),
            names: "Bob".into(),
            finishers: vec![1],
            kind: "team".into(),
            ..RankEntry::default()
        };
        let team_dup = RankEntry {
            map: "APEX".into(),
            rank: 1,
            ts: 30,
            demo: "team".into(),
            names: "Cara".into(),
            finishers: vec![2, 1],
            kind: "team".into(),
            ..RankEntry::default()
        };
        let entries = vec![team_new, solo, team_dup];
        let out = collect_rank_entries(&entries, "Apex", 1);
        assert_eq!(out.len(), 2);
        assert!(!out[0].is_team());
        assert_eq!(out[0].demo, "solo");
        assert_eq!(out[1].demo, "team");
        assert_eq!(out[1].names, "Bob, Cara");
        assert_eq!(out[1].finishers, vec![1, 2]);
        assert_eq!(out[1].ts, 30);
    }

    #[test]
    fn collect_rank_entries_handles_empty_and_ties_stably() {
        assert!(collect_rank_entries(&[], "Apex", 1).is_empty());
        let a = RankEntry {
            map: "M".into(),
            rank: 1,
            ts: 5,
            demo: "a".into(),
            ..RankEntry::default()
        };
        let b = RankEntry {
            map: "m".into(),
            rank: 1,
            ts: 5,
            demo: "b".into(),
            ..RankEntry::default()
        };
        let out = collect_rank_entries(&[a, b], "M", 1);
        assert_eq!(out[0].demo, "a");
        assert_eq!(out[1].demo, "b");
    }

    #[test]
    fn collect_search_entries_is_substring_case_insensitive_and_dedupes_demo() {
        let entries = vec![
            RankEntry {
                map: "Hard Apex 2".into(),
                rank: 1,
                demo: "same".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "apex".into(),
                rank: 1,
                demo: "same".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "APEX".into(),
                rank: 2,
                demo: "other".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "Other".into(),
                rank: 1,
                demo: "nope".into(),
                ..RankEntry::default()
            },
        ];
        let out = collect_search_entries(&entries, "apex", 1);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].map, "Hard Apex 2");
        assert!(collect_search_entries(&entries, "", 1).is_empty());
    }

    #[test]
    fn append_unique_name_matches_exact_members_only() {
        let mut names = String::from("Alice");
        assert_eq!(
            append_unique_name(&mut names, "Alice"),
            AppendNameResult::Unchanged
        );
        assert_eq!(
            append_unique_name(&mut names, "Alice2"),
            AppendNameResult::Appended
        );
        assert_eq!(
            append_unique_name(&mut names, "Bob"),
            AppendNameResult::Appended
        );
        assert_eq!(names, "Alice, Alice2, Bob");
        assert_eq!(
            append_unique_name(&mut names, ""),
            AppendNameResult::Unchanged
        );
        assert_eq!(
            append_unique_name(&mut names, "Bob"),
            AppendNameResult::Unchanged
        );
    }

    #[test]
    fn find_latest_tie_keeps_the_later_entry_and_rejects_wrong_rank() {
        let entries = vec![
            RankEntry {
                map: "Apex".into(),
                rank: 1,
                ts: 5,
                demo: "first".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "apex".into(),
                rank: 1,
                ts: 5,
                demo: "second".into(),
                ..RankEntry::default()
            },
            RankEntry {
                map: "Apex".into(),
                rank: 2,
                ts: 10,
                demo: "other-rank".into(),
                ..RankEntry::default()
            },
        ];
        assert_eq!(find_latest(&entries, "APEX", 1).unwrap().demo, "second");
        assert_eq!(find_latest(&entries, "APEX", 2).unwrap().demo, "other-rank");
        assert!(find_latest(&entries, "Apex", 3).is_none());
    }

    #[test]
    fn browser_demo_file_name_preserves_utf8_and_bounds_output() {
        assert_eq!(
            browser_demo_file_name("地图✓", "文件名.演示.demo", 1, 2).unwrap(),
            "地图✓_rank2_1_文件名.演示.demo"
        );
        let long_map = "m".repeat(200);
        let long_demo = "d".repeat(400);
        assert!(
            browser_demo_file_name(&long_map, &long_demo, 1, 1).is_none() || {
                let name = browser_demo_file_name(&long_map, &long_demo, 1, 1).unwrap();
                name.len() < 512
            }
        );
    }

    #[test]
    fn malformed_manifest_corpus_never_panics() {
        let inputs: [&[u8]; 7] = [
            b"{",
            b"{{{}}}",
            br#"{"status":"ok"}"#,
            br#"{"status":"ok","map":"\u0000","rank":1,"demo":"a"}"#,
            br#"{"status":"ok","map":"M","rank":1,"demo":"a","names":[null,1,{}]}"#,
            br#"{"status":"ok","map":"M","rank":1,"demo":"a","ghosts":"bad"}"#,
            b"{\"status\":\"ok\",\"map\":\"M\",\"rank\":1,\"demo\":\"a\"}\n\xff\xfe",
        ];
        for input in inputs {
            let _ = parse_manifest(input);
        }
    }

    #[test]
    fn browser_demo_file_name_uses_full_identity_and_strips_suffixes() {
        assert_eq!(
            browser_demo_file_name("Apex", "run.demo.GZ", 123, 1).unwrap(),
            "Apex_rank1_123_run.demo"
        );
        assert_eq!(
            browser_demo_file_name("A:pex?/x", "a/b?c#d.demo", i64::MIN, 7).unwrap(),
            "A pex  x_rank7_0_a b c#d.demo"
        );
        assert_eq!(browser_demo_file_name("", "a", 1, 1), None);
        assert_eq!(browser_demo_file_name("Apex", "", 1, 1), None);
    }
}
