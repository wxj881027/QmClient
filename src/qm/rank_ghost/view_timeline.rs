//! Binary `.qmevt` view timeline codec.
//!
//! Layout matches `rank_view_timeline.h`:
//! `QMGHEVT3` + event section + switch section + message section, all integers
//! in little-endian byte order with native 32-bit `int` sizes.

use std::fmt;

/// Current file magic.
pub const VIEW_TIMELINE_MAGIC: &[u8; 8] = b"QMGHEVT3";
/// Legacy magic without the recorded team field.
pub const LEGACY_VIEW_TIMELINE_MAGIC: &[u8; 8] = b"QMGHEVT2";
/// Maximum file size accepted by the C++ reader/writer.
pub const MAX_TIMELINE_BYTES: usize = 128 * 1024 * 1024;
/// `MAX_CLIENTS` in the game protocol.
pub const MAX_CLIENTS: i32 = 128;
/// `NUM_DDRACE_TEAMS` (flock 0, super 128, exclusive upper bound 129).
pub const NUM_DDRACE_TEAMS: i32 = MAX_CLIENTS + 1;

const RECORD_EVENT_BYTES: usize = 5 * 4;
const RECORD_SWITCH_V2_BYTES: usize = (2 + 8) * 4;
const RECORD_SWITCH_V3_BYTES: usize = (3 + 8) * 4;
const RECORD_MESSAGE_BYTES: usize = 7 * 4;

/// Event type ids used by `ValidViewEvent` in C++.
pub mod view_event_type {
    /// Common protocol event: hammer hit.
    pub const HAMMERHIT: i32 = 16;
    /// Common protocol event: explosion.
    pub const EXPLOSION: i32 = 14;
    /// Game event extension: birthday.
    pub const BIRTHDAY: i32 = 65595;
    /// Game event extension: finish.
    pub const FINISH: i32 = 65596;
    /// Common protocol event: spawn.
    pub const SPAWN: i32 = 15;
    /// Common protocol event: damage indicator.
    pub const DAMAGEIND: i32 = 20;
    /// Common protocol event: death.
    pub const DEATH: i32 = 17;
    /// Common protocol event: world sound.
    pub const SOUNDWORLD: i32 = 19;
    /// Game event extension: map sound.
    pub const MAPSOUNDWORLD: i32 = 65602;
}

/// Errors returned by timeline decoding/encoding.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TimelineError {
    /// Input exceeds [`MAX_TIMELINE_BYTES`].
    TooLarge,
    /// File is shorter than the magic.
    TruncatedMagic,
    /// Magic is neither `QMGHEVT3` nor `QMGHEVT2`.
    InvalidMagic,
    /// Section data ended unexpectedly.
    Truncated,
    /// Record count cannot fit in the remaining file or memory limit.
    InvalidCount,
    /// Record has a negative or decreasing relative tick.
    InvalidTickOrder,
    /// Event type or event data is invalid.
    InvalidEvent,
    /// Switch state number or team is invalid.
    InvalidSwitchState,
    /// Message type or message data is invalid.
    InvalidMessage,
    /// Extra bytes remain after all three sections.
    TrailingBytes,
    /// Only produced by `write_view_timeline` when caller data is invalid.
    InvalidRecordData,
}

impl fmt::Display for TimelineError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::TooLarge => "timeline exceeds the size limit",
            Self::TruncatedMagic => "timeline magic is truncated",
            Self::InvalidMagic => "timeline magic is invalid",
            Self::Truncated => "timeline data is truncated",
            Self::InvalidCount => "timeline section count is invalid",
            Self::InvalidTickOrder => "timeline ticks are negative or not sorted",
            Self::InvalidEvent => "timeline event is invalid",
            Self::InvalidSwitchState => "timeline switch state is invalid",
            Self::InvalidMessage => "timeline message is invalid",
            Self::TrailingBytes => "timeline has trailing bytes",
            Self::InvalidRecordData => "timeline cannot be encoded",
        })
    }
}

impl std::error::Error for TimelineError {}

/// One recorded network event.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ViewEvent {
    /// Relative tick from timeline start.
    pub rel_tick: i32,
    /// Event type id (`NETEVENTTYPE_*`).
    pub event_type: i32,
    /// Event payload words.
    pub data: [i32; 3],
}

/// One recorded switch-state snapshot.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ViewSwitchState {
    /// Relative tick from timeline start.
    pub rel_tick: i32,
    /// Highest switch number, 0..=255.
    pub highest_switch_number: i32,
    /// Recorded team, or `-1` for legacy v2 files.
    pub team: i32,
    /// Switch status bitset.
    pub status: [u32; 8],
}

