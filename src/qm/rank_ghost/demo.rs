//! Pure-data demo download preparation and timeline validation.
//!
//! This module covers the security-sensitive part of `ValidateOrUnpackDemo`:
//! gzip expansion with a hard output cap, DDNet demo header validation, and
//! scanning demo chunks to obtain the first/last tick used by the rank cache
//! validator. It does not decode snapshots or require the game engine.

use std::fmt;
use std::io::Read;

use flate2::bufread::GzDecoder;

/// Maximum compressed or raw input accepted by the rank cache.
pub const MAX_DEMO_BYTES: usize = 128 * 1024 * 1024;
/// Maximum unpacked demo size.
pub const MAX_UNPACKED_DEMO_BYTES: usize = 256 * 1024 * 1024;
/// Demo header marker without the trailing NUL (7 bytes).
pub const DEMO_MAGIC: &[u8; 7] = b"TWDEMO\0";
const DEMO_HEADER_BYTES: usize = 176;
const TIMELINE_MARKERS_BYTES: usize = 4 + 64 * 4;
const SHA256_EXTENSION: [u8; 16] = [
    0x6b, 0xe6, 0xda, 0x4a, 0xce, 0xbd, 0x38, 0x0c, 0x9b, 0x5b, 0x12, 0x89, 0xc8, 0x42, 0xd7, 0x80,
];
const OLD_DEMO_VERSION: u8 = 3;
const SHA256_DEMO_VERSION: u8 = 6;
const TICK_COMPRESSION_DEMO_VERSION: u8 = 5;
const MIN_TICK: i32 = 0;
const MAX_TICK: i32 = 0x6fff_ffff;
const CHUNKTYPEFLAG_TICKMARKER: u8 = 0x80;
const CHUNKTICKFLAG_KEYFRAME: u8 = 0x40;
const CHUNKTICKFLAG_TICK_COMPRESSED: u8 = 0x20;
const CHUNKMASK_TICK: u8 = 0x1f;
const CHUNKMASK_TICK_LEGACY: u8 = 0x3f;
const CHUNKMASK_TYPE: u8 = 0x60;
const CHUNKMASK_SIZE: u8 = 0x1f;

/// Errors returned by demo preparation/scanning.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum DemoError {
    /// Input exceeds [`MAX_UNPACKED_DEMO_BYTES`].
    TooLarge,
    /// Neither gzip nor `TWDEMO\0` input.
    NotDemo,
    /// Gzip stream was truncated, invalid, or had trailing bytes.
    InvalidGzip,
    /// Gzip output exceeded [`MAX_UNPACKED_DEMO_BYTES`].
    UnpackedTooLarge,
    /// Demo header is too short or has invalid strings/marker.
    InvalidHeader,
    /// Demo version is below 3.
    UnsupportedVersion(u8),
    /// Timeline marker block is truncated.
    TruncatedTimelineMarkers,
    /// Timeline marker block has an invalid marker value.
    InvalidTimelineMarker,
    /// Map block is truncated.
    TruncatedMap,
    /// Chunk scan encountered an unrecoverable malformed chunk before a keyframe.
    InvalidChunk,
    /// Demo has no tick markers/keyframes or first/last ticks are invalid.
    InvalidTimeline,
}

impl fmt::Display for DemoError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::TooLarge => "demo exceeds the size limit",
            Self::NotDemo => "data is neither gzip nor a DDNet demo",
            Self::InvalidGzip => "gzip stream is invalid or truncated",
            Self::UnpackedTooLarge => "unpacked demo exceeds the size limit",
            Self::InvalidHeader => "demo header is invalid",
            Self::UnsupportedVersion(_) => "demo version is not supported",
            Self::TruncatedTimelineMarkers => "demo timeline markers are truncated",
            Self::InvalidTimelineMarker => "demo timeline marker is invalid",
            Self::TruncatedMap => "demo map block is truncated",
            Self::InvalidChunk => "demo chunk is invalid",
            Self::InvalidTimeline => "demo timeline is invalid",
        })
    }
}

impl std::error::Error for DemoError {}

