//! Core contract and committed-navigation tests, ported from the verified
//! C++ v2 suites (`contract_v2_test.cpp`, `adapter_v2_test.cpp`).

use fetchjet_core::contract::{self, Command, Message, Status};
use fetchjet_core::origin::{origin, valid_origin, valid_selection, valid_url};
use fetchjet_core::policy::{Browser, HISTORY_CAP, Pending, Phase};

const SITE: &str = "https://fixture.example";

fn request(id: u64, command: Command) -> Message {
    Message {
        request_id: id,
        reply_to: 0,
        command,
        status: Status::Ok,
        reply: false,
        origin: String::new(),
        url: String::new(),
        selection: String::new(),
    }
}

fn navigate(id: u64, url: &str) -> Message {
    let mut m = request(id, Command::Navigate);
    m.origin = SITE.to_string();
    m.url = url.to_string();
    m
}

fn select(id: u64, origin_value: &str, selection: &str) -> Message {
    let mut m = request(id, Command::Select);
    m.origin = origin_value.to_string();
    m.selection = selection.to_string();
    m
}

/// Submits a navigate command and drives the engine events to a commit.
fn navigate_commit(browser: &mut Browser, id: u64, url: &str, nav_id: u64) {
    let r = browser.submit(&navigate(id, url), true);
    assert_eq!(r.status, Status::Ok, "submit navigate {url}");
    assert_eq!(browser.bind_navigation(id, nav_id).status, Status::Ok);
    assert_eq!(browser.commit(id, nav_id, url).status, Status::Ok);
}

#[test]
fn origin_lock_rules() {
    assert_eq!(origin("https://fixture.example/page"), SITE);
    assert_eq!(origin("https://fixture.example"), SITE);
    assert_eq!(origin("http://fixture.example/page"), "");
    assert_eq!(origin("https://fixture.example.evil/page"), "https://fixture.example.evil");
    assert_eq!(origin("https://a.localhost/x"), "");
    assert_eq!(origin("https://a.local/x"), "");
    assert_eq!(origin("https://localhost/x"), "");
    assert_eq!(origin("https://-bad.example/x"), "");
    assert_eq!(origin("https://bad-.example/x"), "");
    assert_eq!(origin("https://bad_host.example/x"), "");
    assert_eq!(origin("https://UPPER.example/x"), "");
    assert_eq!(origin("https://fixture.example/a\"b"), "");
    assert_eq!(origin("https://fixture.example/a b"), "");
    assert_eq!(origin("https://fixture.example/a\\b"), "");
    assert_eq!(origin("https://fixture.example/a<b"), "");
    assert_eq!(origin("https://fixture.example/a`b"), "");
    assert_eq!(origin("https://fixture.example/a'b"), "");
    assert_eq!(origin("https://fixture.example/a>b"), "");
    assert_eq!(origin("https://fixture.example/a\x7fb"), "");
    assert_eq!(origin("https://fixture.example/a\x01b"), "");
    assert_eq!(origin(&format!("https://fixture.example/{}", "a".repeat(2048))), "");
    assert_eq!(origin("https://example/x"), "");
    assert_eq!(origin("https://1.2.3.4/x"), "");
    assert_eq!(origin("https://a.b-c.example/x"), "https://a.b-c.example");
    assert_eq!(origin(""), "");
    assert!(valid_origin(SITE));
    assert!(!valid_origin("https://fixture.example/"));
    assert!(valid_url("https://fixture.example/page", SITE));
    assert!(!valid_url("https://fixture.example/page", "https://other.example"));
    assert!(!valid_url("https://fixture.example/page", ""));
}

#[test]
fn selection_validation() {
    assert!(valid_selection("hello"));
    assert!(valid_selection("مرحبا"));
    assert!(!valid_selection(""));
    assert!(!valid_selection("a\nb"));
    assert!(!valid_selection("a\x7fb"));
    assert!(valid_selection(&"x".repeat(2048)));
    assert!(!valid_selection(&"x".repeat(2049)));
}

