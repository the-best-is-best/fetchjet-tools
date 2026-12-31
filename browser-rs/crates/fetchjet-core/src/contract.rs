//! ABI v2 wire contract: explicit little-endian serialization, bounded to
//! 2048 bytes per text field and 6188 bytes per frame. Ported from the
//! verified `contract_v2.h`.

use crate::origin::{CAPACITY, valid_origin, valid_selection, valid_url};

pub const MAGIC: u32 = 0x3242_4a46; // little-endian bytes "FJB2"
pub const VERSION: u16 = 2;
pub const HEADER_SIZE: usize = 44;
pub const MAX_WIRE_SIZE: usize = HEADER_SIZE + 3 * CAPACITY;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u16)]
pub enum Command {
    Navigate = 1,
    Back = 2,
    Forward = 3,
    Reload = 4,
    Stop = 5,
    Select = 6,
    Cancel = 7,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u16)]
pub enum Status {
    Ok = 0,
    Rejected = 1,
    Stale = 2,
    Duplicate = 3,
    Busy = 4,
    Unsupported = 5,
    Cancelled = 6,
    Failed = 7,
    Offer = 8,
}

impl Command {
    pub fn from_u16(value: u16) -> Option<Self> {
        Some(match value {
            1 => Self::Navigate,
            2 => Self::Back,
            3 => Self::Forward,
            4 => Self::Reload,
            5 => Self::Stop,
            6 => Self::Select,
            7 => Self::Cancel,
            _ => return None,
        })
    }
}

impl Status {
    pub fn from_u16(value: u16) -> Option<Self> {
        Some(match value {
            0 => Self::Ok,
            1 => Self::Rejected,
            2 => Self::Stale,
            3 => Self::Duplicate,
            4 => Self::Busy,
            5 => Self::Unsupported,
            6 => Self::Cancelled,
            7 => Self::Failed,
            8 => Self::Offer,
            _ => return None,
        })
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Message {
    pub request_id: u64,
    pub reply_to: u64,
    pub command: Command,
    pub status: Status,
    pub reply: bool,
    pub origin: String,
    pub url: String,
    pub selection: String,
}

impl Default for Command {
    fn default() -> Self {
        Self::Navigate
    }
}

impl Default for Status {
    fn default() -> Self {
        Self::Ok
    }
}

pub fn reply_status_allowed(command: Command, status: Status) -> bool {
    if status == Status::Offer {
        command == Command::Select
    } else {
        true
    }
}

/// Command-specific validation. `reply` selects request vs reply rules.
pub fn validate(message: &Message, reply: bool) -> bool {
    if message.request_id == 0 {
        return false;
    }
    if message.reply != reply {
        return false;
    }
    if message.origin.len() > CAPACITY || message.url.len() > CAPACITY || message.selection.len() > CAPACITY {
        return false;
    }
    if !reply && (message.reply_to != 0 || message.status != Status::Ok) {
        return false;
    }
    if reply && (message.reply_to == 0 || !reply_status_allowed(message.command, message.status)) {
        return false;
    }
    match message.command {
        Command::Navigate => {
            valid_origin(&message.origin)
                && valid_url(&message.url, &message.origin)
                && message.selection.is_empty()
        }
        Command::Select => {
            valid_origin(&message.origin)
                && message.url.is_empty()
                && valid_selection(&message.selection)
        }
        Command::Back | Command::Forward | Command::Reload | Command::Stop | Command::Cancel => {
            message.origin.is_empty() && message.url.is_empty() && message.selection.is_empty()
        }
    }
}

fn put_u16(out: &mut Vec<u8>, value: u16) {
    out.extend_from_slice(&value.to_le_bytes());
}

fn put_u32(out: &mut Vec<u8>, value: u32) {
    out.extend_from_slice(&value.to_le_bytes());
}

fn put_u64(out: &mut Vec<u8>, value: u64) {
    out.extend_from_slice(&value.to_le_bytes());
}

fn get_u16(bytes: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([bytes[at], bytes[at + 1]])
}

fn get_u32(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]])
}

fn get_u64(bytes: &[u8], at: usize) -> u64 {
    let mut raw = [0u8; 8];
    raw.copy_from_slice(&bytes[at..at + 8]);
    u64::from_le_bytes(raw)
}

/// Encodes a validated message. Returns an empty vector when invalid.
pub fn encode(message: &Message, reply: bool) -> Vec<u8> {
    if !validate(message, reply) {
        return Vec::new();
    }
    let total = HEADER_SIZE + message.origin.len() + message.url.len() + message.selection.len();
    let mut out = Vec::with_capacity(total);
    put_u32(&mut out, MAGIC);
    put_u16(&mut out, VERSION);
    put_u16(&mut out, HEADER_SIZE as u16);
    put_u32(&mut out, total as u32);
    put_u64(&mut out, message.request_id);
    put_u64(&mut out, message.reply_to);
    put_u16(&mut out, message.command as u16);
    put_u16(&mut out, message.status as u16);
    put_u32(&mut out, if reply { 1 } else { 0 });
    put_u16(&mut out, message.origin.len() as u16);
    put_u16(&mut out, message.url.len() as u16);
    put_u16(&mut out, message.selection.len() as u16);
    put_u16(&mut out, 0);
    out.extend_from_slice(message.origin.as_bytes());
    out.extend_from_slice(message.url.as_bytes());
    out.extend_from_slice(message.selection.as_bytes());
    out
}

/// Decodes and fully validates one frame. Any malformation returns `None`.
pub fn decode(bytes: &[u8]) -> Option<Message> {
    if bytes.len() < HEADER_SIZE || bytes.len() > MAX_WIRE_SIZE {
        return None;
    }
    if get_u32(bytes, 0) != MAGIC
        || get_u16(bytes, 4) != VERSION
        || get_u16(bytes, 6) != HEADER_SIZE as u16
        || get_u32(bytes, 8) as usize != bytes.len()
    {
        return None;
    }
    let flags = get_u32(bytes, 32);
    if flags > 1 || get_u16(bytes, 42) != 0 {
        return None;
    }
    let origin_len = get_u16(bytes, 36) as usize;
    let url_len = get_u16(bytes, 38) as usize;
    let selection_len = get_u16(bytes, 40) as usize;
    if origin_len > CAPACITY || url_len > CAPACITY || selection_len > CAPACITY {
        return None;
    }
    if HEADER_SIZE + origin_len + url_len + selection_len != bytes.len() {
        return None;
    }
    let command = Command::from_u16(get_u16(bytes, 28))?;
    let status = Status::from_u16(get_u16(bytes, 30))?;
    let mut at = HEADER_SIZE;
    let origin = std::str::from_utf8(&bytes[at..at + origin_len]).ok()?.to_string();
    at += origin_len;
    let url = std::str::from_utf8(&bytes[at..at + url_len]).ok()?.to_string();
    at += url_len;
    let selection = std::str::from_utf8(&bytes[at..at + selection_len]).ok()?.to_string();
    let message = Message {
        request_id: get_u64(bytes, 12),
        reply_to: get_u64(bytes, 20),
        command,
        status,
        reply: flags == 1,
        origin,
        url,
        selection,
    };
    if !validate(&message, message.reply) {
        return None;
    }
    Some(message)
}
