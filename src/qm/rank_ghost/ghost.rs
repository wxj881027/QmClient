//! Binary `.gho` ghost replay codec.
//!
//! This is a dependency-free port of the format used by
//! `engine/client/ghost.cpp`: a 101/133-byte header followed by compressed
//! chunks. Each chunk payload is variable-length integer packing followed by
//! the engine's fixed Huffman code. Every format detail is kept byte
//! compatible with the C++ reader/writer.

use std::fmt;
use std::sync::OnceLock;

/// Header marker.
pub const HEADER_MARKER: &[u8; 8] = b"TWGHOST\0";
/// Current file version written by `encode_ghost`.
pub const CURRENT_VERSION: u8 = 6;
/// Minimum supported file version.
pub const MIN_VERSION: u8 = 4;
/// Maximum item size in bytes.
pub const MAX_ITEM_SIZE: usize = 128;
/// Maximum items stored in one chunk.
pub const NUM_ITEMS_PER_CHUNK: usize = 50;
/// Maximum uncompressed chunk size.
pub const MAX_CHUNK_SIZE: usize = MAX_ITEM_SIZE * NUM_ITEMS_PER_CHUNK;
/// Header bytes without the SHA-256 suffix (versions 4/5).
pub const HEADER_BASE_BYTES: usize = 101;
/// Header bytes including the SHA-256 suffix (version 6).
pub const HEADER_V6_BYTES: usize = 133;
/// Maximum owner bytes including trailing NUL.
pub const OWNER_CAPACITY: usize = 16;
/// Maximum map name bytes including trailing NUL.
pub const MAP_CAPACITY: usize = 64;
/// Maximum valid tick delta count (`MAX_TICK - MIN_TICK`).
const MAX_TICKS: i32 = 0x6fff_ffff;

/// Ghost item type ids from `ghost.h`.
pub const GHOST_DATA_TYPE_SKIN: u8 = 0;
/// Character sample without an explicit tick.
pub const GHOST_DATA_TYPE_CHARACTER_NO_TICK: u8 = 1;
/// Character sample with an explicit tick.
pub const GHOST_DATA_TYPE_CHARACTER: u8 = 2;
/// Replay start tick.
pub const GHOST_DATA_TYPE_START_TICK: u8 = 3;

/// Errors returned by ghost header/chunk decoding and encoding.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum GhostError {
    /// File is shorter than the minimum header.
    TruncatedHeader,
    /// Header marker does not match `TWGHOST\0`.
    InvalidMarker,
    /// Version is not in 4..=6.
    UnsupportedVersion(u8),
    /// Owner or map name is not NUL-terminated valid UTF-8.
    InvalidHeaderString(&'static str),
    /// Owner/map is too long for its fixed header buffer.
    NameTooLong(&'static str),
    /// Header tick count is outside the valid range.
    InvalidTicks(i32),
    /// Header time is not positive.
    InvalidTime(i32),
    /// Header ticks exceed the supplied file size.
    TicksExceedFileSize,
    /// Header map name or hash/CRC does not match the active map.
    MapMismatch,
    /// Truncated chunk header or payload.
    TruncatedChunk,
    /// Chunk type/count/size is invalid.
    InvalidChunkHeader,
    /// Chunk payload does not match its declared item count/size.
    InvalidChunkPayload,
    /// Item size/type is invalid.
    InvalidItem(&'static str),
    /// Chunk compression failed or output exceeded the limit.
    CompressionFailed,
    /// Chunk decompression failed or exceeded the limit.
    DecompressionFailed,
    /// Variable-int payload failed to decode.
    InvalidVarInt,
    /// A type id has no known fixed size.
    UnknownItemType(u8),
    /// Trailing bytes remain after the last chunk.
    TrailingBytes,
}

impl fmt::Display for GhostError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::TruncatedHeader => f.write_str("ghost header is truncated"),
            Self::InvalidMarker => f.write_str("ghost header marker is invalid"),
            Self::UnsupportedVersion(v) => write!(f, "ghost version {v} is not supported"),
            Self::InvalidHeaderString(field) => write!(f, "ghost header {field} is invalid"),
            Self::NameTooLong(field) => write!(f, "ghost header {field} is too long"),
            Self::InvalidTicks(v) => write!(f, "ghost tick count {v} is invalid"),
            Self::InvalidTime(v) => write!(f, "ghost time {v} is invalid"),
            Self::TicksExceedFileSize => f.write_str("ghost tick count exceeds the file size"),
            Self::MapMismatch => f.write_str("ghost map does not match the current map"),
            Self::TruncatedChunk => f.write_str("ghost chunk is truncated"),
            Self::InvalidChunkHeader => f.write_str("ghost chunk header is invalid"),
            Self::InvalidChunkPayload => f.write_str("ghost chunk payload is invalid"),
            Self::InvalidItem(reason) => write!(f, "ghost item is invalid: {reason}"),
            Self::CompressionFailed => f.write_str("ghost compression failed"),
            Self::DecompressionFailed => f.write_str("ghost decompression failed"),
            Self::InvalidVarInt => f.write_str("ghost variable integer is invalid"),
            Self::UnknownItemType(t) => write!(f, "ghost item type {t} has no known size"),
            Self::TrailingBytes => f.write_str("ghost file has trailing bytes"),
        }
    }
}

impl std::error::Error for GhostError {}

/// Parsed ghost file header.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GhostHeader {
    /// File format version, 4..=6.
    pub version: u8,
    /// Owner display name.
    pub owner: String,
    /// Map name.
    pub map: String,
    /// Bytes at the legacy CRC / zeroes position.
    pub legacy_crc: [u8; 4],
    /// Number of recorded ticks.
    pub num_ticks: i32,
    /// Duration in milliseconds.
    pub time: i32,
    /// Map SHA-256, zeroed for versions below 6.
    pub map_sha256: [u8; 32],
}

impl GhostHeader {
    /// Header bytes required for this version.
    pub fn encoded_len(&self) -> usize {
        if self.version >= 6 {
            HEADER_V6_BYTES
        } else {
            HEADER_BASE_BYTES
        }
    }

    /// Check active-map identity using the same rules as the C++ loader.
    pub fn matches_map(
        &self,
        map: &str,
        map_sha256: &[u8; 32],
        map_crc: u32,
        strict: bool,
    ) -> bool {
        if self.map != map {
            return false;
        }
        if self.version >= 6 {
            !strict || self.map_sha256 == *map_sha256
        } else {
            !strict || u32::from_be_bytes(self.legacy_crc) == map_crc
        }
    }
}

/// One generic chunk item.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GhostItem {
    /// Item type id, 0..=255.
    pub item_type: u8,
    /// Item payload; size must be 1..=128 and a multiple of 4.
    pub data: Vec<u8>,
}

/// Decoded ghost file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GhostFile {
    /// File header.
    pub header: GhostHeader,
    /// All chunk items in file order.
    pub items: Vec<GhostItem>,
}

/// Decoded skin item (`CGhostSkin`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GhostSkin {
    /// Six skin id/name words.
    pub skin: [i32; 6],
    /// Whether custom colors are enabled.
    pub use_custom_color: i32,
    /// Body color.
    pub color_body: i32,
    /// Feet color.
    pub color_feet: i32,
}

impl GhostSkin {
    fn from_bytes(data: &[u8]) -> Result<Self, GhostError> {
        let words = decode_i32_words(data, 9)?;
        Ok(Self {
            skin: [words[0], words[1], words[2], words[3], words[4], words[5]],
            use_custom_color: words[6],
            color_body: words[7],
            color_feet: words[8],
        })
    }
}

