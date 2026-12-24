#pragma once

// Compact block codec for Cartographer project payloads.
//
// Raw DEFLATE (RFC 1951) streams written by a self-contained encoder, plus the
// lossless pre-filters the project format applies before compression:
// byte-plane shuffling for fixed-width numbers and LEB128 varints for ids and
// indices. Header-only so every .carto reader can carry the same code.
//
// The encoder is deterministic: the same input always yields the same bytes,
// so compact project text stays canonical. The decoder is bounded: it never
// writes past the declared raw size and refuses malformed or oversubscribed
// codes, back-references before the start of output and trailing input.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace carto::core::compact {

namespace detail {

inline constexpr std::array<std::uint16_t, 29> kLengthBase{
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
inline constexpr std::array<std::uint8_t, 29> kLengthExtra{
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
inline constexpr std::array<std::uint16_t, 30> kDistanceBase{
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
inline constexpr std::array<std::uint8_t, 30> kDistanceExtra{
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
inline constexpr std::array<std::uint8_t, 19> kCodeLengthOrder{
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

inline constexpr std::size_t kWindow = 32768U;
inline constexpr std::size_t kMinMatch = 3U;
inline constexpr std::size_t kMaxMatch = 258U;
inline constexpr std::size_t kHashBits = 16U;
inline constexpr std::size_t kMaxChain = 96U;
inline constexpr std::size_t kBlockSymbols = 1U << 16U;

class BitWriter {
public:
    void put(std::uint32_t value, unsigned bits) {
        buffer_ |= static_cast<std::uint64_t>(value) << count_;
        count_ += bits;
        while (count_ >= 8U) {
            out_.push_back(static_cast<std::uint8_t>(buffer_));
            buffer_ >>= 8U;
            count_ -= 8U;
        }
    }
    void put_code(std::uint32_t code, unsigned length) {
        std::uint32_t reversed = 0U;
        for (unsigned i = 0U; i < length; ++i) reversed |= ((code >> i) & 1U) << (length - 1U - i);
        put(reversed, length);
    }
    std::vector<std::uint8_t> finish() {
        if (count_ > 0U) out_.push_back(static_cast<std::uint8_t>(buffer_));
        buffer_ = 0U;
        count_ = 0U;
        return std::move(out_);
    }

private:
    std::vector<std::uint8_t> out_;
    std::uint64_t buffer_ = 0U;
    unsigned count_ = 0U;
};

// Huffman code lengths no longer than `limit`. At least two symbols always
// receive a code so every tree is complete. When the optimal tree is too deep
// the frequencies are flattened and the tree is rebuilt; this converges
// because equal frequencies give a balanced tree well inside every limit.
inline std::vector<std::uint8_t> code_lengths(std::vector<std::uint32_t> freq, unsigned limit) {
    const std::size_t n = freq.size();
    std::size_t used = 0U;
    for (const auto f : freq) used += f != 0U ? 1U : 0U;
    for (std::size_t s = 0U; used < 2U && s < n; ++s)
        if (freq[s] == 0U) { freq[s] = 1U; ++used; }
    std::vector<std::uint8_t> lengths(n, 0U);
    for (;;) {
        struct Node { std::uint64_t weight; std::int32_t left, right; std::uint32_t order; };
        std::vector<Node> nodes;
        nodes.reserve(2U * n);
        std::vector<std::int32_t> heap;
        const auto less = [&nodes](std::int32_t a, std::int32_t b) {
            const auto& x = nodes[static_cast<std::size_t>(a)];
            const auto& y = nodes[static_cast<std::size_t>(b)];
            if (x.weight != y.weight) return x.weight > y.weight;
            return x.order > y.order;
        };
        for (std::size_t s = 0U; s < n; ++s) {
            if (freq[s] == 0U) continue;
            nodes.push_back({freq[s], -1, static_cast<std::int32_t>(s), static_cast<std::uint32_t>(nodes.size())});
            heap.push_back(static_cast<std::int32_t>(nodes.size() - 1U));
        }
        std::make_heap(heap.begin(), heap.end(), less);
        while (heap.size() > 1U) {
            std::pop_heap(heap.begin(), heap.end(), less);
            const auto a = heap.back(); heap.pop_back();
            std::pop_heap(heap.begin(), heap.end(), less);
            const auto b = heap.back(); heap.pop_back();
            nodes.push_back({nodes[static_cast<std::size_t>(a)].weight + nodes[static_cast<std::size_t>(b)].weight,
                             a, b, static_cast<std::uint32_t>(nodes.size())});
            heap.push_back(static_cast<std::int32_t>(nodes.size() - 1U));
            std::push_heap(heap.begin(), heap.end(), less);
        }
        std::fill(lengths.begin(), lengths.end(), std::uint8_t{0U});
        unsigned deepest = 0U;
        std::vector<std::pair<std::int32_t, unsigned>> stack{{heap.front(), 0U}};
        while (!stack.empty()) {
            const auto [index, depth] = stack.back();
            stack.pop_back();
            const auto& node = nodes[static_cast<std::size_t>(index)];
            if (node.left < 0) {
                lengths[static_cast<std::size_t>(node.right)] = static_cast<std::uint8_t>(depth);
                deepest = std::max(deepest, depth);
            } else {
                stack.push_back({node.left, depth + 1U});
                stack.push_back({node.right, depth + 1U});
            }
        }
        if (deepest <= limit) return lengths;
        for (auto& f : freq)
            if (f != 0U) f = (f >> 1U) | 1U;
    }
}

inline std::vector<std::uint32_t> canonical_codes(const std::vector<std::uint8_t>& lengths) {
    std::array<std::uint32_t, 16> count{};
    for (const auto l : lengths) ++count[l];
    count[0] = 0U;
    std::array<std::uint32_t, 16> next{};
    std::uint32_t code = 0U;
    for (unsigned bits = 1U; bits < 16U; ++bits) {
        code = (code + count[bits - 1U]) << 1U;
        next[bits] = code;
    }
    std::vector<std::uint32_t> codes(lengths.size(), 0U);
    for (std::size_t s = 0U; s < lengths.size(); ++s)
        if (lengths[s] != 0U) codes[s] = next[lengths[s]]++;
    return codes;
}

inline unsigned length_symbol(std::size_t length) {
    unsigned index = 0U;
    while (index + 1U < kLengthBase.size() && kLengthBase[index + 1U] <= length) ++index;
    return index;
}

inline unsigned distance_symbol(std::size_t distance) {
    unsigned index = 0U;
    while (index + 1U < kDistanceBase.size() && kDistanceBase[index + 1U] <= distance) ++index;
    return index;
}

struct Symbol {
    std::uint16_t length;   // 0 for a literal
    std::uint16_t value;    // literal byte or match distance
};

inline void write_block(BitWriter& out, const std::vector<Symbol>& symbols, bool final_block) {
    std::vector<std::uint32_t> lit_freq(286U, 0U), dist_freq(30U, 0U);
    for (const auto& s : symbols) {
        if (s.length == 0U) {
            ++lit_freq[s.value];
        } else {
            ++lit_freq[257U + length_symbol(s.length)];
            ++dist_freq[distance_symbol(s.value)];
        }
    }
    lit_freq[256] = 1U;
    const auto lit_len = code_lengths(lit_freq, 15U);
    const auto dist_len = code_lengths(dist_freq, 15U);
    std::size_t hlit = 286U;
    while (hlit > 257U && lit_len[hlit - 1U] == 0U) --hlit;
    std::size_t hdist = 30U;
    while (hdist > 1U && dist_len[hdist - 1U] == 0U) --hdist;

    std::vector<std::uint8_t> all(lit_len.begin(), lit_len.begin() + static_cast<std::ptrdiff_t>(hlit));
    all.insert(all.end(), dist_len.begin(), dist_len.begin() + static_cast<std::ptrdiff_t>(hdist));
    struct Run { std::uint8_t symbol; std::uint8_t extra; };
    std::vector<Run> runs;
    for (std::size_t i = 0U; i < all.size();) {
        const auto value = all[i];
        std::size_t run = 1U;
        while (i + run < all.size() && all[i + run] == value) ++run;
        std::size_t left = run;
        if (value == 0U) {
            while (left >= 11U) { const auto take = std::min<std::size_t>(left, 138U); runs.push_back({18U, static_cast<std::uint8_t>(take - 11U)}); left -= take; }
            if (left >= 3U) { runs.push_back({17U, static_cast<std::uint8_t>(left - 3U)}); left = 0U; }
        } else {
            runs.push_back({value, 0U});
            --left;
            while (left >= 3U) { const auto take = std::min<std::size_t>(left, 6U); runs.push_back({16U, static_cast<std::uint8_t>(take - 3U)}); left -= take; }
        }
        while (left > 0U) { runs.push_back({value, 0U}); --left; }
        i += run;
    }
    std::vector<std::uint32_t> cl_freq(19U, 0U);
    for (const auto& r : runs) ++cl_freq[r.symbol];
    const auto cl_len = code_lengths(cl_freq, 7U);
    std::size_t hclen = 19U;
    while (hclen > 4U && cl_len[kCodeLengthOrder[hclen - 1U]] == 0U) --hclen;

    const auto lit_codes = canonical_codes(lit_len);
    const auto dist_codes = canonical_codes(dist_len);
    const auto cl_codes = canonical_codes(cl_len);
    out.put(final_block ? 1U : 0U, 1U);
    out.put(2U, 2U);
    out.put(static_cast<std::uint32_t>(hlit - 257U), 5U);
    out.put(static_cast<std::uint32_t>(hdist - 1U), 5U);
    out.put(static_cast<std::uint32_t>(hclen - 4U), 4U);
    for (std::size_t i = 0U; i < hclen; ++i) out.put(cl_len[kCodeLengthOrder[i]], 3U);
    for (const auto& r : runs) {
        out.put_code(cl_codes[r.symbol], cl_len[r.symbol]);
        if (r.symbol == 16U) out.put(r.extra, 2U);
        else if (r.symbol == 17U) out.put(r.extra, 3U);
        else if (r.symbol == 18U) out.put(r.extra, 7U);
    }
    for (const auto& s : symbols) {
        if (s.length == 0U) {
            out.put_code(lit_codes[s.value], lit_len[s.value]);
            continue;
        }
        const auto ls = length_symbol(s.length);
        out.put_code(lit_codes[257U + ls], lit_len[257U + ls]);
        out.put(static_cast<std::uint32_t>(s.length - kLengthBase[ls]), kLengthExtra[ls]);
        const auto ds = distance_symbol(s.value);
        out.put_code(dist_codes[ds], dist_len[ds]);
        out.put(static_cast<std::uint32_t>(s.value - kDistanceBase[ds]), kDistanceExtra[ds]);
    }
    out.put_code(lit_codes[256], lit_len[256]);
}

class BitReader {
public:
    explicit BitReader(std::span<const std::uint8_t> in) : in_(in) {}
    bool bits(unsigned count, std::uint32_t& value) {
        while (have_ < count) {
            if (pos_ >= in_.size()) return false;
            buffer_ |= static_cast<std::uint64_t>(in_[pos_++]) << have_;
            have_ += 8U;
        }
        value = static_cast<std::uint32_t>(buffer_ & ((std::uint64_t{1} << count) - 1U));
        buffer_ >>= count;
        have_ -= count;
        return true;
    }
    // True when every remaining bit lies in the final partial byte and the
    // whole input has been consumed.
    [[nodiscard]] bool exhausted() const noexcept { return pos_ == in_.size() && have_ < 8U; }

private:
    std::span<const std::uint8_t> in_;
    std::size_t pos_ = 0U;
    std::uint64_t buffer_ = 0U;
    unsigned have_ = 0U;
};

struct Decoder {
    std::array<std::uint16_t, 16> count{};
    std::vector<std::uint16_t> symbol;

    // Builds a canonical decoder. Oversubscribed codes are refused; an
    // incomplete code is admitted only when it has a single symbol.
    bool build(std::span<const std::uint8_t> lengths) {
        count.fill(0U);
        for (const auto l : lengths) ++count[l];
        if (count[0] == lengths.size()) return false;
        int left = 1;
        for (unsigned bits = 1U; bits < 16U; ++bits) {
            left <<= 1;
            left -= count[bits];
            if (left < 0) return false;
        }
        const std::size_t coded = lengths.size() - count[0];
        if (left > 0 && coded != 1U) return false;
        std::array<std::uint16_t, 16> offset{};
        for (unsigned bits = 1U; bits < 15U; ++bits) offset[bits + 1U] = static_cast<std::uint16_t>(offset[bits] + count[bits]);
        symbol.assign(lengths.size(), 0U);
        for (std::size_t s = 0U; s < lengths.size(); ++s)
            if (lengths[s] != 0U) symbol[offset[lengths[s]]++] = static_cast<std::uint16_t>(s);
        count[0] = 0U;
        return true;
    }

    bool decode(BitReader& in, std::uint32_t& out) const {
        int code = 0, first = 0, index = 0;
        for (unsigned bits = 1U; bits < 16U; ++bits) {
            std::uint32_t bit = 0U;
            if (!in.bits(1U, bit)) return false;
            code |= static_cast<int>(bit);
            const int c = count[bits];
            if (code - c < first) {
                out = symbol[static_cast<std::size_t>(index + (code - first))];
                return true;
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

} // namespace detail

// Compresses `raw` into one raw DEFLATE stream.
inline std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> raw) {
    using namespace detail;
    BitWriter out;
    const std::size_t n = raw.size();
    std::vector<std::int32_t> head(std::size_t{1} << kHashBits, -1);
    std::vector<std::int32_t> prev(kWindow, -1);
    const auto hash = [&raw](std::size_t i) {
        const std::uint32_t v = std::uint32_t{raw[i]} | (std::uint32_t{raw[i + 1U]} << 8U) | (std::uint32_t{raw[i + 2U]} << 16U);
        return static_cast<std::size_t>((v * 2654435761U) >> (32U - kHashBits));
    };
    const auto insert = [&](std::size_t i) {
        if (i + kMinMatch > n) return;
        const auto h = hash(i);
        prev[i & (kWindow - 1U)] = head[h];
        head[h] = static_cast<std::int32_t>(i);
    };
    const auto longest = [&](std::size_t i, std::size_t& distance) {
        std::size_t best = 0U;
        if (i + kMinMatch > n) return best;
        const std::size_t limit = std::min(kMaxMatch, n - i);
        std::int32_t candidate = head[hash(i)];
        for (std::size_t chain = 0U; candidate >= 0 && chain < kMaxChain; ++chain) {
            const auto c = static_cast<std::size_t>(candidate);
            if (c >= i || i - c > kWindow - 1U) break;
            if (raw[c + best] == raw[i + best]) {
                std::size_t length = 0U;
                while (length < limit && raw[c + length] == raw[i + length]) ++length;
                if (length > best) {
                    best = length;
                    distance = i - c;
                    if (length == limit) break;
                }
            }
            const auto next = prev[c & (kWindow - 1U)];
            if (next >= candidate) break;
            candidate = next;
        }
        return best >= kMinMatch ? best : 0U;
    };

    std::vector<Symbol> symbols;
    symbols.reserve(kBlockSymbols);
    std::size_t i = 0U;
    while (i < n) {
        std::size_t distance = 0U;
        std::size_t length = longest(i, distance);
        if (length != 0U && i + 1U < n) {
            // One-step lazy evaluation: prefer a longer match at the next byte.
            insert(i);
            std::size_t next_distance = 0U;
            const std::size_t next_length = longest(i + 1U, next_distance);
            if (next_length > length) {
                symbols.push_back({0U, raw[i]});
                ++i;
                length = next_length;
                distance = next_distance;
            } else {
                symbols.push_back({static_cast<std::uint16_t>(length), static_cast<std::uint16_t>(distance)});
                for (std::size_t k = 1U; k < length; ++k) insert(i + k);
                i += length;
                length = 0U;
            }
            if (length != 0U) {
                symbols.push_back({static_cast<std::uint16_t>(length), static_cast<std::uint16_t>(distance)});
                for (std::size_t k = 0U; k < length; ++k) insert(i + k);
                i += length;
            }
        } else {
            insert(i);
            symbols.push_back({0U, raw[i]});
            ++i;
        }
        if (symbols.size() >= kBlockSymbols) {
            write_block(out, symbols, i >= n);
            symbols.clear();
            if (i >= n) return out.finish();
        }
    }
    write_block(out, symbols, true);
    return out.finish();
}

// Decompresses one raw DEFLATE stream that must expand to exactly
// `raw_size` bytes and use all of `stored`.
inline std::optional<std::vector<std::uint8_t>> inflate(std::span<const std::uint8_t> stored, std::size_t raw_size) {
    using namespace detail;
    BitReader in(stored);
    std::vector<std::uint8_t> out;
    out.reserve(raw_size);
    Decoder fixed_lit, fixed_dist;
    {
        std::array<std::uint8_t, 288> l{};
        for (std::size_t s = 0U; s < 288U; ++s) l[s] = s < 144U ? 8U : s < 256U ? 9U : s < 280U ? 7U : 8U;
        std::array<std::uint8_t, 30> d{};
        d.fill(5U);
        fixed_lit.build(l);
        fixed_dist.build(d);
    }
    std::uint32_t final_block = 0U;
    while (final_block == 0U) {
        std::uint32_t type = 0U;
        if (!in.bits(1U, final_block) || !in.bits(2U, type)) return std::nullopt;
        // The encoder writes only Huffman blocks; stored and reserved block
        // types are refused.
        if (type == 0U || type == 3U) return std::nullopt;
        Decoder dynamic_lit, dynamic_dist;
        const Decoder* lit = &fixed_lit;
        const Decoder* dist = &fixed_dist;
        if (type == 2U) {
            std::uint32_t hlit = 0U, hdist = 0U, hclen = 0U;
            if (!in.bits(5U, hlit) || !in.bits(5U, hdist) || !in.bits(4U, hclen)) return std::nullopt;
            hlit += 257U; hdist += 1U; hclen += 4U;
            if (hlit > 286U || hdist > 30U) return std::nullopt;
            std::array<std::uint8_t, 19> cl{};
            for (std::size_t k = 0U; k < hclen; ++k) {
                std::uint32_t v = 0U;
                if (!in.bits(3U, v)) return std::nullopt;
                cl[kCodeLengthOrder[k]] = static_cast<std::uint8_t>(v);
            }
            Decoder cl_decoder;
            if (!cl_decoder.build(cl)) return std::nullopt;
            std::vector<std::uint8_t> lengths;
            lengths.reserve(hlit + hdist);
            while (lengths.size() < hlit + hdist) {
                std::uint32_t symbol = 0U;
                if (!cl_decoder.decode(in, symbol)) return std::nullopt;
                if (symbol < 16U) { lengths.push_back(static_cast<std::uint8_t>(symbol)); continue; }
                std::uint32_t repeat = 0U;
                std::uint8_t value = 0U;
                if (symbol == 16U) {
                    if (lengths.empty() || !in.bits(2U, repeat)) return std::nullopt;
                    value = lengths.back(); repeat += 3U;
                } else if (symbol == 17U) {
                    if (!in.bits(3U, repeat)) return std::nullopt;
                    repeat += 3U;
                } else {
                    if (!in.bits(7U, repeat)) return std::nullopt;
                    repeat += 11U;
                }
                if (lengths.size() + repeat > hlit + hdist) return std::nullopt;
                lengths.insert(lengths.end(), repeat, value);
            }
            if (lengths[256] == 0U) return std::nullopt;
            if (!dynamic_lit.build(std::span<const std::uint8_t>(lengths.data(), hlit)) ||
                !dynamic_dist.build(std::span<const std::uint8_t>(lengths.data() + hlit, hdist)))
                return std::nullopt;
            lit = &dynamic_lit;
            dist = &dynamic_dist;
        }
        for (;;) {
            std::uint32_t symbol = 0U;
            if (!lit->decode(in, symbol)) return std::nullopt;
            if (symbol < 256U) {
                if (out.size() >= raw_size) return std::nullopt;
                out.push_back(static_cast<std::uint8_t>(symbol));
                continue;
            }
            if (symbol == 256U) break;
            symbol -= 257U;
            if (symbol >= 29U) return std::nullopt;
            std::uint32_t extra = 0U;
            if (!in.bits(kLengthExtra[symbol], extra)) return std::nullopt;
            const std::size_t length = kLengthBase[symbol] + extra;
            std::uint32_t dsym = 0U;
            if (!dist->decode(in, dsym) || dsym >= 30U || !in.bits(kDistanceExtra[dsym], extra)) return std::nullopt;
            const std::size_t distance = kDistanceBase[dsym] + extra;
            if (distance > out.size() || length > raw_size - out.size()) return std::nullopt;
            const std::size_t from = out.size() - distance;
            for (std::size_t k = 0U; k < length; ++k) out.push_back(out[from + k]);
        }
    }
    if (out.size() != raw_size || !in.exhausted()) return std::nullopt;
    return out;
}

// CRC-32 (IEEE 802.3, reflected, as in zlib and PNG) of the raw bytes. Every
// compact block carries it, so a corrupted stream that still inflates to the
// declared size is refused instead of read as wrong data.
inline std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0U; n < 256U; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1U) != 0U ? 0xedb88320U ^ (c >> 1U) : c >> 1U;
            t[n] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xffffffffU;
    for (const auto b : bytes) c = table[(c ^ b) & 0xffU] ^ (c >> 8U);
    return c ^ 0xffffffffU;
}

// Byte-plane shuffle: byte k of every `stride`-byte element is stored
// together, so the slowly varying sign and exponent bytes of numbers form
// long runs the compressor can find.
inline std::vector<std::uint8_t> shuffle(std::span<const std::uint8_t> bytes, std::size_t stride) {
    std::vector<std::uint8_t> out(bytes.size());
    if (stride <= 1U || bytes.size() % stride != 0U) {
        std::copy(bytes.begin(), bytes.end(), out.begin());
        return out;
    }
    const std::size_t count = bytes.size() / stride;
    for (std::size_t e = 0U; e < count; ++e)
        for (std::size_t b = 0U; b < stride; ++b) out[b * count + e] = bytes[e * stride + b];
    return out;
}

inline std::vector<std::uint8_t> unshuffle(std::span<const std::uint8_t> bytes, std::size_t stride) {
    std::vector<std::uint8_t> out(bytes.size());
    if (stride <= 1U || bytes.size() % stride != 0U) {
        std::copy(bytes.begin(), bytes.end(), out.begin());
        return out;
    }
    const std::size_t count = bytes.size() / stride;
    for (std::size_t e = 0U; e < count; ++e)
        for (std::size_t b = 0U; b < stride; ++b) out[e * stride + b] = bytes[b * count + e];
    return out;
}

inline void put_varint(std::vector<std::uint8_t>& out, std::uint64_t value) {
    while (value >= 0x80U) {
        out.push_back(static_cast<std::uint8_t>(value | 0x80U));
        value >>= 7U;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

// Reads one canonical (shortest-form) varint; overlong forms are refused.
inline bool get_varint(std::span<const std::uint8_t> in, std::size_t& pos, std::uint64_t& value) {
    value = 0U;
    for (unsigned shift = 0U; shift < 64U; shift += 7U) {
        if (pos >= in.size()) return false;
        const std::uint8_t byte = in[pos++];
        if (shift == 63U && byte > 1U) return false;
        value |= static_cast<std::uint64_t>(byte & 0x7fU) << shift;
        if ((byte & 0x80U) == 0U) return byte != 0U || shift == 0U;
    }
    return false;
}

inline std::uint64_t zigzag(std::int64_t value) {
    return (static_cast<std::uint64_t>(value) << 1U) ^ static_cast<std::uint64_t>(value >> 63);
}

inline std::int64_t unzigzag(std::uint64_t value) {
    return static_cast<std::int64_t>(value >> 1U) ^ -static_cast<std::int64_t>(value & 1U);
}

// Standard padded base64, used to carry compact blocks in project text.
inline constexpr char kBase64Alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

inline std::string base64_encode(std::span<const std::uint8_t> bytes) {
    std::string out;
    out.reserve((bytes.size() + 2U) / 3U * 4U);
    std::size_t i = 0U;
    for (; i + 2U < bytes.size(); i += 3U) {
        const std::uint32_t v = (std::uint32_t{bytes[i]} << 16U) | (std::uint32_t{bytes[i + 1U]} << 8U) | bytes[i + 2U];
        out.push_back(kBase64Alphabet[(v >> 18U) & 63U]); out.push_back(kBase64Alphabet[(v >> 12U) & 63U]);
        out.push_back(kBase64Alphabet[(v >> 6U) & 63U]); out.push_back(kBase64Alphabet[v & 63U]);
    }
    if (i < bytes.size()) {
        std::uint32_t v = std::uint32_t{bytes[i]} << 16U;
        if (i + 1U < bytes.size()) v |= std::uint32_t{bytes[i + 1U]} << 8U;
        out.push_back(kBase64Alphabet[(v >> 18U) & 63U]); out.push_back(kBase64Alphabet[(v >> 12U) & 63U]);
        out.push_back(i + 1U < bytes.size() ? kBase64Alphabet[(v >> 6U) & 63U] : '=');
        out.push_back('=');
    }
    return out;
}

inline std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view text) {
    if (text.size() % 4U != 0U) return std::nullopt;
    const auto decode = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4U * 3U);
    for (std::size_t i = 0U; i < text.size(); i += 4U) {
        const bool pad2 = text[i + 2U] == '=', pad3 = text[i + 3U] == '=';
        if ((pad2 && !pad3) || ((pad2 || pad3) && i + 4U != text.size())) return std::nullopt;
        const int a = decode(text[i]), b = decode(text[i + 1U]);
        const int c = pad2 ? 0 : decode(text[i + 2U]), d = pad3 ? 0 : decode(text[i + 3U]);
        if (a < 0 || b < 0 || c < 0 || d < 0 ||
            (pad2 && (b & 15) != 0) || (pad3 && !pad2 && (c & 3) != 0)) return std::nullopt;
        const std::uint32_t v = (std::uint32_t(a) << 18U) | (std::uint32_t(b) << 12U) | (std::uint32_t(c) << 6U) | std::uint32_t(d);
        out.push_back(static_cast<std::uint8_t>(v >> 16U));
        if (!pad2) out.push_back(static_cast<std::uint8_t>(v >> 8U));
        if (!pad3) out.push_back(static_cast<std::uint8_t>(v));
    }
    return out;
}

// Packed document: a whole project text stored compressed. The first line is
//
//   CARTOGRAPHER_PACKED 1 <raw bytes> <crc32 of the raw bytes> <blocks>\n
//
// followed by that many blocks, each a little-endian 32-bit stored size and
// one raw DEFLATE stream. Every block expands to kPackedBlockBytes except the
// last, so blocks are independent and are coded on several threads. The text
// inside is the ordinary project text, byte for byte.
inline constexpr std::string_view kPackedMagic = "CARTOGRAPHER_PACKED";
inline constexpr std::size_t kPackedBlockBytes = std::size_t{1} << 20U;

namespace detail {

template <typename Work>
void for_each_block(std::size_t count, const Work& work) {
    const std::size_t workers = std::min<std::size_t>(count, std::clamp(std::thread::hardware_concurrency(), 1U, 8U));
    if (workers <= 1U) {
        for (std::size_t i = 0U; i < count; ++i) work(i);
        return;
    }
    std::vector<std::future<void>> running;
    running.reserve(workers);
    for (std::size_t w = 0U; w < workers; ++w)
        running.push_back(std::async(std::launch::async, [&work, w, workers, count] {
            for (std::size_t i = w; i < count; i += workers) work(i);
        }));
    for (auto& one : running) one.get();
}

} // namespace detail

[[nodiscard]] inline bool is_packed_document(std::span<const std::uint8_t> bytes) noexcept {
    return bytes.size() > kPackedMagic.size() && bytes[kPackedMagic.size()] == ' ' &&
           std::equal(kPackedMagic.begin(), kPackedMagic.end(), bytes.begin(),
                      [](char a, std::uint8_t b) { return static_cast<std::uint8_t>(a) == b; });
}

[[nodiscard]] inline std::vector<std::uint8_t> pack_document(std::span<const std::uint8_t> raw) {
    const std::size_t count = (raw.size() + kPackedBlockBytes - 1U) / kPackedBlockBytes;
    std::vector<std::vector<std::uint8_t>> blocks(count);
    detail::for_each_block(count, [&](std::size_t i) {
        const std::size_t first = i * kPackedBlockBytes;
        blocks[i] = deflate(raw.subspan(first, std::min(kPackedBlockBytes, raw.size() - first)));
    });
    const std::string head = std::string(kPackedMagic) + " 1 " + std::to_string(raw.size()) + ' ' +
                             std::to_string(crc32(raw)) + ' ' + std::to_string(count) + '\n';
    std::vector<std::uint8_t> out(head.begin(), head.end());
    for (const auto& block : blocks) {
        for (unsigned k = 0U; k < 4U; ++k) out.push_back(static_cast<std::uint8_t>(block.size() >> (8U * k)));
        out.insert(out.end(), block.begin(), block.end());
    }
    return out;
}

// The raw text of a packed document, or nothing when its header, a block or
// the checksum is wrong, or when it would expand past `max_raw`.
[[nodiscard]] inline std::optional<std::vector<std::uint8_t>> unpack_document(std::span<const std::uint8_t> bytes,
                                                                              std::size_t max_raw) {
    if (!is_packed_document(bytes)) return std::nullopt;
    std::size_t at = kPackedMagic.size();
    std::array<std::uint64_t, 4> field{};
    for (std::size_t f = 0U; f < field.size(); ++f) {
        if (at >= bytes.size() || bytes[at] != ' ') return std::nullopt;
        const std::size_t first = ++at;
        while (at < bytes.size() && bytes[at] >= '0' && bytes[at] <= '9' && at - first < 18U)
            field[f] = field[f] * 10U + (bytes[at++] - std::uint8_t{'0'});
        if (at == first || (bytes[first] == '0' && at - first > 1U)) return std::nullopt;
    }
    if (at >= bytes.size() || bytes[at++] != '\n') return std::nullopt;
    const auto [version, raw_size, crc, count] = field;
    if (version != 1U || raw_size == 0U || raw_size > max_raw || crc > 0xffffffffULL ||
        count != (raw_size + kPackedBlockBytes - 1U) / kPackedBlockBytes) return std::nullopt;
    std::vector<std::span<const std::uint8_t>> stored;
    stored.reserve(std::min<std::size_t>(static_cast<std::size_t>(count), bytes.size() / 4U));
    for (std::uint64_t i = 0U; i < count; ++i) {
        if (bytes.size() - at < 4U) return std::nullopt;
        std::size_t size = 0U;
        for (unsigned k = 0U; k < 4U; ++k) size |= std::size_t{bytes[at++]} << (8U * k);
        if (size == 0U || size > bytes.size() - at) return std::nullopt;
        stored.push_back(bytes.subspan(at, size));
        at += size;
    }
    if (at != bytes.size()) return std::nullopt;
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(raw_size));
    std::vector<std::uint8_t> ok(stored.size(), 0U);
    detail::for_each_block(stored.size(), [&](std::size_t i) {
        const std::size_t first = i * kPackedBlockBytes;
        const auto block = inflate(stored[i], std::min(kPackedBlockBytes, raw.size() - first));
        if (!block) return;
        std::copy(block->begin(), block->end(), raw.begin() + static_cast<std::ptrdiff_t>(first));
        ok[i] = 1U;
    });
    if (std::find(ok.begin(), ok.end(), std::uint8_t{0U}) != ok.end() || crc32(raw) != crc) return std::nullopt;
    return raw;
}

} // namespace carto::core::compact