/// Message payload kind.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum ViewMessageType {
    /// Race finish message.
    RaceFinish = 0,
    /// Race time message.
    RaceTime = 1,
    /// Global sound message.
    SoundGlobal = 2,
    /// Map global sound message.
    MapSoundGlobal = 3,
}

impl ViewMessageType {
    fn from_i32(value: i32) -> Option<Self> {
        match value {
            0 => Some(Self::RaceFinish),
            1 => Some(Self::RaceTime),
            2 => Some(Self::SoundGlobal),
            3 => Some(Self::MapSoundGlobal),
            _ => None,
        }
    }
}

/// One recorded message.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ViewMessage {
    /// Relative tick from timeline start.
    pub rel_tick: i32,
    /// Message kind.
    pub message_type: ViewMessageType,
    /// Message payload words.
    pub data: [i32; 5],
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct ViewTimeline {
    pub events: Vec<ViewEvent>,
    pub switch_states: Vec<ViewSwitchState>,
    pub messages: Vec<ViewMessage>,
}

fn valid_event(event: &ViewEvent) -> bool {
    match event.event_type {
        view_event_type::HAMMERHIT
        | view_event_type::EXPLOSION
        | view_event_type::BIRTHDAY
        | view_event_type::FINISH
        | view_event_type::SPAWN
        | view_event_type::DAMAGEIND => true,
        view_event_type::DEATH => event.data[2] >= 0 && event.data[2] < MAX_CLIENTS,
        view_event_type::SOUNDWORLD | view_event_type::MAPSOUNDWORLD => event.data[2] >= 0,
        _ => false,
    }
}

fn valid_switch(state: &ViewSwitchState) -> bool {
    (0..256).contains(&state.highest_switch_number)
        && state.team >= -1
        && state.team < NUM_DDRACE_TEAMS
}

fn valid_message(message: &ViewMessage) -> bool {
    match message.message_type {
        ViewMessageType::RaceFinish => message.data[0] >= 0 && message.data[0] < MAX_CLIENTS,
        ViewMessageType::RaceTime => true,
        ViewMessageType::SoundGlobal | ViewMessageType::MapSoundGlobal => message.data[0] >= 0,
    }
}

struct Reader<'a> {
    data: &'a [u8],
    offset: usize,
}

impl<'a> Reader<'a> {
    fn new(data: &'a [u8]) -> Self {
        Self { data, offset: 0 }
    }

    fn remaining(&self) -> usize {
        self.data.len() - self.offset
    }

    fn read_exact(&mut self, len: usize) -> Result<&'a [u8], TimelineError> {
        if len > self.remaining() {
            return Err(TimelineError::Truncated);
        }
        let slice = &self.data[self.offset..self.offset + len];
        self.offset += len;
        Ok(slice)
    }

    fn read_i32(&mut self) -> Result<i32, TimelineError> {
        let bytes = self.read_exact(4)?;
        Ok(i32::from_le_bytes(bytes.try_into().expect("four bytes")))
    }

    fn read_u32(&mut self) -> Result<u32, TimelineError> {
        let bytes = self.read_exact(4)?;
        Ok(u32::from_le_bytes(bytes.try_into().expect("four bytes")))
    }

    fn read_array_i32<const N: usize>(&mut self) -> Result<[i32; N], TimelineError> {
        let mut out = [0; N];
        for item in &mut out {
            *item = self.read_i32()?;
        }
        Ok(out)
    }

    fn read_array_u32<const N: usize>(&mut self) -> Result<[u32; N], TimelineError> {
        let mut out = [0; N];
        for item in &mut out {
            *item = self.read_u32()?;
        }
        Ok(out)
    }
}