/// Decoded character frame after legacy tick reconstruction.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GhostCharacter {
    /// X position.
    pub x: i32,
    /// Y position.
    pub y: i32,
    /// X velocity.
    pub vel_x: i32,
    /// Y velocity.
    pub vel_y: i32,
    /// Angle.
    pub angle: i32,
    /// Direction and QmClient packed strong/weak/jump flags.
    pub direction: i32,
    /// Weapon id.
    pub weapon: i32,
    /// Hook state.
    pub hook_state: i32,
    /// Hook X.
    pub hook_x: i32,
    /// Hook Y.
    pub hook_y: i32,
    /// Attack tick.
    pub attack_tick: i32,
    /// Absolute sample tick after legacy reconstruction.
    pub tick: i32,
}

impl GhostCharacter {
    fn from_bytes(data: &[u8], explicit_tick: bool) -> Result<Self, GhostError> {
        let count = if explicit_tick { 12 } else { 11 };
        let words = decode_i32_words(data, count)?;
        Ok(Self {
            x: words[0],
            y: words[1],
            vel_x: words[2],
            vel_y: words[3],
            angle: words[4],
            direction: words[5],
            weapon: words[6],
            hook_state: words[7],
            hook_x: words[8],
            hook_y: words[9],
            attack_tick: words[10],
            tick: if explicit_tick { words[11] } else { 0 },
        })
    }
}

/// Typed ghost track matching `CGhost::ReadTrack` semantics.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GhostTrack {
    /// Header metadata.
    pub header: GhostHeader,
    /// Optional skin item.
    pub skin: Option<GhostSkin>,
    /// Reconstructed character frames.
    pub characters: Vec<GhostCharacter>,
    /// Resolved start tick, or `-1` when no start-tick item was present.
    pub start_tick: i32,
}

fn decode_i32_words(data: &[u8], count: usize) -> Result<Vec<i32>, GhostError> {
    if data.len() != count * 4 {
        return Err(GhostError::InvalidItem("unexpected item size"));
    }
    let (chunks, _) = data.as_chunks::<4>();
    Ok(chunks
        .iter()
        .map(|chunk| i32::from_le_bytes(*chunk))
        .collect())
}

fn fits_i32(value: i64) -> bool {
    i32::try_from(value).is_ok()
}

/// Decode and semantically validate a complete ghost track.
///
/// Checks skin/character item types, rejects mixed ticked and unticked
/// characters, requires the item count to equal `header.num_ticks`, and
/// reconstructs legacy ticks from `attack_tick` changes exactly like
/// `qm_ghost_timeline::Prepare`.
pub fn decode_ghost_track(data: &[u8]) -> Result<GhostTrack, GhostError> {
    let file = decode_ghost(data)?;
    let mut skin = None;
    let mut start_tick = -1i32;
    let mut characters = Vec::with_capacity(file.header.num_ticks as usize);
    let mut explicit_tick = false;
    let mut unticked = false;

    for item in &file.items {
        match item.item_type {
            GHOST_DATA_TYPE_SKIN => {
                if skin.is_none() {
                    skin = Some(GhostSkin::from_bytes(&item.data)?);
                }
            }
            GHOST_DATA_TYPE_CHARACTER_NO_TICK => {
                if explicit_tick {
                    return Err(GhostError::InvalidItem(
                        "ghost character with and without tick cannot be mixed",
                    ));
                }
                if characters.len() >= file.header.num_ticks as usize {
                    return Err(GhostError::InvalidItem("too many ghost characters"));
                }
                unticked = true;
                characters.push(GhostCharacter::from_bytes(&item.data, false)?);
            }
            GHOST_DATA_TYPE_CHARACTER => {
                if unticked {
                    return Err(GhostError::InvalidItem(
                        "ghost character with and without tick cannot be mixed",
                    ));
                }
                if characters.len() >= file.header.num_ticks as usize {
                    return Err(GhostError::InvalidItem("too many ghost characters"));
                }
                explicit_tick = true;
                characters.push(GhostCharacter::from_bytes(&item.data, true)?);
            }
            GHOST_DATA_TYPE_START_TICK => {
                let words = decode_i32_words(&item.data, 1)?;
                start_tick = words[0];
            }
            _ => return Err(GhostError::UnknownItemType(item.item_type)),
        }
    }

    if characters.len() != file.header.num_ticks as usize {
        return Err(GhostError::InvalidItem("character count mismatch"));
    }

    let count = characters.len();
    let legacy_start = if !explicit_tick {
        let mut legacy = 0i64;
        for index in 1..count {
            if characters[index].attack_tick != characters[index - 1].attack_tick {
                legacy = i64::from(characters[index].attack_tick) - index as i64;
            }
        }
        if !fits_i32(legacy) || !fits_i32(legacy + count as i64 - 1) {
            return Err(GhostError::InvalidItem("invalid legacy timeline"));
        }
        for (index, character) in characters.iter_mut().enumerate() {
            character.tick = (legacy + index as i64) as i32;
        }
        legacy
    } else {
        0
    };

    let first_tick = if explicit_tick {
        i64::from(characters[0].tick)
    } else {
        legacy_start
    };
    let resolved_start = if start_tick == -1 {
        i32::try_from(first_tick).map_err(|_| GhostError::InvalidItem("invalid start tick"))?
    } else {
        start_tick
    };
    let mut previous = first_tick;
    for character in &characters {
        let tick = i64::from(character.tick);
        if tick < previous || !fits_i32(tick - i64::from(resolved_start)) {
            return Err(GhostError::InvalidItem("invalid timeline"));
        }
        previous = tick;
    }

    Ok(GhostTrack {
        header: file.header,
        skin,
        characters,
        start_tick,
    })
}

fn has_nul_and_valid_utf8(bytes: &[u8], field: &'static str) -> Result<String, GhostError> {
    let Some(end) = bytes.iter().position(|byte| *byte == 0) else {
        return Err(GhostError::InvalidHeaderString(field));
    };
    let text =
        std::str::from_utf8(&bytes[..end]).map_err(|_| GhostError::InvalidHeaderString(field))?;
    Ok(text.to_owned())
}

fn encode_fixed_string(
    value: &str,
    capacity: usize,
    field: &'static str,
) -> Result<Vec<u8>, GhostError> {
    if value.as_bytes().contains(&0) {
        return Err(GhostError::InvalidHeaderString(field));
    }
    if value.len() >= capacity {
        return Err(GhostError::NameTooLong(field));
    }
    let mut out = vec![0; capacity];
    out[..value.len()].copy_from_slice(value.as_bytes());
    Ok(out)
}

fn parse_i32_be(bytes: &[u8]) -> i32 {
    u32::from_be_bytes(bytes.try_into().expect("four bytes")) as i32
}

fn write_i32_be(out: &mut [u8], value: i32) {
    out.copy_from_slice(&(value as u32).to_be_bytes());
}

/// Parse and validate a ghost header from the beginning of `data`.
///
/// `data` must contain the complete file; the loaded file size is used for the
/// same tick-count sanity check as `CGhostLoader::ValidateHeader`.
pub fn parse_ghost_header(data: &[u8]) -> Result<(GhostHeader, usize), GhostError> {
    parse_ghost_header_with_size(data, data.len())
}