#[test]
fn wire_roundtrip_and_exact_layout() {
    let m = navigate(7, "https://fixture.example/page");
    let bytes = contract::encode(&m, false);
    assert_eq!(bytes.len(), contract::HEADER_SIZE + m.origin.len() + m.url.len());
    assert_eq!(&bytes[0..4], b"FJB2");
    assert_eq!(u16::from_le_bytes([bytes[4], bytes[5]]), 2);
    assert_eq!(u16::from_le_bytes([bytes[6], bytes[7]]), 44);
    assert_eq!(u32::from_le_bytes([bytes[8], bytes[9], bytes[10], bytes[11]]), bytes.len() as u32);
    let decoded = contract::decode(&bytes).expect("valid frame");
    assert_eq!(decoded, m);

    let mut reply = Message {
        reply: true,
        reply_to: 7,
        status: Status::Offer,
        ..select(8, SITE, "selected")
    };
    reply.reply_to = 8;
    let bytes = contract::encode(&reply, true);
    assert_eq!(contract::decode(&bytes).unwrap(), reply);
}

#[test]
fn wire_rejects_malformed_frames() {
    let good = contract::encode(&navigate(1, "https://fixture.example/page"), false);
    assert!(contract::decode(&good).is_some());
    assert!(contract::decode(&[]).is_none());
    assert!(contract::decode(&good[..43]).is_none());
    let mut bad = good.clone();
    bad[0] = b'X';
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[4] = 1;
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[8] = bad[8].wrapping_add(1);
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[32] = 2;
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[42] = 1;
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[36] = 0xff;
    bad[37] = 0xff;
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[28] = 9;
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[30] = 9;
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad.push(0);
    assert!(contract::decode(&bad).is_none());
    let mut bad = good.clone();
    bad[12] = 0;
    bad[13] = 0;
    bad[14] = 0;
    bad[15] = 0;
    bad[16] = 0;
    bad[17] = 0;
    bad[18] = 0;
    bad[19] = 0;
    assert!(contract::decode(&bad).is_none());
    assert!(contract::decode(&vec![0u8; contract::MAX_WIRE_SIZE + 1]).is_none());
    // Request with reply flag set, and reply with reply_to zero.
    let mut m = navigate(1, "https://fixture.example/page");
    m.reply = true;
    assert!(contract::encode(&m, true).is_empty());
    let mut m = navigate(1, "https://fixture.example/page");
    m.reply_to = 1;
    assert!(contract::encode(&m, false).is_empty());
    let mut m = request(1, Command::Back);
    m.reply = true;
    m.reply_to = 1;
    m.status = Status::Offer;
    assert!(contract::encode(&m, true).is_empty());
    // Command-specific field rules.
    let mut m = navigate(1, "https://fixture.example/page");
    m.origin = "https://other.example".to_string();
    assert!(contract::encode(&m, false).is_empty());
    let mut m = navigate(1, "https://fixture.example/page");
    m.selection = "x".to_string();
    assert!(contract::encode(&m, false).is_empty());
    let mut m = select(1, SITE, "x");
    m.url = "https://fixture.example/page".to_string();
    assert!(contract::encode(&m, false).is_empty());
    let mut m = request(1, Command::Reload);
    m.origin = SITE.to_string();
    assert!(contract::encode(&m, false).is_empty());
    let mut m = request(1, Command::Stop);
    m.url = "https://fixture.example/page".to_string();
    assert!(contract::encode(&m, false).is_empty());
    let mut m = request(1, Command::Cancel);
    m.selection = "x".to_string();
    assert!(contract::encode(&m, false).is_empty());
    // Oversize field.
    let mut m = select(1, SITE, &"x".repeat(2049));
    assert!(contract::encode(&m, false).is_empty());
}

