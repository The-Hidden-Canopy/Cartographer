#pragma once

#include <carto/biological/authoring.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace carto::biological {

struct FurUvStrand {
    static constexpr std::size_t kMaxPathPoints = 64U;
    static constexpr double kMaxWidthTexels = 64.0;
    // Maximum distance from the centerline with nonzero texel coverage,
    // including the half-texel antialias ramp.
    [[nodiscard]] static constexpr double coverage_radius_texels(double width) noexcept {
        return 0.5 * width + 0.5;
    }
    std::uint64_t id{};
    // Explicit UVs on one chart. Split the path at seams before baking.
    std::vector<core::Vec2d> path;
    double root_width_texels = 1.0;
    double tip_width_texels = 0.0;
    double opacity = 1.0;
    std::array<double, 3U> root_linear_rgb{}, tip_linear_rgb{};
};

struct FurUvLayer {
    LayerId layer;
    // Back to front in increasing stable strand ID order.
    std::span<const FurUvStrand> strands;
};

enum class FurCoatGuideMode : std::uint8_t { biological_source, artistic };

struct FurLayerRelief {
    double underfur{};
    double guard_hair{};

    [[nodiscard]] constexpr bool valid() const noexcept {
        return underfur >= 0.0 && underfur <= 1.0 && guard_hair >= 0.0 && guard_hair <= 1.0;
    }
    [[nodiscard]] constexpr bool enabled() const noexcept { return underfur > 0.0 || guard_hair > 0.0; }
    [[nodiscard]] constexpr bool operator==(const FurLayerRelief&) const noexcept = default;
};

struct FurLayerOcclusion {
    double underfur = 0.35;
    double guard_hair = 0.20;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return underfur >= 0.0 && underfur <= 1.0 && guard_hair >= 0.0 && guard_hair <= 1.0;
    }
    [[nodiscard]] constexpr bool operator==(const FurLayerOcclusion&) const noexcept = default;
};

struct FurLayerAnisotropy {
    double underfur = 0.25;
    double guard_hair = 0.65;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return underfur >= 0.0 && underfur <= 1.0 && guard_hair >= 0.0 && guard_hair <= 1.0;
    }
    [[nodiscard]] constexpr bool enabled() const noexcept { return underfur > 0.0 || guard_hair > 0.0; }
    [[nodiscard]] constexpr bool operator==(const FurLayerAnisotropy&) const noexcept = default;
};

struct FurCoatTextureRequest {
    assets::Sha256Digest expected_authoring_digest;
    assets::Sha256Digest surface_digest; // exact UV source declared by the layer owner
    std::uint32_t width{}, height{};
    FurUvLayer underfur, guard_hair;
    // Optional existing skin. RGBA8, sRGB color and straight linear alpha.
    // Rows start at V=0, with U increasing within each row.
    std::span<const std::uint8_t> skin_rgba;
    FurCoatGuideMode mode = FurCoatGuideMode::biological_source;
    std::uint32_t artistic_uv_set = 0U;
    // Optional binary texel coverage of the reviewed mesh region. This belongs
    // to the bake result, so raw CFUR guide identity is independent of it.
    std::span<const std::uint8_t> region_coverage{};
    double relief_strength = 0.0;
    // Optional effective tangent normals, linear RGBA8 with positive Y.
    // The relief is composed with these values rather than replacing them.
    std::span<const std::uint8_t> base_normal_rgba{};
    // Optional independent strengths. Requires the shared strength to be zero.
    std::optional<FurLayerRelief> layer_relief{};
    // Optional chart identities for color coverage and the relief gradient.
    // Zero marks an uncovered texel.
    std::span<const std::uint32_t> region_islands{};
    // Optional exact UV root chart for each strand, in layer and strand order.
    std::array<std::span<const std::uint32_t>, 2U> strand_islands{};
    std::optional<FurLayerAnisotropy> layer_anisotropy{};
    // Optional resolved skin material data. Linear RG direction and B strength.
    std::span<const std::uint8_t> base_anisotropy_rgba{};
    // Optional row-major 2x2 map from UV derivatives to the mesh tangent frame.
    // One matrix per texel. With no matrices, directions use the UV axes.
    std::span<const std::array<float, 4U>> uv_to_tangent{};
    // Supply the derived color and data maps at source precision for publication.
    bool retain_texture_precision = false;
    std::span<const std::uint16_t> base_normal_rgba16{}, base_anisotropy_rgba16{};
    // Optional high-precision skin in the same straight sRGB convention.
    // Callers may supply one skin representation.
    std::span<const std::uint16_t> skin_rgba16{};
    std::array<std::span<const std::size_t>, 2U> painted_strokes{};
};