/// Parse a header from `data` while validating tick count against the full
/// file size. Used by `CGhostLoader::GetGhostInfo`, which reads only the
/// header prefix instead of the whole ghost file.
pub fn parse_ghost_header_with_size(
    data: &[u8],
    file_size: usize,
) -> Result<(GhostHeader, usize), GhostError> {
    if data.len() < HEADER_BASE_BYTES {
        return Err(GhostError::TruncatedHeader);
    }
    if &data[..8] != HEADER_MARKER {
        return Err(GhostError::InvalidMarker);
    }
    let version = data[8];
    if !(MIN_VERSION..=CURRENT_VERSION).contains(&version) {
        return Err(GhostError::UnsupportedVersion(version));
    }
    let owner = has_nul_and_valid_utf8(&data[9..25], "owner")?;
    let map = has_nul_and_valid_utf8(&data[25..89], "map")?;
    let legacy_crc = data[89..93].try_into().expect("four bytes");
    let num_ticks = parse_i32_be(&data[93..97]);
    let time = parse_i32_be(&data[97..101]);
    if num_ticks <= 0 || num_ticks > MAX_TICKS {
        return Err(GhostError::InvalidTicks(num_ticks));
    }
    if time <= 0 {
        return Err(GhostError::InvalidTime(time));
    }
    if num_ticks as usize > file_size {
        return Err(GhostError::TicksExceedFileSize);
    }
    let (header_len, map_sha256) = if version >= 6 {
        if data.len() < HEADER_V6_BYTES {
            return Err(GhostError::TruncatedHeader);
        }
        let mut sha = [0u8; 32];
        sha.copy_from_slice(&data[101..133]);
        (HEADER_V6_BYTES, sha)
    } else {
        (HEADER_BASE_BYTES, [0u8; 32])
    };
    Ok((
        GhostHeader {
            version,
            owner,
            map,
            legacy_crc,
            num_ticks,
            time,
            map_sha256,
        },
        header_len,
    ))
}

/// Encode a ghost header. Version 6 writes the SHA-256 suffix; versions 4/5
/// write the legacy 101-byte layout.
pub fn encode_ghost_header(header: &GhostHeader) -> Result<Vec<u8>, GhostError> {
    if !(MIN_VERSION..=CURRENT_VERSION).contains(&header.version) {
        return Err(GhostError::UnsupportedVersion(header.version));
    }
    if header.num_ticks <= 0 || header.num_ticks > MAX_TICKS {
        return Err(GhostError::InvalidTicks(header.num_ticks));
    }
    if header.time <= 0 {
        return Err(GhostError::InvalidTime(header.time));
    }
    let owner = encode_fixed_string(&header.owner, OWNER_CAPACITY, "owner")?;
    let map = encode_fixed_string(&header.map, MAP_CAPACITY, "map")?;
    let mut out = Vec::with_capacity(header.encoded_len());
    out.extend_from_slice(HEADER_MARKER);
    out.push(header.version);
    out.extend_from_slice(&owner);
    out.extend_from_slice(&map);
    out.extend_from_slice(&header.legacy_crc);
    let mut ticks = [0u8; 4];
    write_i32_be(&mut ticks, header.num_ticks);
    out.extend_from_slice(&ticks);
    let mut time = [0u8; 4];
    write_i32_be(&mut time, header.time);
    out.extend_from_slice(&time);
    if header.version >= 6 {
        out.extend_from_slice(&header.map_sha256);
    }
    Ok(out)
}

// Frequency table copied verbatim from `engine/shared/huffman.cpp`.
const HUFFMAN_FREQ_TABLE: [u64; 257] = [
    1 << 30,
    4545,
    2657,
    431,
    1950,
    919,
    444,
    482,
    2244,
    617,
    838,
    542,
    715,
    1814,
    304,
    240,
    754,
    212,
    647,
    186,
    283,
    131,
    146,
    166,
    543,
    164,
    167,
    136,
    179,
    859,
    363,
    113,
    157,
    154,
    204,
    108,
    137,
    180,
    202,
    176,
    872,
    404,
    168,
    134,
    151,
    111,
    113,
    109,
    120,
    126,
    129,
    100,
    41,
    20,
    16,
    22,
    18,
    18,
    17,
    19,
    16,
    37,
    13,
    21,
    362,
    166,
    99,
    78,
    95,
    88,
    81,
    70,
    83,
    284,
    91,
    187,
    77,
    68,
    52,
    68,
    59,
    66,
    61,
    638,
    71,
    157,
    50,
    46,
    69,
    43,
    11,
    24,
    13,
    19,
    10,
    12,
    12,
    20,
    14,
    9,
    20,
    20,
    10,
    10,
    15,
    15,
    12,
    12,
    7,
    19,
    15,
    14,
    13,
    18,
    35,
    19,
    17,
    14,
    8,
    5,
    15,
    17,
    9,
    15,
    14,
    18,
    8,
    10,
    2173,
    134,
    157,
    68,
    188,
    60,
    170,
    60,
    194,
    62,
    175,
    71,
    148,
    67,
    167,
    78,
    211,
    67,
    156,
    69,
    1674,
    90,
    174,
    53,
    147,
    89,
    181,
    51,
    174,
    63,
    163,
    80,
    167,
    94,
    128,
    122,
    223,
    153,
    218,
    77,
    200,
    110,
    190,
    73,
    174,
    69,
    145,
    66,
    277,
    143,
    141,
    60,
    136,
    53,
    180,
    57,
    142,
    57,
    158,
    61,
    166,
    112,
    152,
    92,
    26,
    22,
    21,
    28,
    20,
    26,
    30,
    21,
    32,
    27,
    20,
    17,
    23,
    21,
    30,
    22,
    22,
    21,
    27,
    25,
    17,
    27,
    23,
    18,
    39,
    26,
    15,
    21,
    12,
    18,
    18,
    27,
    20,
    18,
    15,
    19,
    11,
    17,
    33,
    12,
    18,
    15,
    19,
    18,
    16,
    26,
    17,
    18,
    9,
    10,
    25,
    22,
    22,
    17,
    20,
    16,
    6,
    16,
    15,
    20,
    14,
    18,
    24,
    335,
    1,
];
const HUFFMAN_EOF_SYMBOL: usize = 256;
const HUFFMAN_MAX_SYMBOLS: usize = 257;
const HUFFMAN_MAX_NODES: usize = HUFFMAN_MAX_SYMBOLS * 2 - 1;

#[derive(Clone, Copy)]
struct HuffmanNode {
    leaves: [u16; 2],
    bits: u32,
    num_bits: u32,
    symbol: u8,
    is_leaf: bool,
    is_eof: bool,
}

#[derive(Clone, Copy)]
struct ConstructNode {
    node_id: u16,
    frequency: u64,
}

struct HuffmanTree {
    nodes: [HuffmanNode; HUFFMAN_MAX_NODES],
    start_node: usize,
}

fn huffman_tree() -> &'static HuffmanTree {
    static TREE: OnceLock<HuffmanTree> = OnceLock::new();
    TREE.get_or_init(build_huffman_tree)
}

fn build_huffman_tree() -> HuffmanTree {
    let mut nodes = [HuffmanNode {
        leaves: [0; 2],
        bits: 0,
        num_bits: 0,
        symbol: 0,
        is_leaf: false,
        is_eof: false,
    }; HUFFMAN_MAX_NODES];
    let mut left = [ConstructNode {
        node_id: 0,
        frequency: 0,
    }; HUFFMAN_MAX_SYMBOLS];
    for i in 0..HUFFMAN_MAX_SYMBOLS {
        nodes[i] = HuffmanNode {
            leaves: [0xffff, 0xffff],
            bits: 0,
            num_bits: 0,
            symbol: (i & 0xff) as u8,
            is_leaf: true,
            is_eof: i == HUFFMAN_EOF_SYMBOL,
        };
        left[i] = ConstructNode {
            node_id: i as u16,
            frequency: HUFFMAN_FREQ_TABLE[i],
        };
    }
    let mut num_nodes = HUFFMAN_MAX_SYMBOLS;
    let mut num_left = HUFFMAN_MAX_SYMBOLS;
    while num_left > 1 {
        left[..num_left].sort_by_key(|node| std::cmp::Reverse(node.frequency));
        let parent = num_nodes;
        let leaf0 = left[num_left - 1].node_id;
        let leaf1 = left[num_left - 2].node_id;
        nodes[parent] = HuffmanNode {
            leaves: [leaf0, leaf1],
            bits: 0,
            num_bits: 0,
            symbol: 0,
            is_leaf: false,
            is_eof: false,
        };
        left[num_left - 2].node_id = parent as u16;
        left[num_left - 2].frequency += left[num_left - 1].frequency;
        num_nodes += 1;
        num_left -= 1;
    }
    let start_node = num_nodes - 1;

    fn set_bits(nodes: &mut [HuffmanNode; HUFFMAN_MAX_NODES], index: usize, bits: u32, depth: u32) {
        let node = nodes[index];
        if node.is_leaf {
            nodes[index].bits = bits;
            nodes[index].num_bits = depth;
            return;
        }
        // C++ recurses into leaf[1] first with bit set, then leaf[0].
        set_bits(
            nodes,
            node.leaves[1] as usize,
            bits | (1u32 << depth),
            depth + 1,
        );
        set_bits(nodes, node.leaves[0] as usize, bits, depth + 1);
    }
    set_bits(&mut nodes, start_node, 0, 0);
    HuffmanTree { nodes, start_node }
}

