#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/eval/graph.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/scene/scene.hpp>

#include <optional>
#include <vector>

namespace carto::project {

struct ModuleMateAnchor {
    scene::ObjectId object;
    std::uint64_t mesh_asset = 0U;
    geometry::FaceId face;
    geometry::EdgeId edge;
    assets::Sha256Digest boundary_digest;
};

struct ModuleMateRecipe {
    eval::NodeId node;
    ModuleMateAnchor moving;
    ModuleMateAnchor target;
};

// Fingerprint the directed face boundary from its selected edge. Positions
// are excluded so a dimension edit can preserve the geometric reference.
[[nodiscard]] core::Result<assets::Sha256Digest> module_mate_boundary_digest(
    const geometry::EditableMesh& mesh, geometry::FaceId face, geometry::EdgeId edge);

[[nodiscard]] core::Result<std::optional<ModuleMateRecipe>> find_module_mate_recipe(
    const eval::EvaluationGraph& graph, scene::ObjectId moving);
[[nodiscard]] core::Result<std::vector<ModuleMateRecipe>> find_module_mates_for_target(
    const eval::EvaluationGraph& graph, scene::ObjectId target, bool include_descendants = false);
[[nodiscard]] core::Result<eval::NodeId> set_module_mate_recipe(
    eval::EvaluationGraph& graph, const ModuleMateRecipe& recipe);

} // namespace carto::project
