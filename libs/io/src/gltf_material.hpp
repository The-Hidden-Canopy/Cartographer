#pragma once
#include <carto/io/gltf_export.hpp>
#include <carto/project/project.hpp>
#include <carto/render/material.hpp>
namespace carto::io::detail {
struct UsdaPreviewSurface {
    core::Vec4d diffuse_opacity;
    core::Vec3d emission;
    double metallic = 0.0, roughness = 0.5, ior = 1.5;
    double clearcoat = 0.0, clearcoat_roughness = 0.0, opacity_threshold = 0.0;
};
struct GltfMaterialProjection {
    std::size_t index = 0;
    std::optional<render::UvSetId> uv;
    bool requires_tangent_frame = false;
    std::optional<std::size_t> baked_texcoord{};
    std::optional<UsdaPreviewSurface> usda_preview{};
    // glTF TEXCOORD_n order, with the tangent-dependent map UV first.
    std::vector<render::UvSetId> uv_sets{};
};
class GltfMaterialWriter {
  public:
    GltfMaterialWriter(const project::ProjectDocument &, const GltfExportOptions &,
                       GltfExportReport &);
    ~GltfMaterialWriter();
    [[nodiscard]] core::Result<GltfMaterialProjection> material(std::uint64_t mesh,
                                                                std::optional<std::uint32_t> slot);
    // Preserve the complete sorted index mapping for the legacy constant profile.
    [[nodiscard]] core::Result<void> prepare_catalog();
    // Complete comma-terminated top-level JSON members, added to the same
    // atomic single-file GLTF/GLB document, never a sidecar authoring source.
    [[nodiscard]] core::Result<std::string> finish();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace carto::io::detail