/// Compress bytes with the engine's fixed Huffman code.
///
/// `max_output` bounds the produced bytes the same way the C++ caller's
/// `OutputSize` does.
pub fn huffman_compress(input: &[u8], max_output: usize) -> Result<Vec<u8>, GhostError> {
    let tree = huffman_tree();
    let nodes = &tree.nodes;
    let mut output = Vec::with_capacity(input.len().min(max_output));
    let mut bits: u64 = 0;
    let mut bitcount: u32 = 0;

    fn push_symbol(
        nodes: &[HuffmanNode; HUFFMAN_MAX_NODES],
        symbol: usize,
        bits: &mut u64,
        bitcount: &mut u32,
        output: &mut Vec<u8>,
        max_output: usize,
    ) -> Result<(), GhostError> {
        let node = nodes[symbol];
        *bits |= (node.bits as u64) << *bitcount;
        *bitcount += node.num_bits;
        while *bitcount >= 8 {
            if output.len() >= max_output {
                return Err(GhostError::CompressionFailed);
            }
            output.push((*bits & 0xff) as u8);
            *bits >>= 8;
            *bitcount -= 8;
        }
        Ok(())
    }

    for byte in input {
        push_symbol(
            nodes,
            *byte as usize,
            &mut bits,
            &mut bitcount,
            &mut output,
            max_output,
        )?;
    }
    push_symbol(
        nodes,
        HUFFMAN_EOF_SYMBOL,
        &mut bits,
        &mut bitcount,
        &mut output,
        max_output,
    )?;
    if bitcount != 0 {
        if output.len() >= max_output {
            return Err(GhostError::CompressionFailed);
        }
        output.push((bits & 0xff) as u8);
    }
    Ok(output)
}

/// Decompress bytes with the engine's fixed Huffman code.
pub fn huffman_decompress(input: &[u8], max_output: usize) -> Result<Vec<u8>, GhostError> {
    let tree = huffman_tree();
    let nodes = &tree.nodes;
    let start_node = tree.start_node;
    let mut output = Vec::new();
    let mut input_pos = 0usize;
    let mut bits = 0u32;
    let mut bitcount = 0u32;
    let mut node = start_node;

    loop {
        while !nodes[node].is_leaf {
            if bitcount == 0 {
                if input_pos >= input.len() {
                    return Err(GhostError::DecompressionFailed);
                }
                bits = input[input_pos] as u32;
                input_pos += 1;
                bitcount = 8;
            }
            let branch = (bits & 1) as usize;
            bits >>= 1;
            bitcount -= 1;
            node = nodes[node].leaves[branch] as usize;
        }
        if nodes[node].is_eof {
            break;
        }
        if output.len() >= max_output {
            return Err(GhostError::DecompressionFailed);
        }
        output.push(nodes[node].symbol);
        node = start_node;
    }
    Ok(output)
}

/// Encode one signed integer using DDNet's variable-int packing.
pub fn pack_varint(value: i32) -> Vec<u8> {
    let mut out = Vec::with_capacity(5);
    let sign = value < 0;
    let mut remaining = if sign { !value as u32 } else { value as u32 };
    let mut first = (remaining & 0x3f) as u8;
    if sign {
        first |= 0x40;
    }
    remaining >>= 6;
    out.push(first);
    while remaining != 0 {
        if let Some(last) = out.last_mut() {
            *last |= 0x80;
        }
        let byte = (remaining & 0x7f) as u8;
        out.push(byte);
        remaining >>= 7;
    }
    out
}

fn unpack_varint(input: &[u8], offset: &mut usize) -> Result<i32, GhostError> {
    if *offset >= input.len() {
        return Err(GhostError::InvalidVarInt);
    }
    let first = input[*offset];
    *offset += 1;
    let sign = (first >> 6) & 1;
    let mut value = (first & 0x3f) as u32;
    const MASKS: [u32; 4] = [0x7f, 0x7f, 0x7f, 0x0f];
    const SHIFTS: [u32; 4] = [6, 13, 20, 27];
    for i in 0..4 {
        if first_continuation(input, *offset - 1) {
            if *offset >= input.len() {
                return Err(GhostError::InvalidVarInt);
            }
            let byte = input[*offset];
            *offset += 1;
            value |= ((byte as u32) & MASKS[i]) << SHIFTS[i];
            if byte & 0x80 == 0 {
                break;
            }
            if i == 3 {
                return Err(GhostError::InvalidVarInt);
            }
        } else {
            break;
        }
    }
    let signed = if sign != 0 {
        (value as i32) ^ -1
    } else {
        value as i32
    };
    Ok(signed)
}

fn first_continuation(input: &[u8], index: usize) -> bool {
    input.get(index).is_some_and(|byte| byte & 0x80 != 0)
}

/// Encode little-endian 32-bit words with variable-int packing.
pub fn compress_varints(bytes: &[u8], max_output: usize) -> Result<Vec<u8>, GhostError> {
    if !bytes.len().is_multiple_of(4) {
        return Err(GhostError::InvalidVarInt);
    }
    let mut output = Vec::new();
    let (chunks, _) = bytes.as_chunks::<4>();
    for chunk in chunks {
        let value = i32::from_le_bytes(*chunk);
        let packed = pack_varint(value);
        if output.len() + packed.len() > max_output {
            return Err(GhostError::InvalidVarInt);
        }
        output.extend_from_slice(&packed);
    }
    Ok(output)
}

/// Decode variable-int words into little-endian 32-bit bytes.
pub fn decompress_varints(input: &[u8], max_output: usize) -> Result<Vec<u8>, GhostError> {
    if !max_output.is_multiple_of(4) {
        return Err(GhostError::InvalidVarInt);
    }
    let mut output = Vec::new();
    let mut offset = 0usize;
    while offset < input.len() {
        if output.len() + 4 > max_output {
            return Err(GhostError::InvalidVarInt);
        }
        let value = unpack_varint(input, &mut offset)?;
        output.extend_from_slice(&value.to_le_bytes());
    }
    Ok(output)
}

fn diff_item(previous: &[u8], current: &[u8], out: &mut Vec<u8>) -> Result<(), GhostError> {
    if previous.len() != current.len() || !current.len().is_multiple_of(4) {
        return Err(GhostError::InvalidItem("delta size mismatch"));
    }
    let (past_chunks, _) = previous.as_chunks::<4>();
    let (now_chunks, _) = current.as_chunks::<4>();
    for (past, now) in past_chunks.iter().zip(now_chunks) {
        let past = u32::from_le_bytes(*past);
        let now = u32::from_le_bytes(*now);
        out.extend_from_slice(&now.wrapping_sub(past).to_le_bytes());
    }
    Ok(())
}