/// Parsed demo header fields used by rank cache validation.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DemoHeader {
    /// Demo format version.
    pub version: u8,
    /// Network/protocol version string.
    pub netversion: String,
    /// Embedded map name.
    pub map_name: String,
    /// Embedded map size in bytes.
    pub map_size: u32,
    /// Embedded map CRC.
    pub map_crc: u32,
    /// Demo type string.
    pub kind: String,
    /// Recorded length from the header.
    pub length: u32,
    /// Timestamp string.
    pub timestamp: String,
}

/// One keyframe marker found during scanning.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DemoKeyframe {
    /// Byte offset of the keyframe chunk header in the demo.
    pub file_offset: usize,
    /// Tick at the keyframe marker.
    pub tick: i32,
}

/// Demo scanning result.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DemoInfo {
    /// Parsed header.
    pub header: DemoHeader,
    /// First recorded tick, or `-1` when none was found.
    pub first_tick: i32,
    /// Last recorded tick, or `-1` when none was found.
    pub last_tick: i32,
    /// Keyframes found during scan.
    pub keyframes: Vec<DemoKeyframe>,
    /// Readable timeline markers (clamped to 64 by the C++ loader).
    pub timeline_markers: Vec<u32>,
    /// Offset where demo chunks begin.
    pub chunks_offset: usize,
}

fn field_string(bytes: &[u8]) -> Option<String> {
    let end = bytes.iter().position(|byte| *byte == 0)?;
    std::str::from_utf8(&bytes[..end]).ok().map(str::to_owned)
}

/// Validate a demo header and return its parsed form plus the offset to its
/// timeline marker block (if the version has one).
fn parse_demo_header(data: &[u8]) -> Result<(DemoHeader, usize), DemoError> {
    if data.len() < DEMO_HEADER_BYTES || &data[..7] != DEMO_MAGIC {
        return Err(DemoError::InvalidHeader);
    }
    let version = data[7];
    if version < OLD_DEMO_VERSION {
        return Err(DemoError::UnsupportedVersion(version));
    }
    let netversion = field_string(&data[8..72]).ok_or(DemoError::InvalidHeader)?;
    let map_name = field_string(&data[72..136]).ok_or(DemoError::InvalidHeader)?;
    let map_size = u32::from_be_bytes(data[136..140].try_into().expect("four bytes"));
    let map_crc = u32::from_be_bytes(data[140..144].try_into().expect("four bytes"));
    let kind = field_string(&data[144..152]).ok_or(DemoError::InvalidHeader)?;
    let length = u32::from_be_bytes(data[152..156].try_into().expect("four bytes"));
    let timestamp = field_string(&data[156..176]).ok_or(DemoError::InvalidHeader)?;
    let header = DemoHeader {
        version,
        netversion,
        map_name,
        map_size,
        map_crc,
        kind,
        length,
        timestamp,
    };
    Ok((header, DEMO_HEADER_BYTES))
}

/// Detect whether input starts with the gzip magic bytes.
pub fn is_gzip(data: &[u8]) -> bool {
    data.len() >= 2 && data[0] == 0x1f && data[1] == 0x8b
}

/// Unpack a gzip-compressed demo or return raw demo bytes unchanged.
///
/// Mirrors `ValidateOrUnpackDemo`: non-gzip input must start with the demo
/// magic; gzip input must consume the whole stream and unpack to a valid demo
/// no larger than [`MAX_UNPACKED_DEMO_BYTES`]. Trailing compressed members are
/// rejected, matching the C++ `Stream.avail_in == 0` check.
pub fn unpack_demo(data: &[u8]) -> Result<Vec<u8>, DemoError> {
    if data.len() > MAX_UNPACKED_DEMO_BYTES {
        return Err(DemoError::TooLarge);
    }
    if !is_gzip(data) {
        if data.len() < DEMO_MAGIC.len() || &data[..DEMO_MAGIC.len()] != DEMO_MAGIC {
            return Err(DemoError::NotDemo);
        }
        return Ok(data.to_vec());
    }

    let mut decoder = GzDecoder::new(data);
    let mut output = Vec::new();
    let mut buffer = [0u8; 64 * 1024];
    loop {
        let read = decoder
            .read(&mut buffer)
            .map_err(|_| DemoError::InvalidGzip)?;
        if read == 0 {
            break;
        }
        if output.len() + read > MAX_UNPACKED_DEMO_BYTES {
            return Err(DemoError::UnpackedTooLarge);
        }
        output.extend_from_slice(&buffer[..read]);
    }
    if !decoder.into_inner().is_empty() {
        return Err(DemoError::InvalidGzip);
    }
    if output.len() < DEMO_MAGIC.len() || &output[..DEMO_MAGIC.len()] != DEMO_MAGIC {
        return Err(DemoError::NotDemo);
    }
    Ok(output)
}

