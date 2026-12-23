#include <carto/geometry/modifier_stack.hpp>
#include <carto/geometry/solidify.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace carto;
using geometry::FaceId;
using geometry::VertexId;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// Two coplanar quads in XY, normal +Z: 6 vertices, 7 edges, 6 on the boundary.
geometry::EditableMesh strip() {
    geometry::EditableMesh mesh;
    check(static_cast<bool>(mesh.insert_bulk(
        {{VertexId{1}, {0, 0, 0}}, {VertexId{2}, {1, 0, 0}}, {VertexId{3}, {1, 1, 0}},
         {VertexId{4}, {0, 1, 0}}, {VertexId{5}, {2, 0, 0}}, {VertexId{6}, {2, 1, 0}}},
        {{FaceId{1}, {VertexId{1}, VertexId{2}, VertexId{3}, VertexId{4}}},
         {FaceId{2}, {VertexId{2}, VertexId{5}, VertexId{6}, VertexId{3}}}})),
        "strip topology");
    return mesh;
}

geometry::EditableMesh cube() {
    geometry::EditableMesh mesh;
    check(static_cast<bool>(mesh.insert_bulk(
        {{VertexId{1}, {0, 0, 0}}, {VertexId{2}, {1, 0, 0}}, {VertexId{3}, {1, 1, 0}},
         {VertexId{4}, {0, 1, 0}}, {VertexId{5}, {0, 0, 1}}, {VertexId{6}, {1, 0, 1}},
         {VertexId{7}, {1, 1, 1}}, {VertexId{8}, {0, 1, 1}}},
        {{FaceId{1}, {VertexId{1}, VertexId{4}, VertexId{3}, VertexId{2}}},
         {FaceId{2}, {VertexId{5}, VertexId{6}, VertexId{7}, VertexId{8}}},
         {FaceId{3}, {VertexId{1}, VertexId{2}, VertexId{6}, VertexId{5}}},
         {FaceId{4}, {VertexId{2}, VertexId{3}, VertexId{7}, VertexId{6}}},
         {FaceId{5}, {VertexId{3}, VertexId{4}, VertexId{8}, VertexId{7}}},
         {FaceId{6}, {VertexId{4}, VertexId{1}, VertexId{5}, VertexId{8}}}})),
        "cube topology");
    return mesh;
}

void solidify_open_surface_closes_its_rim() {
    const auto source = strip();
    const auto result = geometry::solidify_mesh(source, {0.25, -1.0});
    check(static_cast<bool>(result), "solidify strip");
    const auto& mesh = result.value();
    check(mesh.vertex_count() == 12U, "two shells of vertices");
    check(mesh.face_count() == 2U * 2U + 6U, "two shells plus one rim quad per boundary edge");
    check(static_cast<bool>(mesh.validate()), "solid validates");
    check(static_cast<bool>(mesh.compile()), "solid compiles");
    // offset -1 keeps the source as the outer shell, with its IDs and positions.
    for (const auto& vertex : source.vertices_sorted()) {
        const auto* outer = mesh.find_vertex(vertex.id);
        const auto* inner = mesh.find_vertex(VertexId{6U + vertex.id.value});
        check(outer != nullptr && inner != nullptr, "outer keeps IDs, inner sits above them");
        check(outer->position.z == 0.0, "outer shell is the source surface");
        check(std::abs(inner->position.z + 0.25) < 1e-12, "inner shell lies one thickness behind");
    }
    for (const auto& edge : mesh.edges_sorted(64U)) {
        check(edge.second_half_edge.has_value(), "solidified strip is closed");
    }
}

void solidify_offset_centres_the_shell() {
    const auto result = geometry::solidify_mesh(strip(), {0.5, 0.0});
    check(static_cast<bool>(result), "centred solidify");
    check(std::abs(result.value().find_vertex(VertexId{1})->position.z - 0.25) < 1e-12, "outer half thickness");
    check(std::abs(result.value().find_vertex(VertexId{7})->position.z + 0.25) < 1e-12, "inner half thickness");
}

void solidify_closed_surface_has_no_rim() {
    const auto result = geometry::solidify_mesh(cube(), {0.1, -1.0});
    check(static_cast<bool>(result), "solidify cube");
    check(result.value().face_count() == 12U, "closed source makes two disjoint shells");
    check(static_cast<bool>(result.value().validate()), "hollow cube validates");
    // Corner normals point along the diagonal, so the inner corner moves inward.
    const auto* inner = result.value().find_vertex(VertexId{8U + 7U});
    const double step = 0.1 / std::sqrt(3.0);
    check(std::abs(inner->position.x - (1.0 - step)) < 1e-12, "inner corner moves along the corner normal");
}

void solidify_refuses_invalid_requests() {
    const auto source = strip();
    check(!geometry::solidify_mesh(source, {0.0, -1.0}), "zero thickness refused");
    check(!geometry::solidify_mesh(source, {-1.0, -1.0}), "negative thickness refused");
    check(!geometry::solidify_mesh(source, {std::nan(""), -1.0}), "NaN thickness refused");
    check(!geometry::solidify_mesh(source, {0.1, 1.5}), "offset outside [-1, 1] refused");
    check(!geometry::solidify_mesh(geometry::EditableMesh{}, {0.1, -1.0}), "empty mesh refused");
}