fn undiff_item(previous: &[u8], diff: &[u8], out: &mut Vec<u8>) -> Result<(), GhostError> {
    if previous.len() != diff.len() || !diff.len().is_multiple_of(4) {
        return Err(GhostError::InvalidItem("delta size mismatch"));
    }
    let (past_chunks, _) = previous.as_chunks::<4>();
    let (diff_chunks, _) = diff.as_chunks::<4>();
    for (past, delta) in past_chunks.iter().zip(diff_chunks) {
        let past = u32::from_le_bytes(*past);
        let delta = u32::from_le_bytes(*delta);
        out.extend_from_slice(&past.wrapping_add(delta).to_le_bytes());
    }
    Ok(())
}

fn validate_item(item: &GhostItem) -> Result<(), GhostError> {
    if item.data.is_empty() || item.data.len() > MAX_ITEM_SIZE || !item.data.len().is_multiple_of(4)
    {
        return Err(GhostError::InvalidItem("size"));
    }
    Ok(())
}

fn encode_chunk(items: &[GhostItem]) -> Result<Vec<u8>, GhostError> {
    if items.is_empty() || items.len() > NUM_ITEMS_PER_CHUNK {
        return Err(GhostError::InvalidChunkPayload);
    }
    let item_type = items[0].item_type;
    let mut payload = Vec::new();
    for (index, item) in items.iter().enumerate() {
        if item.item_type != item_type {
            return Err(GhostError::InvalidChunkPayload);
        }
        validate_item(item)?;
        if index == 0 {
            payload.extend_from_slice(&item.data);
        } else {
            if items[index - 1].data.len() != item.data.len() {
                return Err(GhostError::InvalidItem("size mismatch between deltas"));
            }
            diff_item(&items[index - 1].data, &item.data, &mut payload)?;
        }
    }
    let packed = compress_varints(&payload, MAX_CHUNK_SIZE)?;
    let compressed = huffman_compress(&packed, MAX_CHUNK_SIZE)?;
    if compressed.is_empty() || compressed.len() > u16::MAX as usize {
        return Err(GhostError::CompressionFailed);
    }
    let size = compressed.len();
    let mut output = Vec::with_capacity(4 + size);
    output.push(item_type);
    output.push(items.len() as u8);
    output.push(((size >> 8) & 0xff) as u8);
    output.push((size & 0xff) as u8);
    output.extend_from_slice(&compressed);
    Ok(output)
}

/// Known fixed item size by type id.
pub fn ghost_item_size(item_type: u8) -> Option<usize> {
    match item_type {
        GHOST_DATA_TYPE_SKIN => Some(9 * 4),
        GHOST_DATA_TYPE_CHARACTER_NO_TICK => Some(11 * 4),
        GHOST_DATA_TYPE_CHARACTER => Some(12 * 4),
        GHOST_DATA_TYPE_START_TICK => Some(4),
        _ => None,
    }
}

fn decode_chunk_payload(
    compressed: &[u8],
    item_type: u8,
    count: usize,
    size: usize,
    previous: &mut Option<GhostItem>,
    retain_previous: bool,
) -> Result<Vec<GhostItem>, GhostError> {
    if count == 0 || count > NUM_ITEMS_PER_CHUNK {
        return Err(GhostError::InvalidChunkHeader);
    }
    let unpacked = huffman_decompress(compressed, MAX_CHUNK_SIZE)?;
    let payload = decompress_varints(&unpacked, MAX_CHUNK_SIZE)?;
    if payload.len() != count * size {
        return Err(GhostError::InvalidChunkPayload);
    }
    let mut items = Vec::with_capacity(count);
    for index in 0..count {
        let chunk = &payload[index * size..(index + 1) * size];
        let data = if let Some(prev) = previous.as_ref() {
            if prev.item_type == item_type {
                if prev.data.len() != size {
                    return Err(GhostError::InvalidItem("incompatible delta base"));
                }
                let mut out = Vec::with_capacity(size);
                undiff_item(&prev.data, chunk, &mut out)?;
                out
            } else {
                chunk.to_vec()
            }
        } else {
            chunk.to_vec()
        };
        let item = GhostItem { item_type, data };
        *previous = Some(item.clone());
        items.push(item);
    }
    if !retain_previous {
        *previous = None;
    }
    Ok(items)
}

/// Decode a complete ghost file using known item sizes.
pub fn decode_ghost(data: &[u8]) -> Result<GhostFile, GhostError> {
    decode_ghost_with_size(data, ghost_item_size)
}

/// Decode a complete ghost file with a caller-supplied item-size resolver.
pub fn decode_ghost_with_size<F>(data: &[u8], item_size: F) -> Result<GhostFile, GhostError>
where
    F: Fn(u8) -> Option<usize>,
{
    let (header, mut offset) = parse_ghost_header(data)?;
    let mut previous: Option<GhostItem> = None;
    let mut items = Vec::new();
    while offset < data.len() {
        if data.len() - offset < 4 {
            return Err(GhostError::TruncatedChunk);
        }
        let item_type = data[offset];
        let count = data[offset + 1] as usize;
        let size = ((data[offset + 2] as usize) << 8) | data[offset + 3] as usize;
        offset += 4;
        if size == 0 || size > MAX_CHUNK_SIZE || count == 0 || count > NUM_ITEMS_PER_CHUNK {
            return Err(GhostError::InvalidChunkHeader);
        }
        if data.len() - offset < size {
            return Err(GhostError::TruncatedChunk);
        }
        let size_for_type = item_size(item_type).ok_or(GhostError::UnknownItemType(item_type))?;
        if size_for_type == 0 || size_for_type > MAX_ITEM_SIZE || !size_for_type.is_multiple_of(4) {
            return Err(GhostError::InvalidItem("size"));
        }
        let compressed = &data[offset..offset + size];
        offset += size;

        // Version 4 keeps the previous item across chunk boundaries; versions
        // 5 and 6 reset the delta base at every chunk.
        let retain_previous = header.version == 4;
        if !retain_previous {
            previous = None;
        }
        let chunk_items = decode_chunk_payload(
            compressed,
            item_type,
            count,
            size_for_type,
            &mut previous,
            retain_previous,
        )?;
        items.extend(chunk_items);
    }
    Ok(GhostFile { header, items })
}

/// Decoded ghost file using chunk-derived item sizes.
///
/// `CGhostLoader` historically consumed arbitrary item sizes per chunk for
/// engine compatibility; this keeps that behavior while still validating
/// headers, chunk bounds, compression, varints and delta compatibility.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GenericGhostFile {
    /// File header.
    pub header: GhostHeader,
    /// Items in file order.
    pub items: Vec<GhostItem>,
    /// Items whose v4 delta base had an incompatible size.
    pub invalid_items: Vec<bool>,
}

/// Decode a ghost file without binding item payloads to fixed type sizes.
pub fn decode_ghost_generic(data: &[u8]) -> Result<GenericGhostFile, GhostError> {
    let (header, mut offset) = parse_ghost_header(data)?;
    let mut previous: Option<GhostItem> = None;
    let mut items = Vec::new();
    let mut invalid_items = Vec::new();
    while offset < data.len() {
        if data.len() - offset < 4 {
            return Err(GhostError::TruncatedChunk);
        }
        let item_type = data[offset];
        let count = data[offset + 1] as usize;
        let size = ((data[offset + 2] as usize) << 8) | data[offset + 3] as usize;
        offset += 4;
        if size == 0 || size > MAX_CHUNK_SIZE || count == 0 || count > NUM_ITEMS_PER_CHUNK {
            return Err(GhostError::InvalidChunkHeader);
        }
        if data.len() - offset < size {
            return Err(GhostError::TruncatedChunk);
        }
        let compressed = &data[offset..offset + size];
        offset += size;
        let unpacked = huffman_decompress(compressed, MAX_CHUNK_SIZE)?;
        let payload = decompress_varints(&unpacked, MAX_CHUNK_SIZE)?;
        if payload.is_empty() || !payload.len().is_multiple_of(count) {
            return Err(GhostError::InvalidChunkPayload);
        }
        let item_size = payload.len() / count;
        if !item_size.is_multiple_of(4) || item_size > MAX_ITEM_SIZE {
            return Err(GhostError::InvalidItem("size"));
        }
        if header.version != 4 {
            previous = None;
        }
        for index in 0..count {
            let chunk = &payload[index * item_size..(index + 1) * item_size];
            let mut invalid = false;
            let item_data = if let Some(prev) = previous.as_ref() {
                if prev.item_type == item_type {
                    if prev.data.len() != item_size {
                        invalid = true;
                        chunk.to_vec()
                    } else {
                        let mut out = Vec::with_capacity(item_size);
                        undiff_item(&prev.data, chunk, &mut out)?;
                        out
                    }
                } else {
                    chunk.to_vec()
                }
            } else {
                chunk.to_vec()
            };
            let item = GhostItem {
                item_type,
                data: item_data,
            };
            if !invalid {
                previous = Some(item.clone());
            }
            items.push(item);
            invalid_items.push(invalid);
        }
    }
    Ok(GenericGhostFile {
        header,
        items,
        invalid_items,
    })
}

