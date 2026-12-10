#pragma once
#include <carto/production/authoring_material.hpp>
#include <cstdint>
#include <optional>
namespace carto::production {
inline constexpr std::uint32_t kMinAuthoringMaterialBakeResolution = 4;
inline constexpr std::uint32_t kMaxAuthoringMaterialBakeResolution = 1024;
// Six core maps and an optional clearcoat normal use at most 28 MiB. Export uses
// this same texel allowance across all unique material/variant bakes.
inline constexpr std::uint64_t kMaxAuthoringMaterialBakeTexels = 1024ULL * 1024;
[[nodiscard]] constexpr bool authoring_material_bake_fits_budget(
    std::uint32_t resolution, std::uint64_t used_texels = 0) noexcept {
    if (resolution < kMinAuthoringMaterialBakeResolution ||
        resolution > kMaxAuthoringMaterialBakeResolution ||
        (resolution & (resolution - 1)))
        return false;
    const auto texels = std::uint64_t(resolution) * resolution;
    // Subtraction after validating the bounded extent avoids accumulator
    // overflow even when a caller supplies an invalid prior budget.
    return used_texels <= kMaxAuthoringMaterialBakeTexels - texels;
}
// Explicit UV rectangle sampled into one square raster. Positive spans only;
// no automatic wrapping, UDIM naming, adjacent-tile stitching or publication.
struct AuthoringMaterialBakeDomain {
    core::Vec2d origin{0.0, 0.0};
    core::Vec2d span{1.0, 1.0};
};
struct AuthoringMaterialBake {
    // Base/alpha, roughness-metallic, tangent normal, AO, emission, clearcoat.
    // Color RGB is sRGB encoded; alpha and all data channels remain linear.
    std::array<assets::Rgba8MipLevel, 6> maps;
    std::optional<assets::Rgba8MipLevel> clearcoat_normal_map;
    render::StandardMaterial factors;
    render::UvSetId uv = 1;
    bool normal_mapping = false;
    assets::Sha256Digest program_digest;
    // The program digest identifies the executable source, not this raster's
    // domain or resolution. Consumers must retain these alongside its maps.
    AuthoringMaterialBakeDomain domain;
};
struct AuthoringMaterialBake16 {
    // Same map order and color interpretation as AuthoringMaterialBake, but
    // samples are unsigned 16-bit rather than unsigned 8-bit.
    std::array<assets::Rgba16MipLevel, 6> maps;
    std::optional<assets::Rgba16MipLevel> clearcoat_normal_map;
    // Optional baked transmission, thickness and anisotropy data maps.
    // Source factors are retained even when zero for ordinary map bindings;
    // graph-varying transmission/anisotropy is baked into the map at factor 1.
    std::array<std::optional<assets::Rgba16MipLevel>, 3> optical_maps;
    render::StandardMaterial factors;
    render::UvSetId uv = 1;
    bool normal_mapping = false;
    assets::Sha256Digest program_digest;
    AuthoringMaterialBakeDomain domain;
};
struct AuthoringMaterialBake16Budget {
    std::uint64_t max_texels = 1024ULL * 1024ULL;
    std::uint64_t used_texels = 0;
    // Six core, up to three optical, and one clearcoat-normal RGBA16 raster, plus three double
    // emission channels per texel.
    // This covers bake-owned payloads, not source textures or export buffers.
    std::uint64_t max_work_bytes = 128ULL * 1024ULL * 1024ULL;
};
inline constexpr std::uint32_t kMaxAuthoringMaterialBake16Resolution = 4096U;
// Total export allowance is separate from the per-material 4K extent so
// callers can budget multiple high-resolution material/variant bakes.
inline constexpr std::uint64_t kMaxAuthoringMaterialBake16Texels = 8ULL * 4096ULL * 4096ULL;
inline constexpr std::uint64_t kMaxAuthoringMaterialBake16WorkBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
// Explicit finite-resolution approximation of the existing executable program
// over one [0,1] UV tile. No authoring source is changed. Pixel centers and
// derivatives are deterministic; output error/filtering is not analytic parity.
// Resolution must be a power of two from 4 through 1024. This is a retained
// raster bake, not a streamed or multi-tile/UDIM bake.
[[nodiscard]] core::Result<AuthoringMaterialBake> bake_authoring_material(
    const AuthoringMaterialProgram& program, std::uint32_t resolution);
// Domain-aware variant for subregion and explicit tile preparation. Texture
// samplers retain their authored address modes; this does not rewrite UVs.
// Domain endpoints must stay within +/-1e6 and all pixel centers must remain
// strictly representable in increasing order. Failures publish no raster.
[[nodiscard]] core::Result<AuthoringMaterialBake> bake_authoring_material(
    const AuthoringMaterialProgram& program, std::uint32_t resolution,
    AuthoringMaterialBakeDomain domain);
[[nodiscard]] core::Result<AuthoringMaterialBake16> bake_authoring_material16(
    const AuthoringMaterialProgram& program, std::uint32_t resolution,
    AuthoringMaterialBakeDomain domain = {}, AuthoringMaterialBake16Budget budget = {});
} // namespace carto::production
