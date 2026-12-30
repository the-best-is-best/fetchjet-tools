#pragma once
#include "contract.h"
#include <charconv>
#include <chrono>

namespace fjbrowser {
inline bool supported(std::string_view text) {
    std::array<unsigned, 4> v{};
    for (auto &part : v) {
        if (text.empty()) return false;
        auto end = text.data() + text.size();
        auto [next, ec] = std::from_chars(text.data(), end, part);
        if (ec != std::errc{}) return false;
        if (&part == &v.back()) return next == end && v >= std::array<unsigned, 4>{131, 0, 2903, 40};
        if (next == end || *next != '.') return false;
        text.remove_prefix(next - text.data() + 1);
    }
    return false;
}

class Navigation {
    std::string site, initial, direct;
    std::uint64_t last = 0;
    bool enabled = true;
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline = Clock::time_point::max();
public:
    explicit Navigation(const std::string &url) : site(origin(url)), initial(url) {
        if (!site.empty() && initial[site.size()] != '/') initial.insert(site.size(), "/");
    }
    bool get(std::string_view method, std::string_view url) const {
        return enabled && !site.empty() && method == "GET" && origin(url) == site;
    }
    bool start(const std::string &url, std::uint64_t id, bool gesture, bool redirect) {
        direct.clear();
        deadline = Clock::time_point::max();
        bool first = !initial.empty() && initial == url;
        initial.clear();
        if (!id || !get("GET", url) || redirect || id <= last || (!first && !gesture)) return false;
        last = id;
        if (candidate(site, url)) direct = url;
        return true;
    }
    void completed(std::uint64_t id, bool aborted = false) {
        if (last != id) return;
        if (aborted && deadline == Clock::time_point::max())
            deadline = Clock::now() + std::chrono::seconds(2);
        else direct.clear();
    }
    void revoke() { enabled = false; direct.clear(); }
    bool attachment(const std::string &url) {
        auto exact = std::exchange(direct, {});
        return enabled && Clock::now() < deadline && !exact.empty() && exact == url;
    }
};
}
