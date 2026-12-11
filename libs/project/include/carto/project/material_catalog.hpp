#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/assets/texture_source.hpp>
#include <carto/core/result.hpp>
#include <carto/core/revision.hpp>
#include <carto/project/material_graph.hpp>
#include <carto/render/material.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace carto::project {

using MaterialVariantId = std::uint64_t;

// Durable source-image identity. The locator is authoring input only; prepared
// products bind immutable bytes by digest and never depend on a workstation
// path at runtime.
struct TextureSourceRecord {
    assets::TextureAssetId id = 0U;
    std::string name{};
    std::string relative_locator;
    assets::Sha256Digest content_digest;
    assets::TextureSourceFormat format = assets::TextureSourceFormat::png;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::string provenance;
    core::Revision revision{};

    [[nodiscard]] core::Result<void> validate() const;
    // Managed generated-map lineage only; arbitrary provenance is descriptive.
    [[nodiscard]] core::Result<std::vector<assets::Sha256Digest>> lineage_digests() const;
};

enum class SamplerAddressMode : std::uint8_t {
    repeat,
    mirrored_repeat,
    clamp_to_edge,
};

enum class SamplerFilter : std::uint8_t {
    nearest,
    linear,
    // Only valid for mip selection: sample the base level without mipmapping.
    none,
};

// Source sampler intent remains engine independent. Destination adapters map
// this record into their own native sampler representations.
struct SamplerIntent {
    render::SamplerId id = 0U;
    std::string name{};
    SamplerAddressMode address_u = SamplerAddressMode::repeat;
    SamplerAddressMode address_v = SamplerAddressMode::repeat;
    SamplerAddressMode address_w = SamplerAddressMode::repeat;
    SamplerFilter minification = SamplerFilter::linear;
    SamplerFilter magnification = SamplerFilter::linear;
    SamplerFilter mip = SamplerFilter::linear;
    core::Revision revision{};

    [[nodiscard]] core::Result<void> validate() const;
};

// Optional fields distinguish "not overridden" from an explicit reset to the
// default value. An optional TextureRef may contain an unbound TextureRef to
// remove a base material's texture binding deliberately.
struct MaterialVariantOverride {
    std::optional<core::Vec4d> base_color_factor;
    std::optional<double> metallic;
    std::optional<double> roughness;
    std::optional<double> normal_scale;
    std::optional<double> occlusion_strength;
    std::optional<core::Vec3d> emissive_factor;
    std::optional<double> emissive_strength;
    std::optional<double> dielectric_f0;
    std::optional<double> clearcoat;
    std::optional<double> clearcoat_roughness;
    std::optional<double> clearcoat_normal_scale;
    std::optional<double> ior;
    std::optional<double> transmission;
    std::optional<double> thickness;
    std::optional<core::Vec3d> attenuation_color;
    std::optional<double> attenuation_distance;
    std::optional<double> anisotropy;
    std::optional<double> anisotropy_rotation;
    std::optional<render::AlphaMode> alpha_mode;
    std::optional<double> alpha_cutoff;
    std::optional<render::TextureRef> base_color;
    std::optional<render::TextureRef> metallic_roughness;
    std::optional<render::TextureRef> normal;
    std::optional<render::TextureRef> occlusion;
    std::optional<render::TextureRef> emissive;
    std::optional<render::TextureRef> transmission_map;
    std::optional<render::TextureRef> thickness_map;
    std::optional<render::TextureRef> anisotropy_map;
    std::optional<render::TextureRef> clearcoat_map;
    std::optional<render::TextureRef> clearcoat_roughness_map;
    std::optional<render::TextureRef> clearcoat_normal_map;
    // Zero selects the default tangent UV even when the base overrides it.
    std::optional<render::UvSetId> anisotropy_tangent_uv_set;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] core::Result<void> validate() const;
};

struct MaterialVariant {
    MaterialVariantId id = 0U;
    std::string name{};
    render::MaterialId base_material = 0U;
    MaterialVariantOverride overrides;
    // Empty means the variant is not restricted to specific mesh assets.
    // Otherwise this list is canonical, sorted, unique, and non-zero.
    std::vector<std::uint64_t> permitted_mesh_assets;
    core::Revision revision{};

    [[nodiscard]] core::Result<void> validate() const;
};

struct MaterialRegionKey {
    std::uint64_t mesh_asset = 0U;
    std::uint32_t region_id = 0U;

    [[nodiscard]] constexpr auto operator<=>(const MaterialRegionKey&) const noexcept = default;
};

struct MaterialRegionAssignment {
    MaterialRegionKey key;
    render::MaterialId material = 0U;
    std::optional<MaterialVariantId> variant;

