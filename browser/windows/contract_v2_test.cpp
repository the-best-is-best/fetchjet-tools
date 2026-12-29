#include "policy_v2.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using namespace fjbrowser::v2;

namespace {
int checks = 0;
int failures = 0;

void check(bool condition, const char* what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

Message request(std::uint64_t id, Command command, std::string origin_value = {},
                std::string url = {}, std::string selection = {}) {
    Message m;
    m.request_id = id;
    m.command = command;
    m.status = Status::ok;
    m.origin = std::move(origin_value);
    m.url = std::move(url);
    m.selection = std::move(selection);
    return m;
}

Message reply(const Message& req, Status status) {
    Message m = req;
    m.reply = true;
    m.reply_to = req.request_id;
    m.status = status;
    return m;
}

std::vector<std::uint8_t> bytes(const Message& m) {
    return encode(m, false);
}

void corrupt(std::vector<std::uint8_t>& wire, std::size_t at, std::uint8_t value) {
    if (at < wire.size()) wire[at] = value;
}
}

int main() {
    const std::string site = "https://public.example";
    const std::string url = site + "/page";
    const std::string selection = "Selected text";

    check(valid_origin(site), "valid origin");
    check(valid_url(url, site), "valid url");
    check(valid_selection(selection), "valid selection");
    check(!valid_origin("http://public.example"), "reject http origin");
    check(!valid_origin("https://user@public.example"), "reject userinfo origin");
    check(!valid_origin("https://127.0.0.1"), "reject IPv4 origin");
    check(!valid_origin("https://localhost"), "reject localhost origin");
    check(!valid_origin("https://a.local"), "reject .local origin");
    check(!valid_origin("https://Public.example"), "reject uppercase origin");
    check(!valid_origin("https://x..com"), "reject malformed host");
    check(!valid_origin("https://public.example:443"), "reject explicit port");
    check(!valid_url("https://other.example/page", site), "reject wrong-origin URL");
    check(!valid_selection(""), "reject empty selection");
    check(!valid_selection(std::string("a\0b", 3)), "reject NUL selection");
    check(!valid_selection("bad\x01text"), "reject control selection");
    check(!valid_selection("\xc0\xaf"), "reject overlong UTF-8");
    check(!valid_selection("\xed\xa0\x80"), "reject surrogate UTF-8");
    check(valid_selection("caf\xc3\xa9 \xe2\x82\xac"), "accept valid UTF-8 selection");

    const std::vector<Message> requests = {
        request(1, Command::navigate, site, url),
        request(2, Command::back),
        request(3, Command::forward),
        request(4, Command::reload),
        request(5, Command::stop),
        request(6, Command::select, site, {}, selection),
        request(7, Command::cancel),
    };
    for (const auto& m : requests) {
        const auto wire = bytes(m);
        check(!wire.empty(), "encode request");
        const auto decoded = decode(wire);
        check(decoded.has_value(), "decode request");
        if (decoded) {
            check(decoded->request_id == m.request_id && decoded->command == m.command &&
                  decoded->status == m.status && decoded->origin == m.origin &&
                  decoded->url == m.url && decoded->selection == m.selection,
                  "request round trip");
        }
    }

    const auto navigate_wire = bytes(requests[0]);
    check(navigate_wire.size() >= header_size, "wire header size");
    check(navigate_wire[0] == 0x46 && navigate_wire[1] == 0x4a && navigate_wire[2] == 0x42 &&
          navigate_wire[3] == 0x32, "explicit little-endian magic");
    check(navigate_wire[4] == 2 && navigate_wire[5] == 0, "explicit little-endian version");
    check(navigate_wire[6] == header_size && navigate_wire[7] == 0, "explicit little-endian header size");
    check(navigate_wire[12] == 1 && navigate_wire[13] == 0, "explicit little-endian request id");

    check(encode(request(0, Command::navigate, site, url), false).empty(), "reject zero request id");
    check(!encode(request(1, Command::navigate, site, site + "/x?y=1"), false).empty(), "accept query URL");
    check(encode(request(1, Command::navigate, site, "https://other.example/x"), false).empty(),
          "reject navigate wrong origin");
    check(encode(request(1, Command::navigate, site, url, selection), false).empty(),
          "reject navigate with selection");
    check(encode(request(1, Command::select, site, url, selection), false).empty(),
          "reject select with url");
    check(encode(request(1, Command::select, site, {}, std::string("bad\0selection", 13)), false).empty(),
          "reject select with NUL");
    check(encode(request(1, Command::back, site), false).empty(), "reject back with origin");
    check(encode(request(1, Command::back, {}, url), false).empty(), "reject back with url");
    check(encode(request(1, Command::back, {}, {}, selection), false).empty(), "reject back with selection");
    check(encode(request(1, static_cast<Command>(99)), false).empty(), "reject unknown command");

    auto wire = bytes(requests[0]);
    auto bad = wire;
    bad[0] ^= 0xff;
    check(!decode(bad).has_value(), "reject bad magic");
    bad = wire;
    bad[4] = 3;
    check(!decode(bad).has_value(), "reject bad version");
    bad = wire;
    bad[6] = 40;
    check(!decode(bad).has_value(), "reject bad header size");
    bad = wire;
    bad[8] ^= 1;
    check(!decode(bad).has_value(), "reject bad total size");
    bad = wire;
    corrupt(bad, 32, 1);
    check(!decode(bad).has_value(), "reject malformed request with reply flag");
    bad = wire;
    corrupt(bad, 42, 1);
    check(!decode(bad).has_value(), "reject nonzero trailing reserved field");
    bad = wire;
    bad[30] = 99;
    check(!decode(bad).has_value(), "reject unknown status");
    check(!decode(std::span<const std::uint8_t>(wire.data(), wire.size() - 1)).has_value(),
          "reject truncated wire");
    std::vector<std::uint8_t> trailing = wire;
    trailing.push_back(0);
    check(!decode(trailing).has_value(), "reject trailing byte");
    std::vector<std::uint8_t> oversize(max_wire_size + 1, 0);
    check(!decode(oversize).has_value(), "reject oversize wire");
    bad = wire;
    bad[36] = 0xff;
    bad[37] = 0xff;
    check(!decode(bad).has_value(), "reject oversize origin length");

    const auto navigate_reply = reply(requests[0], Status::ok);
    check(!encode(navigate_reply, true).empty(), "encode reply");
    const auto decoded_reply = decode(encode(navigate_reply, true));
    check(decoded_reply && decoded_reply->reply_to == 1 && decoded_reply->status == Status::ok,
          "reply round trip");
    check(encode(reply(requests[0], Status::offer), true).empty(), "reject offer for navigate");
    check(!encode(reply(requests[5], Status::offer), true).empty(), "accept offer for select");
    auto bad_reply = reply(requests[0], Status::ok);
    bad_reply.reply_to = 0;
    check(encode(bad_reply, true).empty(), "reject reply without reply_to");
    auto mismatched = reply(requests[0], Status::ok);
    mismatched.request_id = 2;
    mismatched.reply_to = 1;
    check(!Browser::correlated(requests[0], mismatched), "reject uncorrelated reply");

    // Committed-navigation model: nothing is visible until a correlated commit.
    Browser browser(site);
    check(browser.phase() == Phase::idle, "initial idle");
    check(browser.current_origin() == site, "locked origin");
    check(!browser.has_committed_document(), "initial document not committed");
    check(browser.current_url().empty(), "no visible URL before commit");
    check(browser.document_generation() == 0, "no document generation before commit");
    auto first = browser.submit(requests[0], false);
    check(first.status == Status::ok && browser.phase() == Phase::navigating,
          "initial navigation accepted without gesture");
    check(browser.pending_kind() == Pending::navigate, "pending navigate recorded");
    check(browser.current_url().empty(), "start does not optimistically update URL");
    check(browser.document_generation() == 0, "start does not create a document");
    check(browser.submit(requests[1]).status == Status::busy, "single outstanding command");
    check(browser.submit(requests[0]).status == Status::duplicate, "duplicate request rejected");
    check(browser.submit(request(0, Command::reload)).status == Status::rejected,
          "zero request id rejected");
    check(browser.commit(1, 0, url).status == Status::stale, "commit without bound navigation id rejected");
    check(browser.bind_navigation(1, 0).status == Status::rejected, "zero navigation id rejected");
    check(browser.commit(1, 100, url).status == Status::stale, "commit before bind rejected");
    check(browser.bind_navigation(1, 100).status == Status::ok, "bind navigation id");
    check(browser.bind_navigation(1, 100).status == Status::duplicate, "duplicate bind rejected");
    check(browser.bind_navigation(1, 101).status == Status::rejected, "rebind to other navigation rejected");
    check(browser.commit(1, 101, url).status == Status::stale, "commit with wrong navigation id rejected");
    check(browser.commit(2, 100, url).status == Status::stale, "commit with wrong request id rejected");
    check(browser.current_url().empty(), "rejected commits leave no visible document");
    check(browser.commit(1, 100, url).status == Status::ok, "navigation commits");
    check(browser.current_url() == url, "current URL updated on commit");
    check(browser.document_generation() == 1, "commit creates document generation");
    check(browser.phase() == Phase::idle, "commit returns idle");
    check(browser.submit(request(2, Command::navigate, site, site + "/next"), false).status ==
          Status::rejected, "non-initial navigation needs gesture");
    auto second = browser.submit(request(3, Command::navigate, site, site + "/next"), true);
    check(second.status == Status::ok, "gesture navigation accepted");
    check(browser.current_url() == url, "pending navigation does not change visible URL");
    check(browser.document_generation() == 1, "pending navigation does not create a document");
    check(browser.redirect(3, "https://other.example/").status == Status::rejected,
          "redirect rejected");
    check(browser.current_url() == url, "redirect leaves current URL unchanged");
    check(browser.phase() == Phase::idle, "redirect returns idle");
    check(browser.document_generation() == 1, "redirect leaves generation unchanged");
    check(browser.bind_navigation(3, 102).status == Status::stale, "bind after redirect is stale");

    auto next = browser.submit(request(4, Command::navigate, site, site + "/next"), true);
    check(next.status == Status::ok, "second navigation accepted");
    check(browser.bind_navigation(4, 102).status == Status::ok, "second navigation binds");
    check(browser.commit(4, 102, site + "/next").status == Status::ok, "second navigation commits");
    check(browser.current_url() == site + "/next", "second URL visible after commit");
    check(browser.document_generation() == 2, "second commit creates generation");
    check(browser.history_size() == 2, "history has two entries");

    auto back = browser.submit(request(5, Command::back));
    check(back.status == Status::ok && browser.pending_kind() == Pending::back, "back is pending");
    check(browser.phase() == Phase::navigating, "back enters navigating");
    check(browser.current_url() == site + "/next", "back does not optimistically change URL");
    check(browser.document_generation() == 2, "back does not optimistically change generation");
    check(browser.bind_navigation(5, 103).status == Status::ok, "back binds navigation");
    check(browser.commit(5, 103, url).status == Status::ok, "back commits");
    check(browser.current_url() == url, "back commit restores prior URL");
    check(browser.document_generation() == 3, "back commit creates new generation");

    auto forward = browser.submit(request(6, Command::forward));
    check(forward.status == Status::ok && browser.pending_kind() == Pending::forward, "forward is pending");
    check(browser.current_url() == url, "forward does not optimistically change URL");
    check(browser.bind_navigation(6, 104).status == Status::ok, "forward binds navigation");
    check(browser.commit(6, 104, site + "/next").status == Status::ok, "forward commits");
    check(browser.current_url() == site + "/next", "forward commit restores next URL");
    check(browser.document_generation() == 4, "forward commit creates new generation");
    check(browser.submit(request(7, Command::forward)).status == Status::rejected,
          "forward at end of history rejected");

    auto back_fail = browser.submit(request(7, Command::back));
    check(back_fail.status == Status::ok, "back pending before failure");
    check(browser.bind_navigation(7, 105).status == Status::ok, "failed back binds");
    check(browser.fail_pending(7, 105).status == Status::failed, "failed back reported");
    check(browser.current_url() == site + "/next", "failed back keeps visible URL");
    check(browser.document_generation() == 4, "failed back keeps generation");
    check(browser.phase() == Phase::idle, "failed back returns idle");
    check(browser.submit(request(8, Command::forward)).status == Status::rejected,
          "failed back does not move cursor");

    auto reload = browser.submit(request(8, Command::reload));
    check(reload.status == Status::ok && browser.pending_kind() == Pending::reload, "reload is pending");
    check(browser.current_url() == site + "/next", "reload does not optimistically change URL");
    check(browser.bind_navigation(8, 106).status == Status::ok, "reload binds navigation");
    check(browser.commit(8, 106, site + "/next").status == Status::ok, "same-URL reload commits");
    check(browser.current_url() == site + "/next", "reload commit keeps URL");
    check(browser.document_generation() == 5, "reload creates new generation");
    check(browser.history_size() == 2, "reload does not duplicate history");

    auto reload_fail = browser.submit(request(9, Command::reload));
    check(reload_fail.status == Status::ok, "reload pending before failure");
    check(browser.bind_navigation(9, 107).status == Status::ok, "failed reload binds");
    check(browser.fail_pending(9, 107).status == Status::failed, "failed reload reported");
    check(browser.current_url() == site + "/next", "failed reload keeps visible URL");
    check(browser.document_generation() == 5, "failed reload keeps generation");
    check(browser.submit(request(10, Command::stop)).status == Status::rejected,
          "stop without outstanding navigation rejected");

    auto third = browser.submit(request(10, Command::navigate, site, site + "/third"), true);
    check(third.status == Status::ok, "third navigation accepted");
    check(browser.current_url() == site + "/next", "third navigation not visible before commit");
    check(browser.submit(request(11, Command::stop)).status == Status::cancelled,
          "stop cancels outstanding navigation");
    check(browser.phase() == Phase::idle, "stop returns idle");
    check(browser.current_url() == site + "/next", "stop keeps visible URL");
    check(browser.document_generation() == 5, "stop keeps generation");
    check(browser.commit(10, 108, site + "/third").status == Status::stale,
          "stale commit after stop rejected");
    check(browser.fail_pending(10, 108).status == Status::stale,
          "stale failure after stop rejected");

    check(browser.submit(request(12, Command::select, site, {}, selection)).status == Status::offer,
          "selection offer");
    check(browser.phase() == Phase::selecting, "selection phase");
    check(browser.commit(12, 0, url).status == Status::stale,
          "commit cannot clear selection");
    check(browser.redirect(12, "https://other.example/").status == Status::stale,
          "redirect cannot clear selection");
    check(!browser.take_handoff(12, "https://other.example", selection).has_value(),
          "wrong-origin handoff rejected");
    check(!browser.take_handoff(12, site, "other selection").has_value(),
          "wrong-selection handoff rejected");
    check(!browser.take_handoff(11, site, selection).has_value(),
          "wrong request id handoff rejected");
    auto taken = browser.take_handoff(12, site, selection);
    check(taken && *taken == selection, "selected-only handoff");
    check(!browser.take_handoff(12, site, selection).has_value(), "handoff is one-shot");
    check(!browser.permission_allowed(), "permission denied by default");
    check(!browser.frame_navigation_allowed(url), "frame navigation denied");
    check(!browser.popup_allowed(), "popup denied");

    Browser fresh(site);
    check(fresh.submit(request(1, Command::select, site, {}, selection)).status == Status::rejected,
          "select rejected before any committed document");
    check(fresh.submit(request(1, Command::navigate, site, site + "/other"), false).status ==
          Status::ok, "initial navigation accepted without gesture");

    Browser wrong_target(site);
    check(wrong_target.submit(request(1, Command::navigate, site, url), false).status == Status::ok,
          "wrong target setup");
    check(wrong_target.bind_navigation(1, 200).status == Status::ok, "wrong target bind");
    check(wrong_target.commit(1, 200, site + "/wrong").status == Status::rejected,
          "commit with unexpected target rejected");
    check(wrong_target.current_url().empty() && wrong_target.document_generation() == 0,
          "unexpected target commit leaves no visible document");
    check(wrong_target.phase() == Phase::idle, "unexpected target commit returns idle");

    Browser busy_select(site);
    check(busy_select.submit(request(1, Command::navigate, site, url), false).status == Status::ok,
          "busy select setup");
    check(busy_select.submit(request(2, Command::select, site, {}, selection)).status == Status::busy,
          "select blocked while navigating");
    check(busy_select.bind_navigation(1, 201).status == Status::ok, "busy select bind");
    check(busy_select.commit(1, 201, url).status == Status::ok, "busy select commit");
    check(busy_select.submit(request(3, Command::select, site, {}, selection)).status == Status::offer,
          "select allowed after commit");

    Browser interrupted(site);
    check(interrupted.submit(request(1, Command::navigate, site, site + "/a"), false).status == Status::ok,
          "interrupt setup navigation");
    check(interrupted.bind_navigation(1, 300).status == Status::ok, "interrupt bind");
    check(interrupted.submit(request(2, Command::cancel)).status == Status::cancelled,
          "terminal cancel interrupts active navigation");
    check(interrupted.phase() == Phase::terminal, "terminal cancel state");
    check(interrupted.commit(1, 300, site + "/a").status == Status::failed,
          "old commit fails after terminal cancel");
    check(interrupted.submit(request(3, Command::reload)).status == Status::failed,
          "post-cancel command rejected");

    Browser selection_interrupt(site);
    check(selection_interrupt.submit(request(1, Command::select, site, {}, selection)).status ==
          Status::rejected, "selection interrupt needs committed document");
    check(selection_interrupt.submit(request(1, Command::navigate, site, url), false).status == Status::ok,
          "selection interrupt commit setup");
    check(selection_interrupt.bind_navigation(1, 301).status == Status::ok, "selection interrupt bind");
    check(selection_interrupt.commit(1, 301, url).status == Status::ok, "selection interrupt commit");
    check(selection_interrupt.submit(request(2, Command::select, site, {}, selection)).status ==
          Status::offer, "selection interrupt offer");
    check(selection_interrupt.submit(request(3, Command::cancel)).status == Status::cancelled,
          "terminal cancel interrupts pending selection");
    check(selection_interrupt.phase() == Phase::terminal, "selection cancel terminal state");
    check(!selection_interrupt.take_handoff(2, site, selection).has_value(),
          "cancelled selection cannot be taken");

    Browser selection_stop(site);
    check(selection_stop.submit(request(1, Command::navigate, site, url), false).status == Status::ok,
          "selection stop setup");
    check(selection_stop.bind_navigation(1, 302).status == Status::ok, "selection stop bind");
    check(selection_stop.commit(1, 302, url).status == Status::ok, "selection stop commit");
    check(selection_stop.submit(request(2, Command::select, site, {}, selection)).status == Status::offer,
          "selection stop offer");
    check(selection_stop.submit(request(3, Command::stop)).status == Status::rejected,
          "stop only interrupts active navigation");
    check(selection_stop.phase() == Phase::selecting, "selection remains pending after rejected stop");
    check(selection_stop.submit(request(4, Command::navigate, site, site + "/b"), true).status ==
          Status::busy, "navigation cannot replace pending selection");

    Browser download_browser(site);
    auto download_ok = download_browser.download(url, true);
    check(download_ok.status == Status::ok && download_ok.hide_allowed && download_ok.cancel_required,
          "hide allowed only after cancel success");
    check(!download_ok.handoff_allowed, "download alone does not authorize handoff");
    check(download_browser.download("https://other.example/file", true).status == Status::rejected,
          "download wrong origin rejected");
    check(download_browser.download("not-a-url", true).status == Status::rejected,
          "download malformed URL rejected");
    check(download_browser.download(url, false).status == Status::failed,
          "download cancel failure is terminal failure");
    check(download_browser.phase() == Phase::terminal, "cancel failure terminal state");
    check(!download_browser.download(url, true).hide_allowed, "terminal state never hides download");

    Browser download_select(site);
    check(download_select.submit(request(1, Command::navigate, site, url), false).status == Status::ok,
          "download selection setup");
    check(download_select.bind_navigation(1, 303).status == Status::ok, "download selection bind");
    check(download_select.commit(1, 303, url).status == Status::ok, "download selection commit");
    check(download_select.submit(request(2, Command::select, site, {}, selection)).status == Status::offer,
          "download selection offer");
    auto with_selection = download_select.download(url, true);
    check(with_selection.hide_allowed && with_selection.handoff_allowed,
          "download handoff allowed for current document with selection");
    check(!download_select.download(site + "/other", true).handoff_allowed,
          "download handoff denied for different URL");
    check(download_select.take_handoff(2, site, selection).has_value(),
          "selection survives allowed download");

    Browser overflow(site);
    auto max_nav = overflow.submit(request(std::numeric_limits<std::uint64_t>::max(), Command::navigate,
                                           site, site + "/max"), false);
    check(max_nav.status == Status::ok, "max request id accepted once");
    check(overflow.bind_navigation(std::numeric_limits<std::uint64_t>::max(), 400).status == Status::ok,
          "max navigation binds");
    check(overflow.commit(std::numeric_limits<std::uint64_t>::max(), 400, site + "/max").status ==
          Status::ok, "max navigation commits");
    check(overflow.submit(request(1, Command::reload)).status == Status::failed,
          "exhausted monotonic id space fails closed");
    check(overflow.phase() == Phase::terminal, "overflow terminal state");
    check(overflow.last_request_id() == std::numeric_limits<std::uint64_t>::max(),
          "overflow does not wrap last id");

    Browser history(site);
    std::uint64_t id = 1;
    std::uint64_t nav = 1;
    check(history.submit(request(id, Command::navigate, site, site + "/0"), false).status == Status::ok,
          "history initial navigation");
    check(history.bind_navigation(id, nav).status == Status::ok, "history initial bind");
    check(history.commit(id, nav, site + "/0").status == Status::ok, "history initial completion");
    for (int i = 1; i <= 80; ++i) {
        ++id;
        ++nav;
        const auto result = history.submit(request(id, Command::navigate, site, site + "/" + std::to_string(i)), true);
        check(result.status == Status::ok, "history navigation accepted");
        check(history.bind_navigation(id, nav).status == Status::ok, "history navigation bound");
        check(history.commit(id, nav, site + "/" + std::to_string(i)).status == Status::ok,
              "history navigation completed");
    }
    check(history.history_size() <= history_cap, "history is bounded");
    check(history.history_size() == history_cap, "history reaches cap");

    std::cout << "checks=" << checks << " failures=" << failures << '\n';
    return failures == 0 ? 0 : 1;
}
