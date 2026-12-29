use std::ffi::{c_char, c_void, CStr};
use std::fs::File;
use std::io::Read;
use std::path::Path;
use std::ptr;
use std::slice;

use qm_rank_ghost::demo::{is_gzip, unpack_demo, validate_demo_timeline, MAX_UNPACKED_DEMO_BYTES};
use qm_rank_ghost::download::{next_candidate_path, MAX_CONCURRENT_DOWNLOADS};
use qm_rank_ghost::fs_util::{read_file_limited, write_atomic};
use qm_rank_ghost::ghost::{
    decode_ghost_generic, encode_ghost_chunk, parse_ghost_header_with_size, GhostHeader,
    HEADER_V6_BYTES, MAX_ITEM_SIZE, NUM_ITEMS_PER_CHUNK,
};
use qm_rank_ghost::manifest::{
    build_rank_list, parse_manifest, RankEntry, RankSortColumn, MAX_MANIFEST_BYTES,
};
use qm_rank_ghost::manifest_cache::{
    format_manifest_meta, load_manifest_cache, parse_manifest_meta, ManifestCache,
    MAX_MANIFEST_META_BYTES,
};
use qm_rank_ghost::team_metadata::{
    parse_team_metadata, write_team_metadata, TeamEntry, MAX_TEAM_METADATA_BYTES,
};
use qm_rank_ghost::view_timeline::{
    read_view_timeline, write_view_timeline, ViewEvent, ViewMessage, ViewMessageType,
    ViewSwitchState, ViewTimeline, MAX_TIMELINE_BYTES,
};

fn write_error(error: *mut c_char, error_size: usize, message: &str) {
    if error.is_null() || error_size == 0 {
        return;
    }
    let bytes = message.as_bytes();
    let len = bytes.len().min(error_size - 1);
    unsafe {
        ptr::copy_nonoverlapping(bytes.as_ptr(), error as *mut u8, len);
        *error.add(len) = 0;
    }
}

struct ManifestHandle {
    entries: Vec<RankEntry>,
    sha256: Option<[u8; 32]>,
    remote_last_modified: Option<i64>,
}

struct ViewTimelineHandle {
    timeline: ViewTimeline,
}

#[repr(C)]
pub struct QmRankSpan {
    data: *const u8,
    len: usize,
}

#[repr(C)]
pub struct QmRankEntryView {
    map: QmRankSpan,
    time: QmRankSpan,
    demo: QmRankSpan,
    names: QmRankSpan,
    kind: QmRankSpan,
    uuid: QmRankSpan,
    rev: QmRankSpan,
    finishers: *const i32,
    ghosts: *const i32,
    finisher_count: usize,
    ghost_count: usize,
    ts: i64,
    rank: i32,
    cid: i32,
    team: i32,
    flags: u32,
}

fn span(value: &str) -> QmRankSpan {
    QmRankSpan {
        data: value.as_ptr(),
        len: value.len(),
    }
}

fn entry_view(entry: &RankEntry) -> QmRankEntryView {
    QmRankEntryView {
        map: span(&entry.map),
        time: span(&entry.time),
        demo: span(&entry.demo),
        names: span(&entry.names),
        kind: span(&entry.kind),
        uuid: span(&entry.uuid),
        rev: span(&entry.rev),
        finishers: entry.finishers.as_ptr(),
        ghosts: entry.ghosts.as_ptr(),
        finisher_count: entry.finishers.len(),
        ghost_count: entry.ghosts.len(),
        ts: entry.ts,
        rank: entry.rank,
        cid: entry.cid,
        team: entry.team,
        flags: u32::from(entry.has_ghosts) | (u32::from(entry.kept) << 1),
    }
}

fn handle_ref<'a>(handle: *const c_void) -> Option<&'a ManifestHandle> {
    if handle.is_null() {
        None
    } else {
        Some(unsafe { &*(handle as *const ManifestHandle) })
    }
}

