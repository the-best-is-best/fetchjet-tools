//! Shared, platform-independent FetchJet browser helper contracts.
//!
//! Ported from the verified C++ v1/v2 reference headers:
//! - `origin`: v1 `contract.h` origin lock (HTTPS only, ASCII host rules).
//! - `contract`: v2 explicit little-endian wire format, bounded to 2048 bytes
//!   per text field and 6188 bytes per frame.
//! - `policy`: v2 committed-navigation state machine (no optimistic updates).

pub mod contract;
pub mod origin;
pub mod policy;

pub use contract::{Command, Message, Status};
pub use origin::{origin, valid_origin, valid_selection, valid_url};
pub use policy::{Browser, Pending, Phase, Result as PolicyResult};

/// Cheap runtime contract sanity check used by `--self-check`.
pub fn self_check() -> bool {
    let mut browser = Browser::new("https://fixture.example/page");
    let mut request = Message {
        request_id: 1,
        reply_to: 0,
        command: Command::Navigate,
        status: Status::Ok,
        reply: false,
        origin: "https://fixture.example".to_string(),
        url: "https://fixture.example/page".to_string(),
        selection: String::new(),
    };
    if browser.submit(&request, false).status != Status::Ok {
        return false;
    }
    let frame = contract::encode(&request, false);
    if contract::decode(&frame).as_ref() != Some(&request) {
        return false;
    }
    if browser.bind_navigation(1, 2).status != Status::Ok {
        return false;
    }
    if browser.commit(1, 2, "https://fixture.example/page").status != Status::Ok {
        return false;
    }
    request.request_id = 2;
    request.command = Command::Cancel;
    request.origin.clear();
    request.url.clear();
    browser.submit(&request, false).status == Status::Cancelled
}