struct Cursor<'a> {
    data: &'a [u8],
    offset: usize,
}

impl<'a> Cursor<'a> {
    fn remaining(&self) -> usize {
        self.data.len() - self.offset
    }

    fn skip(&mut self, len: usize) -> Result<(), DemoError> {
        if len > self.remaining() {
            return Err(DemoError::TruncatedMap);
        }
        self.offset += len;
        Ok(())
    }

    fn read_u8(&mut self) -> Option<u8> {
        let value = *self.data.get(self.offset)?;
        self.offset += 1;
        Some(value)
    }

    fn read_exact(&mut self, len: usize) -> Option<&'a [u8]> {
        if len > self.remaining() {
            return None;
        }
        let slice = &self.data[self.offset..self.offset + len];
        self.offset += len;
        Some(slice)
    }
}

fn read_chunk_header(
    cursor: &mut Cursor<'_>,
    header: &DemoHeader,
    tick: &mut i32,
) -> Result<Option<(i32, u8, usize)>, DemoError> {
    let Some(chunk) = cursor.read_u8() else {
        return Ok(None);
    };
    if chunk & CHUNKTYPEFLAG_TICKMARKER != 0 {
        let legacy_delta = chunk & CHUNKMASK_TICK_LEGACY;
        let chunk_type = chunk & (CHUNKTYPEFLAG_TICKMARKER | CHUNKTICKFLAG_KEYFRAME);
        let new_tick = if header.version < TICK_COMPRESSION_DEMO_VERSION && legacy_delta != 0 {
            if *tick < 0 {
                return Err(DemoError::InvalidChunk);
            }
            tick.checked_add(i32::from(legacy_delta))
                .ok_or(DemoError::InvalidChunk)?
        } else if chunk & CHUNKTICKFLAG_TICK_COMPRESSED != 0 {
            if *tick < 0 {
                return Err(DemoError::InvalidChunk);
            }
            tick.checked_add(i32::from(chunk & CHUNKMASK_TICK))
                .ok_or(DemoError::InvalidChunk)?
        } else {
            let bytes = cursor.read_exact(4).ok_or(DemoError::InvalidChunk)?;
            let raw = u32::from_be_bytes(bytes.try_into().expect("four bytes"));
            if raw > i32::MAX as u32 {
                return Err(DemoError::InvalidChunk);
            }
            raw as i32
        };
        if !(MIN_TICK..MAX_TICK).contains(&new_tick) {
            return Err(DemoError::InvalidChunk);
        }
        *tick = new_tick;
        Ok(Some((i32::from(chunk_type), 0, 0)))
    } else {
        let chunk_type = i32::from((chunk & CHUNKMASK_TYPE) >> 5);
        let mut size = usize::from(chunk & CHUNKMASK_SIZE);
        if size == 30 {
            let byte = cursor.read_u8().ok_or(DemoError::InvalidChunk)?;
            size = usize::from(byte);
        } else if size == 31 {
            let bytes = cursor.read_exact(2).ok_or(DemoError::InvalidChunk)?;
            size = (usize::from(bytes[1]) << 8) | usize::from(bytes[0]);
        }
        Ok(Some((chunk_type, 1, size)))
    }
}

