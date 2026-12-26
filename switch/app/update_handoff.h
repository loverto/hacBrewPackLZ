// The deliberately small on-card contract between a downloader and the Switch app.
// A digest binds the review to a file; it is not a signature or proof of a trusted sender.
#pragma once
#include "hbp_bundle.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace hbp::handoff {

constexpr const char* Inbox = "sdmc:/switch/hbp-update-inbox";
constexpr std::size_t MaxRequestSize = 192;

struct Request {
    std::uint64_t application = 0;
    std::uint32_t version = 0;
    std::int64_t size = 0;
    std::string_view basename;
    std::array<std::uint8_t, 32> sha256{};
    bool samePatch(std::uint64_t id, std::uint32_t patch) const {
        return id == application && patch == version;
    }
};

inline bool lowerHex(std::string_view text, std::size_t length) {
    return text.size() == length && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

inline bool validToken(std::string_view token) { return lowerHex(token, 32); }

template <class T> inline bool positive(std::string_view text, int radix, T& value) {
    if (text.empty())
        return false;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, radix);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size() && value > 0;
}

inline std::optional<Request> parse(std::string_view text) {
    if (text.size() > MaxRequestSize)
        return {};
    std::array<std::string_view, 6> fields;
    for (auto& field : fields) {
        auto lf = text.find('\n');
        if (lf == std::string_view::npos)
            return {};
        field = text.substr(0, lf);
        text.remove_prefix(lf + 1);
    }
    if (!text.empty() || fields[0] != "HBP-UPDATE-1" || !lowerHex(fields[1], 16) || !lowerHex(fields[5], 64))
        return {};
    Request result;
    if (!positive(fields[1], 16, result.application) || !positive(fields[2], 10, result.version) || !positive(fields[3], 10, result.size))
        return {};
    // Constants, not views onto the caller's buffer: never accept an arbitrary path from the sender.
    if (fields[4] == "update.nsp")
        result.basename = "update.nsp";
    else if (fields[4] == "update.nsz")
        result.basename = "update.nsz";
    else
        return {};
    for (std::size_t i = 0; i < result.sha256.size(); ++i) {
        unsigned int byte = 0;
        auto pair = fields[5].substr(i * 2, 2);
        std::from_chars(pair.data(), pair.data() + pair.size(), byte, 16);
        result.sha256[i] = static_cast<std::uint8_t>(byte);
    }
    return result;
}

}  // namespace hbp::handoff