pub fn read_view_timeline(data: &[u8]) -> Result<ViewTimeline, TimelineError> {
    if data.len() > MAX_TIMELINE_BYTES {
        return Err(TimelineError::TooLarge);
    }
    let mut reader = Reader::new(data);
    let magic = reader
        .read_exact(8)
        .map_err(|_| TimelineError::TruncatedMagic)?;
    let legacy_v2 = if magic == LEGACY_VIEW_TIMELINE_MAGIC {
        true
    } else if magic == VIEW_TIMELINE_MAGIC {
        false
    } else {
        return Err(TimelineError::InvalidMagic);
    };

    let mut memory_remaining = MAX_TIMELINE_BYTES;
    let mut output = ViewTimeline::default();

    // Events.
    let count = reader.read_u32()? as usize;
    if count > reader.remaining() / RECORD_EVENT_BYTES
        || count > memory_remaining / std::mem::size_of::<ViewEvent>()
    {
        return Err(TimelineError::InvalidCount);
    }
    memory_remaining -= count * std::mem::size_of::<ViewEvent>();
    output.events.reserve(count);
    let mut previous_tick = -1;
    for _ in 0..count {
        let event = ViewEvent {
            rel_tick: reader.read_i32()?,
            event_type: reader.read_i32()?,
            data: reader.read_array_i32()?,
        };
        if event.rel_tick < 0 || event.rel_tick < previous_tick || !valid_event(&event) {
            return Err(if event.rel_tick < 0 || event.rel_tick < previous_tick {
                TimelineError::InvalidTickOrder
            } else {
                TimelineError::InvalidEvent
            });
        }
        previous_tick = event.rel_tick;
        output.events.push(event);
    }

    // Switch states.
    let switch_bytes = if legacy_v2 {
        RECORD_SWITCH_V2_BYTES
    } else {
        RECORD_SWITCH_V3_BYTES
    };
    let count = reader.read_u32()? as usize;
    if count > reader.remaining() / switch_bytes
        || count > memory_remaining / std::mem::size_of::<ViewSwitchState>()
    {
        return Err(TimelineError::InvalidCount);
    }
    memory_remaining -= count * std::mem::size_of::<ViewSwitchState>();
    output.switch_states.reserve(count);
    let mut previous_tick = -1;
    for _ in 0..count {
        let rel_tick = reader.read_i32()?;
        let highest_switch_number = reader.read_i32()?;
        let team = if legacy_v2 { -1 } else { reader.read_i32()? };
        let status = reader.read_array_u32()?;
        let state = ViewSwitchState {
            rel_tick,
            highest_switch_number,
            team,
            status,
        };
        if state.rel_tick < 0 || state.rel_tick < previous_tick {
            return Err(TimelineError::InvalidTickOrder);
        }
        if !valid_switch(&state) {
            return Err(TimelineError::InvalidSwitchState);
        }
        previous_tick = state.rel_tick;
        output.switch_states.push(state);
    }

    // Messages.
    let count = reader.read_u32()? as usize;
    if count > reader.remaining() / RECORD_MESSAGE_BYTES
        || count > memory_remaining / std::mem::size_of::<ViewMessage>()
    {
        return Err(TimelineError::InvalidCount);
    }
    output.messages.reserve(count);
    let mut previous_tick = -1;
    for _ in 0..count {
        let rel_tick = reader.read_i32()?;
        let type_id = reader.read_i32()?;
        let data = reader.read_array_i32()?;
        let Some(message_type) = ViewMessageType::from_i32(type_id) else {
            return Err(TimelineError::InvalidMessage);
        };
        let message = ViewMessage {
            rel_tick,
            message_type,
            data,
        };
        if message.rel_tick < 0 || message.rel_tick < previous_tick {
            return Err(TimelineError::InvalidTickOrder);
        }
        if !valid_message(&message) {
            return Err(TimelineError::InvalidMessage);
        }
        previous_tick = message.rel_tick;
        output.messages.push(message);
    }

    if reader.remaining() != 0 {
        return Err(TimelineError::TrailingBytes);
    }
    Ok(output)
}

/// Encode a `.qmevt` file in current `QMGHEVT3` format.
///
/// Unlike the C++ writer, this validates record ranges before writing so a
/// corrupt timeline can never be published to the cache.
pub fn write_view_timeline(timeline: &ViewTimeline) -> Result<Vec<u8>, TimelineError> {
    validate_timeline_for_write(timeline)?;
    let mut total = VIEW_TIMELINE_MAGIC.len() + 3 * 4;
    for event in &timeline.events {
        validate_event_for_write(event)?;
        total = total
            .checked_add(RECORD_EVENT_BYTES)
            .ok_or(TimelineError::InvalidRecordData)?;
    }
    for state in &timeline.switch_states {
        validate_switch_for_write(state)?;
        total = total
            .checked_add(RECORD_SWITCH_V3_BYTES)
            .ok_or(TimelineError::InvalidRecordData)?;
    }
    for message in &timeline.messages {
        validate_message_for_write(message)?;
        total = total
            .checked_add(RECORD_MESSAGE_BYTES)
            .ok_or(TimelineError::InvalidRecordData)?;
    }
    if total > MAX_TIMELINE_BYTES
        || timeline.events.len() > u32::MAX as usize
        || timeline.switch_states.len() > u32::MAX as usize
        || timeline.messages.len() > u32::MAX as usize
    {
        return Err(TimelineError::TooLarge);
    }

    let mut output = Vec::with_capacity(total);
    output.extend_from_slice(VIEW_TIMELINE_MAGIC);
    output.extend_from_slice(&(timeline.events.len() as u32).to_le_bytes());
    for event in &timeline.events {
        output.extend_from_slice(&event.rel_tick.to_le_bytes());
        output.extend_from_slice(&event.event_type.to_le_bytes());
        for word in event.data {
            output.extend_from_slice(&word.to_le_bytes());
        }
    }
    output.extend_from_slice(&(timeline.switch_states.len() as u32).to_le_bytes());
    for state in &timeline.switch_states {
        output.extend_from_slice(&state.rel_tick.to_le_bytes());
        output.extend_from_slice(&state.highest_switch_number.to_le_bytes());
        output.extend_from_slice(&state.team.to_le_bytes());
        for word in state.status {
            output.extend_from_slice(&word.to_le_bytes());
        }
    }
    output.extend_from_slice(&(timeline.messages.len() as u32).to_le_bytes());
    for message in &timeline.messages {
        output.extend_from_slice(&message.rel_tick.to_le_bytes());
        output.extend_from_slice(&(message.message_type as i32).to_le_bytes());
        for word in message.data {
            output.extend_from_slice(&word.to_le_bytes());
        }
    }
    Ok(output)
}

