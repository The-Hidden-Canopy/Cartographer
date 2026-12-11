#pragma once

#include <carto/assets/texture_mip.hpp>
#include <carto/project/material_catalog.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace carto::production {

[[nodiscard]] assets::TextureSourceLimits authoring_texture_limits();

struct AuthoringTextureAdmission {
    const project::TextureSourceRecord* source;
    std::span<const std::uint8_t> encoded;
};

// Disposable source-pixel/mip cache. Authoritative texture records stay in the
// catalog. Failed admission leaves the previous good source and programs
// intact.
class AuthoringTextureLibrary final {
  public:
    AuthoringTextureLibrary();
    ~AuthoringTextureLibrary();
    [[nodiscard]] core::Result<void> admit(const project::TextureSourceRecord &record,
                                           std::span<const std::uint8_t> encoded);
    [[nodiscard]] core::Result<std::shared_ptr<const assets::Rgba8MipChain>>
    prepare(const project::TextureSourceRecord &record, assets::TextureSemantic semantic,
            assets::ColorSpace color_space,
            std::optional<std::uint8_t> masked_color_cutoff = std::nullopt) const;
    // A null result means this admitted source is not a 16-bit PNG. Failure
    // must not silently downgrade a high-precision source to RGBA8.
    [[nodiscard]] core::Result<std::shared_ptr<const assets::Rgba16MipChain>>
    prepare16(const project::TextureSourceRecord &record, assets::TextureSemantic semantic,
              assets::ColorSpace color_space, std::uint16_t masked_color_cutoff = 0U) const;
    // Retain exact 16-bit PNG source bytes for precision-preserving export.
    [[nodiscard]] core::Result<std::shared_ptr<const std::vector<std::uint8_t>>>
    high_precision_png(const project::TextureSourceRecord &record) const;
    // Source-container color metadata is retained in the admission receipt,
    // even when only decoded pixels are cached.
    [[nodiscard]] core::Result<bool>
    source_has_color_metadata(const project::TextureSourceRecord &record) const;
    [[nodiscard]] std::uint64_t resident_bytes() const;
    // Copies admitted records and decoded pixels atomically into a separate
    // library. Immutable high-precision source bytes may be shared. Derived
    // mip caches are not shared or copied; the snapshot lazily builds its own
    // under the same per-library budgets. No mutable alias escapes.
    [[nodiscard]] core::Result<std::shared_ptr<const AuthoringTextureLibrary>> snapshot() const;
    [[nodiscard]] core::Result<std::shared_ptr<const AuthoringTextureLibrary>>
    snapshot(const project::TextureSourceRecord* extra_source, std::span<const std::uint8_t> extra_encoded) const;
    [[nodiscard]] core::Result<std::shared_ptr<const AuthoringTextureLibrary>>
    snapshot(std::span<const AuthoringTextureAdmission> additions) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct AuthoringSurfaceSample {
    core::Vec2d uv, uv_dx, uv_dy;
    // Coordinates for secondary_uv_set(), including screen derivatives.
    std::optional<core::Vec2d> uv1{}, uv1_dx{}, uv1_dy{};
};
struct AuthoringMaterialSample {
    render::StandardMaterial material;
    core::Vec3d tangent_normal{0, 0, 1};
    bool normal_mapped = false;
    core::Vec3d clearcoat_tangent_normal{0, 0, 1};
    bool clearcoat_normal_mapped = false;
    double ambient_occlusion = 1;
    // Mapped linear texels before scalar factors: transmission, thickness,
    // anisotropy. Retaining them avoids losing authored maps when factors are 0.
    std::array<std::optional<std::array<double, 4>>, 3> optical_texels{};
    // Linear strength/roughness texels before factors, including when zero.
    std::array<std::optional<std::array<double, 4>>, 2> clearcoat_texels{};
    // Graph-resolved clearcoat factors before their texture multipliers.
    std::array<double, 2> clearcoat_factors{0.0, 0.1};
};

// Public, disposable shader-facing packet. No runtime handles or project truth.
inline constexpr std::size_t kAuthoringMaterialMapCount = 11U;
inline constexpr std::size_t kAuthoringAnisotropyMapSlot = 7U;

// RGBA32F words: header and five core bindings in 0..23, optical factors
// and outputs in 24..27, six optical/clearcoat bindings in 28..51,
// surface factors in 52..53, and three words per instruction from 56.
// ABI v9 adds secondary-UV graph parameters to the v8 sampler layout.
// It differs from all earlier authoring packets and
// must be paired with the matching native shader. Padded to 32
// texels per row. The bounded native interpreter uses 32 live registers and
// at most 128 instructions; unsupported register pressure fails before upload.
struct AuthoringMaterialGpuPacket {
    render::StandardMaterial material;
    std::array<std::shared_ptr<const assets::Rgba8MipChain>, kAuthoringMaterialMapCount> maps;
    std::array<std::shared_ptr<const assets::Rgba16MipChain>, kAuthoringMaterialMapCount> maps16;
    std::optional<render::UvSetId> secondary_uv_set;
    std::vector<std::array<float, 4>> words;
    assets::Sha256Digest digest;
};

struct AuthoringMaterialBakeMetadata {
    render::StandardMaterial material;
    std::array<bool, 3> optical_maps{};
    bool graph_transmission = false;
    bool graph_anisotropy = false;
    bool graph_clearcoat = false;
    bool graph_clearcoat_roughness = false;
    bool clearcoat_varies = false;
    bool clearcoat_roughness_varies = false;
    std::array<bool, 2> clearcoat_maps{};
    bool base_normal_mapping = false;
    bool clearcoat_normal_mapping = false;
    assets::Sha256Digest digest;
};

// Bounded executable CPU reference, not a shader-compilation receipt. Direct
// material slots can sample two authored UV sets; graph uv.u/uv.v address the
// primary set and uv1.u/uv1.v address the second. A second set must be bound.
class AuthoringMaterialProgram final {
  public:
    AuthoringMaterialProgram() = default;
    // False for a default-constructed program that was never compiled.
    [[nodiscard]] bool executable() const noexcept { return impl_ != nullptr; }
    [[nodiscard]] core::Result<AuthoringMaterialSample>
    evaluate(const AuthoringSurfaceSample &surface) const;
    [[nodiscard]] std::optional<render::UvSetId> uv_set() const;
    [[nodiscard]] std::optional<render::UvSetId> secondary_uv_set() const;
    [[nodiscard]] bool normal_mapping() const;
    [[nodiscard]] bool anisotropy_mapping() const;
    [[nodiscard]] bool requires_anisotropy_tangents() const;
    [[nodiscard]] bool per_fragment() const;
    [[nodiscard]] std::uint64_t texture_bytes() const;
    [[nodiscard]] core::Result<AuthoringMaterialGpuPacket> gpu_packet() const;
    [[nodiscard]] core::Result<AuthoringMaterialBakeMetadata> bake_metadata() const;