    [[nodiscard]] core::Result<void> validate() const;
};

struct MaterialGraphBinding {
    std::string graph_identity;
    core::Revision source_revision;
    assets::Sha256Digest source_digest;
    MaterialGraphEvaluationInputs inputs{};
};

// Provider-neutral authoring truth owned by ProjectDocument. Compiled
// materials, generated mips, native engine materials, and cache entries are
// derived products and cannot replace this catalog.
class MaterialCatalog final {
public:
    // V5 adds transmission, IOR, thickness, attenuation and anisotropy (and
    // their maps) in trailing MATERIAL_EXTENSIONS / VARIANT_EXTENSIONS sections.
    // V8 joins non-mipmapped samplers and full clearcoat texture records.
    // V9 adds independent tangent UV bindings for material anisotropy.
    static constexpr std::uint32_t kSchemaVersion = 9U;
    static constexpr std::size_t kMaxSerializedBytes = 32U * 1024U * 1024U;
    static constexpr std::size_t kMaxRecordsPerKind = 65'536U;
    static constexpr std::size_t kMaxVariantMeshScope = 65'536U;
    static constexpr std::size_t kMaxMaterialGraphBindingInputValues = 65'536U;

    [[nodiscard]] core::Result<void> insert_texture(TextureSourceRecord texture);
    [[nodiscard]] core::Result<void> replace_texture(TextureSourceRecord texture);
    [[nodiscard]] core::Result<void> insert_sampler(SamplerIntent sampler);
    [[nodiscard]] core::Result<void> insert_material(render::MaterialAsset material);
    [[nodiscard]] core::Result<void> replace_material(render::MaterialAsset material);
    [[nodiscard]] core::Result<void> insert_variant(MaterialVariant variant);
    [[nodiscard]] core::Result<void> insert_assignment(MaterialRegionAssignment assignment);
    [[nodiscard]] core::Result<void> replace_assignment(MaterialRegionAssignment assignment);
    [[nodiscard]] core::Result<void> erase_assignment(MaterialRegionKey key);
    [[nodiscard]] core::Result<void> insert_material_graph(MaterialGraph graph);
    [[nodiscard]] core::Result<void> replace_material_graph(MaterialGraph graph);
    [[nodiscard]] core::Result<void> bind_material_graph(
        render::MaterialId material, std::string graph_identity);
    [[nodiscard]] core::Result<void> set_material_graph_inputs(
        render::MaterialId material,
        std::string_view graph_identity,
        core::Revision graph_revision,
        const assets::Sha256Digest& graph_digest,
        MaterialGraphEvaluationInputs inputs);
    [[nodiscard]] core::Result<void> unbind_material_graph(render::MaterialId material);

    [[nodiscard]] const std::map<assets::TextureAssetId, TextureSourceRecord>&
    textures() const noexcept {
        return textures_;
    }
    [[nodiscard]] const std::map<render::SamplerId, SamplerIntent>&
    samplers() const noexcept {
        return samplers_;
    }
    [[nodiscard]] const std::map<render::MaterialId, render::MaterialAsset>&
    materials() const noexcept {
        return materials_;
    }
    [[nodiscard]] const std::map<MaterialVariantId, MaterialVariant>&
    variants() const noexcept {
        return variants_;
    }
    [[nodiscard]] const std::map<MaterialRegionKey, MaterialRegionAssignment>&
    assignments() const noexcept {
        return assignments_;
    }
    [[nodiscard]] const std::map<std::string, MaterialGraph>&
    material_graphs() const noexcept {
        return material_graphs_;
    }
    [[nodiscard]] const std::map<render::MaterialId, MaterialGraphBinding>&
    material_graph_bindings() const noexcept {
        return material_graph_bindings_;
    }

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] core::Result<render::StandardMaterial> resolve_material(
        render::MaterialId material,
        std::optional<MaterialVariantId> variant = std::nullopt) const;
    // The serializer may emit an older compatible schema when newer features
    // are unused. Product manifests must advertise this exact version.
    [[nodiscard]] std::uint32_t serialized_schema_version() const noexcept;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
    [[nodiscard]] static core::Result<MaterialCatalog> deserialize(std::string_view text);

private:
    std::map<assets::TextureAssetId, TextureSourceRecord> textures_;
    std::map<render::SamplerId, SamplerIntent> samplers_;
    std::map<render::MaterialId, render::MaterialAsset> materials_;
    std::map<MaterialVariantId, MaterialVariant> variants_;
    std::map<MaterialRegionKey, MaterialRegionAssignment> assignments_;
    std::map<std::string, MaterialGraph> material_graphs_;
    std::map<render::MaterialId, MaterialGraphBinding> material_graph_bindings_;
};

} // namespace carto::project
