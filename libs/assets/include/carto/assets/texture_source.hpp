#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::assets {

enum class TextureSourceFormat {
    png,
    jpeg,
    tga,
    dds,
    exr,
    pfm, // RGB float32 PFM, explicitly interpreted as scene-linear Rec.709
};

enum class TextureSourceStage {
    // Container/header structure and source bytes were inspected and hashed.
    // Pixel decode, color conversion, and GPU upload are not implied.
    container_inspected,
    decoded,
};

[[nodiscard]] const char* texture_source_format_name(TextureSourceFormat format) noexcept;
[[nodiscard]] const char* texture_source_media_type(TextureSourceFormat format) noexcept;

struct TextureSourceLimits {
    std::uint64_t max_source_bytes = 256ULL * 1024ULL * 1024ULL;
    std::uint32_t max_dimension = 16'384U;
    std::uint64_t max_pixels = 268'435'456ULL;
    std::uint32_t max_mip_levels = 32U;

    [[nodiscard]] core::Result<void> validate() const;
};

// This is source-admission evidence, not decoded-image evidence. Unknown
// channel/bit-depth data in block-compressed DDS containers remains zero until
// an actual decoder resolves it.
struct TextureSourceAdmission {
    TextureSourceFormat format = TextureSourceFormat::png;
    TextureSourceStage stage = TextureSourceStage::container_inspected;
    BlobRef source;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::uint32_t channels = 0U;
    std::uint32_t bit_depth = 0U;
    std::uint32_t mip_levels = 1U;
    bool compressed = false;
    bool high_dynamic_range = false;
    // PNG color chunks, JPEG ICC/EXIF color tags, and TGA 2.0 gamma/correction
    // fields are recorded so callers without color management can refuse pixels.
    bool has_color_encoding_metadata = false;

    [[nodiscard]] core::Result<void> validate(
        const TextureSourceLimits& limits = {}) const;
};

// Detects and structurally inspects PNG, JPEG, TGA, DDS, or EXR source bytes,
// binds their SHA-256 digest, and rejects a mismatched declared media type.
// It does not claim to decode pixels.
[[nodiscard]] core::Result<TextureSourceAdmission> inspect_texture_source(
    std::span<const std::uint8_t> bytes,
    std::string_view declared_media_type = {},
    const TextureSourceLimits& limits = {});

struct DecodedRgba8Texture {
    TextureSourceAdmission admission;
    // Canonical tightly packed, top-left-origin RGBA8 pixels.
    std::vector<std::uint8_t> pixels;

    [[nodiscard]] core::Result<void> validate(
        const TextureSourceLimits& limits = {}) const;
};

// Straight, top-left RGBA samples represented as native uint16 values. The
// source receipt remains digest-bound; color interpretation is a binding
// decision, not a conversion performed by this value type.
struct DecodedRgba16Texture {
    TextureSourceAdmission admission;
    std::vector<std::uint16_t> pixels;

    [[nodiscard]] core::Result<void> validate(
        const TextureSourceLimits& limits = {}) const;
};

// Decodes bounded 24/32-bit true-color TGA, including RLE packets and both
// horizontal/vertical origin flags. Source bytes remain digest-bound in the
// decoded admission receipt.
[[nodiscard]] core::Result<DecodedRgba8Texture> decode_tga_rgba8(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits = {});

// Windows builds use the Windows system codec for RGBA8 PNG decoding; other
// builds use decode_png_rgba8_portable. Still images yield straight RGBA8
// samples bound to the original source digest.
[[nodiscard]] core::Result<DecodedRgba8Texture> decode_png_rgba8(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits = {});
[[nodiscard]] core::Result<DecodedRgba8Texture> decode_texture_rgba8(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits = {});

// Decode a still 16-bit PNG without narrowing its samples. Embedded color
// metadata is refused because this path cannot preserve its interpretation.
// Decodes any admitted PNG to straight RGBA8 without a system codec: every
// color type and bit depth, interlacing and tRNS. 16-bit samples round to 8.
[[nodiscard]] core::Result<DecodedRgba8Texture> decode_png_rgba8_portable(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits = {});

[[nodiscard]] core::Result<DecodedRgba16Texture> decode_png_rgba16(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits = {});

} // namespace carto::assets