  private:
    struct Impl;
    [[nodiscard]] core::Result<AuthoringMaterialGpuPacket> make_packet(bool for_bake) const;
    std::shared_ptr<const Impl> impl_;
    explicit AuthoringMaterialProgram(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}
    friend core::Result<AuthoringMaterialProgram>
    compile_authoring_material(const project::MaterialCatalog &, render::MaterialId,
                               std::optional<project::MaterialVariantId>,
                               const AuthoringTextureLibrary *);
};
[[nodiscard]] core::Result<AuthoringMaterialProgram>
compile_authoring_material(const project::MaterialCatalog &catalog, render::MaterialId material,
                           std::optional<project::MaterialVariantId> variant = std::nullopt,
                           const AuthoringTextureLibrary *textures = nullptr);

// Samples the direct base color at UV texel centers using the material's
// ordinary texture binding and a one-texel footprint. Output is straight RGBA8.
[[nodiscard]] core::Result<std::vector<std::uint8_t>>
rasterize_authoring_base_color(const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
                              std::uint32_t width, std::uint32_t height,
                              const AuthoringTextureLibrary* textures);
[[nodiscard]] core::Result<std::vector<std::uint16_t>>
rasterize_authoring_base_color16(const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
                                std::uint32_t width, std::uint32_t height,
                                const AuthoringTextureLibrary* textures);
[[nodiscard]] core::Result<std::vector<std::uint8_t>>
rasterize_authoring_tangent_normal(const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
                                  std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary& textures);
// Samples the effective ambient occlusion after channel mapping and strength.
[[nodiscard]] core::Result<std::vector<std::uint8_t>>
rasterize_authoring_occlusion(const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
                             std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary& textures);
// Linear RG direction and B strength, with the source rotation and strength resolved.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> rasterize_authoring_anisotropy(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures);
// Linear RGBA8 with effective roughness in G and effective metallic in B.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> rasterize_authoring_metallic_roughness(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures);

// The same effective direct material maps at RGBA16 precision for fur baking.
[[nodiscard]] core::Result<std::vector<std::uint16_t>> rasterize_authoring_fur_data16(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, assets::TextureSemantic semantic,
    const AuthoringTextureLibrary* textures);

// Constant-only compatibility entry. Texture/UV-dependent graphs fail here;
// callers requiring surface evaluation use compile_authoring_material instead.
[[nodiscard]] core::Result<render::StandardMaterial>
resolve_authoring_material(const project::MaterialCatalog &catalog, render::MaterialId material,
                           std::optional<project::MaterialVariantId> variant = std::nullopt);

} // namespace carto::production