/// Scan demo chunks and validate the header/timeline just like
/// `CDemoPlayer::Load` without decoding snapshots.
pub fn scan_demo(data: &[u8]) -> Result<DemoInfo, DemoError> {
    if data.len() > MAX_UNPACKED_DEMO_BYTES {
        return Err(DemoError::TooLarge);
    }
    let (header, mut offset) = parse_demo_header(data)?;

    let mut timeline_markers = Vec::new();
    if header.version > OLD_DEMO_VERSION {
        if data.len() - offset < TIMELINE_MARKERS_BYTES {
            return Err(DemoError::TruncatedTimelineMarkers);
        }
        let num = u32::from_be_bytes(
            data[offset..offset + 4]
                .try_into()
                .expect("timeline count bytes"),
        ) as usize;
        let markers_start = offset + 4;
        let clamped = num.min(64);
        for index in 0..clamped {
            let start = markers_start + index * 4;
            let marker =
                u32::from_be_bytes(data[start..start + 4].try_into().expect("marker bytes"));
            timeline_markers.push(marker);
        }
        offset += TIMELINE_MARKERS_BYTES;
        if header.version >= SHA256_DEMO_VERSION {
            // C++ probes 16 bytes; if they are not the DDNet SHA-256 extension
            // it rewinds whatever it read, so short demo bodies are valid here.
            if data.len() - offset >= 16 && data[offset..offset + 16] == SHA256_EXTENSION {
                if data.len() - offset < 48 {
                    return Err(DemoError::InvalidHeader);
                }
                offset += 48;
            }
        }
    }

    // Skip embedded map bytes.
    if header.map_size as usize > data.len() - offset {
        return Err(DemoError::TruncatedMap);
    }
    offset += header.map_size as usize;
    let chunks_offset = offset;

    let mut cursor = Cursor {
        data,
        offset: chunks_offset,
    };
    let mut tick = -1;
    let mut first_tick = -1;
    let mut last_tick = -1;
    let mut keyframes = Vec::new();
    loop {
        let position = cursor.offset;
        match read_chunk_header(&mut cursor, &header, &mut tick) {
            Ok(None) => break,
            Ok(Some((chunk_type, is_normal, size))) => {
                if chunk_type & i32::from(CHUNKTYPEFLAG_TICKMARKER) != 0 {
                    if chunk_type & i32::from(CHUNKTICKFLAG_KEYFRAME) != 0 {
                        keyframes.push(DemoKeyframe {
                            file_offset: position,
                            tick,
                        });
                    }
                    if first_tick == -1 {
                        first_tick = tick;
                    }
                    last_tick = tick;
                } else if is_normal == 1 && size > 0 {
                    if let Err(error) = cursor.skip(size) {
                        // C++ ScanFile treats tail truncation as recoverable
                        // when a keyframe has already been indexed.
                        if !keyframes.is_empty() {
                            break;
                        }
                        return Err(match error {
                            DemoError::TruncatedMap => DemoError::InvalidChunk,
                            other => other,
                        });
                    }
                }
            }
            Err(error) => {
                if !keyframes.is_empty() {
                    break;
                }
                return Err(error);
            }
        }
    }

    if keyframes.is_empty() || first_tick < 0 || last_tick < first_tick {
        return Err(DemoError::InvalidTimeline);
    }

    // C++ Load checks clamped timeline markers after scanning.
    for marker in &timeline_markers {
        let marker = *marker;
        if marker > i32::MAX as u32 {
            return Err(DemoError::InvalidTimelineMarker);
        }
        let marker = marker as i32;
        if marker < first_tick || marker > last_tick {
            return Err(DemoError::InvalidTimelineMarker);
        }
    }

    Ok(DemoInfo {
        header,
        first_tick,
        last_tick,
        keyframes,
        timeline_markers,
        chunks_offset,
    })
}