fn validate_tick_order(previous: &mut i32, tick: i32) -> Result<(), TimelineError> {
    if tick < 0 || tick < *previous {
        return Err(TimelineError::InvalidTickOrder);
    }
    *previous = tick;
    Ok(())
}

fn validate_event_for_write(event: &ViewEvent) -> Result<(), TimelineError> {
    if !valid_event(event) {
        return Err(TimelineError::InvalidRecordData);
    }
    Ok(())
}

fn validate_switch_for_write(state: &ViewSwitchState) -> Result<(), TimelineError> {
    if !valid_switch(state) {
        return Err(TimelineError::InvalidRecordData);
    }
    Ok(())
}

fn validate_message_for_write(message: &ViewMessage) -> Result<(), TimelineError> {
    if !valid_message(message) {
        return Err(TimelineError::InvalidRecordData);
    }
    Ok(())
}

// Apply ordering validation after per-record checks so write rejects corrupt
// timelines consistently with read.
pub(crate) fn validate_timeline_for_write(timeline: &ViewTimeline) -> Result<(), TimelineError> {
    let mut previous = -1;
    for event in &timeline.events {
        validate_tick_order(&mut previous, event.rel_tick)?;
        validate_event_for_write(event)?;
    }
    let mut previous = -1;
    for state in &timeline.switch_states {
        validate_tick_order(&mut previous, state.rel_tick)?;
        validate_switch_for_write(state)?;
    }
    let mut previous = -1;
    for message in &timeline.messages {
        validate_tick_order(&mut previous, message.rel_tick)?;
        validate_message_for_write(message)?;
    }
    Ok(())
}

/// Whether an event is close enough to the playback head to dispatch.
pub fn view_event_fresh(event_tick: i32, current_tick: i32, max_lag_ticks: i32) -> bool {
    if event_tick > current_tick {
        return false;
    }
    event_tick >= current_tick - max_lag_ticks.max(1)
}

