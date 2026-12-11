#pragma once
#include <carto/project/material_catalog.hpp>
#include <cstdint>
#include <optional>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>
namespace carto::io {
// Transient inspection evidence, not an imported material binding. The parent
// artifact digest identifies the captured source; material indices are glTF's
// zero-based array indices. Raw JSON is the source token, not a canonical form.
struct GltfUnrepresentedClearcoatNormal {
    std::uint64_t source_material_index = 0U;
    std::string raw_texture_info;
    assets::Sha256Digest raw_texture_info_digest;
    // Present only when the existing UV0/image/sampler/transform reader can
    // decode the descriptor and its non-negative finite scale. IDs are
    // temporary import-catalog IDs; neither value is an admitted binding.
    std::optional<render::TextureRef> inspected_binding{};
    std::optional<double> inspected_scale{};
};
// Applies both per encoded image and to all encoded images in one import.
inline constexpr std::size_t kGltfMaterialMaxEncodedImageBytes = 64U * 1024U * 1024U;
struct GltfMaterialImportLimits {
    // Logical RGBA8 output of one validation decode, not codec scratch or
    // the memory held by the encoded source and returned catalog.
    std::uint64_t max_single_decoded_image_bytes = 64ULL * 1024ULL * 1024ULL;
    // Cumulative decoded output processed sequentially; this bounds work,
    // not simultaneously resident image bytes.
    std::uint64_t max_total_decoded_work_bytes = 1024ULL * 1024ULL * 1024ULL;
};
struct ImportedGltfMaterials {
    project::MaterialCatalog catalog;
    // Index+1 is the temporary image asset ID in catalog. Caller remaps IDs
    // and admits these verified PNG/JPEGs to its own content-addressed source store.
    std::vector<std::vector<std::uint8_t>> encoded_images;
    // Per source material, map glTF TEXCOORD_0/1 to temporary authored UV IDs.
    std::vector<std::array<render::UvSetId, 2U>> material_uv_sets;
    assets::Sha256Digest artifact_digest;
    std::uint64_t logical_peak_decoded_image_bytes = 0U;
    std::uint64_t logical_total_decoded_work_bytes = 0U;
    // Appearance the source carried that Cartographer could not represent
    // and therefore did not import. Empty means a faithful import.
    std::vector<std::string> losses;
    // Bounded raw descriptors for optional clearcoat normal inputs that the
    // current catalog cannot retain. Required extensions still fail closed.
    std::vector<GltfUnrepresentedClearcoatNormal> unrepresented_clearcoat_normals;
};
// Materials-only reimport of Cartographer's bounded embedded GLTF/GLB profile.
// The scene adapter can disable the profile requirement for the same strictly
// supported glTF 2.0 material subset; this never relaxes appearance validation.
// Geometry/hierarchy are not imported. No external URI is read during parsing;
// external images must have been captured in an owned source package. Unknown visual
// extensions, UV sets beyond TEXCOORD_1 and unrepresentable samplers fail closed.
[[nodiscard]] core::Result<ImportedGltfMaterials>
import_gltf_materials(std::span<const std::uint8_t> bytes,
                      bool require_cartographer_profile = true,
                      const GltfMaterialImportLimits& limits = {});
} // namespace carto::io
