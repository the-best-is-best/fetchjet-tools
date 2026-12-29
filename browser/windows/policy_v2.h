#pragma once

#include "contract_v2.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fjbrowser::v2 {

constexpr std::size_t history_cap = 64;

enum class Phase { idle, navigating, selecting, terminal };
enum class Pending { none, navigate, back, forward, reload };

struct Result {
    Status status{Status::rejected};
    std::uint64_t request_id{};
    std::uint64_t reply_to{};
    bool cancel_required{false};
    bool hide_allowed{false};
    bool handoff_allowed{false};
};

// Pure committed-navigation model. A command only records a pending action;
// the visible document (current_url_, history cursor, document generation)
// changes exclusively in commit(), after a correlated successful top-level
// navigation with a bound navigation id and the exact expected target URL.
class Browser {
    std::string current_origin_;
    std::string current_url_;
    std::vector<std::string> history_;
    std::size_t cursor_{};
    std::uint64_t generation_{};
    std::uint64_t last_id_{};
    std::uint64_t outstanding_{};
    Phase phase_{Phase::idle};
    Pending pending_{Pending::none};
    std::string pending_target_;
    std::uint64_t pending_navigation_{};
    bool initial_{true};
    bool handoff_pending_{false};
    std::uint64_t handoff_id_{};
    std::uint64_t handoff_generation_{};
    std::string handoff_origin_;
    std::string handoff_selection_;

    static std::string normalized(std::string_view url, std::string_view site) {
        std::string value(url);
        if (value.size() == site.size()) value.push_back('/');
        return value;
    }

    void clear_selection() {
        handoff_pending_ = false;
        handoff_id_ = 0;
        handoff_generation_ = 0;
        handoff_origin_.clear();
        handoff_selection_.clear();
    }

    void clear_pending() {
        outstanding_ = 0;
        pending_ = Pending::none;
        pending_target_.clear();
        pending_navigation_ = 0;
        clear_selection();
        if (phase_ != Phase::terminal) phase_ = Phase::idle;
    }

    void terminate() {
        phase_ = Phase::terminal;
        clear_pending();
    }

    void push_history(const std::string& url) {
        if (!history_.empty()) history_.resize(cursor_ + 1);
        history_.push_back(url);
        if (history_.size() > history_cap) history_.erase(history_.begin());
        cursor_ = history_.size() - 1;
    }

    Result begin_pending(std::uint64_t id, Pending kind, std::string target) {
        last_id_ = id;
        outstanding_ = id;
        pending_ = kind;
        pending_target_ = std::move(target);
        pending_navigation_ = 0;
        clear_selection();
        phase_ = Phase::navigating;
        return {Status::ok, id, 0};
    }

public:
    explicit Browser(std::string_view initial_url) {
        const auto site = origin(initial_url);
        if (site.empty() || !valid_url(initial_url, site)) {
            terminate();
            return;
        }
        current_origin_ = site;
    }

    const std::string& current_origin() const { return current_origin_; }
    const std::string& current_url() const { return current_url_; }
    Phase phase() const { return phase_; }
    std::uint64_t outstanding() const { return outstanding_; }
    std::uint64_t last_request_id() const { return last_id_; }
    std::size_t history_size() const { return history_.size(); }
    std::uint64_t document_generation() const { return generation_; }
    bool has_committed_document() const { return generation_ != 0; }
    Pending pending_kind() const { return pending_; }
    const std::string& pending_target() const { return pending_target_; }
    std::uint64_t pending_navigation() const { return pending_navigation_; }

    Result submit(const Message& request, bool user_gesture = false) {
        if (phase_ == Phase::terminal) return {Status::failed, request.request_id, 0};
        if (!validate(request, false)) return {Status::rejected, request.request_id, 0};
        if (last_id_ == std::numeric_limits<std::uint64_t>::max()) {
            terminate();
            return {Status::failed, request.request_id, 0};
        }
        if (request.request_id <= last_id_) {
            return {request.request_id == last_id_ ? Status::duplicate : Status::stale,
                    request.request_id, 0};
        }

        if (request.command == Command::cancel) {
            last_id_ = request.request_id;
            terminate();
            return {Status::cancelled, request.request_id, 0};
        }

        if (request.command == Command::stop) {
            if (phase_ != Phase::navigating || outstanding_ == 0)
                return {Status::rejected, request.request_id, 0};
            last_id_ = request.request_id;
            clear_pending();
            return {Status::cancelled, request.request_id, 0};
        }

        if (outstanding_ != 0) return {Status::busy, request.request_id, 0};

        switch (request.command) {
        case Command::navigate: {
            if (request.origin != current_origin_ || !valid_url(request.url, current_origin_))
                return {Status::rejected, request.request_id, 0};
            if (!initial_ && !user_gesture) return {Status::rejected, request.request_id, 0};
            auto target = normalized(request.url, current_origin_);
            initial_ = false;
            return begin_pending(request.request_id, Pending::navigate, std::move(target));
        }
        case Command::back:
            if (cursor_ == 0) return {Status::rejected, request.request_id, 0};
            return begin_pending(request.request_id, Pending::back, history_[cursor_ - 1]);
        case Command::forward:
            if (cursor_ + 1 >= history_.size()) return {Status::rejected, request.request_id, 0};
            return begin_pending(request.request_id, Pending::forward, history_[cursor_ + 1]);
        case Command::reload:
            if (current_url_.empty()) return {Status::rejected, request.request_id, 0};
            return begin_pending(request.request_id, Pending::reload, current_url_);
        case Command::select:
            if (phase_ != Phase::idle) return {Status::rejected, request.request_id, 0};
            if (request.origin != current_origin_ || !valid_selection(request.selection) ||
                generation_ == 0)
                return {Status::rejected, request.request_id, 0};
            last_id_ = request.request_id;
            outstanding_ = request.request_id;
            handoff_pending_ = true;
            handoff_id_ = request.request_id;
            handoff_generation_ = generation_;
            handoff_origin_ = request.origin;
            handoff_selection_ = request.selection;
            phase_ = Phase::selecting;
            return {Status::offer, request.request_id, 0};
        case Command::stop:
        case Command::cancel:
            break;
        }
        return {Status::unsupported, request.request_id, 0};
    }