/// Encode one homogeneous chunk of raw fixed-size items.
///
/// The output includes the 4-byte chunk header and is byte-compatible with
/// `CGhostRecorder::FlushChunk`. Used by the streaming engine recorder.
pub fn encode_ghost_chunk(
    item_type: u8,
    raw_items: &[u8],
    item_count: usize,
    item_size: usize,
) -> Result<Vec<u8>, GhostError> {
    if item_size == 0 || item_size > MAX_ITEM_SIZE || !item_size.is_multiple_of(4) {
        return Err(GhostError::InvalidItem("size"));
    }
    if item_count == 0 || item_count > NUM_ITEMS_PER_CHUNK {
        return Err(GhostError::InvalidChunkPayload);
    }
    if raw_items.len() != item_count * item_size {
        return Err(GhostError::InvalidChunkPayload);
    }
    let mut items = Vec::with_capacity(item_count);
    for index in 0..item_count {
        let start = index * item_size;
        items.push(GhostItem {
            item_type,
            data: raw_items[start..start + item_size].to_vec(),
        });
    }
    encode_chunk(&items)
}

/// Encode a ghost file in the current version-6 chunk format.
///
/// Chunk boundaries follow the C++ writer: split on type change, 50 items, or
/// 6400 bytes of buffered payload. Items within one chunk must have equal
/// size; the first item is stored raw and later items as 32-bit deltas.
pub fn encode_ghost(header: &GhostHeader, items: &[GhostItem]) -> Result<Vec<u8>, GhostError> {
    if header.version != CURRENT_VERSION {
        // The C++ writer always produces the current version; supporting older
        // writers would require emulating their cross-chunk delta semantics.
        return Err(GhostError::UnsupportedVersion(header.version));
    }
    let mut output = encode_ghost_header(header)?;

    let mut chunk_start = 0usize;
    while chunk_start < items.len() {
        let first = &items[chunk_start];
        validate_item(first)?;
        let mut end = chunk_start + 1;
        let mut buffered = first.data.len();
        while end < items.len() {
            let next = &items[end];
            validate_item(next)?;
            if next.item_type != first.item_type
                || end - chunk_start >= NUM_ITEMS_PER_CHUNK
                || buffered + next.data.len() > MAX_CHUNK_SIZE
            {
                break;
            }
            if next.data.len() != first.data.len() {
                return Err(GhostError::InvalidItem("size mismatch between deltas"));
            }
            buffered += next.data.len();
            end += 1;
        }
        output.extend_from_slice(&encode_chunk(&items[chunk_start..end])?);
        chunk_start = end;
    }
    Ok(output)
}

/// Convenience helper for parsing a header without reading chunks.
pub fn ghost_header(data: &[u8]) -> Result<GhostHeader, GhostError> {
    parse_ghost_header(data).map(|(header, _)| header)
}

pub use parse_ghost_header as parse_header;