/// Validate that `data` is a loadable demo with a sane timeline.
pub fn validate_demo_timeline(data: &[u8]) -> Result<DemoInfo, DemoError> {
    scan_demo(data)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn demo_header(version: u8, map_size: u32) -> Vec<u8> {
        let mut out = vec![0u8; DEMO_HEADER_BYTES];
        out[..7].copy_from_slice(DEMO_MAGIC);
        out[7] = version;
        out[8..13].copy_from_slice(b"0.6\0\0");
        out[72..77].copy_from_slice(b"test\0");
        out[136..140].copy_from_slice(&map_size.to_be_bytes());
        out[140..144].copy_from_slice(&0x1234_5678u32.to_be_bytes());
        out[144..149].copy_from_slice(b"race\0");
        out[156..162].copy_from_slice(b"2026\x00\x00");
        out
    }

    fn append_tick_marker(out: &mut Vec<u8>, tick: i32, keyframe: bool) {
        // Uncompressed full tick marker: bit 7 set, keyframe optional, low
        // legacy bits zero so the 4-byte tick follows.
        let mut flags = CHUNKTYPEFLAG_TICKMARKER;
        if keyframe {
            flags |= CHUNKTICKFLAG_KEYFRAME;
        }
        out.push(flags);
        out.extend_from_slice(&(tick as u32).to_be_bytes());
    }

    fn append_message_chunk(out: &mut Vec<u8>, size: usize) {
        // Type 2 (message), size must fit in 5 bits.
        let first = 2u8 << 5 | size as u8;
        out.push(first);
        out.extend(std::iter::repeat_n(0xaa, size));
    }

    fn build_demo(version: u8, ticks: &[(i32, bool)]) -> Vec<u8> {
        let mut out = demo_header(version, 0);
        if version > 3 {
            let mut markers = vec![0u8; TIMELINE_MARKERS_BYTES];
            markers[..4].copy_from_slice(&0u32.to_be_bytes());
            out.extend_from_slice(&markers);
        }
        for (tick, keyframe) in ticks {
            append_tick_marker(&mut out, *tick, *keyframe);
            append_message_chunk(&mut out, 1);
        }
        out
    }

    #[test]
    fn parses_current_demo_and_collects_keyframes() {
        let demo = build_demo(6, &[(10, true), (15, false), (20, true)]);
        let info = scan_demo(&demo).unwrap();
        assert_eq!(info.header.version, 6);
        assert_eq!(info.header.map_name, "test");
        assert_eq!(info.first_tick, 10);
        assert_eq!(info.last_tick, 20);
        assert_eq!(info.keyframes.len(), 2);
        assert_eq!(info.keyframes[0].tick, 10);
        assert_eq!(info.keyframes[1].tick, 20);
        assert!(info.timeline_markers.is_empty());
    }

    #[test]
    fn parses_legacy_v3_demo_and_v4_v5_marker_layouts() {
        for version in [3, 4, 5] {
            let demo = build_demo(version, &[(1, true), (2, false)]);
            let info = scan_demo(&demo).unwrap();
            assert_eq!(info.header.version, version);
            assert_eq!(info.first_tick, 1);
            assert_eq!(info.last_tick, 2);
        }
    }

    #[test]
    fn parses_v6_with_sha_extension_and_skips_map_block() {
        let mut demo = demo_header(6, 4);
        demo.extend_from_slice(&[0; TIMELINE_MARKERS_BYTES]);
        demo.extend_from_slice(&SHA256_EXTENSION);
        demo.extend_from_slice(&[0x55; 32]);
        demo.extend_from_slice(b"MAP!");
        append_tick_marker(&mut demo, 7, true);
        let info = scan_demo(&demo).unwrap();
        assert_eq!(info.first_tick, 7);
        assert_eq!(info.last_tick, 7);
        assert_eq!(
            info.chunks_offset,
            DEMO_HEADER_BYTES + TIMELINE_MARKERS_BYTES + 48 + 4
        );
        assert!(info.keyframes.len() == 1);
    }

    #[test]
    fn accepts_compressed_tick_delta_for_v5_and_rejects_missing_base() {
        let mut demo = demo_header(5, 0);
        demo.extend_from_slice(&[0; TIMELINE_MARKERS_BYTES]);
        demo.push(CHUNKTYPEFLAG_TICKMARKER | CHUNKTICKFLAG_TICK_COMPRESSED | 5);
        assert_eq!(scan_demo(&demo), Err(DemoError::InvalidChunk)); // no previous tick base

        let mut demo = demo_header(5, 0);
        demo.extend_from_slice(&[0; TIMELINE_MARKERS_BYTES]);
        append_tick_marker(&mut demo, 100, true);
        demo.push(CHUNKTYPEFLAG_TICKMARKER | CHUNKTICKFLAG_TICK_COMPRESSED | 5);
        let info = scan_demo(&demo).unwrap();
        assert_eq!(info.first_tick, 100);
        assert_eq!(info.last_tick, 105);
    }

    #[test]
    fn rejects_missing_keyframes_truncated_map_and_bad_header() {
        let demo = build_demo(6, &[(1, false)]);
        assert_eq!(scan_demo(&demo), Err(DemoError::InvalidTimeline));

        let mut demo = demo_header(6, 999);
        demo.extend_from_slice(&[0; TIMELINE_MARKERS_BYTES]);
        assert_eq!(scan_demo(&demo), Err(DemoError::TruncatedMap));

        let mut bad = demo_header(6, 0);
        bad[0] = b'X';
        assert_eq!(scan_demo(&bad), Err(DemoError::InvalidHeader));
        let mut bad = demo_header(6, 0);
        bad[8..72].fill(b'A');
        assert_eq!(scan_demo(&bad), Err(DemoError::InvalidHeader));
        let mut old = demo_header(2, 0);
        old[7] = 2;
        assert_eq!(scan_demo(&old), Err(DemoError::UnsupportedVersion(2)));
    }

    #[test]
    fn rejects_invalid_timeline_markers() {
        let mut demo = demo_header(6, 0);
        let mut markers = vec![0u8; TIMELINE_MARKERS_BYTES];
        markers[..4].copy_from_slice(&1u32.to_be_bytes());
        markers[4..8].copy_from_slice(&99u32.to_be_bytes());
        demo.extend_from_slice(&markers);
        demo.extend_from_slice(&[0; 16]);
        append_tick_marker(&mut demo, 10, true);
        assert_eq!(scan_demo(&demo), Err(DemoError::InvalidTimelineMarker));
    }

    #[test]
    fn truncated_tail_is_tolerated_after_keyframe_like_cpp() {
        let mut demo = build_demo(6, &[(10, true)]);
        // Start a normal chunk that claims 10 bytes but only provide 2.
        demo.push(2u8 << 5 | 10);
        demo.extend_from_slice(&[0, 0]);
        let info = scan_demo(&demo).unwrap();
        assert_eq!(info.first_tick, 10);
        assert_eq!(info.last_tick, 10);
    }

    #[test]
    fn unpack_demo_detects_raw_and_gzip_forms() {
        use flate2::write::GzEncoder;
        use flate2::Compression;
        use std::io::Write;

        let raw = build_demo(6, &[(1, true)]);
        assert_eq!(unpack_demo(&raw).unwrap(), raw);
        assert_eq!(unpack_demo(b"not a demo"), Err(DemoError::NotDemo));

        let mut encoder = GzEncoder::new(Vec::new(), Compression::default());
        encoder.write_all(&raw).unwrap();
        let compressed = encoder.finish().unwrap();
        assert!(is_gzip(&compressed));
        assert_eq!(unpack_demo(&compressed).unwrap(), raw);

        // Truncated gzip stream and trailing junk must be rejected.
        assert!(unpack_demo(&compressed[..compressed.len() - 3]).is_err());
        let mut trailing = compressed.clone();
        trailing.push(0);
        assert_eq!(unpack_demo(&trailing), Err(DemoError::InvalidGzip));
    }

    #[test]
    fn unpack_demo_enforces_input_and_output_limits() {
        assert_eq!(
            unpack_demo(&vec![0u8; MAX_UNPACKED_DEMO_BYTES + 1]),
            Err(DemoError::TooLarge)
        );
        use flate2::write::GzEncoder;
        use flate2::Compression;
        use std::io::Write;

        let mut encoder = GzEncoder::new(Vec::new(), Compression::default());
        let chunk = vec![0u8; 1024 * 1024];
        // Write max + 1 MiB of zeros; compressed payload stays small.
        for _ in 0..((MAX_UNPACKED_DEMO_BYTES / chunk.len()) + 1) {
            encoder.write_all(&chunk).unwrap();
        }
        let compressed = encoder.finish().unwrap();
        // A huge gzip bomb is rejected before trusting its headers.
        assert_eq!(unpack_demo(&compressed), Err(DemoError::UnpackedTooLarge));
    }

    #[test]
    fn header_size_and_extension_boundaries() {
        let mut demo = demo_header(6, 0);
        demo.extend_from_slice(&[0; TIMELINE_MARKERS_BYTES]);
        demo.extend_from_slice(&SHA256_EXTENSION);
        demo.extend_from_slice(&[0; 31]); // one byte short of SHA
        assert_eq!(scan_demo(&demo), Err(DemoError::InvalidHeader));

        let mut demo = demo_header(6, 1);
        demo.extend_from_slice(&[0; TIMELINE_MARKERS_BYTES]);
        // Missing one map byte.
        assert_eq!(scan_demo(&demo), Err(DemoError::TruncatedMap));
    }
}
