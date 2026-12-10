#pragma once

#include <carto/agent/workbench.hpp>
#include <carto/ai/ai.hpp>

namespace carto::agent::detail {
// Use the execution grammar, never substring matching, for embedded identities.
inline core::Result<std::vector<geometry::EdgeId>> checkpoint_edges(const AgentPlanStep& step) {
    std::vector<geometry::EdgeId> edges;
    if (const auto* edge = std::get_if<geometry::EdgeId>(&step.target.component)) edges.push_back(*edge);
    const auto* vertex = std::get_if<geometry::VertexId>(&step.target.component);
    const auto* face = std::get_if<geometry::FaceId>(&step.target.component);
    if (vertex != nullptr || face != nullptr) {
        editor::ToolRegistry tools;
        if (auto registered = tools.register_builtin_tools(); !registered)
            return core::Result<std::vector<geometry::EdgeId>>::failure(registered.error());
        editor::AuthoringContext authoring;
        authoring.selection_mode = vertex != nullptr
            ? editor::SelectionMode::vertex : editor::SelectionMode::face;
        authoring.objects = {step.target.object};
        authoring.component_object = step.target.object;
        authoring.component_mesh_revision = core::Revision{};
        if (vertex != nullptr) {
            authoring.vertices = {*vertex};
        } else {
            authoring.faces = {*face};
        }
        ai::Context context{core::Revision{}, authoring, ai::build_operation_ontology(tools.descriptors())};
        ai::NativePlanner planner;
        const auto proposal = planner.propose(step.intent, context);
        if (!proposal) {
            // A failed face intent could already be checkpointed for review.
            // Only a valid knife intent introduces embedded edge identities.
            if (face != nullptr) return core::Result<std::vector<geometry::EdgeId>>::success(std::move(edges));
            return core::Result<std::vector<geometry::EdgeId>>::failure(proposal.error());
        }
        if (proposal.value().preview_kind == editor::PreviewKind::slide_vertex &&
            !proposal.value().parameters.support_edge) {
            return core::Result<std::vector<geometry::EdgeId>>::failure(core::Diagnostic(
                core::ErrorCode::invalid_state,
                "checkpoint slide requires an explicit support edge to preserve endpoint identity"));
        }
        if (proposal.value().parameters.support_edge) edges.push_back(*proposal.value().parameters.support_edge);
        if (const auto& chord = proposal.value().parameters.knife_chord) {
            edges.push_back(chord->first_edge);
            edges.push_back(chord->second_edge);
        }
    }
    return core::Result<std::vector<geometry::EdgeId>>::success(std::move(edges));
}
} // namespace carto::agent::detail

