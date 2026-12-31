//! Origin lock and field validation, ported from the verified v1 `contract.h`
//! and v2 `contract_v2.h`. HTTPS only, ASCII host rules, 2048-byte cap.

pub const CAPACITY: usize = 2048;

/// Returns the locked origin (`https://host`) or an empty string when the URL
/// is not an acceptable HTTPS URL for the helper.
pub fn origin(url: &str) -> String {
    let bytes = url.as_bytes();
    if bytes.len() > CAPACITY || !bytes.starts_with(b"https://") {
        return String::new();
    }
    for &c in bytes {
        if c <= 32 || c >= 127 || b"\\\"<>'`".contains(&c) {
            return String::new();
        }
    }
    let rest = &bytes[8..];
    let end = rest
        .iter()
        .position(|&c| c == b'/' || c == b'?' || c == b'#')
        .unwrap_or(rest.len());
    let name = &rest[..end];
    if name.len() > 253 || !name.contains(&b'.') {
        return String::new();
    }
    if name.ends_with(b".localhost") || name.ends_with(b".local") {
        return String::new();
    }
    let mut labels = name.split(|&c| c == b'.').peekable();
    while let Some(label) = labels.next() {
        if label.is_empty() || label.len() > 63 || label[0] == b'-' || label[label.len() - 1] == b'-' {
            return String::new();
        }
        for &c in label {
            if !(c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'-') {
                return String::new();
            }
        }
        if labels.peek().is_none() && !label.iter().all(|c| c.is_ascii_lowercase()) {
            return String::new();
        }
    }
    // `name` is ASCII by construction above.
    format!("https://{}", String::from_utf8_lossy(name))
}

pub fn valid_origin(value: &str) -> bool {
    !value.is_empty() && value.len() <= CAPACITY && origin(value) == value
}

pub fn valid_url(url: &str, origin_value: &str) -> bool {
    !origin_value.is_empty() && url.len() <= CAPACITY && origin(url) == origin_value
}

/// Selection text: 1..=2048 bytes, no ASCII control characters. `&str` is
/// already valid UTF-8, matching the C++ UTF-8 validator's accepted set.
pub fn valid_selection(value: &str) -> bool {
    if value.is_empty() || value.len() > CAPACITY {
        return false;
    }
    value.bytes().all(|c| c >= 0x20 && c != 0x7f)
}

/// Byte-level variant used by the wire decoder: rejects invalid UTF-8 too.
pub fn valid_selection_bytes(value: &[u8]) -> bool {
    match std::str::from_utf8(value) {
        Ok(text) => valid_selection(text),
        Err(_) => false,
    }
}
