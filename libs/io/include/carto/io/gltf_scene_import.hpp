#pragma once
#include <carto/geometry/mesh.hpp>
#include <carto/io/gltf_material_import.hpp>
#include <carto/kinematic/graph.hpp>
#include <carto/kinematic/skin.hpp>
#include <carto/project/imported_skin.hpp>
#include <carto/scene/scene.hpp>
#include <cstdint>
#include <optional>
#include <filesystem>
namespace carto::io {
// One skinned node. The graph's JointId i + 1 is the skin's joint i, carried
// by node joint_nodes[i]; rest transforms come from the inverse bind matrices.
// Influence keys are compiled-mesh vertex indices of mesh_asset.
struct ImportedGltfSkin {
    std::uint64_t node = 0U;
    std::uint64_t mesh_asset = 0U;
    std::vector<std::uint64_t> joint_nodes;
    kinematic::KinematicGraph graph;
    std::map<std::uint32_t, std::vector<kinematic::JointInfluence>> influences;
    std::vector<project::ImportedSkinClip> clips;
};
struct ImportedGltfScene {
    std::vector<geometry::EditableMesh> meshes;
    // Source node/mesh indices become one-based temporary identities.
    std::vector<scene::SceneObject> nodes;
    ImportedGltfMaterials materials;
    // This catalog entry is a derived projection, not a source material index.
    std::optional<std::uint64_t> projected_default_material;
    // Filled only when GltfSceneImportOptions::import_skins is set.
    std::vector<ImportedGltfSkin> skins;
    std::vector<std::string> warnings;
};
// Per-scene admission bounds. They cover production character and creature
// scans (several hundred thousand triangles) with headroom; the triangle
// bound also caps the per-face provenance arrays an exporter may attach.
inline constexpr std::size_t kGltfSceneMaxVertices = 4'000'000U;
inline constexpr std::size_t kGltfSceneMaxTriangles = 4'000'000U;
struct GltfSceneImportOptions {
    // glTF's implicit material is single-sided. The authoring viewport is
    // two-sided, so callers must explicitly accept this visual projection.
    bool allow_default_material_projection = false;
    GltfMaterialImportLimits material_limits{};
    // Skins, their joint weights and the clips that animate their joints are
    // imported instead of refused. Animation of non-joint nodes, morph
    // weights, cubic-spline keys and cameras are still refused.
    bool import_skins = false;
};
// Snapshots the exact document and referenced external sibling buffers and PNG/JPEG images into a
// single bounded source artifact.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> capture_gltf_scene_source(
    const std::filesystem::path& document_path, std::span<const std::uint8_t> bytes);
// Static triangle scenes, embedded glTF/GLB or an owned captured source.
// COLOR_0 is imported as linear corner-domain color4; orphan color values
// remain in the glTF source and are reported.
// Parsing never consults the filesystem, network or executable adapters.
// Unsupported visual/animation features fail before an authoring document can
// be changed.
[[nodiscard]] core::Result<ImportedGltfScene>
import_gltf_scene(std::span<const std::uint8_t> bytes,
                  GltfSceneImportOptions options = {});
} // namespace carto::io