/// Validate a pair of header fields without allocating a full decode.
pub fn validate_header_for_file(data: &[u8]) -> Result<usize, GhostError> {
    parse_ghost_header(data).map(|(_, length)| length)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn header() -> GhostHeader {
        GhostHeader {
            version: 6,
            owner: "Alice".into(),
            map: "Apex".into(),
            legacy_crc: [0; 4],
            num_ticks: 3,
            time: 1000,
            map_sha256: [7; 32],
        }
    }

    fn item(item_type: u8, size: usize, seed: u32) -> GhostItem {
        let mut data = Vec::with_capacity(size);
        for index in 0..size / 4 {
            data.extend_from_slice(&seed.wrapping_add(index as u32 * 17).to_le_bytes());
        }
        GhostItem { item_type, data }
    }

    #[test]
    fn header_round_trip_v6_and_legacy_v4_v5() {
        let h = header();
        let bytes = encode_ghost_header(&h).unwrap();
        assert_eq!(bytes.len(), HEADER_V6_BYTES);
        let (parsed, len) = parse_ghost_header(&bytes).unwrap();
        assert_eq!(len, HEADER_V6_BYTES);
        assert_eq!(parsed, h);

        for version in [4, 5] {
            let mut old = header();
            old.version = version;
            old.legacy_crc = 0x12345678u32.to_be_bytes();
            let bytes = encode_ghost_header(&old).unwrap();
            assert_eq!(bytes.len(), HEADER_BASE_BYTES);
            let (parsed, len) = parse_ghost_header(&bytes).unwrap();
            assert_eq!(len, HEADER_BASE_BYTES);
            assert_eq!(parsed.version, version);
            assert_eq!(parsed.legacy_crc, old.legacy_crc);
            assert_eq!(parsed.map_sha256, [0; 32]);
        }
    }

    #[test]
    fn header_validation_rejects_each_bad_field() {
        let good = encode_ghost_header(&header()).unwrap();
        assert_eq!(
            parse_ghost_header(&good[..HEADER_BASE_BYTES - 1]),
            Err(GhostError::TruncatedHeader)
        );
        let mut bad = good.clone();
        bad[0] ^= 1;
        assert_eq!(parse_ghost_header(&bad), Err(GhostError::InvalidMarker));
        let mut bad = good.clone();
        bad[8] = 3;
        assert_eq!(
            parse_ghost_header(&bad),
            Err(GhostError::UnsupportedVersion(3))
        );
        let mut bad = good.clone();
        bad[9..25].fill(b'A');
        assert_eq!(
            parse_ghost_header(&bad),
            Err(GhostError::InvalidHeaderString("owner"))
        );
        let mut bad = good.clone();
        bad[25..89].fill(b'A');
        assert_eq!(
            parse_ghost_header(&bad),
            Err(GhostError::InvalidHeaderString("map"))
        );
        let mut bad = good.clone();
        bad[93..97].copy_from_slice(&0u32.to_be_bytes());
        assert_eq!(parse_ghost_header(&bad), Err(GhostError::InvalidTicks(0)));
        let mut bad = good.clone();
        bad[97..101].copy_from_slice(&0u32.to_be_bytes());
        assert_eq!(parse_ghost_header(&bad), Err(GhostError::InvalidTime(0)));
        let mut bad = good;
        bad[93..97].copy_from_slice(&1000u32.to_be_bytes());
        assert_eq!(
            parse_ghost_header(&bad),
            Err(GhostError::TicksExceedFileSize)
        );
    }

    #[test]
    fn map_matching_honors_version_and_strict_flag() {
        let h = header();
        assert!(h.matches_map("Apex", &[7; 32], 1, false));
        assert!(h.matches_map("Apex", &[7; 32], 1, true));
        assert!(!h.matches_map("apex", &[7; 32], 1, false));
        assert!(!h.matches_map("Apex", &[8; 32], 1, true));
        let mut old = header();
        old.version = 5;
        old.legacy_crc = 0xdeadbeefu32.to_be_bytes();
        assert!(old.matches_map("Apex", &[0; 32], 0xdeadbeef, true));
        assert!(!old.matches_map("Apex", &[0; 32], 0, true));
    }

    #[test]
    fn huffman_matches_known_engine_vectors() {
        // Vectors were cross-checked against 225 engine-written ghost files
        // from the local cache, including byte-identical re-encoding.
        assert_eq!(huffman_compress(&[], 6400).unwrap(), [0x8a, 0x1b]);
        assert_eq!(
            huffman_compress(b"hello world", 6400).unwrap(),
            [
                0xae, 0x95, 0x13, 0x5c, 0x09, 0x57, 0xc2, 0x16, 0xb1, 0x56, 0xdc, 0xda, 0x22, 0x38,
                0xb9, 0x12, 0x9c, 0xa8, 0xb8, 0x01,
            ]
        );
        assert_eq!(
            huffman_decompress(&[0x8a, 0x1b], 6400).unwrap(),
            Vec::<u8>::new()
        );
        assert_eq!(
            huffman_decompress(
                &[
                    0xae, 0x95, 0x13, 0x5c, 0x09, 0x57, 0xc2, 0x16, 0xb1, 0x56, 0xdc, 0xda, 0x22,
                    0x38, 0xb9, 0x12, 0x9c, 0xa8, 0xb8, 0x01,
                ],
                6400
            )
            .unwrap(),
            b"hello world"
        );
    }

    fn character_item(kind: u8, tick: i32, attack_tick: i32) -> GhostItem {
        let mut words = vec![1, 2, 3, 4, 5, 6, 7, 8, 9, 10, attack_tick];
        if kind == GHOST_DATA_TYPE_CHARACTER {
            words.push(tick);
        }
        let mut data = Vec::new();
        for word in words {
            data.extend_from_slice(&word.to_le_bytes());
        }
        GhostItem {
            item_type: kind,
            data,
        }
    }

    #[test]
    fn track_decoder_validates_semantics_and_reconstructs_legacy_ticks() {
        let mut h = header();
        h.num_ticks = 3;
        let skin = GhostItem {
            item_type: GHOST_DATA_TYPE_SKIN,
            data: (0i32..9).flat_map(|v| v.to_le_bytes()).collect(),
        };
        let mut items = vec![
            skin.clone(),
            GhostItem {
                item_type: GHOST_DATA_TYPE_START_TICK,
                data: 100i32.to_le_bytes().to_vec(),
            },
        ];
        for tick in [100, 100, 101] {
            items.push(character_item(GHOST_DATA_TYPE_CHARACTER, tick, 5));
        }
        let bytes = encode_ghost(&h, &items).unwrap();
        let track = decode_ghost_track(&bytes).unwrap();
        assert_eq!(track.skin.as_ref().unwrap().skin[0], 0);
        assert_eq!(track.start_tick, 100);
        assert_eq!(track.characters.len(), 3);
        assert_eq!(track.characters[2].tick, 101);

        // Legacy unticked characters reconstruct ticks from attack changes.
        let mut legacy = vec![skin.clone()];
        for attack in [8, 8, 9] {
            legacy.push(character_item(GHOST_DATA_TYPE_CHARACTER_NO_TICK, 0, attack));
        }
        let bytes = encode_ghost(&h, &legacy).unwrap();
        let track = decode_ghost_track(&bytes).unwrap();
        assert_eq!(
            track.characters.iter().map(|c| c.tick).collect::<Vec<_>>(),
            vec![7, 8, 9]
        );
        assert_eq!(track.start_tick, -1);

        // Mixed ticked/unticked and count mismatch are rejected.
        let mut mixed = vec![skin.clone()];
        mixed.push(character_item(GHOST_DATA_TYPE_CHARACTER, 1, 0));
        mixed.push(character_item(GHOST_DATA_TYPE_CHARACTER_NO_TICK, 0, 0));
        mixed.push(character_item(GHOST_DATA_TYPE_CHARACTER, 2, 0));
        let bytes = encode_ghost(&h, &mixed).unwrap();
        assert!(matches!(
            decode_ghost_track(&bytes),
            Err(GhostError::InvalidItem(_))
        ));

        let mut too_few = vec![skin.clone()];
        too_few.push(character_item(GHOST_DATA_TYPE_CHARACTER, 1, 0));
        let bytes = encode_ghost(&h, &too_few).unwrap();
        assert!(matches!(
            decode_ghost_track(&bytes),
            Err(GhostError::InvalidItem(_))
        ));

        let mut descending = vec![skin];
        descending.push(character_item(GHOST_DATA_TYPE_CHARACTER, 5, 0));
        descending.push(character_item(GHOST_DATA_TYPE_CHARACTER, 4, 0));
        descending.push(character_item(GHOST_DATA_TYPE_CHARACTER, 6, 0));
        let bytes = encode_ghost(&h, &descending).unwrap();
        assert!(matches!(
            decode_ghost_track(&bytes),
            Err(GhostError::InvalidItem(_))
        ));
    }

    #[test]
    fn ghost_file_matches_known_engine_wire_bytes() {
        let h = GhostHeader {
            version: 6,
            owner: "A".into(),
            map: "M".into(),
            legacy_crc: [0; 4],
            num_ticks: 2,
            time: 20,
            map_sha256: [0; 32],
        };
        let items = vec![
            GhostItem {
                item_type: GHOST_DATA_TYPE_START_TICK,
                data: 42i32.to_le_bytes().to_vec(),
            },
            GhostItem {
                item_type: GHOST_DATA_TYPE_START_TICK,
                data: 43i32.to_le_bytes().to_vec(),
            },
        ];
        let bytes = encode_ghost(&h, &items).unwrap();
        // Header (133) + one chunk header [type=3,count=2,size=4] + payload.
        assert_eq!(bytes.len(), 133 + 4 + 4);
        assert_eq!(&bytes[..8], HEADER_MARKER);
        assert_eq!(bytes[8], 6);
        assert_eq!(bytes[133..141], [3, 2, 0, 4, 0x12, 0x51, 0x71, 0x03]);
        assert!(encode_ghost(&h, &items).is_ok());
        let decoded = decode_ghost(&bytes).unwrap();
        assert_eq!(decoded.items, items);
    }

    #[test]
    fn huffman_round_trips_empty_all_bytes_and_repetitive_data() {
        for input in [
            vec![],
            vec![0],
            (0u8..=255).collect::<Vec<_>>(),
            vec![b'A'; 1000],
        ] {
            let compressed = huffman_compress(&input, 6400).unwrap();
            let decompressed = huffman_decompress(&compressed, 6400).unwrap();
            assert_eq!(decompressed, input);
        }
    }

    #[test]
    fn huffman_truncation_and_output_limits_fail() {
        let input = vec![b'Z'; 100];
        let compressed = huffman_compress(&input, 6400).unwrap();
        for end in 0..compressed.len() {
            assert!(huffman_decompress(&compressed[..end], 6400).is_err());
        }
        assert!(huffman_decompress(&compressed, input.len() - 1).is_err());
        assert!(huffman_compress(&input, 1).is_err());
    }

    #[test]
    fn varint_handles_signed_boundaries_and_rejects_truncation() {
        for value in [
            0,
            1,
            -1,
            63,
            -64,
            64,
            -65,
            i16::MIN as i32,
            i16::MAX as i32,
            i32::MIN,
            i32::MAX,
        ] {
            let packed = pack_varint(value);
            let bytes = compress_varints(&value.to_le_bytes(), 6400).unwrap();
            assert_eq!(bytes, packed);
            let decoded = decompress_varints(&packed, 4).unwrap();
            assert_eq!(i32::from_le_bytes(decoded.try_into().unwrap()), value);
        }
        assert!(decompress_varints(&[0x80], 4).is_err());
        assert!(compress_varints(&[1, 2, 3], 4).is_err());
        assert!(decompress_varints(&[0; 4], 2).is_err());
    }

    #[test]
    fn chunk_codec_round_trips_mixed_items_and_chunk_boundaries() {
        let h = header();
        let mut items = Vec::new();
        for i in 0..55u32 {
            items.push(item(GHOST_DATA_TYPE_CHARACTER, 48, i));
        }
        items.push(item(GHOST_DATA_TYPE_SKIN, 36, 99));
        items.push(item(GHOST_DATA_TYPE_START_TICK, 4, 123));
        let file = encode_ghost(&h, &items).unwrap();
        let decoded = decode_ghost(&file).unwrap();
        assert_eq!(decoded.header, h);
        assert_eq!(decoded.items, items);
        // 50-item chunk plus 5-item chunk plus one skin and one start tick.
        assert_eq!(count_chunks(&file, &h), 4);
    }

    fn count_chunks(file: &[u8], header: &GhostHeader) -> usize {
        let mut offset = header.encoded_len();
        let mut count = 0;
        while offset < file.len() {
            let size = ((file[offset + 2] as usize) << 8) | file[offset + 3] as usize;
            offset += 4 + size;
            count += 1;
        }
        count
    }

    #[test]
    fn chunk_encoding_is_byte_stable_for_repeated_encodes() {
        let h = header();
        let items = vec![
            item(GHOST_DATA_TYPE_CHARACTER, 48, 1),
            item(GHOST_DATA_TYPE_CHARACTER, 48, 2),
            item(GHOST_DATA_TYPE_CHARACTER, 48, 3),
        ];
        let a = encode_ghost(&h, &items).unwrap();
        let b = encode_ghost(&h, &items).unwrap();
        assert_eq!(a, b);
        // Header + chunk header + payload must not contain uninitialized bytes.
        assert!(a.len() > HEADER_V6_BYTES + 4);
    }

    #[test]
    fn decode_rejects_corrupt_chunks_and_trailing_bytes() {
        let h = header();
        let items = vec![
            item(GHOST_DATA_TYPE_CHARACTER, 48, 1),
            item(GHOST_DATA_TYPE_CHARACTER, 48, 2),
        ];
        let file = encode_ghost(&h, &items).unwrap();

        let mut bad = file.clone();
        bad.push(0);
        assert!(matches!(
            decode_ghost(&bad),
            Err(GhostError::TruncatedChunk)
        ));

        let mut bad = file.clone();
        bad[HEADER_V6_BYTES + 1] = 0; // zero item count
        assert_eq!(decode_ghost(&bad), Err(GhostError::InvalidChunkHeader));

        let mut bad = file.clone();
        let last = bad.len() - 1;
        bad[last] ^= 0xff;
        assert!(decode_ghost(&bad).is_err());

        let mut bad = file;
        bad[HEADER_V6_BYTES] = 200; // unknown type
        assert_eq!(decode_ghost(&bad), Err(GhostError::UnknownItemType(200)));
    }

    #[test]
    fn v4_cross_chunk_delta_is_supported_and_v5_resets_base() {
        let mut h = header();
        h.version = 4;
        let first = item(GHOST_DATA_TYPE_CHARACTER, 48, 10);
        let second = item(GHOST_DATA_TYPE_CHARACTER, 48, 11);
        let chunk1 = encode_chunk(std::slice::from_ref(&first)).unwrap();
        // For v4 the next chunk starts with a delta against the previous item.
        let mut payload = Vec::new();
        diff_item(&first.data, &second.data, &mut payload).unwrap();
        let packed = compress_varints(&payload, MAX_CHUNK_SIZE).unwrap();
        let compressed = huffman_compress(&packed, MAX_CHUNK_SIZE).unwrap();
        let mut chunk2 = vec![
            GHOST_DATA_TYPE_CHARACTER,
            1,
            ((compressed.len() >> 8) & 0xff) as u8,
            (compressed.len() & 0xff) as u8,
        ];
        chunk2.extend_from_slice(&compressed);

        let mut file = encode_ghost_header(&h).unwrap();
        file.extend_from_slice(&chunk1);
        file.extend_from_slice(&chunk2);
        let decoded = decode_ghost_with_size(&file, ghost_item_size).unwrap();
        assert_eq!(decoded.items, vec![first, second]);
    }

    #[test]
    fn encode_rejects_bad_item_shapes_and_size_mismatch() {
        let h = header();
        let bad = GhostItem {
            item_type: GHOST_DATA_TYPE_START_TICK,
            data: vec![1, 2, 3],
        };
        assert!(matches!(
            encode_ghost(&h, &[bad]),
            Err(GhostError::InvalidItem(_))
        ));
        let bad = GhostItem {
            item_type: GHOST_DATA_TYPE_START_TICK,
            data: vec![0; MAX_ITEM_SIZE + 4],
        };
        assert!(matches!(
            encode_ghost(&h, &[bad]),
            Err(GhostError::InvalidItem(_))
        ));
        let a = GhostItem {
            item_type: GHOST_DATA_TYPE_START_TICK,
            data: vec![0; 4],
        };
        let b = GhostItem {
            item_type: GHOST_DATA_TYPE_START_TICK,
            data: vec![0; 8],
        };
        assert!(matches!(
            encode_ghost(&h, &[a, b]),
            Err(GhostError::InvalidItem(_))
        ));
    }

    #[test]
    fn pseudo_random_huffman_round_trips_and_truncations_never_panic() {
        let mut state = 0x1234_5678u32;
        for length in [0usize, 1, 2, 3, 7, 31, 255, 1024, 4096] {
            let input: Vec<u8> = (0..length)
                .map(|_| {
                    state = state.wrapping_mul(1664525).wrapping_add(1013904223);
                    (state >> 24) as u8
                })
                .collect();
            let compressed = huffman_compress(&input, 6400).unwrap();
            assert_eq!(huffman_decompress(&compressed, 6400).unwrap(), input);
            if compressed.len() <= 64 {
                for end in 0..compressed.len() {
                    assert!(huffman_decompress(&compressed[..end], 6400).is_err());
                }
            }
        }
    }

    #[test]
    fn random_item_sequences_round_trip_and_truncated_files_fail() {
        let h = header();
        let mut state = 0x9e37_79b9u32;
        let mut next = || {
            state = state.wrapping_mul(1664525).wrapping_add(1013904223);
            state
        };
        for _ in 0..20 {
            let mut items = Vec::new();
            for _ in 0..30 {
                let kind = (next() % 4) as u8;
                let size = ghost_item_size(kind).unwrap();
                let mut data = Vec::with_capacity(size);
                for _ in 0..size / 4 {
                    data.extend_from_slice(&next().to_le_bytes());
                }
                items.push(GhostItem {
                    item_type: kind,
                    data,
                });
            }
            let bytes = encode_ghost(&h, &items).unwrap();
            let decoded = decode_ghost(&bytes).unwrap();
            assert_eq!(decoded.items, items);
            for cut in [1usize, 2, 3, bytes.len() / 2, bytes.len() - 1] {
                assert!(decode_ghost(&bytes[..cut]).is_err(), "cut={cut}");
            }
        }
    }

    #[test]
    fn header_encoding_rejects_overlong_names_and_nul() {
        let mut h = header();
        h.owner = "x".repeat(OWNER_CAPACITY);
        assert_eq!(
            encode_ghost_header(&h),
            Err(GhostError::NameTooLong("owner"))
        );
        let mut h = header();
        h.map = "x".repeat(MAP_CAPACITY);
        assert_eq!(encode_ghost_header(&h), Err(GhostError::NameTooLong("map")));
        let mut h = header();
        h.owner = "a\0b".into();
        assert!(matches!(
            encode_ghost_header(&h),
            Err(GhostError::InvalidHeaderString("owner"))
        ));
    }
}
