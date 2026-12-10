#pragma once

#include <carto/io/gltf_export.hpp>

#include <cstdint>
#include <filesystem>

namespace carto::desktop {
[[nodiscard]] inline io::GltfExportOptions interchange_export_options(
    const std::filesystem::path& project_path, bool bake_graphs, std::uint32_t bake_resolution,
    bool large_bake_budget = false) {
    io::GltfExportOptions options{};
    options.project_path = project_path;
    options.graph_bake_resolution = bake_graphs ? bake_resolution : 0U;
    if (bake_graphs && large_bake_budget) {
        options.graph_bake_texel_limit = 8ULL * 4096ULL * 4096ULL;
        options.graph_bake_work_byte_limit = 1792ULL * 1024ULL * 1024ULL;
        options.embedded_image_byte_limit = 320ULL * 1024ULL * 1024ULL;
    }
    return options;
}
} // namespace carto::desktop