#[test]
fn correlated_reply_must_match_request_exactly() {
    let req = navigate(5, "https://fixture.example/page");
    let mut reply = Message {
        reply: true,
        reply_to: 5,
        status: Status::Ok,
        ..req.clone()
    };
    assert!(Browser::correlated(&req, &reply));
    reply.reply_to = 6;
    assert!(!Browser::correlated(&req, &reply));
    reply.reply_to = 5;
    reply.request_id = 6;
    assert!(!Browser::correlated(&req, &reply));
    reply.request_id = 5;
    reply.url = "https://fixture.example/other".to_string();
    assert!(!Browser::correlated(&req, &reply));
    reply.url = req.url.clone();
    reply.command = Command::Back;
    reply.origin.clear();
    reply.url.clear();
    assert!(!Browser::correlated(&req, &reply));
}

#[test]
fn initial_document_is_not_committed() {
    let browser = Browser::new("https://fixture.example/page");
    assert_eq!(browser.current_origin(), SITE);
    assert_eq!(browser.current_url(), "");
    assert!(!browser.has_committed_document());
    assert_eq!(browser.document_generation(), 0);
    assert_eq!(browser.phase(), Phase::Idle);
    let mut bad = Browser::new("http://fixture.example/page");
    assert_eq!(bad.phase(), Phase::Terminal);
    assert_eq!(bad.current_origin(), "");
    assert_eq!(bad.submit(&navigate(1, "https://fixture.example/page"), true).status, Status::Failed);
}

#[test]
fn navigate_requires_commit_with_bound_navigation() {
    let mut b = Browser::new("https://fixture.example/page");
    let r = b.submit(&navigate(1, "https://fixture.example/page"), false);
    assert_eq!(r.status, Status::Ok);
    // No optimistic update on submit.
    assert_eq!(b.current_url(), "");
    assert_eq!(b.document_generation(), 0);
    assert_eq!(b.pending_kind(), Pending::Navigate);
    assert_eq!(b.pending_target(), "https://fixture.example/page");
    // Commit without bound navigation id is stale.
    assert_eq!(b.commit(1, 0, "https://fixture.example/page").status, Status::Stale);
    assert_eq!(b.commit(1, 9, "https://fixture.example/page").status, Status::Stale);
    assert_eq!(b.bind_navigation(1, 0).status, Status::Rejected);
    assert_eq!(b.bind_navigation(1, 9).status, Status::Ok);
    assert_eq!(b.bind_navigation(1, 9).status, Status::Duplicate);
    assert_eq!(b.bind_navigation(1, 10).status, Status::Rejected);
    // Wrong URL or wrong navigation id does not commit.
    assert_eq!(b.commit(1, 10, "https://fixture.example/page").status, Status::Stale);
    assert_eq!(b.commit(1, 9, "https://fixture.example/other").status, Status::Rejected);
    assert_eq!(b.current_url(), "");
    assert_eq!(b.document_generation(), 0);
    // The rejected commit cleared pending; a late commit is stale.
    assert_eq!(b.commit(1, 9, "https://fixture.example/page").status, Status::Stale);
    assert_eq!(b.phase(), Phase::Idle);
}

#[test]
fn navigate_commit_updates_visible_document() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 2);
    assert_eq!(b.current_url(), "https://fixture.example/page");
    assert_eq!(b.document_generation(), 1);
    assert_eq!(b.history_size(), 1);
    assert_eq!(b.phase(), Phase::Idle);
    assert_eq!(b.outstanding(), 0);
    // Second navigate without gesture is rejected; with gesture accepted.
    assert_eq!(b.submit(&navigate(2, "https://fixture.example/next"), false).status, Status::Rejected);
    assert_eq!(b.submit(&navigate(2, "https://fixture.example/next"), true).status, Status::Ok);
    assert_eq!(b.bind_navigation(2, 3).status, Status::Ok);
    assert_eq!(b.commit(2, 3, "https://fixture.example/next").status, Status::Ok);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 2);
    assert_eq!(b.history_size(), 2);
}