/// Returns an owning handle, or null on failure.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_parse(
    data: *const u8,
    data_size: usize,
    error: *mut c_char,
    error_size: usize,
) -> *mut c_void {
    if data.is_null() || data_size == 0 {
        write_error(error, error_size, "manifest data is empty");
        return ptr::null_mut();
    }
    if data_size > MAX_MANIFEST_BYTES {
        write_error(error, error_size, "manifest exceeds the size limit");
        return ptr::null_mut();
    }
    let bytes = slice::from_raw_parts(data, data_size);
    match parse_manifest(bytes) {
        Ok(entries) => Box::into_raw(Box::new(ManifestHandle {
            entries,
            sha256: None,
            remote_last_modified: None,
        })) as *mut c_void,
        Err(err) => {
            write_error(error, error_size, &err.to_string());
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_count(handle: *const c_void) -> usize {
    handle_ref(handle).map_or(0, |manifest| manifest.entries.len())
}

/// Copies pointers to one entry's fields into `out`; valid until the handle is freed.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_entry(
    handle: *const c_void,
    index: usize,
    out: *mut QmRankEntryView,
) -> bool {
    if out.is_null() {
        return false;
    }
    let Some(manifest) = handle_ref(handle) else {
        return false;
    };
    let Some(entry) = manifest.entries.get(index) else {
        return false;
    };
    *out = entry_view(entry);
    true
}

unsafe fn cstr_or_empty<'a>(value: *const c_char) -> &'a str {
    if value.is_null() {
        ""
    } else {
        CStr::from_ptr(value).to_str().unwrap_or("")
    }
}

/// 过滤、排序、截断并回填选中项；结果仍是同一种条目句柄。
#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_build_list(
    handle: *const c_void,
    map: *const c_char,
    query: *const c_char,
    first_rank: i32,
    last_rank: i32,
    sort_column: i32,
    descending: i32,
    display_limit: i32,
    selected_demo: *const c_char,
    selected_index: i32,
    out_selected_index: *mut i32,
) -> *mut c_void {
    let Some(manifest) = handle_ref(handle) else {
        return ptr::null_mut();
    };
    let Some(sort_column) = RankSortColumn::from_i32(sort_column) else {
        return ptr::null_mut();
    };
    let (entries, selected) = build_rank_list(
        &manifest.entries,
        cstr_or_empty(map),
        cstr_or_empty(query),
        first_rank,
        last_rank,
        sort_column,
        descending != 0,
        display_limit,
        cstr_or_empty(selected_demo),
        selected_index,
    );
    if !out_selected_index.is_null() {
        *out_selected_index = selected;
    }
    Box::into_raw(Box::new(ManifestHandle {
        entries,
        sha256: None,
        remote_last_modified: None,
    })) as *mut c_void
}

/// 成功时返回持有条目与摘要的句柄。
#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_cache_load(
    manifest_path: *const c_char,
    meta_path: *const c_char,
    error: *mut c_char,
    error_size: usize,
) -> *mut c_void {
    let result = (|| -> Result<*mut c_void, String> {
        let manifest_path = path_from_cstr(manifest_path, "manifest cache")?;
        let meta_path = path_from_cstr(meta_path, "manifest meta")?;
        let ManifestCache {
            entries,
            sha256,
            remote_last_modified,
        } = load_manifest_cache(Path::new(manifest_path), Path::new(meta_path))
            .map_err(|err| err.to_string())?;
        Ok(Box::into_raw(Box::new(ManifestHandle {
            entries,
            sha256: Some(sha256),
            remote_last_modified,
        })) as *mut c_void)
    })();
    match result {
        Ok(handle) => handle,
        Err(message) => {
            write_error(error, error_size, &message);
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_cache_count(handle: *const c_void) -> usize {
    qm_rank_manifest_count(handle)
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_cache_entry(
    handle: *const c_void,
    index: usize,
    out: *mut QmRankEntryView,
) -> bool {
    qm_rank_manifest_entry(handle, index, out)
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_cache_sha256(
    handle: *const c_void,
    out_sha256: *mut u8,
) -> bool {
    if out_sha256.is_null() {
        return false;
    }
    let Some(cache) = handle_ref(handle) else {
        return false;
    };
    let Some(sha256) = cache.sha256 else {
        return false;
    };
    ptr::copy_nonoverlapping(sha256.as_ptr(), out_sha256, 32);
    true
}

/// 没有可信值时返回 0。
#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_cache_last_modified(handle: *const c_void) -> i64 {
    handle_ref(handle)
        .and_then(|manifest| manifest.remote_last_modified)
        .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_cache_free(handle: *mut c_void) {
    qm_rank_manifest_free(handle);
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_parse_meta(
    data: *const u8,
    data_size: usize,
    out_last_modified: *mut i64,
    out_sha256: *mut u8,
) -> bool {
    if out_last_modified.is_null() || out_sha256.is_null() {
        return false;
    }
    if data_size as u64 > MAX_MANIFEST_META_BYTES {
        return false;
    }
    let bytes = if data_size == 0 {
        &[][..]
    } else if data.is_null() {
        return false;
    } else {
        slice::from_raw_parts(data, data_size)
    };
    let Some(meta) = parse_manifest_meta(bytes) else {
        return false;
    };
    *out_last_modified = meta.last_modified;
    ptr::copy_nonoverlapping(meta.sha256.as_ptr(), out_sha256, 32);
    true
}

/// 包含结尾 NUL。
#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_format_meta(
    last_modified: i64,
    sha256: *const u8,
    out_buffer: *mut c_char,
    out_size: usize,
) -> bool {
    if sha256.is_null() || out_buffer.is_null() || out_size == 0 {
        return false;
    }
    let mut digest = [0u8; 32];
    ptr::copy_nonoverlapping(sha256, digest.as_mut_ptr(), digest.len());
    let Some(text) = format_manifest_meta(last_modified, &digest) else {
        return false;
    };
    let bytes = text.as_bytes();
    if bytes.len() >= out_size {
        return false;
    }
    ptr::copy_nonoverlapping(bytes.as_ptr(), out_buffer as *mut u8, bytes.len());
    *out_buffer.add(bytes.len()) = 0;
    true
}

/// 计数器全局共享，避免并发任务重名。
#[no_mangle]
pub unsafe extern "C" fn qm_rank_download_next_candidate(
    cache_dir: *const c_char,
    out_path: *mut c_char,
    out_size: usize,
) -> bool {
    if cache_dir.is_null() || out_path.is_null() || out_size == 0 {
        return false;
    }
    let Ok(dir) = CStr::from_ptr(cache_dir).to_str() else {
        return false;
    };
    let Some(path) = next_candidate_path(dir, std::process::id()) else {
        return false;
    };
    let bytes = path.as_bytes();
    if bytes.len() >= out_size {
        return false;
    }
    ptr::copy_nonoverlapping(bytes.as_ptr(), out_path as *mut u8, bytes.len());
    *out_path.add(bytes.len()) = 0;
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_download_max_concurrent() -> usize {
    MAX_CONCURRENT_DOWNLOADS
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_manifest_free(handle: *mut c_void) {
    if !handle.is_null() {
        drop(Box::from_raw(handle as *mut ManifestHandle));
    }
}

#[repr(C)]
pub struct QmRankViewEvent {
    rel_tick: i32,
    event_type: i32,
    data: [i32; 3],
}

#[repr(C)]
pub struct QmRankViewSwitchState {
    rel_tick: i32,
    highest_switch_number: i32,
    team: i32,
    status: [u32; 8],
}

#[repr(C)]
pub struct QmRankViewMessage {
    rel_tick: i32,
    message_type: i32,
    data: [i32; 5],
}

fn timeline_handle_ref<'a>(handle: *const c_void) -> Option<&'a ViewTimelineHandle> {
    if handle.is_null() {
        None
    } else {
        Some(unsafe { &*(handle as *const ViewTimelineHandle) })
    }
}

/// Returns an owning handle, or null on failure.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_parse(
    data: *const u8,
    data_size: usize,
) -> *mut c_void {
    if data_size > MAX_TIMELINE_BYTES {
        return ptr::null_mut();
    }
    let bytes = if data_size == 0 {
        &[][..]
    } else if data.is_null() {
        return ptr::null_mut();
    } else {
        slice::from_raw_parts(data, data_size)
    };
    match read_view_timeline(bytes) {
        Ok(timeline) => Box::into_raw(Box::new(ViewTimelineHandle { timeline })) as *mut c_void,
        Err(_) => ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_event_count(handle: *const c_void) -> usize {
    timeline_handle_ref(handle).map_or(0, |timeline| timeline.timeline.events.len())
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_event(
    handle: *const c_void,
    index: usize,
    out: *mut QmRankViewEvent,
) -> bool {
    if out.is_null() {
        return false;
    }
    let Some(handle) = timeline_handle_ref(handle) else {
        return false;
    };
    let Some(event) = handle.timeline.events.get(index) else {
        return false;
    };
    *out = QmRankViewEvent {
        rel_tick: event.rel_tick,
        event_type: event.event_type,
        data: event.data,
    };
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_switch_count(handle: *const c_void) -> usize {
    timeline_handle_ref(handle).map_or(0, |timeline| timeline.timeline.switch_states.len())
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_switch(
    handle: *const c_void,
    index: usize,
    out: *mut QmRankViewSwitchState,
) -> bool {
    if out.is_null() {
        return false;
    }
    let Some(handle) = timeline_handle_ref(handle) else {
        return false;
    };
    let Some(state) = handle.timeline.switch_states.get(index) else {
        return false;
    };
    *out = QmRankViewSwitchState {
        rel_tick: state.rel_tick,
        highest_switch_number: state.highest_switch_number,
        team: state.team,
        status: state.status,
    };
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_message_count(handle: *const c_void) -> usize {
    timeline_handle_ref(handle).map_or(0, |timeline| timeline.timeline.messages.len())
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_message(
    handle: *const c_void,
    index: usize,
    out: *mut QmRankViewMessage,
) -> bool {
    if out.is_null() {
        return false;
    }
    let Some(handle) = timeline_handle_ref(handle) else {
        return false;
    };
    let Some(message) = handle.timeline.messages.get(index) else {
        return false;
    };
    *out = QmRankViewMessage {
        rel_tick: message.rel_tick,
        message_type: message.message_type as i32,
        data: message.data,
    };
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_free(handle: *mut c_void) {
    if !handle.is_null() {
        drop(Box::from_raw(handle as *mut ViewTimelineHandle));
    }
}

/// Returns a newly allocated byte buffer.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_write(
    events: *const QmRankViewEvent,
    event_count: usize,
    switch_states: *const QmRankViewSwitchState,
    switch_count: usize,
    messages: *const QmRankViewMessage,
    message_count: usize,
    out_data: *mut *mut u8,
    out_size: *mut usize,
) -> bool {
    if out_data.is_null() || out_size.is_null() {
        return false;
    }
    *out_data = ptr::null_mut();
    *out_size = 0;
    if (event_count != 0 && events.is_null())
        || (switch_count != 0 && switch_states.is_null())
        || (message_count != 0 && messages.is_null())
    {
        return false;
    }
    let header_bytes = 8usize + 3 * 4;
    let Some(total) = header_bytes
        .checked_add(event_count.saturating_mul(20))
        .and_then(|value| value.checked_add(switch_count.saturating_mul(44)))
        .and_then(|value| value.checked_add(message_count.saturating_mul(28)))
    else {
        return false;
    };
    if total > MAX_TIMELINE_BYTES {
        return false;
    }
    let event_items = if event_count == 0 {
        &[][..]
    } else {
        slice::from_raw_parts(events, event_count)
    };
    let switch_items = if switch_count == 0 {
        &[][..]
    } else {
        slice::from_raw_parts(switch_states, switch_count)
    };
    let message_items = if message_count == 0 {
        &[][..]
    } else {
        slice::from_raw_parts(messages, message_count)
    };
    let timeline = ViewTimeline {
        events: event_items
            .iter()
            .map(|event| ViewEvent {
                rel_tick: event.rel_tick,
                event_type: event.event_type,
                data: event.data,
            })
            .collect(),
        switch_states: switch_items
            .iter()
            .map(|state| ViewSwitchState {
                rel_tick: state.rel_tick,
                highest_switch_number: state.highest_switch_number,
                team: state.team,
                status: state.status,
            })
            .collect(),
        messages: message_items
            .iter()
            .filter_map(|message| {
                let message_type = match message.message_type {
                    0 => Some(ViewMessageType::RaceFinish),
                    1 => Some(ViewMessageType::RaceTime),
                    2 => Some(ViewMessageType::SoundGlobal),
                    3 => Some(ViewMessageType::MapSoundGlobal),
                    _ => None,
                }?;
                Some(ViewMessage {
                    rel_tick: message.rel_tick,
                    message_type,
                    data: message.data,
                })
            })
            .collect(),
    };
    if timeline.messages.len() != message_count {
        return false;
    }
    match write_view_timeline(&timeline) {
        Ok(bytes) => {
            let boxed = bytes.into_boxed_slice();
            let size = boxed.len();
            *out_data = Box::into_raw(boxed) as *mut u8;
            *out_size = size;
            true
        }
        Err(_) => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_view_timeline_free_bytes(data: *mut u8, size: usize) {
    if !data.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(data, size)));
    }
}

/// Unpacks gzip in place when needed.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_demo_validate_or_unpack(
    path: *const c_char,
    error: *mut c_char,
    error_size: usize,
) -> bool {
    let result = (|| -> Result<(), String> {
        if path.is_null() {
            return Err("demo path is null".to_owned());
        }
        let path = CStr::from_ptr(path)
            .to_str()
            .map_err(|_| "demo path is not valid UTF-8".to_owned())?;
        let file_path = Path::new(path);
        let input = read_file_limited(file_path, MAX_UNPACKED_DEMO_BYTES as u64)
            .map_err(|err| err.to_string())?;
        if !is_gzip(&input) {
            validate_demo_timeline(&input).map_err(|err| err.to_string())?;
            return Ok(());
        }
        let unpacked = unpack_demo(&input).map_err(|err| err.to_string())?;
        validate_demo_timeline(&unpacked).map_err(|err| err.to_string())?;
        write_atomic(file_path, &unpacked).map_err(|err| err.to_string())
    })();
    match result {
        Ok(()) => true,
        Err(message) => {
            write_error(error, error_size, &message);
            false
        }
    }
}

const MAX_GHOST_FILE_BYTES: u64 = 512 * 1024 * 1024;
const GHOST_OWNER_CAPACITY: usize = 16;
const GHOST_MAP_CAPACITY: usize = 64;

struct GhostFileHandle {
    file: qm_rank_ghost::ghost::GenericGhostFile,
}

fn ghost_file_handle_ref<'a>(handle: *const c_void) -> Option<&'a GhostFileHandle> {
    if handle.is_null() {
        None
    } else {
        Some(unsafe { &*(handle as *const GhostFileHandle) })
    }
}

fn copy_fixed_c_string<const N: usize>(out: &mut [c_char; N], value: &str) {
    out.fill(0);
    let bytes = value.as_bytes();
    let len = bytes.len().min(N - 1);
    for (dst, src) in out.iter_mut().zip(bytes.iter().take(len)) {
        *dst = *src as c_char;
    }
}

#[repr(C)]
pub struct QmRankGhostFileInfo {
    owner: [c_char; GHOST_OWNER_CAPACITY],
    map: [c_char; GHOST_MAP_CAPACITY],
    num_ticks: i32,
    time: i32,
}

fn ghost_info_from_header(header: &GhostHeader) -> QmRankGhostFileInfo {
    let mut owner = [0 as c_char; GHOST_OWNER_CAPACITY];
    let mut map = [0 as c_char; GHOST_MAP_CAPACITY];
    copy_fixed_c_string(&mut owner, &header.owner);
    copy_fixed_c_string(&mut map, &header.map);
    QmRankGhostFileInfo {
        owner,
        map,
        num_ticks: header.num_ticks,
        time: header.time,
    }
}

fn path_from_cstr<'a>(path: *const c_char, field: &str) -> Result<&'a str, String> {
    if path.is_null() {
        return Err(format!("{field} path is null"));
    }
    unsafe { CStr::from_ptr(path) }
        .to_str()
        .map_err(|_| format!("{field} path is not valid UTF-8"))
}

fn validate_ghost_map(
    header: &GhostHeader,
    map: &str,
    map_sha256: *const u8,
    map_crc: u32,
    strict: bool,
) -> Result<(), String> {
    if map_sha256.is_null() {
        return Err("map sha256 is null".to_owned());
    }
    let mut sha = [0u8; 32];
    unsafe {
        ptr::copy_nonoverlapping(map_sha256, sha.as_mut_ptr(), sha.len());
    }
    if header.matches_map(map, &sha, map_crc, strict) {
        Ok(())
    } else {
        Err(format!(
            "ghost map '{}' does not match active map '{}'",
            header.map, map
        ))
    }
}

/// Fully decodes the file for streaming item reads.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_file_open(
    path: *const c_char,
    map: *const c_char,
    map_sha256: *const u8,
    map_crc: u32,
    strict_map: bool,
    out_info: *mut QmRankGhostFileInfo,
    error: *mut c_char,
    error_size: usize,
) -> *mut c_void {
    let result = (|| -> Result<*mut c_void, String> {
        if out_info.is_null() {
            return Err("ghost info output is null".to_owned());
        }
        let path = path_from_cstr(path, "ghost")?;
        let map = if map.is_null() {
            return Err("map name is null".to_owned());
        } else {
            CStr::from_ptr(map)
                .to_str()
                .map_err(|_| "map name is not valid UTF-8".to_owned())?
        };
        let bytes = read_file_limited(Path::new(path), MAX_GHOST_FILE_BYTES)
            .map_err(|err| format!("failed to read ghost file: {err}"))?;
        let (header, _) = qm_rank_ghost::ghost::parse_ghost_header(&bytes)
            .map_err(|err| format!("invalid ghost header: {err}"))?;
        validate_ghost_map(&header, map, map_sha256, map_crc, strict_map)?;
        let file = decode_ghost_generic(&bytes).map_err(|err| format!("invalid ghost data: {err}"))?;
        *out_info = ghost_info_from_header(&file.header);
        Ok(Box::into_raw(Box::new(GhostFileHandle { file })) as *mut c_void)
    })();
    match result {
        Ok(handle) => handle,
        Err(message) => {
            write_error(error, error_size, &message);
            ptr::null_mut()
        }
    }
}

/// Reads only the header prefix for menu listings.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_read_info(
    path: *const c_char,
    map: *const c_char,
    map_sha256: *const u8,
    map_crc: u32,
    strict_map: bool,
    out_info: *mut QmRankGhostFileInfo,
    error: *mut c_char,
    error_size: usize,
) -> bool {
    let result = (|| -> Result<(), String> {
        if out_info.is_null() {
            return Err("ghost info output is null".to_owned());
        }
        let path = path_from_cstr(path, "ghost")?;
        let map = if map.is_null() {
            return Err("map name is null".to_owned());
        } else {
            CStr::from_ptr(map)
                .to_str()
                .map_err(|_| "map name is not valid UTF-8".to_owned())?
        };
        let mut file =
            File::open(path).map_err(|err| format!("failed to open ghost file: {err}"))?;
        let metadata = file
            .metadata()
            .map_err(|err| format!("failed to stat ghost file: {err}"))?;
        if !metadata.is_file() {
            return Err("ghost path is not a regular file".to_owned());
        }
        let file_size = usize::try_from(metadata.len())
            .map_err(|_| "ghost file is too large".to_owned())?;
        let mut prefix = [0u8; HEADER_V6_BYTES];
        let mut read = 0usize;
        while read < prefix.len() {
            let n = file
                .read(&mut prefix[read..])
                .map_err(|err| format!("failed to read ghost header: {err}"))?;
            if n == 0 {
                break;
            }
            read += n;
        }
        let (header, _) = parse_ghost_header_with_size(&prefix[..read], file_size)
            .map_err(|err| format!("invalid ghost header: {err}"))?;
        validate_ghost_map(&header, map, map_sha256, map_crc, strict_map)?;
        *out_info = ghost_info_from_header(&header);
        Ok(())
    })();
    match result {
        Ok(()) => true,
        Err(message) => {
            write_error(error, error_size, &message);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_file_item_count(handle: *const c_void) -> usize {
    ghost_file_handle_ref(handle).map_or(0, |file| file.file.items.len())
}

/// Data pointer is valid until the handle is freed.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_file_item(
    handle: *const c_void,
    index: usize,
    out_data: *mut *const u8,
    out_size: *mut usize,
    out_type: *mut u32,
) -> bool {
    if out_data.is_null() || out_size.is_null() || out_type.is_null() {
        return false;
    }
    let Some(handle) = ghost_file_handle_ref(handle) else {
        return false;
    };
    let Some(item) = handle.file.items.get(index) else {
        return false;
    };
    if handle.file.invalid_items.get(index).copied().unwrap_or(false) {
        return false;
    }
    *out_data = item.data.as_ptr();
    *out_size = item.data.len();
    *out_type = u32::from(item.item_type);
    true
}

/// Reads only one item's type; unlike `qm_rank_ghost_file_item` this can
/// still report era-incompatible delta items so C++ can return a read error
/// on `ReadData` without aborting `ReadNextType`.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_file_item_type(
    handle: *const c_void,
    index: usize,
    out_type: *mut u32,
) -> bool {
    if out_type.is_null() {
        return false;
    }
    let Some(handle) = ghost_file_handle_ref(handle) else {
        return false;
    };
    let Some(item) = handle.file.items.get(index) else {
        return false;
    };
    *out_type = u32::from(item.item_type);
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_file_free(handle: *mut c_void) {
    if !handle.is_null() {
        drop(Box::from_raw(handle as *mut GhostFileHandle));
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_encode_chunk(
    item_type: u32,
    raw_items: *const u8,
    item_count: usize,
    item_size: usize,
    out_data: *mut *mut u8,
    out_size: *mut usize,
    error: *mut c_char,
    error_size: usize,
) -> bool {
    if !out_data.is_null() {
        *out_data = ptr::null_mut();
    }
    if !out_size.is_null() {
        *out_size = 0;
    }
    let result = (|| -> Result<Vec<u8>, String> {
        if out_data.is_null() || out_size.is_null() {
            return Err("chunk output pointer is null".to_owned());
        }
        if item_count == 0 || raw_items.is_null() {
            return Err("chunk input is empty".to_owned());
        }
        if item_count > NUM_ITEMS_PER_CHUNK {
            return Err("chunk has too many items".to_owned());
        }
        if item_size == 0 || item_size > MAX_ITEM_SIZE || !item_size.is_multiple_of(4) {
            return Err("chunk item size is invalid".to_owned());
        }
        let total = item_count
            .checked_mul(item_size)
            .ok_or_else(|| "chunk size overflow".to_owned())?;
        if total > isize::MAX as usize {
            return Err("chunk size overflow".to_owned());
        }
        let raw = slice::from_raw_parts(raw_items, total);
        encode_ghost_chunk(item_type as u8, raw, item_count, item_size)
            .map_err(|err| format!("failed to encode ghost chunk: {err}"))
    })();
    match result {
        Ok(bytes) => {
            let boxed = bytes.into_boxed_slice();
            *out_size = boxed.len();
            *out_data = Box::into_raw(boxed) as *mut u8;
            true
        }
        Err(message) => {
            write_error(error, error_size, &message);
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_ghost_free_bytes(data: *mut u8, size: usize) {
    if !data.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(data, size)));
    }
}

struct TeamMetadataHandle {
    entries: Vec<TeamEntry>,
}

fn team_metadata_handle_ref<'a>(handle: *const c_void) -> Option<&'a TeamMetadataHandle> {
    if handle.is_null() {
        None
    } else {
        Some(unsafe { &*(handle as *const TeamMetadataHandle) })
    }
}

/// `QMGTEAM 1` sidecar; returns an owning handle.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_team_metadata_parse(
    data: *const u8,
    data_size: usize,
    error: *mut c_char,
    error_size: usize,
) -> *mut c_void {
    let bytes = if data_size == 0 {
        &[][..]
    } else if data.is_null() {
        write_error(error, error_size, "team metadata data is null");
        return ptr::null_mut();
    } else if data_size > MAX_TEAM_METADATA_BYTES {
        write_error(error, error_size, "team metadata is too large");
        return ptr::null_mut();
    } else {
        slice::from_raw_parts(data, data_size)
    };
    match parse_team_metadata(bytes) {
        Ok(entries) => Box::into_raw(Box::new(TeamMetadataHandle { entries })) as *mut c_void,
        Err(err) => {
            write_error(error, error_size, &err.to_string());
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_team_metadata_count(handle: *const c_void) -> usize {
    team_metadata_handle_ref(handle).map_or(0, |metadata| metadata.entries.len())
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_team_metadata_entry(
    handle: *const c_void,
    index: usize,
    out_filename: *mut QmRankSpan,
    out_team: *mut i32,
) -> bool {
    if out_filename.is_null() || out_team.is_null() {
        return false;
    }
    let Some(handle) = team_metadata_handle_ref(handle) else {
        return false;
    };
    let Some(entry) = handle.entries.get(index) else {
        return false;
    };
    *out_filename = QmRankSpan {
        data: entry.filename.as_ptr(),
        len: entry.filename.len(),
    };
    *out_team = entry.team;
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_team_metadata_free(handle: *mut c_void) {
    if !handle.is_null() {
        drop(Box::from_raw(handle as *mut TeamMetadataHandle));
    }
}

#[repr(C)]
pub struct QmRankTeamEntryView {
    filename: *const u8,
    filename_len: usize,
    team: i32,
}

/// Returns a newly allocated byte buffer.
#[no_mangle]
pub unsafe extern "C" fn qm_rank_team_metadata_write(
    entries: *const QmRankTeamEntryView,
    count: usize,
    out_data: *mut *mut u8,
    out_size: *mut usize,
) -> bool {
    if out_data.is_null() || out_size.is_null() {
        return false;
    }
    *out_data = ptr::null_mut();
    *out_size = 0;
    if count != 0 && entries.is_null() {
        return false;
    }
    if count > isize::MAX as usize / std::mem::size_of::<QmRankTeamEntryView>() {
        return false;
    }
    let mut parsed = Vec::new();
    if parsed.try_reserve(count).is_err() {
        return false;
    }
    if count != 0 {
        let views = slice::from_raw_parts(entries, count);
        for view in views {
            let filename = if view.filename_len == 0 {
                "".to_owned()
            } else if view.filename.is_null() || view.filename_len > MAX_TEAM_METADATA_BYTES {
                return false;
            } else {
                match std::str::from_utf8(slice::from_raw_parts(
                    view.filename,
                    view.filename_len,
                )) {
                    Ok(value) => value.to_owned(),
                    Err(_) => return false,
                }
            };
            parsed.push(TeamEntry {
                filename,
                team: view.team,
            });
        }
    }
    let bytes = write_team_metadata(&parsed);
    let boxed = bytes.into_boxed_slice();
    *out_size = boxed.len();
    *out_data = Box::into_raw(boxed) as *mut u8;
    true
}

#[no_mangle]
pub unsafe extern "C" fn qm_rank_team_metadata_free_bytes(data: *mut u8, size: usize) {
    if !data.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(data, size)));
    }
}