/// Resolve recorded/fixed switch team, falling back to the viewer team.
pub fn resolve_view_switch_team(recorded_team: i32, fallback_team: i32) -> i32 {
    if (0..NUM_DDRACE_TEAMS).contains(&recorded_team) {
        recorded_team
    } else {
        fallback_team.clamp(0, NUM_DDRACE_TEAMS - 1)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn packet(events: &[[i32; 5]], switches: &[Vec<i32>], messages: &[[i32; 7]]) -> Vec<u8> {
        let mut out = Vec::new();
        out.extend_from_slice(b"QMGHEVT3");
        out.extend_from_slice(&(events.len() as u32).to_le_bytes());
        for event in events {
            for word in event {
                out.extend_from_slice(&word.to_le_bytes());
            }
        }
        out.extend_from_slice(&(switches.len() as u32).to_le_bytes());
        for switch in switches {
            for word in switch {
                out.extend_from_slice(&word.to_le_bytes());
            }
        }
        out.extend_from_slice(&(messages.len() as u32).to_le_bytes());
        for message in messages {
            for word in message {
                out.extend_from_slice(&word.to_le_bytes());
            }
        }
        out
    }

    fn valid_timeline() -> ViewTimeline {
        ViewTimeline {
            events: vec![
                ViewEvent {
                    rel_tick: 0,
                    event_type: view_event_type::SPAWN,
                    data: [1, 2, 3],
                },
                ViewEvent {
                    rel_tick: 10,
                    event_type: view_event_type::DEATH,
                    data: [0, 0, 5],
                },
                ViewEvent {
                    rel_tick: 10,
                    event_type: view_event_type::MAPSOUNDWORLD,
                    data: [0, 0, 7],
                },
            ],
            switch_states: vec![ViewSwitchState {
                rel_tick: 2,
                highest_switch_number: 255,
                team: 128,
                status: [0xdead_beef, 1, 2, 3, 4, 5, 6, u32::MAX],
            }],
            messages: vec![
                ViewMessage {
                    rel_tick: 3,
                    message_type: ViewMessageType::RaceFinish,
                    data: [127, 1, 2, 3, 4],
                },
                ViewMessage {
                    rel_tick: 4,
                    message_type: ViewMessageType::RaceTime,
                    data: [-5, 1, 2, 3, 4],
                },
                ViewMessage {
                    rel_tick: 5,
                    message_type: ViewMessageType::SoundGlobal,
                    data: [0, 1, 2, 3, 4],
                },
            ],
        }
    }

    #[test]
    fn round_trip_preserves_all_sections_and_exact_layout() {
        let timeline = valid_timeline();
        let bytes = write_view_timeline(&timeline).unwrap();
        assert_eq!(&bytes[..8], VIEW_TIMELINE_MAGIC);
        assert_eq!(u32::from_le_bytes(bytes[8..12].try_into().unwrap()), 3);
        assert_eq!(decode(&bytes), timeline);

        let empty = ViewTimeline::default();
        let bytes = write_view_timeline(&empty).unwrap();
        assert_eq!(
            bytes,
            vec![
                b'Q', b'M', b'G', b'H', b'E', b'V', b'T', b'3', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
            ]
        );
    }

    fn decode(bytes: &[u8]) -> ViewTimeline {
        read_view_timeline(bytes).unwrap()
    }

    #[test]
    fn reads_legacy_v2_switch_records_without_team() {
        let bytes = packet(
            &[],
            &[{
                let mut record = vec![4, 255, 1, 0, 0, 0, 0, 0, 0, 0];
                record.drain(2..2);
                record
            }],
            &[],
        );
        let mut legacy = bytes;
        legacy[..8].copy_from_slice(b"QMGHEVT2");
        let timeline = decode(&legacy);
        assert_eq!(timeline.switch_states.len(), 1);
        assert_eq!(timeline.switch_states[0].rel_tick, 4);
        assert_eq!(timeline.switch_states[0].highest_switch_number, 255);
        assert_eq!(timeline.switch_states[0].team, -1);
    }

    #[test]
    fn rejects_every_truncation_point() {
        let bytes = write_view_timeline(&valid_timeline()).unwrap();
        for end in 0..bytes.len() {
            assert!(read_view_timeline(&bytes[..end]).is_err(), "end={end}");
        }
        assert!(read_view_timeline(&bytes).is_ok());
    }

    #[test]
    fn rejects_invalid_magic_and_trailing_bytes() {
        let mut bytes = write_view_timeline(&ViewTimeline::default()).unwrap();
        assert_eq!(
            read_view_timeline(&bytes[..7]),
            Err(TimelineError::TruncatedMagic)
        );
        bytes[0] = b'X';
        assert_eq!(read_view_timeline(&bytes), Err(TimelineError::InvalidMagic));
        let mut bytes = write_view_timeline(&ViewTimeline::default()).unwrap();
        bytes.push(0);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::TrailingBytes)
        );
    }

    #[test]
    fn rejects_oversized_input_and_corrupt_counts() {
        let data = vec![0; MAX_TIMELINE_BYTES + 1];
        assert_eq!(read_view_timeline(&data), Err(TimelineError::TooLarge));

        let mut bytes = Vec::new();
        bytes.extend_from_slice(b"QMGHEVT3");
        bytes.extend_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(read_view_timeline(&bytes), Err(TimelineError::InvalidCount));

        let mut bytes = packet(&[[0, view_event_type::SPAWN, 0, 0, 0]], &[], &[]);
        bytes.truncate(bytes.len() - 1);
        assert_eq!(read_view_timeline(&bytes), Err(TimelineError::Truncated));
    }

    #[test]
    fn rejects_invalid_event_types_and_ranges() {
        for event in [
            [0, 9999, 0, 0, 0],
            [0, view_event_type::DEATH, 0, 0, 128],
            [0, view_event_type::SOUNDWORLD, 0, 0, -1],
        ] {
            let bytes = packet(&[event], &[], &[]);
            assert_eq!(read_view_timeline(&bytes), Err(TimelineError::InvalidEvent));
        }
        let okay = packet(&[[0, view_event_type::DEATH, 0, 0, 127]], &[], &[]);
        assert!(read_view_timeline(&okay).is_ok());
    }

    #[test]
    fn rejects_unordered_or_negative_ticks() {
        let bytes = packet(
            &[
                [5, view_event_type::SPAWN, 0, 0, 0],
                [4, view_event_type::SPAWN, 0, 0, 0],
            ],
            &[],
            &[],
        );
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidTickOrder)
        );
        let bytes = packet(&[[-1, view_event_type::SPAWN, 0, 0, 0]], &[], &[]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidTickOrder)
        );
    }

    #[test]
    fn validates_switch_fields_and_legacy_team_fallback() {
        let mut state = vec![0, 0, -1];
        state.extend([0; 8]);
        let bytes = packet(&[], &[state], &[]);
        assert!(read_view_timeline(&bytes).is_ok());

        let mut bad = vec![0, 256, 0];
        bad.extend([0; 8]);
        let bytes = packet(&[], &[bad], &[]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidSwitchState)
        );

        let mut bad = vec![0, 0, 129];
        bad.extend([0; 8]);
        let bytes = packet(&[], &[bad], &[]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidSwitchState)
        );
    }

    #[test]
    fn validates_message_types_and_values() {
        let good = packet(&[], &[], &[[0, 0, 127, 0, 0, 0, 0]]);
        assert!(read_view_timeline(&good).is_ok());
        let bad_type = packet(&[], &[], &[[0, 4, 0, 0, 0, 0, 0]]);
        assert_eq!(
            read_view_timeline(&bad_type),
            Err(TimelineError::InvalidMessage)
        );
        let bad_finish = packet(&[], &[], &[[0, 0, 128, 0, 0, 0, 0]]);
        assert_eq!(
            read_view_timeline(&bad_finish),
            Err(TimelineError::InvalidMessage)
        );
        let bad_sound = packet(&[], &[], &[[0, 2, -1, 0, 0, 0, 0]]);
        assert_eq!(
            read_view_timeline(&bad_sound),
            Err(TimelineError::InvalidMessage)
        );
        let race_time = packet(&[], &[], &[[0, 1, -999, 0, 0, 0, 0]]);
        assert!(read_view_timeline(&race_time).is_ok());
    }

    #[test]
    fn write_rejects_invalid_records_and_overflowing_counts() {
        let mut timeline = ViewTimeline::default();
        timeline.events.push(ViewEvent {
            rel_tick: 0,
            event_type: 999,
            data: [0; 3],
        });
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidRecordData)
        );

        let mut timeline = ViewTimeline::default();
        timeline.switch_states.push(ViewSwitchState {
            rel_tick: 0,
            highest_switch_number: 256,
            team: 0,
            status: [0; 8],
        });
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidRecordData)
        );

        let mut timeline = ViewTimeline::default();
        timeline.messages.push(ViewMessage {
            rel_tick: 0,
            message_type: ViewMessageType::RaceFinish,
            data: [128, 0, 0, 0, 0],
        });
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidRecordData)
        );
    }

    #[test]
    fn writes_known_v3_record_layout_byte_for_byte() {
        let timeline = ViewTimeline {
            events: vec![ViewEvent {
                rel_tick: 1,
                event_type: view_event_type::SPAWN,
                data: [1, 2, 3],
            }],
            switch_states: vec![],
            messages: vec![],
        };
        let bytes = write_view_timeline(&timeline).unwrap();
        let expected = [
            b'Q', b'M', b'G', b'H', b'E', b'V', b'T', b'3', 1, 0, 0, 0, // event count
            1, 0, 0, 0, // rel_tick
            15, 0, 0, 0, // SPAWN type id
            1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, // data
            0, 0, 0, 0, // switch count
            0, 0, 0, 0, // message count
        ];
        assert_eq!(bytes, expected);
    }

    #[test]
    fn helpers_match_cpp_semantics() {
        assert!(view_event_fresh(100, 100, 3));
        assert!(view_event_fresh(98, 100, 3));
        assert!(!view_event_fresh(96, 100, 3));
        assert!(!view_event_fresh(101, 100, 3));
        assert_eq!(resolve_view_switch_team(-1, 200), 128);
        assert_eq!(resolve_view_switch_team(64, 200), 64);
        assert_eq!(resolve_view_switch_team(128, 200), 128);
        assert_eq!(resolve_view_switch_team(129, -5), 0);
    }

    #[test]
    fn empty_short_and_unknown_version_headers_are_rejected() {
        assert_eq!(read_view_timeline(b""), Err(TimelineError::TruncatedMagic));
        assert_eq!(
            read_view_timeline(b"QMGHEVT"),
            Err(TimelineError::TruncatedMagic)
        );
        assert_eq!(
            read_view_timeline(b"QMGHEVT1"),
            Err(TimelineError::InvalidMagic)
        );
        // 只有 8 字节 magic 时三个段的计数都缺失，属于数据截断。
        assert_eq!(
            read_view_timeline(VIEW_TIMELINE_MAGIC),
            Err(TimelineError::Truncated)
        );
    }

    #[test]
    fn rejects_section_count_overflow_and_version_layout_mismatch() {
        let mut switches = Vec::new();
        switches.extend_from_slice(VIEW_TIMELINE_MAGIC);
        switches.extend_from_slice(&0u32.to_le_bytes());
        switches.extend_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(
            read_view_timeline(&switches),
            Err(TimelineError::InvalidCount)
        );

        let mut messages = Vec::new();
        messages.extend_from_slice(VIEW_TIMELINE_MAGIC);
        messages.extend_from_slice(&0u32.to_le_bytes());
        messages.extend_from_slice(&0u32.to_le_bytes());
        messages.extend_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(
            read_view_timeline(&messages),
            Err(TimelineError::InvalidCount)
        );

        // 把带 team 字段的 v3 开关记录标成旧 v2：记录长度不同，不能静默误读。
        let mut mixed = packet(
            &[],
            &[vec![0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1]],
            &[],
        );
        mixed[..8].copy_from_slice(LEGACY_VIEW_TIMELINE_MAGIC);
        assert!(read_view_timeline(&mixed).is_err());
    }

    #[test]
    fn validates_all_event_and_message_boundaries() {
        for event in [
            [0, view_event_type::SPAWN, -1, -2, -3],
            [0, view_event_type::HAMMERHIT, -1, 0, 1],
            [0, view_event_type::EXPLOSION, i32::MIN, i32::MAX, -1],
            [0, view_event_type::BIRTHDAY, -1, -1, -1],
            [0, view_event_type::FINISH, -1, -1, -1],
            [0, view_event_type::DAMAGEIND, -1, -1, -1],
            [0, view_event_type::SOUNDWORLD, 0, 0, 0],
            [0, view_event_type::MAPSOUNDWORLD, 0, 0, i32::MAX],
            [0, view_event_type::DEATH, 0, 0, 0],
            [0, view_event_type::DEATH, 0, 0, MAX_CLIENTS - 1],
        ] {
            let bytes = packet(&[event], &[], &[]);
            assert!(read_view_timeline(&bytes).is_ok(), "event={event:?}");
        }
        for event in [
            [0, -1, 0, 0, 0],
            [0, 0, 0, 0, 0],
            [0, 13, 0, 0, 0],
            [0, 21, 0, 0, 0],
            [0, 65594, 0, 0, 0],
            [0, 65597, 0, 0, 0],
            [0, view_event_type::DEATH, 0, 0, -1],
            [0, view_event_type::DEATH, 0, 0, MAX_CLIENTS],
            [0, view_event_type::SOUNDWORLD, 0, 0, -1],
            [0, view_event_type::MAPSOUNDWORLD, 0, 0, -1],
        ] {
            let bytes = packet(&[event], &[], &[]);
            assert_eq!(
                read_view_timeline(&bytes),
                Err(TimelineError::InvalidEvent),
                "event={event:?}"
            );
        }

        for message in [
            [0, 0, 0, 0, 0, 0, 0],
            [0, 0, MAX_CLIENTS - 1, 0, 0, 0, 0],
            [0, 1, i32::MIN, 0, 0, 0, 0],
            [0, 2, 0, 0, 0, 0, 0],
            [0, 3, 0, 0, 0, 0, 0],
        ] {
            let bytes = packet(&[], &[], &[message]);
            assert!(read_view_timeline(&bytes).is_ok(), "message={message:?}");
        }
        for message in [
            [0, -1, 0, 0, 0, 0, 0],
            [0, 4, 0, 0, 0, 0, 0],
            [0, 0, -1, 0, 0, 0, 0],
            [0, 0, MAX_CLIENTS, 0, 0, 0, 0],
            [0, 2, -1, 0, 0, 0, 0],
            [0, 3, -1, 0, 0, 0, 0],
        ] {
            let bytes = packet(&[], &[], &[message]);
            assert_eq!(
                read_view_timeline(&bytes),
                Err(TimelineError::InvalidMessage),
                "message={message:?}"
            );
        }
    }

    #[test]
    fn validates_switch_boundaries_and_per_section_tick_order() {
        for state in [
            vec![0, 0, -1],
            vec![0, 255, 0],
            vec![0, 255, NUM_DDRACE_TEAMS - 1],
        ] {
            let mut record = state;
            record.extend([0; 8]);
            let bytes = packet(&[], &[record], &[]);
            assert!(read_view_timeline(&bytes).is_ok());
        }
        for state in [
            vec![0, -1, 0],
            vec![0, 256, 0],
            vec![0, 0, -2],
            vec![0, 0, NUM_DDRACE_TEAMS],
        ] {
            let mut record = state;
            record.extend([0; 8]);
            let bytes = packet(&[], &[record], &[]);
            assert_eq!(
                read_view_timeline(&bytes),
                Err(TimelineError::InvalidSwitchState)
            );
        }

        // 各段的 tick 只要求段内非递减，不同段互不比较。
        let bytes = packet(
            &[[100, view_event_type::SPAWN, 0, 0, 0]],
            &[{
                let mut record = vec![0, 0, -1];
                record.extend([0; 8]);
                record
            }],
            &[[0, 1, 0, 0, 0, 0, 0]],
        );
        assert!(read_view_timeline(&bytes).is_ok());

        let mut switch_a = vec![5, 0, -1];
        switch_a.extend([0; 8]);
        let mut switch_b = vec![4, 0, -1];
        switch_b.extend([0; 8]);
        let bytes = packet(&[], &[switch_a, switch_b], &[]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidTickOrder)
        );

        let bytes = packet(&[], &[], &[[3, 1, 0, 0, 0, 0, 0], [2, 1, 0, 0, 0, 0, 0]]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidTickOrder)
        );

        let mut negative_switch = vec![-1, 0, -1];
        negative_switch.extend([0; 8]);
        let bytes = packet(&[], &[negative_switch], &[]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidTickOrder)
        );

        let bytes = packet(&[], &[], &[[-1, 1, 0, 0, 0, 0, 0]]);
        assert_eq!(
            read_view_timeline(&bytes),
            Err(TimelineError::InvalidTickOrder)
        );
    }

    #[test]
    fn write_rejects_invalid_tick_order_and_accepts_boundaries() {
        let mut timeline = ViewTimeline::default();
        timeline.events.push(ViewEvent {
            rel_tick: -1,
            event_type: view_event_type::SPAWN,
            data: [0; 3],
        });
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidTickOrder)
        );

        let mut timeline = ViewTimeline::default();
        timeline.events.extend([
            ViewEvent {
                rel_tick: 5,
                event_type: view_event_type::SPAWN,
                data: [0; 3],
            },
            ViewEvent {
                rel_tick: 4,
                event_type: view_event_type::SPAWN,
                data: [0; 3],
            },
        ]);
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidTickOrder)
        );

        let mut timeline = ViewTimeline::default();
        timeline.switch_states.extend([
            ViewSwitchState {
                rel_tick: 1,
                highest_switch_number: 0,
                team: -1,
                status: [0; 8],
            },
            ViewSwitchState {
                rel_tick: 1,
                highest_switch_number: 255,
                team: NUM_DDRACE_TEAMS - 1,
                status: [u32::MAX; 8],
            },
        ]);
        let bytes = write_view_timeline(&timeline).unwrap();
        assert_eq!(decode(&bytes), timeline);

        let mut timeline = ViewTimeline::default();
        timeline.switch_states.extend([
            ViewSwitchState {
                rel_tick: 1,
                highest_switch_number: 0,
                team: -1,
                status: [0; 8],
            },
            ViewSwitchState {
                rel_tick: 0,
                highest_switch_number: 0,
                team: -1,
                status: [0; 8],
            },
        ]);
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidTickOrder)
        );

        let mut timeline = ViewTimeline::default();
        timeline.messages.extend([
            ViewMessage {
                rel_tick: 0,
                message_type: ViewMessageType::RaceFinish,
                data: [0, 0, 0, 0, 0],
            },
            ViewMessage {
                rel_tick: 0,
                message_type: ViewMessageType::RaceTime,
                data: [i32::MIN, 0, 0, 0, 0],
            },
            ViewMessage {
                rel_tick: 1,
                message_type: ViewMessageType::MapSoundGlobal,
                data: [0, 0, 0, 0, 0],
            },
        ]);
        let bytes = write_view_timeline(&timeline).unwrap();
        assert_eq!(decode(&bytes), timeline);

        let mut timeline = ViewTimeline::default();
        timeline.messages.extend([
            ViewMessage {
                rel_tick: 2,
                message_type: ViewMessageType::RaceTime,
                data: [0; 5],
            },
            ViewMessage {
                rel_tick: 1,
                message_type: ViewMessageType::RaceTime,
                data: [0; 5],
            },
        ]);
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidTickOrder)
        );

        let mut timeline = ViewTimeline::default();
        timeline.messages.push(ViewMessage {
            rel_tick: 2,
            message_type: ViewMessageType::SoundGlobal,
            data: [-1, 0, 0, 0, 0],
        });
        assert_eq!(
            write_view_timeline(&timeline),
            Err(TimelineError::InvalidRecordData)
        );
    }

    #[test]
    fn helper_lag_and_team_boundaries_clamp_like_cpp() {
        // lag 下界为 1，0 或负数不能退化成只接受同 tick。
        assert!(view_event_fresh(100, 100, 0));
        assert!(view_event_fresh(99, 100, 0));
        assert!(!view_event_fresh(98, 100, 0));
        assert!(view_event_fresh(99, 100, -5));
        assert!(!view_event_fresh(98, 100, -5));
        assert!(!view_event_fresh(101, 100, -5));

        assert_eq!(resolve_view_switch_team(-1, i32::MIN), 0);
        assert_eq!(resolve_view_switch_team(-1, i32::MAX), 128);
        assert_eq!(resolve_view_switch_team(129, 5), 5);
        assert_eq!(resolve_view_switch_team(0, 5), 0);
    }
}