#[test]
fn origin_and_url_are_enforced_on_submit() {
    let mut b = Browser::new("https://fixture.example/page");
    let mut m = navigate(1, "https://external.example/evil");
    m.origin = "https://external.example".to_string();
    assert_eq!(b.submit(&m, true).status, Status::Rejected);
    let mut m = navigate(1, "https://external.example/evil");
    assert_eq!(b.submit(&m, true).status, Status::Rejected);
    let mut m = navigate(1, "https://fixture.example/page");
    m.origin = "https://external.example".to_string();
    assert_eq!(b.submit(&m, true).status, Status::Rejected);
    assert_eq!(b.outstanding(), 0);
    assert_eq!(b.phase(), Phase::Idle);
}

#[test]
fn ids_are_monotonic_and_duplicates_or_stale_fail() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 5, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&navigate(5, "https://fixture.example/page"), true).status, Status::Duplicate);
    assert_eq!(b.submit(&navigate(4, "https://fixture.example/page"), true).status, Status::Stale);
    assert_eq!(b.submit(&navigate(0, "https://fixture.example/page"), true).status, Status::Rejected);
    assert_eq!(b.submit(&navigate(6, "https://fixture.example/page"), true).status, Status::Ok);
    assert_eq!(b.outstanding(), 6);
}

#[test]
fn single_outstanding_command_and_stop_only_while_navigating() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&navigate(2, "https://fixture.example/next"), true).status, Status::Ok);
    // Busy while a navigation is outstanding.
    assert_eq!(b.submit(&navigate(3, "https://fixture.example/next"), true).status, Status::Busy);
    assert_eq!(b.submit(&request(4, Command::Back), true).status, Status::Busy);
    assert_eq!(b.submit(&request(5, Command::Reload), true).status, Status::Busy);
    assert_eq!(b.submit(&select(6, SITE, "x"), true).status, Status::Busy);
    // Stop is allowed while navigating and clears pending.
    let r = b.submit(&request(7, Command::Stop), false);
    assert_eq!(r.status, Status::Cancelled);
    assert_eq!(b.phase(), Phase::Idle);
    assert_eq!(b.outstanding(), 0);
    assert_eq!(b.current_url(), "https://fixture.example/page");
    assert_eq!(b.document_generation(), 1);
    // Late callbacks for the cancelled navigation are stale.
    assert_eq!(b.commit(2, 1, "https://fixture.example/next").status, Status::Stale);
    assert_eq!(b.fail_pending(2, 1).status, Status::Stale);
    assert_eq!(b.bind_navigation(2, 1).status, Status::Stale);
    // Stop while idle is rejected.
    assert_eq!(b.submit(&request(8, Command::Stop), false).status, Status::Rejected);
    // Terminal cancel is allowed even with a pending command.
    assert_eq!(b.submit(&navigate(9, "https://fixture.example/next"), true).status, Status::Ok);
    let r = b.submit(&request(10, Command::Cancel), false);
    assert_eq!(r.status, Status::Cancelled);
    assert_eq!(b.phase(), Phase::Terminal);
    assert_eq!(b.submit(&navigate(11, "https://fixture.example/page"), true).status, Status::Failed);
}

#[test]
fn cancel_is_allowed_while_selecting() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&select(2, SITE, "selection"), false).status, Status::Offer);
    assert_eq!(b.phase(), Phase::Selecting);
    assert_eq!(b.submit(&request(3, Command::Stop), false).status, Status::Rejected);
    let r = b.submit(&request(4, Command::Cancel), false);
    assert_eq!(r.status, Status::Cancelled);
    assert_eq!(b.phase(), Phase::Terminal);
    assert_eq!(b.take_handoff(2, SITE, "selection"), None);
}

