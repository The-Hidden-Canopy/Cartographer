#pragma once

#include <carto/core/result.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace carto::io {

// Encodes straight RGBA16 samples in row order, without color metadata.
// The material slot supplies the color interpretation.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> encode_rgba16_png(
    std::uint32_t width, std::uint32_t height, std::span<const std::uint16_t> pixels);

// The same contract for straight RGBA8 samples.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> encode_rgba8_png(
    std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> pixels);

} // namespace carto::io
