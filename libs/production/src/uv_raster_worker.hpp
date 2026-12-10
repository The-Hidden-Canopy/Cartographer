#pragma once

#include <carto/production/bake_graph.hpp>
#include <carto/project/project.hpp>

#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::production::detail {

inline constexpr std::size_t kMaxVerifiedUvRasterSamples = 1024U * 1024U;

template <typename Recipe>
[[nodiscard]] Recipe document_uv_tile_recipe(const Recipe& base, BakeTileCoordinate tile) {
    Recipe recipe = base;
    recipe.tile_u = tile.tile_u;
    recipe.tile_v = tile.tile_v;
    recipe.identity += "/tile/" + std::to_string(tile.tile_u) + "/" + std::to_string(tile.tile_v);
    return recipe;
}

template <typename Recipe, typename ValidateSource>
[[nodiscard]] core::Result<std::vector<BakeTileCoordinate>> plan_document_uv_tiles(
    const Recipe& base, const project::ProjectDocument& document, std::string_view map_name,
    ValidateSource validate_source, std::uint64_t retained_bytes_per_texel, std::stop_token stop_token) {
    using Output = core::Result<std::vector<BakeTileCoordinate>>;
    const auto cancelled = [&] {
        return Output::failure(core::Diagnostic(core::ErrorCode::invalid_state,
            std::string(map_name) + " tile schedule cancelled; no partial schedule was returned"));
    };
    if (stop_token.stop_requested()) return cancelled();
    if (auto valid = base.validate(); !valid) return Output::failure(valid.error());
    if (auto valid = validate_source(base, document); !valid) return Output::failure(valid.error());
    const auto target = document.meshes().find(base.target_mesh_asset);
    if (target == document.meshes().end()) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            std::string(map_name) + " target mesh is missing from the bound project"));
    }
    auto tiles = enumerate_bake_tiles(target->second, base.target_uv_set, stop_token);
    if (!tiles) return tiles;
    const auto texels = static_cast<std::uint64_t>(base.width) * base.height;
    const auto over_budget = [&] {
        return Output::failure(core::Diagnostic(core::ErrorCode::unsupported,
            std::string(map_name) + " schedule exceeds its aggregate retained tile budget"));
    };
    if (texels == 0U || retained_bytes_per_texel == 0U ||
        texels > kMaxBakeTileScheduleRgbaBytes / retained_bytes_per_texel) return over_budget();
    const auto raster_bytes = texels * retained_bytes_per_texel;
    auto remaining_bytes = kMaxBakeTileScheduleRgbaBytes;
    for (const auto tile : tiles.value()) {
        if (stop_token.stop_requested()) return cancelled();
        const auto recipe = document_uv_tile_recipe(base, tile);
        if (auto valid = recipe.validate(); !valid) {
            return Output::failure(valid.error().with_context(
                "UDIM tile " + std::to_string(tile.tile_u) + "," + std::to_string(tile.tile_v)));
        }
        const auto metadata_bytes = recipe.serialize().size() + 4096ULL;
        if (raster_bytes > remaining_bytes || metadata_bytes > remaining_bytes - raster_bytes) return over_budget();
        remaining_bytes -= raster_bytes + metadata_bytes;
    }
    return tiles;
}

struct UvRasterTriangle {
    geometry::FaceId face;
    std::uint32_t fan_index = 0U;
    std::array<core::Vec2d, 3U> tile_uvs{};
};

struct UvRasterSample {
    geometry::FaceId face;
    std::uint32_t fan_index = 0U;
    std::array<double, 3U> barycentric{};
};

// A worker verifies every dense texel, including uncovered texels, against
// the canonical rasterizer before the encoder can seal an artifact.
using UvRasterWorker = std::function<core::Result<void>(std::span<const UvRasterTriangle>,
    std::span<const UvRasterSample>, std::uint32_t width, std::uint32_t height)>;

[[nodiscard]] WorldPositionExecutionReport compile_world_position_with_raster(
    const WorldPositionRecipe& recipe, const project::ProjectDocument& document,
    const UvRasterWorker& worker, std::stop_token stop_token);

[[nodiscard]] MaterialSurfaceIdExecutionReport compile_material_surface_id_with_raster(
    const MaterialSurfaceIdRecipe& recipe, const project::ProjectDocument& document,
    const UvRasterWorker& worker, std::stop_token stop_token);

} // namespace carto::production::detail
