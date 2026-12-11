#pragma once

#include <carto/assets/texture.hpp>
#include <carto/core/math.hpp>
#include <carto/core/result.hpp>
#include <carto/core/revision.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <span>
#include <vector>

namespace carto::render {

using UvSetId = std::uint64_t;
using SamplerId = std::uint64_t;
inline constexpr UvSetId kUv0 = 1U;

enum class TextureChannel {
    red,
    green,
    blue,
    alpha,
    one_minus_red,
    one_minus_green,
    one_minus_blue,
    one_minus_alpha,
    constant_zero,
    constant_one,
};

struct ChannelMapping {
    std::array<TextureChannel, 4U> rgba{
        TextureChannel::red,
        TextureChannel::green,
        TextureChannel::blue,
        TextureChannel::alpha,
    };

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] constexpr bool operator==(const ChannelMapping& other) const noexcept {
        return rgba == other.rgba;
    }
};

enum class TextureInterpretation {
    asset,
    linear,
    srgb,
};

enum class NormalConvention {
    directx_y_minus,
    opengl_y_plus,
};

struct TextureTransform {
    core::Vec2d offset{};
    core::Vec2d scale{1.0, 1.0};
    double rotation = 0.0;
    core::Vec2d pivot{0.5, 0.5};

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] constexpr bool operator==(const TextureTransform& other) const noexcept {
        return offset.x == other.offset.x && offset.y == other.offset.y &&
            scale.x == other.scale.x && scale.y == other.scale.y &&
            rotation == other.rotation && pivot.x == other.pivot.x && pivot.y == other.pivot.y;
    }
};

struct TextureRef {
    assets::TextureAssetId asset = 0U;
    // UV0 is a stable authored identity, not an instruction to pick the first
    // attribute layer. Projects may bind any non-zero UvSetId explicitly.
    UvSetId uv_set = kUv0;
    SamplerId sampler = 0U;
    TextureTransform transform{};
    ChannelMapping channels{};
    TextureInterpretation interpretation = TextureInterpretation::asset;
    NormalConvention normal_convention = NormalConvention::directx_y_minus;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return asset != 0U; }
    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] constexpr bool operator==(const TextureRef& other) const noexcept {
        return asset == other.asset && uv_set == other.uv_set && sampler == other.sampler &&
            transform == other.transform && channels == other.channels &&
            interpretation == other.interpretation && normal_convention == other.normal_convention;
    }
};

// The authored binding is intentionally the same value payload as the legacy
// TextureRef name. This keeps existing material fields source-compatible while
// giving new callers the terminology used by the project format.
using TextureBinding = TextureRef;

enum class AlphaMode {
    opaque,
    masked,
    blended,
};

struct StandardMaterial {
    core::Vec4d base_color_factor{1.0, 1.0, 1.0, 1.0};
    double metallic = 0.0;
    double roughness = 0.5;
    double normal_scale = 1.0;
    double occlusion_strength = 1.0;
    core::Vec3d emissive_factor{};
    double emissive_strength = 0.0;
    // Material V2 direct-light controls. Scalar dielectric F0 keeps the first
    // native contract bounded while allowing physically meaningful IOR-like
    // reflectance control. Clearcoat is an energy-conserving secondary GGX
    // lobe with its own roughness.
    double dielectric_f0 = 0.04;
    double clearcoat = 0.0;
    double clearcoat_roughness = 0.1;
    double clearcoat_normal_scale = 1.0;
    // Material V5 transmission and volume, with glTF KHR_materials_ior,
    // _transmission and _volume meaning. ior drives refraction (dielectric_f0
    // still sets reflectance); transmission is the dielectric share that
    // refracts; thickness is the authored wall thickness in metres for thin
    // render geometry (0 = thin-walled); attenuation is interior absorption:
    // the colour reached after attenuation_distance metres (0 = none).
    double ior = 1.5;
    double transmission = 0.0;
    double thickness = 0.0;
    core::Vec3d attenuation_color{1.0, 1.0, 1.0};
    double attenuation_distance = 0.0;
    // Anisotropic GGX (glTF KHR_materials_anisotropy): strength stretches the
    // highlight along the tangent rotated by anisotropy_rotation radians;
    // brushed metal and cutlery need it.
    double anisotropy = 0.0;
    double anisotropy_rotation = 0.0;
    AlphaMode alpha_mode = AlphaMode::opaque;
    double alpha_cutoff = 0.5;
    TextureRef base_color;
    TextureRef metallic_roughness;
    TextureRef normal;
    TextureRef occlusion;
    TextureRef emissive;
    TextureRef transmission_map;   // R scales transmission (glTF transmissionTexture)
    TextureRef thickness_map;      // G scales thickness (glTF thicknessTexture)
    TextureRef anisotropy_map;     // RG direction, B strength (glTF anisotropyTexture)
    TextureRef clearcoat_map;       // R scales the clearcoat factor
    TextureRef clearcoat_roughness_map; // G scales clearcoat roughness
    TextureRef clearcoat_normal_map; // tangent-space normal for the coat lobe
    // When present, the authored tangent frame is independent of the
    // texture coordinates used to sample anisotropy_map (for example glTF).
    UvSetId anisotropy_tangent_uv_set = 0U;