std::vector<geometry::Modifier> stack() {
    return {
        {"mirror", true, geometry::MirrorModifier{geometry::MeshMirrorAxis::x, 0.0}},
        {"subdivide", true, geometry::SubdivideModifier{{1U, true}}},
        {"solidify", true, geometry::SolidifyModifier{{0.05, -1.0}}},
    };
}

void stack_evaluates_without_touching_the_source() {
    const auto source = strip();
    const auto before = source.vertices_sorted();
    const auto mods = stack();
    const auto result = geometry::evaluate_modifier_stack(source, mods);
    check(static_cast<bool>(result), "stack evaluates");
    const auto& evaluation = result.value();
    check(evaluation.stages.size() == 3U && evaluation.evaluated_stages == 3U, "every stage ran");
    check(evaluation.reused_stages == 0U, "no cache, no reuse");
    check(evaluation.stages[0].face_count == 2U, "mirror keeps the face count");
    check(evaluation.stages[1].face_count == 8U, "one subdivision level quadruples quads");
    check(evaluation.stages[2].face_count > 16U, "solidify adds shells and rim");
    check(static_cast<bool>(evaluation.mesh.validate()), "stack result validates");
    const auto after = source.vertices_sorted();
    check(after.size() == before.size() && after[0].position.x == before[0].position.x, "source untouched");
}

void cache_reuses_only_unchanged_stages() {
    const auto source = strip();
    auto mods = stack();
    geometry::ModifierStackCache cache;

    auto first = geometry::evaluate_modifier_stack(source, mods, &cache);
    check(static_cast<bool>(first) && first.value().evaluated_stages == 3U, "cold cache evaluates all");
    check(cache.size() == 3U, "cache holds one entry per stage");

    auto second = geometry::evaluate_modifier_stack(source, mods, &cache);
    check(static_cast<bool>(second) && second.value().reused_stages == 3U, "unchanged stack is fully reused");
    check(second.value().mesh.face_count() == first.value().mesh.face_count(), "reused result matches");

    std::get<geometry::SolidifyModifier>(mods[2].parameters).options.thickness = 0.1;
    auto third = geometry::evaluate_modifier_stack(source, mods, &cache);
    check(static_cast<bool>(third), "edited stack evaluates");
    check(third.value().reused_stages == 2U && third.value().evaluated_stages == 1U,
          "editing the last stage re-runs only that stage");
    check(!third.value().stages[2].reused, "edited stage was evaluated");

    std::get<geometry::MirrorModifier>(mods[0].parameters).plane = 0.5;
    auto fourth = geometry::evaluate_modifier_stack(source, mods, &cache);
    check(static_cast<bool>(fourth) && fourth.value().evaluated_stages == 3U,
          "editing the first stage invalidates everything downstream");

    // Same parameters but a moved source vertex must not reuse anything.
    auto moved = strip();
    check(static_cast<bool>(moved.set_vertex_position(VertexId{1}, {0.0, 0.0, 0.25})), "move vertex");
    auto fifth = geometry::evaluate_modifier_stack(moved, mods, &cache);
    check(static_cast<bool>(fifth) && fifth.value().reused_stages == 0U, "changed input is never reused");
}

void disabled_stage_passes_through() {
    auto mods = stack();
    mods[1].enabled = false;
    const auto result = geometry::evaluate_modifier_stack(strip(), mods);
    check(static_cast<bool>(result), "stack with disabled stage evaluates");
    check(result.value().evaluated_stages == 2U, "disabled stage does not run");
    check(!result.value().stages[1].enabled && result.value().stages[1].face_count == 2U,
          "disabled stage reports its pass-through input");
}

void failing_stage_names_itself() {
    auto mods = stack();
    std::get<geometry::SolidifyModifier>(mods[2].parameters).options.thickness = -1.0;
    geometry::ModifierStackCache cache;
    const auto result = geometry::evaluate_modifier_stack(strip(), mods, &cache);
    check(!result, "invalid stage refuses the stack");
    bool named = false;
    for (const auto& context : result.error().context) {
        if (context.find("modifier 2 'solidify'") != std::string::npos) named = true;
    }
    check(named, "diagnostic names the failing stage");

    const std::vector<geometry::Modifier> too_many(geometry::ModifierStackCache::max_stages + 1U,
        geometry::Modifier{"mirror", true, geometry::MirrorModifier{}});
    check(!geometry::evaluate_modifier_stack(strip(), too_many), "stage limit enforced");
}

} // namespace

int main() {
    try {
        solidify_open_surface_closes_its_rim();
        solidify_offset_centres_the_shell();
        solidify_closed_surface_has_no_rim();
        solidify_refuses_invalid_requests();
        stack_evaluates_without_touching_the_source();
        cache_reuses_only_unchanged_stages();
        disabled_stage_passes_through();
        failing_stage_names_itself();
    } catch (const std::exception& error) {
        std::cerr << "modifier stack test failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "modifier stack tests passed\n";
    return 0;
}
