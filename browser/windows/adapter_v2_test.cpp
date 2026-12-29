#include "adapter_v2.h"

#include <cstdint>
#include <iostream>
#include <string>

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

// Deterministic fake engine: drives NavigationAdapter with scripted event facts
// and a scripted document source. No WebView2, no COM, no OS calls.
struct FakeEngine {
    Browser browser;
    std::string source;
    NavigationAdapter adapter;

    explicit FakeEngine(const std::string& site)
        : browser(site), adapter(browser, [this]() { return source; }) {}

    Result submit(const Message& m, bool gesture = false) { return adapter.submit(m, gesture); }
    Result start(std::uint64_t nav, const std::string& uri, bool redirected = false,
                 bool top = true) {
        return adapter.on_navigation_starting(nav, uri, redirected, top);
    }
    Result source_changed(bool is_new) { return adapter.on_source_changed(is_new); }
    Result content(std::uint64_t nav, bool error = false) {
        return adapter.on_content_loading(nav, error);
    }
    Result completed(std::uint64_t nav, bool success = true, std::int32_t status = 0) {
        return adapter.on_navigation_completed(nav, success, status);
    }
    Result download(const std::string& url, bool cancel_ok) {
        return adapter.on_download_starting(url, cancel_ok);
    }
    // Positive event sequence for one navigation that was already submitted.
    Result commit_sequence(std::uint64_t nav, const std::string& uri) {
        source = uri;
        auto r = start(nav, uri);
        if (r.status != Status::ok) return r;
        r = source_changed(true);
        if (r.status != Status::ok) return r;
        r = content(nav);
        if (r.status != Status::ok) return r;
        return completed(nav);
    }
    // Submits the first (no gesture needed) navigate command, then its events.
    Result navigate_commit(std::uint64_t request_id, std::uint64_t nav, const std::string& uri) {
        auto r = submit(request(request_id, Command::navigate, browser.current_origin(), uri));
        if (r.status != Status::ok) return r;
        return commit_sequence(nav, uri);
    }
};
} // namespace

