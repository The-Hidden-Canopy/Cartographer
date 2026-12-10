#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/eval/graph.hpp>
#include <carto/geometry/sweep.hpp>
#include <carto/render/material.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace carto::project {

class ProjectDocument;

inline constexpr std::string_view kEvaluationCurveType = "carto.geometry.curve_path.v1";
inline constexpr std::string_view kEvaluationSweepType = "carto.geometry.sweep.v1";
inline constexpr std::string_view kEvaluationSweepMaterialType = "carto.geometry.sweep_material.v1";
inline constexpr std::string_view kEvaluationRailingType = "carto.geometry.railing_recipe.v1";

struct SweepEvaluationGraph {
    eval::EvaluationGraph graph;
    eval::NodeId output;
    eval::NodeId curve;
};

struct SweepEvaluationOutput {
    std::string sweep_identity;
    std::optional<render::MaterialId> material;
};

struct SweepMaterialEvaluationGraph {
    eval::EvaluationGraph graph;
    eval::NodeId output;
    SweepEvaluationOutput resolved;
};

struct RailingRecipeMember {
    // Retired members keep their source revisions but have no output node.
    eval::NodeId output;
    core::Revision curve_revision;
    core::Revision sweep_revision;
};

struct RailingEvaluationRecipe {
    eval::NodeId node;
    geometry::RailingParameters parameters;
    std::string base_curve;
    assets::Sha256Digest base_digest;
    assets::Sha256Digest member_digest;
    std::vector<RailingRecipeMember> members;
};

// The recipe is an inline typed graph parameter. It travels with the normal
// graph blob through undo, reopen and Save As.
[[nodiscard]] core::Result<std::optional<RailingEvaluationRecipe>> find_railing_recipe(
    const eval::EvaluationGraph& graph, std::string_view identity);
[[nodiscard]] core::Result<RailingEvaluationRecipe> read_railing_recipe(
    const eval::EvaluationGraph& graph, eval::NodeId node);
[[nodiscard]] core::Result<eval::NodeId> set_railing_recipe(
    eval::EvaluationGraph& graph, const RailingEvaluationRecipe& recipe);

// Binds typed graph nodes to hashes of canonical authored source bytes.
[[nodiscard]] core::Result<SweepEvaluationGraph> make_sweep_evaluation_graph(
    const ProjectDocument& project, std::string_view sweep_identity);
[[nodiscard]] core::Result<SweepEvaluationGraph> append_sweep_evaluation_graph(
    const ProjectDocument& project, eval::EvaluationGraph graph, std::string_view sweep_identity);
// Rebinds one output while preserving the output ID and downstream wires.
[[nodiscard]] core::Result<SweepEvaluationGraph> rebind_sweep_evaluation_graph(
    const ProjectDocument& project, eval::EvaluationGraph graph, eval::NodeId output,
    std::string_view sweep_identity);

// Validates the complete requested dependency path and returns the live sweep
// identity for the existing procedural geometry materializer.
[[nodiscard]] core::Result<std::string> resolve_sweep_evaluation_graph(
    const ProjectDocument& project, const eval::EvaluationGraph& graph, eval::NodeId output);

// Appends a material output to a typed sweep, or rebinds an existing material
// output in place. Its exact catalog source and dependencies are pinned.
[[nodiscard]] core::Result<SweepMaterialEvaluationGraph> bind_sweep_evaluation_material(
    const ProjectDocument& project, eval::EvaluationGraph graph, eval::NodeId output,
    render::MaterialId material);
[[nodiscard]] core::Result<SweepEvaluationOutput> resolve_sweep_evaluation_output(
    const ProjectDocument& project, const eval::EvaluationGraph& graph, eval::NodeId output);

} // namespace carto::project