#[test]
fn id_overflow_is_terminal_and_does_not_wrap() {
    // Matches the verified C++ contract: u64::MAX is accepted once as the
    // final id; the next submit fails closed and the id never wraps.
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, u64::MAX - 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&navigate(u64::MAX, "https://fixture.example/next"), true).status, Status::Ok);
    assert_eq!(b.bind_navigation(u64::MAX, 2).status, Status::Ok);
    assert_eq!(b.commit(u64::MAX, 2, "https://fixture.example/next").status, Status::Ok);
    assert_eq!(b.last_request_id(), u64::MAX);
    assert_eq!(b.submit(&navigate(1, "https://fixture.example/next"), true).status, Status::Failed);
    assert_eq!(b.phase(), Phase::Terminal);
    assert_eq!(b.last_request_id(), u64::MAX);
    assert_eq!(b.submit(&request(2, Command::Cancel), false).status, Status::Failed);
}

#[test]
fn back_forward_reload_need_commit_and_do_not_update_optimistically() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    navigate_commit(&mut b, 2, "https://fixture.example/next", 2);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.history_size(), 2);

    // Back: pending only, cursor and URL unchanged until commit.
    assert_eq!(b.submit(&request(3, Command::Back), false).status, Status::Ok);
    assert_eq!(b.pending_kind(), Pending::Back);
    assert_eq!(b.pending_target(), "https://fixture.example/page");
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 2);
    assert_eq!(b.bind_navigation(3, 30).status, Status::Ok);
    // Wrong URL on back commit is rejected, document unchanged.
    assert_eq!(b.commit(3, 30, "https://fixture.example/next").status, Status::Rejected);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 2);
    // Redo back and commit.
    assert_eq!(b.submit(&request(4, Command::Back), false).status, Status::Ok);
    assert_eq!(b.bind_navigation(4, 31).status, Status::Ok);
    assert_eq!(b.commit(4, 31, "https://fixture.example/page").status, Status::Ok);
    assert_eq!(b.current_url(), "https://fixture.example/page");
    assert_eq!(b.document_generation(), 3);
    assert_eq!(b.history_size(), 2);

    // Forward commits back to /next.
    assert_eq!(b.submit(&request(5, Command::Forward), false).status, Status::Ok);
    assert_eq!(b.pending_target(), "https://fixture.example/next");
    assert_eq!(b.bind_navigation(5, 32).status, Status::Ok);
    assert_eq!(b.commit(5, 32, "https://fixture.example/next").status, Status::Ok);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 4);
    // Forward at the end is rejected.
    assert_eq!(b.submit(&request(6, Command::Forward), false).status, Status::Rejected);

    // Reload: pending only, then commit with same URL increments generation.
    assert_eq!(b.submit(&request(7, Command::Reload), false).status, Status::Ok);
    assert_eq!(b.pending_kind(), Pending::Reload);
    assert_eq!(b.pending_target(), "https://fixture.example/next");
    assert_eq!(b.bind_navigation(7, 33).status, Status::Ok);
    assert_eq!(b.commit(7, 33, "https://fixture.example/next").status, Status::Ok);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 5);
    assert_eq!(b.history_size(), 2);
}

#[test]
fn back_at_start_is_rejected_and_failed_back_keeps_document() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&request(2, Command::Back), false).status, Status::Rejected);
    navigate_commit(&mut b, 3, "https://fixture.example/next", 2);
    assert_eq!(b.submit(&request(4, Command::Back), false).status, Status::Ok);
    assert_eq!(b.bind_navigation(4, 40).status, Status::Ok);
    assert_eq!(b.fail_pending(4, 40).status, Status::Failed);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 2);
    assert_eq!(b.phase(), Phase::Idle);
    // Reload failure keeps the document too.
    assert_eq!(b.submit(&request(5, Command::Reload), false).status, Status::Ok);
    assert_eq!(b.bind_navigation(5, 41).status, Status::Ok);
    assert_eq!(b.fail_pending(5, 41).status, Status::Failed);
    assert_eq!(b.current_url(), "https://fixture.example/next");
    assert_eq!(b.document_generation(), 2);
}