int main() {
    const std::string site = "https://public.example";
    const std::string url = site + "/page";
    const std::string next = site + "/next";
    const std::string selection = "Selected text";

    // Happy path: commit only after the full document lease.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok,
              "navigate accepted");
        check(e.browser.current_url().empty() && e.browser.document_generation() == 0,
              "start does not expose provisional document");
        check(e.start(10, url).status == Status::ok, "top-level start binds");
        check(e.browser.current_url().empty(), "bound start still not visible");
        check(e.source_changed(true).status == Status::ok, "new document signal");
        check(e.content(10).status == Status::ok, "content loading");
        check(e.browser.current_url().empty(), "still not visible before completion");
        e.source = url;
        check(e.completed(10).status == Status::ok, "completion commits");
        check(e.browser.current_url() == url, "committed URL visible");
        check(e.browser.document_generation() == 1, "generation incremented");
        check(e.browser.phase() == Phase::idle, "idle after commit");
        check(!e.adapter.has_lease(), "lease cleared after commit");
    }

    // Completion without a new-document signal (e.g. 204 / no content) does not commit.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "204 setup");
        check(e.start(11, url).status == Status::ok, "204 bind");
        check(e.content(11).status == Status::ok, "204 content loading");
        e.source = url;
        check(e.completed(11).status == Status::rejected, "completion without new document rejected");
        check(e.browser.current_url().empty() && e.browser.document_generation() == 0,
              "204 exposes no document");
        check(e.browser.phase() == Phase::idle, "204 returns idle");
    }

    // Out-of-order: completion arrives before the document signals.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "order setup");
        check(e.start(12, url).status == Status::ok, "order bind");
        e.source = url;
        check(e.completed(12).status == Status::rejected, "early completion rejected");
        check(e.source_changed(true).status == Status::stale, "late source signal is stale");
        check(e.content(12).status == Status::stale, "late content signal is stale");
        check(e.browser.current_url().empty() && e.browser.document_generation() == 0,
              "out-of-order exposes no document");
    }

    // Source changed for the wrong navigation / duplicate completion.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "wrong id setup");
        check(e.start(13, url).status == Status::ok, "wrong id bind");
        check(e.content(99).status == Status::stale, "content for other navigation stale");
        check(e.source_changed(true).status == Status::ok, "source signal accepted");
        check(e.completed(99).status == Status::stale, "completion for other navigation stale");
        check(e.browser.phase() == Phase::navigating, "wrong-id completion leaves navigation pending");
        check(e.content(13).status == Status::ok, "bound content loading");
        e.source = url;
        check(e.completed(13).status == Status::ok, "bound completion commits");
        check(e.completed(13).status == Status::stale, "duplicate completion stale");
        check(e.browser.document_generation() == 1, "duplicate completion does not recommit");
    }

    // Error page and failed completion never commit.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "error setup");
        check(e.start(14, url).status == Status::ok, "error bind");
        check(e.source_changed(true).status == Status::ok, "error source signal");
        check(e.content(14, true).status == Status::rejected, "error page content rejected");
        e.source = url;
        check(e.completed(14).status == Status::rejected, "error page completion rejected");
        check(e.browser.current_url().empty() && e.browser.document_generation() == 0,
              "error page exposes no document");
    }
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "fail setup");
        check(e.start(15, url).status == Status::ok, "fail bind");
        check(e.source_changed(true).status == Status::ok, "fail source signal");
        check(e.content(15).status == Status::ok, "fail content loading");
        check(e.completed(15, false, 0).status == Status::failed, "failed completion reported");
        check(e.browser.current_url().empty() && e.browser.document_generation() == 0,
              "failed completion exposes no document");
        check(e.browser.phase() == Phase::idle, "failed completion returns idle");
    }

    // Redirect and wrong-origin / non-top-level starts fail closed.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "redirect setup");
        check(e.start(16, url, true).status == Status::rejected, "redirected start rejected");
        check(e.browser.phase() == Phase::idle && e.browser.current_url().empty(),
              "redirect leaves no visible document");
    }
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "origin setup");
        check(e.start(17, "https://other.example/x").status == Status::rejected, "cross-origin start rejected");
        check(e.browser.phase() == Phase::idle, "cross-origin start clears pending");
    }
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "frame setup");
        check(e.start(18, url, false, false).status == Status::rejected, "non-top-level start rejected");
        check(e.browser.phase() == Phase::navigating, "frame start does not clear top-level pending");
        check(e.start(19, url).status == Status::ok, "top-level start still binds");
    }
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "target setup");
        check(e.start(20, site + "/other").status == Status::rejected, "start for unexpected target rejected");
        check(e.browser.phase() == Phase::idle, "unexpected target clears pending");
    }

    // Committed source mismatch at completion time.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::navigate, site, url)).status == Status::ok, "source mismatch setup");
        check(e.start(21, url).status == Status::ok, "source mismatch bind");
        check(e.source_changed(true).status == Status::ok, "source mismatch signal");
        check(e.content(21).status == Status::ok, "source mismatch content");
        e.source = site + "/elsewhere";
        check(e.completed(21).status == Status::rejected, "source mismatch rejected");
        check(e.browser.current_url().empty() && e.browser.document_generation() == 0,
              "source mismatch exposes no document");
    }

    // Back / forward / reload are pending and commit only on real completion.
    {
        FakeEngine e(site);
        check(e.navigate_commit(1, 30, url).status == Status::ok, "base commit");
        check(e.browser.document_generation() == 1, "base generation");
        check(e.submit(request(2, Command::navigate, site, next), true).status == Status::ok, "second navigate");
        check(e.commit_sequence(31, next).status == Status::ok, "second commit");
        check(e.browser.current_url() == next && e.browser.document_generation() == 2, "second visible");

        check(e.submit(request(3, Command::back)).status == Status::ok, "back pending");
        check(e.browser.current_url() == next, "back not optimistic");
        check(e.browser.document_generation() == 2, "back generation unchanged before commit");
        check(e.start(32, url).status == Status::ok, "back start binds");
        check(e.source_changed(true).status == Status::ok, "back new document");
        check(e.content(32).status == Status::ok, "back content");
        e.source = url;
        check(e.completed(32).status == Status::ok, "back commits");
        check(e.browser.current_url() == url && e.browser.document_generation() == 3, "back visible after commit");

        check(e.submit(request(4, Command::forward)).status == Status::ok, "forward pending");
        check(e.browser.current_url() == url, "forward not optimistic");
        e.source = next;
        check(e.start(33, next).status == Status::ok, "forward bind");
        check(e.source_changed(true).status == Status::ok, "forward new document");
        check(e.content(33).status == Status::ok, "forward content");
        check(e.completed(33).status == Status::ok, "forward commits");
        check(e.browser.current_url() == next && e.browser.document_generation() == 4, "forward visible after commit");

        check(e.submit(request(5, Command::reload)).status == Status::ok, "reload pending");
        check(e.browser.current_url() == next && e.browser.document_generation() == 4, "reload not optimistic");
        check(e.start(34, next).status == Status::ok, "reload bind");
        check(e.source_changed(true).status == Status::ok, "reload new document");
        check(e.content(34).status == Status::ok, "reload content");
        e.source = next;
        check(e.completed(34).status == Status::ok, "same-URL reload commits");
        check(e.browser.current_url() == next && e.browser.document_generation() == 5, "reload new generation");
    }

    // Failed go-back and failed reload keep the visible document.
    {
        FakeEngine e(site);
        check(e.navigate_commit(1, 40, url).status == Status::ok, "fail-back base");
        check(e.submit(request(2, Command::navigate, site, next), true).status == Status::ok, "fail-back second");
        check(e.commit_sequence(41, next).status == Status::ok, "fail-back second commit");
        check(e.submit(request(3, Command::back)).status == Status::ok, "fail-back pending");
        check(e.start(42, url).status == Status::ok, "fail-back bind");
        check(e.source_changed(true).status == Status::ok, "fail-back signal");
        check(e.content(42).status == Status::ok, "fail-back content");
        check(e.completed(42, false, 0).status == Status::failed, "failed go-back completes as failure");
        check(e.browser.current_url() == next && e.browser.document_generation() == 2,
              "failed go-back keeps visible document");
        check(e.submit(request(4, Command::forward)).status == Status::rejected,
              "failed go-back keeps cursor");
        check(e.submit(request(5, Command::reload)).status == Status::ok, "failed-reload pending");
        check(e.start(43, next).status == Status::ok, "failed-reload bind");
        check(e.source_changed(true).status == Status::ok, "failed-reload signal");
        check(e.content(43).status == Status::ok, "failed-reload content");
        check(e.completed(43, false, 0).status == Status::failed, "failed reload reported");
        check(e.browser.current_url() == next && e.browser.document_generation() == 2,
              "failed reload keeps visible document");
    }

    // Stop mid-navigation and stale callbacks.
    {
        FakeEngine e(site);
        check(e.navigate_commit(1, 50, url).status == Status::ok, "stop base");
        check(e.submit(request(2, Command::navigate, site, next), true).status == Status::ok, "stop navigate");
        check(e.start(51, next).status == Status::ok, "stop bind");
        check(e.submit(request(3, Command::stop)).status == Status::cancelled, "stop cancels pending");
        check(e.browser.current_url() == url && e.browser.document_generation() == 1, "stop keeps visible document");
        check(e.source_changed(true).status == Status::stale, "source signal after stop stale");
        check(e.content(51).status == Status::stale, "content after stop stale");
        check(e.completed(51).status == Status::stale, "completion after stop stale");
        check(e.browser.current_url() == url && e.browser.document_generation() == 1,
              "stale callbacks after stop change nothing");
    }

    // Terminal cancel with pending navigation.
    {
        FakeEngine e(site);
        check(e.navigate_commit(1, 60, url).status == Status::ok, "cancel base");
        check(e.submit(request(2, Command::navigate, site, next), true).status == Status::ok, "cancel navigate");
        check(e.start(61, next).status == Status::ok, "cancel bind");
        check(e.submit(request(3, Command::cancel)).status == Status::cancelled, "terminal cancel");
        check(e.browser.phase() == Phase::terminal, "terminal phase");
        check(e.completed(61).status == Status::failed, "completion after terminal cancel fails");
        check(e.browser.current_url() == url && e.browser.document_generation() == 1,
              "terminal cancel keeps last committed document");
    }

    // Selection keyed to document generation, exact request, one-shot.
    {
        FakeEngine e(site);
        check(e.submit(request(1, Command::select, site, {}, selection)).status == Status::rejected,
              "selection rejected before first commit");
        check(e.navigate_commit(1, 70, url).status == Status::ok, "selection base");
        check(e.submit(request(2, Command::select, site, {}, selection)).status == Status::offer,
              "selection offered on committed document");
        check(e.submit(request(3, Command::navigate, site, next), true).status == Status::busy,
              "navigation blocked while selection pending");
        auto taken = e.browser.take_handoff(2, site, selection);
        check(taken && *taken == selection, "handoff exact and selected-only");
        check(!e.browser.take_handoff(2, site, selection).has_value(), "handoff one-shot");

        check(e.submit(request(4, Command::select, site, {}, selection)).status == Status::offer,
              "second selection offered");
        check(e.submit(request(5, Command::cancel)).status == Status::cancelled,
              "cancel clears pending selection");
        check(!e.browser.take_handoff(4, site, selection).has_value(), "cancelled selection not takeable");
    }

    // Download: cancel success required before hide; handoff separate.
    {
        FakeEngine e(site);
        check(e.navigate_commit(1, 80, url).status == Status::ok, "download base");
        check(e.submit(request(2, Command::select, site, {}, selection)).status == Status::offer,
              "download selection");
        auto ok = e.download(url, true);
        check(ok.status == Status::ok && ok.cancel_required && ok.hide_allowed,
              "download hide only after cancel success");
        check(ok.handoff_allowed, "download handoff allowed for current document and selection");
        auto wrong = e.download(site + "/other", true);
        check(wrong.status == Status::ok && wrong.hide_allowed && !wrong.handoff_allowed,
              "download hide allowed but handoff denied for other URL");
        auto bad = e.download("not-a-url", true);
        check(bad.status == Status::rejected && !bad.hide_allowed && !bad.handoff_allowed,
              "malformed download URL never hides or hands off");
        auto fail = e.download(url, false);
        check(fail.status == Status::failed && !fail.hide_allowed && !fail.handoff_allowed,
              "download cancel failure never hides");
        check(e.browser.phase() == Phase::terminal, "download cancel failure terminal");
        auto after = e.download(url, true);
        check(!after.hide_allowed && !after.handoff_allowed, "terminal state never hides download");
    }

    // Selection tied to the current document generation; reload advances it.
    {
        FakeEngine e(site);
        check(e.navigate_commit(1, 90, url).status == Status::ok, "gen base");
        check(e.submit(request(2, Command::select, site, {}, selection)).status == Status::offer,
              "gen selection");
        check(e.browser.commit(2, 0, url).status == Status::stale, "selection blocks commit");
        auto d = e.download(url, true);
        check(d.handoff_allowed, "matching generation handoff allowed");
        check(e.browser.take_handoff(2, site, selection).has_value(), "handoff taken");
        check(e.submit(request(3, Command::reload)).status == Status::ok, "reload pending after handoff");
        check(e.commit_sequence(91, url).status == Status::ok, "reload commits new generation");
        check(e.browser.document_generation() == 2, "generation advanced");
        check(e.submit(request(4, Command::select, site, {}, selection)).status == Status::offer,
              "selection on new generation");
        auto d2 = e.download(url, true);
        check(d2.handoff_allowed, "handoff allowed on current generation");
    }

    std::cout << "checks=" << checks << " failures=" << failures << '\n';
    return failures == 0 ? 0 : 1;
}
