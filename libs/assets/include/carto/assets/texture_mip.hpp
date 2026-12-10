#pragma once

#include <carto/assets/texture.hpp>
#include <carto/assets/texture_source.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::assets {

inline constexpr std::uint32_t kRgba8MipArtifactVersion = 1U;
inline constexpr std::string_view kRgba8LegacyMipAlgorithm =
    "carto.rgba8-mip.area-box.v1";
inline constexpr std::string_view kRgba8MipAlgorithm =
    "carto.rgba8-mip.area-box.v2";
inline constexpr std::string_view kRgba8LegacyMaskedColorMipAlgorithm =
    "carto.rgba8-mip.masked-color-box.v1";
inline constexpr std::string_view kRgba8MaskedColorMipAlgorithm =
    "carto.rgba8-mip.masked-color-box.v2";
inline constexpr std::string_view kRgba8LegacyAnisotropyMipAlgorithm =
    "carto.rgba8-mip.anisotropy-axis-box.v1";
inline constexpr std::string_view kRgba8AnisotropyMipAlgorithm =
    "carto.rgba8-mip.anisotropy-axis-box.v2";
inline constexpr std::uint64_t kMaxRgba8MipArtifactBytes =
    1024ULL * 1024ULL * 1024ULL;

// Linear UNORM R/G encode a direction and B encodes strength. The
// doubled-angle moment is invariant under reversal and can be interpolated.
[[nodiscard]] constexpr std::array<double, 2> anisotropy_axis_moment(
    double red, double green, double strength) noexcept {
    const double x = 2.0 * red - 1.0;
    const double y = 2.0 * green - 1.0;
    const double length_squared = x * x + y * y;
    if (length_squared <= 1.0e-4) return {};
    const double weight = strength / length_squared;
    return {(x * x - y * y) * weight, (2.0 * x * y) * weight};
}

struct Rgba8MipLevel {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::vector<std::uint8_t> pixels;
};

struct Rgba8MipChain {
    std::uint32_t artifact_version = kRgba8MipArtifactVersion;
    std::string algorithm{kRgba8MipAlgorithm};
    BlobRef source;
    TextureSemantic semantic = TextureSemantic::data;
    ColorSpace color_space = ColorSpace::linear;
    std::vector<Rgba8MipLevel> levels;
    Sha256Digest artifact_digest;

    [[nodiscard]] core::Result<void> validate(
        const TextureSourceLimits& limits = {}) const;
    [[nodiscard]] core::Result<void> refresh_digest(
        const TextureSourceLimits& limits = {});
    [[nodiscard]] std::uint64_t resident_bytes() const noexcept;
};

struct Rgba8MipOptions {
    TextureSemantic semantic = TextureSemantic::data;
    ColorSpace color_space = ColorSpace::linear;
    bool preserve_alpha_coverage = false;
    std::uint8_t alpha_cutoff = 128U;
    // Masked base-color only: exclude rejected texels from filtered RGB and
    // filter first-level alpha as authored pass/fail coverage. Correct the
    // output cutoffs after reducing the chain. Level zero stays exact.
    bool filter_masked_color = false;
};

// High-precision authoring mips use encoded UNORM16 samples. For sRGB
// textures, each RGB texel is decoded before interpolation; alpha stays linear.
struct Rgba16MipLevel {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::vector<std::uint16_t> pixels;
};
struct Rgba16MipChain {
    BlobRef source;
    TextureSemantic semantic = TextureSemantic::data;
    ColorSpace color_space = ColorSpace::linear;
    std::uint16_t alpha_cutoff = 0U;
    bool masked_color = false;
    std::vector<Rgba16MipLevel> levels;
    Sha256Digest artifact_digest;

    [[nodiscard]] core::Result<void> validate(const TextureSourceLimits& limits = {}) const;
    [[nodiscard]] core::Result<void> refresh_digest(const TextureSourceLimits& limits = {});
    [[nodiscard]] std::uint64_t resident_bytes() const noexcept;
};
struct Rgba16MipOptions {
    TextureSemantic semantic = TextureSemantic::data;
    ColorSpace color_space = ColorSpace::linear;
    // Zero disables alpha-coverage preservation.
    std::uint16_t alpha_cutoff = 0U;
    bool masked_color = false;
};
[[nodiscard]] core::Result<Rgba16MipChain> generate_rgba16_mips(
    const DecodedRgba16Texture& decoded, const Rgba16MipOptions& options,
    const TextureSourceLimits& limits = {});

[[nodiscard]] core::Result<Rgba16MipChain> recook_rgba16_mips(
    const Rgba16MipChain& source, const Rgba16MipOptions& options,
    const TextureSourceLimits& limits = {});

// Produces a complete deterministic mip chain. sRGB RGB channels are filtered
// in linear light, normal maps are decoded/averaged/renormalized, and alpha is
// always filtered linearly. Odd extents use fractional pixel coverage.
// Anisotropy mips preserve the unoriented RG axis
// and put coherent strength in B. Coverage preservation is explicit and optional.
[[nodiscard]] core::Result<Rgba8MipChain> generate_rgba8_mips(
    const DecodedRgba8Texture& decoded,
    const Rgba8MipOptions& options,
    const TextureSourceLimits& limits = {});

// Derives another chain from a validated artifact's exact level-zero bytes.
[[nodiscard]] core::Result<Rgba8MipChain> recook_rgba8_mips(
    const Rgba8MipChain& source,
    const Rgba8MipOptions& options,
    const TextureSourceLimits& limits = {});

// Canonical binary persistence for a derived mip artifact. The trailing digest
// authenticates all metadata and pixels, including source identity and the
// algorithm version. Unknown versions, trailing bytes, and digest mismatches
// fail closed.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> serialize_rgba8_mip_chain(
    const Rgba8MipChain& chain,
    const TextureSourceLimits& limits = {});
[[nodiscard]] core::Result<Rgba8MipChain> deserialize_rgba8_mip_chain(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits = {});

} // namespace carto::assets