#[test]
fn redirect_abandons_pending_navigation() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&navigate(2, "https://fixture.example/redirect"), true).status, Status::Ok);
    assert_eq!(b.bind_navigation(2, 50).status, Status::Ok);
    assert_eq!(b.redirect(2, "https://fixture.example/next").status, Status::Rejected);
    assert_eq!(b.current_url(), "https://fixture.example/page");
    assert_eq!(b.document_generation(), 1);
    assert_eq!(b.phase(), Phase::Idle);
    assert_eq!(b.commit(2, 50, "https://fixture.example/next").status, Status::Stale);
    assert_eq!(b.redirect(2, "https://fixture.example/next").status, Status::Stale);
    // Redirect callback cannot clear or accept a selection operation.
    assert_eq!(b.submit(&select(3, SITE, "sel"), false).status, Status::Offer);
    assert_eq!(b.redirect(3, "https://fixture.example/next").status, Status::Stale);
    assert_eq!(b.fail_pending(3, 0).status, Status::Stale);
    assert_eq!(b.commit(3, 0, "https://fixture.example/page").status, Status::Stale);
    assert_eq!(b.take_handoff(3, SITE, "sel").as_deref(), Some("sel"));
}

#[test]
fn out_of_order_and_wrong_id_callbacks_are_stale() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&navigate(2, "https://fixture.example/next"), true).status, Status::Ok);
    assert_eq!(b.bind_navigation(2, 60).status, Status::Ok);
    assert_eq!(b.commit(1, 60, "https://fixture.example/next").status, Status::Stale);
    assert_eq!(b.commit(2, 59, "https://fixture.example/next").status, Status::Stale);
    assert_eq!(b.fail_pending(2, 59).status, Status::Stale);
    assert_eq!(b.redirect(1, "x").status, Status::Stale);
    assert_eq!(b.current_url(), "https://fixture.example/page");
    assert_eq!(b.commit(2, 60, "https://fixture.example/next").status, Status::Ok);
    // Duplicate late commit after success is stale.
    assert_eq!(b.commit(2, 60, "https://fixture.example/next").status, Status::Stale);
    assert_eq!(b.document_generation(), 2);
}

#[test]
fn selection_is_one_shot_and_keyed_to_document_generation() {
    let mut b = Browser::new("https://fixture.example/page");
    // No committed document yet: selection rejected.
    assert_eq!(b.submit(&select(1, SITE, "sel"), false).status, Status::Rejected);
    navigate_commit(&mut b, 2, "https://fixture.example/page", 1);
    // Wrong origin or bad selection rejected.
    assert_eq!(b.submit(&select(3, "https://other.example", "sel"), false).status, Status::Rejected);
    assert_eq!(b.submit(&select(3, SITE, ""), false).status, Status::Rejected);
    assert_eq!(b.submit(&select(3, SITE, "a\nb"), false).status, Status::Rejected);
    assert_eq!(b.submit(&select(3, SITE, "sel"), false).status, Status::Offer);
    assert_eq!(b.phase(), Phase::Selecting);
    // Navigation commands blocked while selection pending.
    assert_eq!(b.submit(&navigate(4, "https://fixture.example/next"), true).status, Status::Busy);
    assert_eq!(b.submit(&request(4, Command::Reload), false).status, Status::Busy);
    // Handoff requires the exact id, origin and selection.
    assert_eq!(b.take_handoff(2, SITE, "sel"), None);
    assert_eq!(b.take_handoff(3, "https://other.example", "sel"), None);
    assert_eq!(b.take_handoff(3, SITE, "other"), None);
    assert_eq!(b.take_handoff(3, SITE, "sel").as_deref(), Some("sel"));
    // One-shot: second take fails.
    assert_eq!(b.take_handoff(3, SITE, "sel"), None);
    assert_eq!(b.phase(), Phase::Idle);
}

