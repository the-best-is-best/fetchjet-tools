#pragma once

#include "contract.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fjbrowser::v2 {

constexpr std::uint32_t magic = 0x32424a46; // little-endian bytes "FJB2"
constexpr std::uint16_t version = 2;
constexpr std::size_t capacity = 2048;
constexpr std::size_t header_size = 44;
constexpr std::size_t max_wire_size = header_size + 3 * capacity;

enum class Command : std::uint16_t {
    navigate = 1,
    back = 2,
    forward = 3,
    reload = 4,
    stop = 5,
    select = 6,
    cancel = 7,
};

enum class Status : std::uint16_t {
    ok = 0,
    rejected = 1,
    stale = 2,
    duplicate = 3,
    busy = 4,
    unsupported = 5,
    cancelled = 6,
    failed = 7,
    offer = 8,
};

struct Message {
    std::uint64_t request_id{};
    std::uint64_t reply_to{};
    Command command{};
    Status status{};
    bool reply{};
    std::string origin;
    std::string url;
    std::string selection;
};

inline bool known(Command command) {
    return static_cast<std::uint16_t>(command) >= static_cast<std::uint16_t>(Command::navigate) &&
           static_cast<std::uint16_t>(command) <= static_cast<std::uint16_t>(Command::cancel);
}

inline bool known(Status status) {
    return static_cast<std::uint16_t>(status) <= static_cast<std::uint16_t>(Status::offer);
}

inline bool valid_origin(std::string_view value) {
    return !value.empty() && value.size() <= capacity && fjbrowser::origin(value) == value;
}

inline bool valid_url(std::string_view url, std::string_view origin) {
    return !origin.empty() && url.size() <= capacity && fjbrowser::origin(url) == origin;
}

inline bool valid_selection(std::string_view value) {
    if (value.empty() || value.size() > capacity) return false;
    std::size_t i = 0;
    while (i < value.size()) {
        const auto c = static_cast<unsigned char>(value[i]);
        if (c < 0x80) {
            if (c < 0x20 || c == 0x7f) return false;
            ++i;
            continue;
        }
        std::size_t len = 0;
        std::uint32_t cp = 0;
        if (c >= 0xc2 && c <= 0xdf) { len = 2; cp = c & 0x1f; }
        else if (c >= 0xe0 && c <= 0xef) { len = 3; cp = c & 0x0f; }
        else if (c >= 0xf0 && c <= 0xf4) { len = 4; cp = c & 0x07; }
        else return false;
        if (i + len > value.size()) return false;
        for (std::size_t j = 1; j < len; ++j) {
            const auto b = static_cast<unsigned char>(value[i + j]);
            if ((b & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (b & 0x3f);
        }
        if (len == 2 && cp < 0x80) return false;
        if (len == 3 && (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))) return false;
        if (len == 4 && (cp < 0x10000 || cp > 0x10ffff)) return false;
        i += len;
    }
    return true;
}

inline bool reply_status_allowed(Command command, Status status) {
    if (!known(command) || !known(status)) return false;
    if (status == Status::offer) return command == Command::select;
    return true;
}

inline bool validate(const Message& message, bool reply) {
    if (!message.request_id || !known(message.command) || !known(message.status)) return false;
    if (message.reply != reply) return false;
    if (message.origin.size() > capacity || message.url.size() > capacity ||
        message.selection.size() > capacity) return false;
    if (!reply && (message.reply_to != 0 || message.status != Status::ok)) return false;
    if (reply && (message.reply_to == 0 || !reply_status_allowed(message.command, message.status))) return false;

    switch (message.command) {
    case Command::navigate:
        return valid_origin(message.origin) && valid_url(message.url, message.origin) &&
               message.selection.empty();
    case Command::select:
        return valid_origin(message.origin) && message.url.empty() &&
               valid_selection(message.selection);
    case Command::back:
    case Command::forward:
    case Command::reload:
    case Command::stop:
    case Command::cancel:
        return message.origin.empty() && message.url.empty() && message.selection.empty();
    }
    return false;
}

inline void put_u16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

inline void put_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::uint8_t>(value >> shift));
}

inline void put_u64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) out.push_back(static_cast<std::uint8_t>(value >> shift));
}

inline std::uint16_t get_u16(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint16_t>(bytes[at] | (static_cast<std::uint16_t>(bytes[at + 1]) << 8));
}

inline std::uint32_t get_u32(std::span<const std::uint8_t> bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value |= static_cast<std::uint32_t>(bytes[at + i]) << (8 * i);
    return value;
}

inline std::uint64_t get_u64(std::span<const std::uint8_t> bytes, std::size_t at) {
    std::uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<std::uint64_t>(bytes[at + i]) << (8 * i);
    return value;
}

inline std::vector<std::uint8_t> encode(const Message& message, bool reply) {
    if (!validate(message, reply)) return {};
    const auto total = header_size + message.origin.size() + message.url.size() + message.selection.size();
    std::vector<std::uint8_t> out;
    out.reserve(total);
    put_u32(out, magic);
    put_u16(out, version);
    put_u16(out, static_cast<std::uint16_t>(header_size));
    put_u32(out, static_cast<std::uint32_t>(total));
    put_u64(out, message.request_id);
    put_u64(out, message.reply_to);
    put_u16(out, static_cast<std::uint16_t>(message.command));
    put_u16(out, static_cast<std::uint16_t>(message.status));
    put_u32(out, reply ? 1u : 0u);
    put_u16(out, static_cast<std::uint16_t>(message.origin.size()));
    put_u16(out, static_cast<std::uint16_t>(message.url.size()));
    put_u16(out, static_cast<std::uint16_t>(message.selection.size()));
    put_u16(out, 0);
    out.insert(out.end(), message.origin.begin(), message.origin.end());
    out.insert(out.end(), message.url.begin(), message.url.end());
    out.insert(out.end(), message.selection.begin(), message.selection.end());
    return out;
}

inline std::optional<Message> decode(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < header_size || bytes.size() > max_wire_size) return std::nullopt;
    if (get_u32(bytes, 0) != magic || get_u16(bytes, 4) != version ||
        get_u16(bytes, 6) != header_size || get_u32(bytes, 8) != bytes.size()) return std::nullopt;
    const auto flags = get_u32(bytes, 32);
    if (flags > 1 || get_u16(bytes, 42) != 0) return std::nullopt;

    const auto origin_len = get_u16(bytes, 36);
    const auto url_len = get_u16(bytes, 38);
    const auto selection_len = get_u16(bytes, 40);
    if (origin_len > capacity || url_len > capacity || selection_len > capacity) return std::nullopt;
    if (header_size + origin_len + url_len + selection_len != bytes.size()) return std::nullopt;

    Message message;
    message.request_id = get_u64(bytes, 12);
    message.reply_to = get_u64(bytes, 20);
    message.command = static_cast<Command>(get_u16(bytes, 28));
    message.status = static_cast<Status>(get_u16(bytes, 30));
    message.reply = flags == 1;
    if (!known(message.command) || !known(message.status)) return std::nullopt;

    std::size_t at = header_size;
    message.origin.assign(reinterpret_cast<const char*>(bytes.data() + at), origin_len);
    at += origin_len;
    message.url.assign(reinterpret_cast<const char*>(bytes.data() + at), url_len);
    at += url_len;
    message.selection.assign(reinterpret_cast<const char*>(bytes.data() + at), selection_len);
    if (!validate(message, message.reply)) return std::nullopt;
    return message;
}

} // namespace fjbrowser::v2
