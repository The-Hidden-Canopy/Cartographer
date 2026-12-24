#pragma once

// SHA-256 compression over whole 64-byte blocks. Rounds rename the working
// words instead of moving them, and the schedule keeps only 16 live words.
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace carto::assets::detail {

inline constexpr std::array<std::uint32_t, 64> kSha256Rounds{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

using Sha256Words = std::array<std::uint32_t, 8>;

inline void sha256_round(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t& d,
                         std::uint32_t e, std::uint32_t f, std::uint32_t g, std::uint32_t& h,
                         std::uint32_t input) noexcept {
    h += (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + (g ^ (e & (f ^ g))) + input;
    d += h;
    h += (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) | (c & (a | b)));
}

inline void compress_sha256(Sha256Words& state, const std::uint8_t* data, std::size_t blocks) noexcept {
    for (; blocks > 0U; --blocks, data += 64) {
        std::array<std::uint32_t, 16> w;
        for (std::size_t i = 0U; i < 16U; ++i) {
            w[i] = (static_cast<std::uint32_t>(data[i * 4U]) << 24U) |
                (static_cast<std::uint32_t>(data[i * 4U + 1U]) << 16U) |
                (static_cast<std::uint32_t>(data[i * 4U + 2U]) << 8U) |
                static_cast<std::uint32_t>(data[i * 4U + 3U]);
        }
        auto [a, b, c, d, e, f, g, h] = state;
        for (std::size_t i = 0U; i < 64U; i += 8U) {
            const auto next = [&w, i](std::size_t step) {
                const auto at = i + step;
                auto& word = w[at & 15U];
                if (at >= 16U) {
                    const auto near = w[(at + 1U) & 15U];
                    const auto far = w[(at + 14U) & 15U];
                    word += (std::rotr(near, 7) ^ std::rotr(near, 18) ^ (near >> 3U)) + w[(at + 9U) & 15U] +
                        (std::rotr(far, 17) ^ std::rotr(far, 19) ^ (far >> 10U));
                }
                return word + kSha256Rounds[at];
            };
            sha256_round(a, b, c, d, e, f, g, h, next(0U));
            sha256_round(h, a, b, c, d, e, f, g, next(1U));
            sha256_round(g, h, a, b, c, d, e, f, next(2U));
            sha256_round(f, g, h, a, b, c, d, e, next(3U));
            sha256_round(e, f, g, h, a, b, c, d, next(4U));
            sha256_round(d, e, f, g, h, a, b, c, next(5U));
            sha256_round(c, d, e, f, g, h, a, b, next(6U));
            sha256_round(b, c, d, e, f, g, h, a, next(7U));
        }
        const Sha256Words added{a, b, c, d, e, f, g, h};
        for (std::size_t i = 0U; i < 8U; ++i) state[i] += added[i];
    }
}

} // namespace carto::assets::detail