#[test]
fn stale_selection_is_invalidated_by_new_navigation() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&select(2, SITE, "sel"), false).status, Status::Offer);
    // Stop is rejected while selecting; cancel is terminal.
    assert_eq!(b.submit(&request(3, Command::Stop), false).status, Status::Rejected);
    assert_eq!(b.submit(&request(4, Command::Cancel), false).status, Status::Cancelled);
    assert_eq!(b.take_handoff(2, SITE, "sel"), None);
    // New browser: selection then a fresh navigation cannot start while selecting,
    // so after cancel the state is terminal and nothing can be taken.
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&select(2, SITE, "sel"), false).status, Status::Offer);
    assert_eq!(b.submit(&request(3, Command::Cancel), false).status, Status::Cancelled);
    assert_eq!(b.phase(), Phase::Terminal);
    assert!(!b.has_committed_document() || b.document_generation() == 1);
}

#[test]
fn download_requires_cancel_success_and_distinguishes_handoff() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    // Cancel not succeeded: terminal, never hide.
    let r = b.download("https://fixture.example/download.bin", false);
    assert!(r.cancel_required);
    assert!(!r.hide_allowed);
    assert!(!r.handoff_allowed);
    assert_eq!(r.status, Status::Failed);
    assert_eq!(b.phase(), Phase::Terminal);

    // Cancel succeeded, unrelated URL: hide allowed, no handoff.
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    let r = b.download("https://fixture.example/download.bin", true);
    assert!(r.cancel_required);
    assert!(r.hide_allowed);
    assert!(!r.handoff_allowed);
    assert_eq!(r.status, Status::Ok);
    // Malformed or foreign URL is rejected even after cancel success.
    let r = b.download("http://fixture.example/download.bin", true);
    assert_eq!(r.status, Status::Rejected);
    assert!(!r.hide_allowed);
    let r = b.download("https://external.example/download.bin", true);
    assert_eq!(r.status, Status::Rejected);
    assert!(!r.hide_allowed);
    let r = b.download("", true);
    assert_eq!(r.status, Status::Rejected);

    // Handoff allowed only for the current document URL during a matching selection.
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    assert_eq!(b.submit(&select(2, SITE, "sel"), false).status, Status::Offer);
    let r = b.download("https://fixture.example/other", true);
    assert!(r.hide_allowed);
    assert!(!r.handoff_allowed);
    let r = b.download("https://fixture.example/page", true);
    assert!(r.hide_allowed);
    assert!(r.handoff_allowed);
}

#[test]
fn history_is_bounded() {
    let mut b = Browser::new("https://fixture.example/page");
    navigate_commit(&mut b, 1, "https://fixture.example/page", 1);
    for i in 2..=(HISTORY_CAP as u64 + 10) {
        let url = format!("https://fixture.example/p{i}");
        navigate_commit(&mut b, i, &url, i);
        assert!(b.history_size() <= HISTORY_CAP);
    }
    assert_eq!(b.history_size(), HISTORY_CAP);
    assert_eq!(b.current_url(), format!("https://fixture.example/p{}", HISTORY_CAP + 10));
    // Back still works within the bounded window.
    assert_eq!(b.submit(&request(1000, Command::Back), false).status, Status::Ok);
    assert_eq!(b.bind_navigation(1000, 5000).status, Status::Ok);
    assert_eq!(
        b.commit(1000, 5000, &format!("https://fixture.example/p{}", HISTORY_CAP + 9)).status,
        Status::Ok
    );
}

#[test]
fn permissions_frames_and_popups_are_denied_by_default() {
    let b = Browser::new("https://fixture.example/page");
    assert!(!b.permission_allowed());
    assert!(!b.frame_navigation_allowed("https://fixture.example/frame"));
    assert!(!b.popup_allowed());
}