struct FurCoatTexture {
    static constexpr std::uint32_t kMaxExtent = 2048U;
    static constexpr std::size_t kMaxTexels = std::size_t{kMaxExtent} * kMaxExtent;
    static constexpr std::size_t kMaxSegments = 131'072U;
    static constexpr std::size_t kMaxTexelVisits = 32'000'000U;

    std::optional<AuthoringSourceIdentity> source;
    assets::Sha256Digest authoring_digest, surface_digest, strand_input_digest, texture_digest;
    std::uint32_t width{}, height{};
    LayerId underfur, guard_hair;
    // All textures have sRGB color and straight linear alpha. Underfur and
    // guard hair are transparent outside their coverage. The final coat
    // composites guard hair over underfur over optional skin in linear light.
    std::vector<std::uint8_t> underfur_rgba, guard_hair_rgba, coat_rgba;
    // Canonical UV strand inputs and skin digest, for managed asset lineage.
    std::vector<std::uint8_t> strand_source_bytes{};
    std::vector<std::uint8_t> relief_normal_rgba{};
    std::vector<std::uint8_t> anisotropy_rgba{};
    std::vector<std::uint16_t> underfur_rgba16{}, guard_hair_rgba16{}, coat_rgba16{};
    std::vector<std::uint16_t> relief_normal_rgba16{}, anisotropy_rgba16{};
};

// Soft ambient occlusion from the two rasterized coverage layers. The
// footprint stops at the selected texel's UV island. Base occlusion is
// effective linear RGBA8, with the red channel used by the material.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> bake_fur_coverage_occlusion(
    const FurCoatTexture& texture, std::span<const std::uint32_t> islands,
    std::span<const std::uint8_t> base_occlusion, const FurLayerOcclusion& strengths);
[[nodiscard]] core::Result<std::vector<std::uint16_t>> bake_fur_coverage_occlusion16(
    const FurCoatTexture& texture, std::span<const std::uint32_t> islands,
    std::span<const std::uint16_t> base_occlusion, const FurLayerOcclusion& strengths);

struct FurCoatGuideSource {
    static constexpr std::size_t kMaxBytes = 16U * 1024U * 1024U;
    assets::Sha256Digest authoring_digest, surface_digest, skin_digest;
    std::uint32_t width{}, height{};
    LayerId underfur, guard_hair;
    std::vector<FurUvStrand> underfur_strands, guard_strands;
    FurCoatGuideMode mode = FurCoatGuideMode::biological_source;
    std::uint32_t artistic_uv_set = 0U;
    // Underfur and guard hair may each retain painted stroke sizes as an
    // ordered suffix of the saved strand list. Imported strands can precede it.
    std::array<std::vector<std::size_t>, 2U> painted_strokes{};
};

// Starts an empty guide draft bound to two authored layers and their mesh.
[[nodiscard]] core::Result<FurCoatGuideSource> prepare_fur_coat_guide_source(
    const BiologicalAuthoringDocument& document, const assets::Sha256Digest& surface_digest,
    std::uint32_t width, std::uint32_t height, LayerId underfur, LayerId guard_hair);
[[nodiscard]] core::Result<FurCoatGuideSource> prepare_artistic_fur_coat_guides(
    const assets::Sha256Digest& surface_digest, std::uint32_t uv_set, std::uint32_t width, std::uint32_t height);

// CFUR1 binds a biological source. CFUR2 binds an artist-authored coat to an exact mesh UV set.
// CFUR3 preserves editable stroke grouping for either source mode.
// Skin bytes travel separately, pinned by their exact RGBA8 digest.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> encode_fur_coat_guides(
    const FurCoatTextureRequest& request, std::array<std::span<const std::size_t>, 2U> painted_strokes = {});

// CFUR stores the digest of decoded skin samples. RGBA16 uses canonical
// big-endian sample bytes and legacy RGBA8 keeps its original byte digest.
[[nodiscard]] assets::Sha256Digest fur_skin_digest16(std::span<const std::uint16_t> samples);
[[nodiscard]] core::Result<FurCoatGuideSource> decode_fur_coat_guides(
    std::span<const std::uint8_t> bytes);

// Pure CPU bake over copied inputs. It returns no texture on stale source,
// out-of-bounds work, degenerate paths, or incompatible coat layers.
[[nodiscard]] core::Result<FurCoatTexture> bake_fur_coat_texture(
    const BiologicalAuthoringDocument& document, const FurCoatTextureRequest& request);
[[nodiscard]] core::Result<FurCoatTexture> bake_artistic_fur_coat_texture(const FurCoatTextureRequest& request);

} // namespace carto::biological
