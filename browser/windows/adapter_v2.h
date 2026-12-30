#pragma once

#include "policy_v2.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace fjbrowser::v2 {

// Pure event-correlation adapter for the committed-navigation model.
//
// It contains no COM, no WebView2 headers and no OS calls. A real WebView2
// adapter later maps ICoreWebView2 events onto these methods.
//
// WebView2's NavigationCompleted is NOT proof that a new visible top-level
// document was rendered: it also fires for failed or canceled navigations,
// error pages, 204/no-content responses and same-document navigations, and it
// says nothing about paint/visibility. The adapter therefore commits only
// when the full document lease below is satisfied:
//   1. NavigationStarting bound to the single pending command: top-level,
//      not redirected, same origin, exact expected target URL.
//   2. SourceChanged with IsNewDocument == true while that lease is bound.
//   3. ContentLoading for the bound navigation id with IsErrorPage == false.
//   4. NavigationCompleted for the bound navigation id with IsSuccess == true
//      and WebErrorStatus == 0.
//   5. The document source read at commit time equals the expected target.
// Anything else fails closed without touching the committed document.
class NavigationAdapter {
public:
    using SourceReader = std::function<std::string()>;

    struct DocumentLease {
        std::uint64_t request_id{};
        std::uint64_t navigation_id{};
        Pending kind{Pending::none};
        std::string target;
        std::uint64_t start_generation{};
        bool new_document{false};
        bool content_loaded{false};
        bool error_page{false};
    };

    NavigationAdapter(Browser& browser, SourceReader read_source)
        : browser_(browser), read_source_(std::move(read_source)) {}

    Browser& browser() { return browser_; }
    const Browser& browser() const { return browser_; }
    bool has_lease() const { return lease_.has_value(); }

    Result submit(const Message& request, bool user_gesture = false) {
        auto result = browser_.submit(request, user_gesture);
        if (result.status == Status::ok || result.status == Status::cancelled) lease_.reset();
        return result;
    }

    // Top-level navigation start reported by the engine.
    Result on_navigation_starting(std::uint64_t navigation_id, std::string_view uri,
                                  bool is_redirected, bool is_top_level) {
        if (browser_.phase() != Phase::navigating || browser_.outstanding() == 0 ||
            browser_.pending_kind() == Pending::none)
            return {Status::stale, browser_.outstanding(), 0};
        const auto request_id = browser_.outstanding();
        if (!is_top_level) return {Status::rejected, request_id, 0};
        if (is_redirected || navigation_id == 0) {
            browser_.redirect(request_id, uri);
            lease_.reset();
            return {Status::rejected, request_id, 0};
        }
        if (lease_) {
            // A second top-level start supersedes the bound lease: fail closed.
            browser_.fail_pending(request_id, lease_->navigation_id);
            lease_.reset();
            return {Status::rejected, request_id, 0};
        }
        if (!valid_url(uri, browser_.current_origin()) || uri != browser_.pending_target()) {
            browser_.fail_pending(request_id, 0);
            lease_.reset();
            return {Status::rejected, request_id, 0};
        }
        const auto bound = browser_.bind_navigation(request_id, navigation_id);
        if (bound.status != Status::ok) return bound;
        DocumentLease lease;
        lease.request_id = request_id;
        lease.navigation_id = navigation_id;
        lease.kind = browser_.pending_kind();
        lease.target = browser_.pending_target();
        lease.start_generation = browser_.document_generation();
        lease_ = std::move(lease);
        return {Status::ok, request_id, 0};
    }

    // SourceChanged has no navigation id; it only counts while a lease is bound.
    Result on_source_changed(bool is_new_document) {
        if (!lease_ || browser_.phase() != Phase::navigating)
            return {Status::stale, browser_.outstanding(), 0};
        if (is_new_document) lease_->new_document = true;
        return {Status::ok, lease_->request_id, 0};
    }

    Result on_content_loading(std::uint64_t navigation_id, bool is_error_page) {
        if (!lease_ || navigation_id != lease_->navigation_id ||
            browser_.phase() != Phase::navigating)
            return {Status::stale, browser_.outstanding(), 0};
        if (is_error_page) {
            lease_->error_page = true;
            return {Status::rejected, lease_->request_id, 0};
        }
        lease_->content_loaded = true;
        return {Status::ok, lease_->request_id, 0};
    }

    Result on_navigation_completed(std::uint64_t navigation_id, bool is_success,
                                   std::int32_t web_error_status) {
        if (browser_.phase() == Phase::terminal)
            return {Status::failed, browser_.outstanding(), 0};
        if (!lease_ || browser_.phase() != Phase::navigating ||
            navigation_id != lease_->navigation_id ||
            browser_.outstanding() != lease_->request_id)
            return {Status::stale, browser_.outstanding(), 0};
        const auto request_id = lease_->request_id;
        const auto bound_id = lease_->navigation_id;
        if (!is_success || web_error_status != 0) {
            browser_.fail_pending(request_id, bound_id);
            lease_.reset();
            return {Status::failed, request_id, 0};
        }
        // WebView2 does not raise SourceChanged when a reload keeps the same
        // URL, so a reload is proven by its bound start, non-error content
        // load and successful completion instead of a new-document signal.
        const bool new_document_evidence =
            lease_->new_document || lease_->kind == Pending::reload;
        if (lease_->error_page || !new_document_evidence || !lease_->content_loaded) {
            browser_.fail_pending(request_id, bound_id);
            lease_.reset();
            return {Status::rejected, request_id, 0};
        }
        const auto source = read_source_ ? read_source_() : std::string{};
        if (source != lease_->target || !valid_url(source, browser_.current_origin())) {
            browser_.fail_pending(request_id, bound_id);
            lease_.reset();
            return {Status::rejected, request_id, 0};
        }
        const auto committed = browser_.commit(request_id, bound_id, source);
        lease_.reset();
        return committed;
    }

    // Called only after the native download was canceled and the cancel call
    // itself succeeded. hide_allowed is the sole permission to hide the
    // download UI; handoff_allowed is separate and requires the current
    // committed document generation plus a matching pending selection.
    Result on_download_starting(std::string_view url, bool cancel_succeeded) {
        return browser_.download(url, cancel_succeeded);
    }

private:
    Browser& browser_;
    SourceReader read_source_;
    std::optional<DocumentLease> lease_;
};

} // namespace fjbrowser::v2