    // Binds the WebView2 navigation id to the single pending navigation.
    Result bind_navigation(std::uint64_t request_id, std::uint64_t navigation_id) {
        if (phase_ == Phase::terminal) return {Status::failed, request_id, 0};
        if (phase_ != Phase::navigating || outstanding_ == 0 || request_id != outstanding_ ||
            pending_ == Pending::none)
            return {Status::stale, request_id, 0};
        if (navigation_id == 0) return {Status::rejected, request_id, 0};
        if (pending_navigation_ != 0)
            return {pending_navigation_ == navigation_id ? Status::duplicate : Status::rejected,
                    request_id, 0};
        pending_navigation_ = navigation_id;
        return {Status::ok, request_id, 0};
    }

    // Commits the pending navigation as the visible document. Requires the
    // bound navigation id and the exact expected same-origin target URL.
    Result commit(std::uint64_t request_id, std::uint64_t navigation_id,
                  std::string_view committed_url) {
        if (phase_ == Phase::terminal) return {Status::failed, request_id, 0};
        if (phase_ != Phase::navigating || outstanding_ == 0 || request_id != outstanding_ ||
            pending_ == Pending::none || pending_navigation_ == 0 ||
            navigation_id != pending_navigation_)
            return {Status::stale, request_id, 0};
        if (!valid_url(committed_url, current_origin_) || committed_url != pending_target_) {
            clear_pending();
            return {Status::rejected, request_id, 0};
        }
        if (generation_ == std::numeric_limits<std::uint64_t>::max()) {
            terminate();
            return {Status::failed, request_id, 0};
        }
        switch (pending_) {
        case Pending::navigate:
            push_history(std::string(committed_url));
            break;
        case Pending::back:
            --cursor_;
            break;
        case Pending::forward:
            ++cursor_;
            break;
        case Pending::reload:
        case Pending::none:
            break;
        }
        current_url_ = std::string(committed_url);
        ++generation_;
        clear_pending();
        return {Status::ok, request_id, 0};
    }

    // Records a failed or abandoned pending navigation without touching the
    // visible document, history cursor or generation.
    Result fail_pending(std::uint64_t request_id, std::uint64_t navigation_id) {
        if (phase_ == Phase::terminal) return {Status::failed, request_id, 0};
        if (phase_ != Phase::navigating || outstanding_ == 0 || request_id != outstanding_ ||
            pending_ == Pending::none)
            return {Status::stale, request_id, 0};
        if (navigation_id != 0 && pending_navigation_ != 0 &&
            navigation_id != pending_navigation_)
            return {Status::stale, request_id, 0};
        clear_pending();
        return {Status::failed, request_id, 0};
    }

    Result redirect(std::uint64_t id, std::string_view target) {
        (void)target;
        if (phase_ == Phase::terminal) return {Status::failed, id, 0};
        if (phase_ != Phase::navigating || outstanding_ == 0 || id != outstanding_ ||
            pending_ == Pending::none)
            return {Status::stale, id, 0};
        clear_pending();
        return {Status::rejected, id, 0};
    }

    std::optional<std::string> take_handoff(std::uint64_t id, std::string_view origin_value,
                                            std::string_view selection) {
        if (phase_ != Phase::selecting || !handoff_pending_ || outstanding_ == 0 ||
            id != outstanding_ || id != handoff_id_ || origin_value != current_origin_ ||
            origin_value != handoff_origin_ || selection != handoff_selection_ ||
            !valid_selection(selection) || generation_ == 0 ||
            generation_ != handoff_generation_)
            return std::nullopt;
        auto result = std::exchange(handoff_selection_, {});
        clear_pending();
        return result;
    }

    Result download(std::string_view url, bool cancel_succeeded) {
        Result result;
        result.cancel_required = true;
        if (phase_ == Phase::terminal) {
            result.status = Status::failed;
            return result;
        }
        if (!cancel_succeeded) {
            terminate();
            result.status = Status::failed;
            return result;
        }
        if (!valid_url(url, current_origin_)) {
            result.status = Status::rejected;
            return result;
        }
        result.status = Status::ok;
        result.hide_allowed = true;
        result.handoff_allowed = phase_ == Phase::selecting && handoff_pending_ &&
                                 handoff_origin_ == current_origin_ && url == current_url_ &&
                                 generation_ != 0 && generation_ == handoff_generation_;
        return result;
    }

    bool permission_allowed() const { return false; }
    bool frame_navigation_allowed(std::string_view) const { return false; }
    bool popup_allowed() const { return false; }

    static bool correlated(const Message& request, const Message& reply) {
        return validate(request, false) && validate(reply, true) &&
               reply.request_id == request.request_id && reply.reply_to == request.request_id &&
               reply.command == request.command && reply.origin == request.origin &&
               reply.url == request.url && reply.selection == request.selection;
    }
};

} // namespace fjbrowser::v2
