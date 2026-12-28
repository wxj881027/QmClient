//! Pure data core for rank ghost replay handling.
//!
//! This crate intentionally has no dependency on the C++ engine, UI, or
//! storage interfaces. It owns parsing, validation, encoding, and file
//! transactions for untrusted rank replay data so those paths can be tested
//! and fuzzed in isolation before C++ callers are switched over.

#![deny(unsafe_code)]
#![warn(missing_docs)]

pub mod demo;
pub mod fs_util;
pub mod ghost;
pub mod manifest;
pub mod team_metadata;
pub mod view_timeline;

pub use demo::{unpack_demo, validate_demo_timeline, DemoError, DemoHeader, DemoInfo};
pub use ghost::{
    decode_ghost, decode_ghost_generic, decode_ghost_track, decode_ghost_with_size, encode_ghost,
    encode_ghost_chunk, encode_ghost_header, ghost_item_size, parse_ghost_header,
    parse_ghost_header_with_size, GenericGhostFile, GhostCharacter, GhostError, GhostFile,
    GhostHeader, GhostItem, GhostSkin, GhostTrack,
};
pub use manifest::{
    browser_demo_file_name, collect_rank_entries, collect_search_entries, find_latest,
    parse_manifest, AppendNameResult, ManifestError, RankEntry,
};
pub use team_metadata::{parse_team_metadata, TeamEntry};
pub use view_timeline::{
    read_view_timeline, write_view_timeline, TimelineError, ViewEvent, ViewMessage,
    ViewMessageType, ViewSwitchState, ViewTimeline,
};
