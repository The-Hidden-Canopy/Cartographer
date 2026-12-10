#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/eval/graph.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/scene/scene.hpp>

#include <optional>
#include <string_view>

namespace carto::project {

inline constexpr std::string_view kEvaluationSketchPadType = "carto.geometry.sketch_pad.v1";

struct SketchPadRecipe {
    eval::NodeId node;
    scene::ObjectId object;
    std::uint64_t mesh_asset = 0U;
    assets::Sha256Digest mesh_digest;
    geometry::DimensionedSketch sketch;
    double depth = 0.0;
    bool generate_uv = false;
    std::vector<geometry::SketchPadCut> cuts;
    std::optional<geometry::SketchRevolveOptions> revolve;
};

enum class SketchRecipeAxis : std::uint8_t { x, y };

// Edits a draft recipe. Existing references keep their geometric identity.
[[nodiscard]] core::Result<void> insert_sketch_axis_after(
    SketchPadRecipe& draft, SketchRecipeAxis axis, std::size_t after);
[[nodiscard]] core::Result<void> remove_unused_sketch_axis(
    SketchPadRecipe& draft, SketchRecipeAxis axis, std::size_t index);
// Freezes eligible dependents at their solved values before removing the
// selected draft axis. Outline corners still need their original axes.
[[nodiscard]] core::Result<void> detach_and_remove_sketch_axis(
    SketchPadRecipe& draft, SketchRecipeAxis axis, std::size_t index);
[[nodiscard]] core::Result<void> move_sketch_pad_cut(SketchPadRecipe& draft, std::size_t from, std::size_t to);
[[nodiscard]] assets::Sha256Digest sketch_pad_recipe_digest(const SketchPadRecipe& recipe);

[[nodiscard]] core::Result<std::optional<SketchPadRecipe>> find_sketch_pad_recipe(
    const eval::EvaluationGraph& graph, scene::ObjectId object);
[[nodiscard]] core::Result<eval::NodeId> set_sketch_pad_recipe(
    eval::EvaluationGraph& graph, const SketchPadRecipe& recipe);

} // namespace carto::project