    [[nodiscard]] UvSetId anisotropy_tangent_uv() const noexcept {
        if (anisotropy_tangent_uv_set != 0U) return anisotropy_tangent_uv_set;
        return anisotropy_map ? anisotropy_map.uv_set : kUv0;
    }

    [[nodiscard]] core::Result<void> validate() const;
};

using MaterialId = std::uint64_t;

struct MaterialAsset {
    MaterialId id = 0U;
    std::string name{};
    StandardMaterial definition;
    core::Revision revision{};

    [[nodiscard]] core::Result<void> validate() const;
};

struct PbrLight {
    core::Vec3d direction_to_light{};
    core::Vec3d radiance{};
};

struct PbrSurface {
    core::Vec3d normal{0.0, 0.0, 1.0};
    core::Vec3d view_direction{0.0, 0.0, 1.0};
    core::Vec3d irradiance{};
    core::Vec3d prefiltered_environment{};
    std::array<double, 2U> brdf_lut{1.0, 0.0};
    // World-space tangent in the final shading frame, with handedness in W.
    std::optional<core::Vec4d> anisotropy_tangent{};
    std::optional<core::Vec3d> clearcoat_normal{};
};

struct PbrEvaluation {
    core::Vec3d direct_diffuse{};
    core::Vec3d direct_specular{};
    core::Vec3d clearcoat_specular{};
    core::Vec3d ibl_diffuse{};
    core::Vec3d ibl_specular{};
    core::Vec3d emissive{};
    core::Vec3d hdr_color{};
};

// Deterministic CPU reference for reflected/direct lobes. Transmission reduces
// diffuse energy, but transmitted radiance requires a separate background or
// environment query; this function does not perform that query. It is not GPU
// execution evidence.
[[nodiscard]] core::Result<PbrEvaluation> evaluate_pbr_reference(
    const StandardMaterial& material,
    const PbrSurface& surface,
    const PbrLight& light);

enum class ToneMapMode {
    aces_fitted,
    neutral,
    linear_diagnostic,
};

[[nodiscard]] core::Result<core::Vec3d> apply_exposure(
    core::Vec3d linear_hdr,
    double exposure_compensation);
[[nodiscard]] core::Result<core::Vec3d> tone_map(
    core::Vec3d linear_hdr,
    ToneMapMode mode);
[[nodiscard]] core::Result<core::Vec3d> linear_to_srgb(core::Vec3d linear_color);

// Quantizes the same exposure -> tone -> sRGB contract in a batch. Inverse
// quantization thresholds avoid per-channel transcendental work. HDR source
// pixels remain unchanged; coverage is copied to output alpha.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> encode_display_rgba8(
    std::span<const core::Vec3d> linear_hdr, std::span<const std::uint8_t> coverage,
    double exposure_ev, ToneMapMode mode);

} // namespace carto::render
