#pragma once

// How a journal record stores its payload. A payload used to be written as
// hex, so every action stored the whole project twice over. Now a payload is
// written as what changed since the entry before it, compressed:
//
//   ~<base64 of a packed document>
//
// The packed document (carto/core/compact_codec.hpp) holds a list of steps
// that rebuild the payload in order:
//
//   C <offset> <bytes>\n          copy that range of the previous payload
//   I <bytes>\n<bytes>            take the bytes that follow
//
// Hex is still read, and still written when it is no larger. An entry's hash
// covers its payload as stored. Each hash also covers the one before it, so
// the chain fixes every step back to the first payload, and checking a long
// history costs what is stored rather than what it rebuilds.

#include <carto/core/compact_codec.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace carto::journal::detail {

using Bytes = std::vector<std::uint8_t>;

inline constexpr char kPackedPayload = '~';
inline constexpr std::size_t kSmallestPackedPayload = 4096U;
inline constexpr std::size_t kSmallestCopy = 64U;

inline std::string_view text_of(std::span<const std::uint8_t> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

inline Bytes payload_steps(std::span<const std::uint8_t> payload, std::span<const std::uint8_t> previous) {
    const std::string_view now = text_of(payload);
    const std::string_view before = text_of(previous);
    const auto next_line = [](std::string_view text, std::size_t at) {
        const auto end = at < text.size() ? text.find('\n', at) : std::string_view::npos;
        return end == std::string_view::npos ? text.size() : end + 1U;
    };
    std::unordered_map<std::string_view, std::size_t> lines;
    for (std::size_t at = 0U; at < before.size();) {
        const std::size_t end = next_line(before, at);
        if (end - at >= kSmallestCopy / 4U) lines.try_emplace(before.substr(at, end - at), at);
        at = end;
    }
    const auto same = [&](std::size_t from, std::size_t at) -> std::size_t {
        if (from >= before.size()) return 0U;
        const std::size_t most = std::min(before.size() - from, now.size() - at);
        return static_cast<std::size_t>(
            std::mismatch(now.begin() + static_cast<std::ptrdiff_t>(at),
                          now.begin() + static_cast<std::ptrdiff_t>(at + most),
                          before.begin() + static_cast<std::ptrdiff_t>(from)).first -
            now.begin()) - at;
    };

    Bytes steps;
    const auto write = [&steps](std::string_view text) { steps.insert(steps.end(), text.begin(), text.end()); };
    std::size_t taken = 0U; // everything before this is already in a step
    const auto take_new = [&](std::size_t end) {
        if (end == taken) return;
        write("I " + std::to_string(end - taken) + "\n");
        write(now.substr(taken, end - taken));
        taken = end;
    };
    std::size_t expected = 0U; // where the previous payload should carry on
    for (std::size_t at = 0U; at < now.size();) {
        std::size_t from = expected;
        std::size_t length = same(from, at);
        if (length < kSmallestCopy) {
            const auto known = lines.find(now.substr(at, next_line(now, at) - at));
            if (known != lines.end()) {
                if (const std::size_t found = same(known->second, at); found > length) {
                    from = known->second;
                    length = found;
                }
            }
        }
        if (length >= kSmallestCopy) {
            take_new(at);
            write("C " + std::to_string(from) + ' ' + std::to_string(length) + "\n");
            at += length;
            taken = at;
            expected = from + length;
            if (at == now.size() || now[at - 1U] == '\n') continue;
        }
        at = next_line(now, at);
        expected = next_line(before, expected);
    }
    take_new(now.size());
    return steps;
}

inline std::optional<Bytes> rebuild_payload(std::span<const std::uint8_t> steps,
                                            std::span<const std::uint8_t> previous, std::uint64_t limit) {
    const std::string_view text = text_of(steps);
    Bytes out;
    std::size_t at = 0U;
    const auto number = [&](char stop) -> std::optional<std::uint64_t> {
        std::uint64_t value = 0U;
        const auto parsed = std::from_chars(text.data() + at, text.data() + text.size(), value);
        const auto end = static_cast<std::size_t>(parsed.ptr - text.data());
        if (parsed.ec != std::errc{} || end >= text.size() || text[end] != stop) return std::nullopt;
        at = end + 1U;
        return value;
    };
    while (at < text.size()) {
        const char kind = text[at];
        if ((kind != 'C' && kind != 'I') || text.size() - at < 2U || text[at + 1U] != ' ') return std::nullopt;
        at += 2U;
        std::span<const std::uint8_t> source = steps.subspan(at);
        if (kind == 'C') {
            const auto offset = number(' ');
            if (!offset || *offset > previous.size()) return std::nullopt;
            source = previous.subspan(static_cast<std::size_t>(*offset));
        }
        const auto length = number('\n');
        if (!length || *length == 0U || *length > limit - out.size()) return std::nullopt;
        if (kind == 'I') source = steps.subspan(at);
        if (*length > source.size()) return std::nullopt;
        const auto count = static_cast<std::size_t>(*length);
        out.insert(out.end(), source.begin(), source.begin() + static_cast<std::ptrdiff_t>(count));
        if (kind == 'I') at += count;
    }
    return out;
}

// The packed form, or nothing when hex is as small.
inline std::optional<std::string> pack_payload(std::span<const std::uint8_t> payload,
                                               std::span<const std::uint8_t> previous) {
    if (payload.size() < kSmallestPackedPayload) return std::nullopt;
    std::string stored(1U, kPackedPayload);
    stored += core::compact::base64_encode(core::compact::pack_document(payload_steps(payload, previous)));
    if (stored.size() >= payload.size() * 2U) return std::nullopt;
    return stored;
}

inline std::optional<Bytes> unpack_payload(std::string_view stored, std::span<const std::uint8_t> previous,
                                           std::uint64_t limit) {
    if (stored.empty() || stored.front() != kPackedPayload) return std::nullopt;
    const auto packed = core::compact::base64_decode(stored.substr(1U));
    if (!packed) return std::nullopt;
    const auto steps = core::compact::unpack_document(*packed, static_cast<std::size_t>(limit * 2U + 4096U));
    if (!steps) return std::nullopt;
    return rebuild_payload(*steps, previous, limit);
}

} // namespace carto::journal::detail
