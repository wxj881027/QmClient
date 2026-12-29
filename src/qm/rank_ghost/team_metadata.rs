//! Text sidecar format for team metadata (`.qmtm` / `teams.qmtm`).

use std::fmt;

/// Maximum sidecar size accepted by the C++ reader.
pub const MAX_TEAM_METADATA_BYTES: usize = 1024 * 1024;
/// File header line.
pub const TEAM_METADATA_HEADER: &str = "QMGTEAM 1";

/// One ghost filename/team pair.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TeamEntry {
    /// Ghost filename without directory.
    pub filename: String,
    /// Team number; negative entries are not written.
    pub team: i32,
}

/// Errors returned by [`parse_team_metadata`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TeamMetadataError {
    /// Input is empty or larger than [`MAX_TEAM_METADATA_BYTES`].
    InvalidSize,
    /// Input is not valid UTF-8 text.
    InvalidUtf8,
    /// First line does not equal `QMGTEAM 1`.
    MissingHeader,
}

impl fmt::Display for TeamMetadataError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::InvalidSize => "team metadata size is invalid",
            Self::InvalidUtf8 => "team metadata is not UTF-8",
            Self::MissingHeader => "team metadata header is missing",
        })
    }
}

impl std::error::Error for TeamMetadataError {}

fn parse_decimal_prefix(value: &str) -> i32 {
    let bytes = value.as_bytes();
    let mut index = 0;
    while index < bytes.len() && bytes[index].is_ascii_whitespace() {
        index += 1;
    }
    let mut negative = false;
    if index < bytes.len() && (bytes[index] == b'+' || bytes[index] == b'-') {
        negative = bytes[index] == b'-';
        index += 1;
    }
    let start = index;
    let mut parsed: i64 = 0;
    while index < bytes.len() && bytes[index].is_ascii_digit() {
        parsed = parsed
            .saturating_mul(10)
            .saturating_add(i64::from(bytes[index] - b'0'));
        index += 1;
    }
    if index == start {
        return 0;
    }
    if negative {
        parsed = -parsed;
    }
    parsed.clamp(i64::from(i32::MIN), i64::from(i32::MAX)) as i32
}

/// Parse team metadata bytes with the same permissive line handling as the
/// C++ reader. The first line must be the exact header `QMGTEAM 1`; malformed
/// later lines are skipped.
pub fn parse_team_metadata(data: &[u8]) -> Result<Vec<TeamEntry>, TeamMetadataError> {
    if data.is_empty() || data.len() > MAX_TEAM_METADATA_BYTES {
        return Err(TeamMetadataError::InvalidSize);
    }
    let text = std::str::from_utf8(data).map_err(|_| TeamMetadataError::InvalidUtf8)?;
    let mut entries = Vec::new();
    let mut header_seen = false;
    for raw_line in text.split('\n') {
        let line = raw_line.strip_suffix('\r').unwrap_or(raw_line);
        if !header_seen {
            if line == TEAM_METADATA_HEADER {
                header_seen = true;
                continue;
            }
            return Err(TeamMetadataError::MissingHeader);
        }
        if line.is_empty() {
            continue;
        }
        let Some(tab) = line.find('\t') else {
            continue;
        };
        if tab == 0 {
            continue;
        }
        let filename = &line[..tab];
        let team = parse_decimal_prefix(&line[tab + 1..]);
        if team < 0 {
            continue;
        }
        entries.push(TeamEntry {
            filename: filename.to_owned(),
            team,
        });
    }
    if !header_seen {
        return Err(TeamMetadataError::MissingHeader);
    }
    Ok(entries)
}

/// Format team metadata exactly as the C++ writer does: entries with empty
/// filenames or negative teams are skipped rather than failing the write.
pub fn write_team_metadata(entries: &[TeamEntry]) -> Vec<u8> {
    let mut output = String::new();
    output.push_str(TEAM_METADATA_HEADER);
    output.push('\n');
    for entry in entries {
        if entry.filename.is_empty() || entry.team < 0 {
            continue;
        }
        output.push_str(&entry.filename);
        output.push('\t');
        output.push_str(&entry.team.to_string());
        output.push('\n');
    }
    output.into_bytes()
}

/// Case-insensitive filename lookup, matching `QmGhostTeamForFile`.
pub fn find_team(entries: &[TeamEntry], filename: &str) -> Option<i32> {
    entries
        .iter()
        .find(|entry| entry.filename.eq_ignore_ascii_case(filename))
        .map(|entry| entry.team)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip_and_skip_invalid_write_entries() {
        let entries = vec![
            TeamEntry {
                filename: "00.gho".into(),
                team: 3,
            },
            TeamEntry {
                filename: "bad.gho".into(),
                team: -1,
            },
            TeamEntry {
                filename: String::new(),
                team: 2,
            },
            TeamEntry {
                filename: "01.gho".into(),
                team: 0,
            },
        ];
        let bytes = write_team_metadata(&entries);
        assert_eq!(
            String::from_utf8(bytes.clone()).unwrap(),
            "QMGTEAM 1\n00.gho\t3\n01.gho\t0\n"
        );
        let parsed = parse_team_metadata(&bytes).unwrap();
        assert_eq!(parsed.len(), 2);
        assert_eq!(find_team(&parsed, "00.GHO"), Some(3));
        assert_eq!(find_team(&parsed, "missing"), None);
    }

    #[test]
    fn accepts_crlf_blank_lines_and_skips_malformed_lines() {
        let data = b"QMGTEAM 1\r\n\r\nname.gho\t12\r\nno-tab\r\n\t4\r\nzero.gho\tabc\r\nneg.gho\t-2\r\npartial.gho\t7x\n";
        let parsed = parse_team_metadata(data).unwrap();
        assert_eq!(
            parsed,
            vec![
                TeamEntry {
                    filename: "name.gho".into(),
                    team: 12,
                },
                TeamEntry {
                    filename: "zero.gho".into(),
                    team: 0,
                },
                TeamEntry {
                    filename: "partial.gho".into(),
                    team: 7,
                },
            ]
        );
    }

    #[test]
    fn rejects_bad_header_size_and_utf8() {
        assert_eq!(
            parse_team_metadata(b""),
            Err(TeamMetadataError::InvalidSize)
        );
        assert_eq!(
            parse_team_metadata(&vec![b'x'; MAX_TEAM_METADATA_BYTES + 1]),
            Err(TeamMetadataError::InvalidSize)
        );
        assert_eq!(
            parse_team_metadata(b"WRONG\nfoo\t1\n"),
            Err(TeamMetadataError::MissingHeader)
        );
        assert_eq!(
            parse_team_metadata(b"QMGTEAM 1\n\xff\t1\n"),
            Err(TeamMetadataError::InvalidUtf8)
        );
    }

    #[test]
    fn header_only_is_valid_and_parses_empty() {
        assert!(parse_team_metadata(b"QMGTEAM 1").unwrap().is_empty());
        assert!(parse_team_metadata(b"QMGTEAM 1\n").unwrap().is_empty());
    }
}
