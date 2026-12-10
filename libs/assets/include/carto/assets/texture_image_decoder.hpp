#pragma once

#include <carto/assets/texture_source.hpp>

#include <cstdint>
#include <vector>

namespace carto::assets {

// Digest-bound still-image decoding for native render adapters. TGA and
// untagged 16-bit PNG previews are portable. Other PNG/JPEG previews
// use Windows Imaging Component.
[[nodiscard]] core::Result<DecodedRgba8Texture> decode_texture_image_rgba8(
    std::vector<std::uint8_t> encoded_source,
    const Sha256Digest& expected_digest,
    std::uint32_t expected_width,
    std::uint32_t expected_height,
    const TextureSourceLimits& limits = {});

} // namespace carto::assets
