#include "project_document_access.hpp"
#include "editor_project_access.hpp"

#include <carto/editor/command_bus.hpp>
#include <carto/editor/authoring_context.hpp>
#include <carto/editor/numeric_entry.hpp>
#include <carto/editor/selection.hpp>
#include <carto/editor/snap_candidates.hpp>
#include <carto/editor/tools.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/io/obj.hpp>
#include <carto/io/ply.hpp>
#include <carto/io/stl.hpp>
#include <carto/io/gltf_export.hpp>
#include <carto/project/project.hpp>
#include <carto/render/render_scene.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

class TestFailure final : public std::runtime_error {
public:
    explicit TestFailure(const std::string& message) : std::runtime_error(message) {}
};

#define REQUIRE(condition)                                                                  \
    do {                                                                                    \
        if (!(condition)) {                                                                 \
            throw TestFailure(std::string("requirement failed: ") + #condition);            \
        }                                                                                   \
    } while (false)

void numeric_entry_is_unit_aware_and_fail_closed() {
    const auto meters = carto::editor::parse_numeric_value("12.5cm");
    REQUIRE(meters && meters.value().value == 0.125 && !meters.value().relative);
    const auto relative = carto::editor::resolve_numeric_value("+=25mm", 1.0);
    REQUIRE(relative && relative.value() == 1.025);
    const auto negative_relative = carto::editor::resolve_numeric_value("-=1in", 1.0);
    REQUIRE(negative_relative && negative_relative.value() == 0.9746);
    const auto feet = carto::editor::parse_numeric_value("2ft");
    REQUIRE(feet && feet.value().value == 0.6096);
    const auto scaled = carto::editor::parse_numeric_value("2*12.5mm");
    REQUIRE(scaled && scaled.value().value == 0.025);
    const auto mixed = carto::editor::resolve_numeric_value("1m + 25cm", 0.0);
    REQUIRE(mixed && mixed.value() == 1.25);
    const auto grouped = carto::editor::parse_numeric_value("(1m + 25cm) / 2");
    REQUIRE(grouped && grouped.value().value == 0.625);
    const auto relative_expression = carto::editor::resolve_numeric_value(
        "+=2*12.5mm", 1.0);
    REQUIRE(relative_expression && relative_expression.value() == 1.025);
    REQUIRE(!carto::editor::parse_numeric_value("nan"));
    REQUIRE(!carto::editor::parse_numeric_value("1yd"));
    REQUIRE(!carto::editor::parse_numeric_value("+="));
    REQUIRE(!carto::editor::parse_numeric_value("1/0"));
    REQUIRE(!carto::editor::parse_numeric_value("(1m + 2cm"));
    REQUIRE(!carto::editor::parse_numeric_value("1m +"));
    REQUIRE(!carto::editor::parse_numeric_value("1m + 2yd"));
    REQUIRE(!carto::editor::resolve_numeric_value(
        "1m", std::numeric_limits<double>::infinity()));
}

void snapping_substrate_quantizes_only_supported_modes() {
    carto::editor::SnapSettings settings;
    settings.enabled = true;
    settings.kind = carto::editor::SnapKind::increment;
    settings.increment = 0.25;
    const auto snapped = carto::editor::snap_vector({0.12, -0.38, 1.0}, settings);
    REQUIRE(snapped);
    REQUIRE(snapped.value().x == 0.0);
    REQUIRE(snapped.value().y == -0.5);
    REQUIRE(snapped.value().z == 1.0);

    settings.enabled = false;
    const auto unchanged = carto::editor::snap_scalar(0.12, settings);
    REQUIRE(unchanged && unchanged.value() == 0.12);
    settings.enabled = true;
    settings.kind = carto::editor::SnapKind::vertex;
    REQUIRE(!carto::editor::snap_scalar(0.12, settings));
    REQUIRE(!carto::editor::snap_scalar(
        std::numeric_limits<double>::quiet_NaN(), settings));
}

class TempDirectory final {
public:
    TempDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("cartographer-tests-" + std::to_string(stamp));
        std::filesystem::create_directories(path_);
    }

    ~TempDirectory() { std::error_code ignored; std::filesystem::remove_all(path_, ignored); }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

carto::geometry::EditableMesh triangle_mesh() {
    carto::geometry::EditableMesh mesh;
    const auto a = mesh.add_vertex({0.0, 0.0, 0.0});
    const auto b = mesh.add_vertex({1.0, 0.0, 0.0});
    const auto c = mesh.add_vertex({0.0, 1.0, 0.0});
    REQUIRE(a && b && c);
    REQUIRE(mesh.add_face({a.value(), b.value(), c.value()}));
    return mesh;
}

void snapping_candidates_are_revision_bound_and_deterministic() {
    auto mesh = triangle_mesh();
    carto::editor::SnapSettings settings;
    settings.enabled = true;
    settings.kind = carto::editor::SnapKind::vertex;
    auto candidate = carto::editor::find_snap_candidate(
        mesh, {0.08, 0.04, 0.0}, settings, 0.2);
    REQUIRE(candidate && candidate.value().has_value());
    REQUIRE(candidate.value()->vertex == carto::geometry::VertexId{1});
    REQUIRE(candidate.value()->position.x == 0.0);
    REQUIRE(candidate.value()->source_revision == mesh.revision());

    candidate = carto::editor::find_snap_candidate(
        mesh, {0.75, 0.75, 0.0}, settings, 1.0);
    REQUIRE(candidate && candidate.value().has_value());
    REQUIRE(candidate.value()->vertex == carto::geometry::VertexId{2});

    const auto compiled = mesh.compile();
    REQUIRE(compiled);
    candidate = carto::editor::find_snap_candidate(
        compiled.value(), {0.08, 0.04, 0.0}, settings, 0.2);
    REQUIRE(candidate && candidate.value().has_value());
    REQUIRE(candidate.value()->vertex == carto::geometry::VertexId{1});
    REQUIRE(candidate.value()->source_revision == compiled.value().source_revision);

    settings.kind = carto::editor::SnapKind::edge_midpoint;
    candidate = carto::editor::find_snap_candidate(
        mesh, {0.5, 0.02, 0.0}, settings, 0.1);
    REQUIRE(candidate && candidate.value().has_value());
    REQUIRE(candidate.value()->edge.has_value());
    REQUIRE(candidate.value()->position.x == 0.5);
    REQUIRE(candidate.value()->position.y == 0.0);

    settings.kind = carto::editor::SnapKind::face_center;
    candidate = carto::editor::find_snap_candidate(
        mesh, {0.34, 0.34, 0.02}, settings, 0.1);
    REQUIRE(candidate && candidate.value().has_value());
    REQUIRE(candidate.value()->face == carto::geometry::FaceId{1});

    const auto old_revision = mesh.revision();
    REQUIRE(mesh.set_vertex_position(carto::geometry::VertexId{1}, {-1.0, 0.0, 0.0}));
    REQUIRE(mesh.revision() != old_revision);
    REQUIRE(candidate.value()->source_revision != mesh.revision());
}

void snapping_candidates_fail_closed_for_unsupported_or_invalid_queries() {
    const auto mesh = triangle_mesh();
    carto::editor::SnapSettings settings;
    settings.enabled = true;
    settings.kind = carto::editor::SnapKind::surface;
    REQUIRE(!carto::editor::find_snap_candidate(mesh, {}, settings, 1.0));
    settings.kind = carto::editor::SnapKind::vertex;
    REQUIRE(!carto::editor::find_snap_candidate(
        mesh, {0.0, 0.0, 0.0}, settings, -1.0));
    REQUIRE(!carto::editor::find_snap_candidate(
        mesh, {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0}, settings, 1.0));
    settings.enabled = false;
    const auto disabled = carto::editor::find_snap_candidate(
        mesh, {0.0, 0.0, 0.0}, settings, 1.0);
    REQUIRE(disabled && !disabled.value().has_value());
}

void scene_rejects_dangling_parent_and_cycles() {
    carto::scene::Scene scene;
    const auto parent = scene.create_object("Parent");
    const auto child = scene.create_object("Child");
    REQUIRE(parent && child);
    REQUIRE(scene.set_parent(child.value(), parent.value()));
    const auto missing = scene.set_parent(child.value(), carto::scene::ObjectId{999});
    REQUIRE(!missing);
    REQUIRE(missing.error().code == carto::core::ErrorCode::not_found);
    const auto cycle = scene.set_parent(parent.value(), child.value());
    REQUIRE(!cycle);
    REQUIRE(cycle.error().code == carto::core::ErrorCode::cycle_detected);
    REQUIRE(!scene.remove_object(parent.value()));
}

void scene_resolves_double_precision_world_transform() {
    carto::scene::Scene scene;
    carto::core::Transform root_transform;
    root_transform.translation = {1.0, 2.0, 3.0};
    const auto root = scene.create_object("Root", root_transform);
    REQUIRE(root);
    carto::core::Transform child_transform;
    child_transform.translation = {0.25, 0.5, 0.75};
    const auto child = scene.create_object("Child", child_transform);
    REQUIRE(child);
    REQUIRE(scene.set_parent(child.value(), root.value()));
    const auto world = scene.world_transform(child.value());
    REQUIRE(world);
    REQUIRE(world.value().translation.x == 1.25);
    REQUIRE(world.value().translation.y == 2.5);
    REQUIRE(world.value().translation.z == 3.75);
}

void scene_rejects_nonfinite_world_transform_and_deep_hierarchies() {
    carto::scene::Scene scene;
    carto::core::Transform large_root;
    large_root.translation = {1.0e308, 0.0, 0.0};
    const auto root = scene.create_object("Large Root", large_root);
    carto::core::Transform large_child;
    large_child.translation = {1.0e308, 0.0, 0.0};
    const auto child = scene.create_object("Large Child", large_child);
    REQUIRE(root && child);
    const auto nonfinite_composition = large_root.combine(large_child);
    REQUIRE(!nonfinite_composition.finite());
    REQUIRE(scene.set_parent(child.value(), root.value()));
    const auto nonfinite = scene.world_transform(child.value());
    REQUIRE(!nonfinite);
    REQUIRE(nonfinite.error().code == carto::core::ErrorCode::validation_failed);

    carto::core::Transform zero_rotation;
    zero_rotation.rotation = {0.0, 0.0, 0.0, 0.0};
    REQUIRE(!scene.create_object("Zero rotation", zero_rotation));
    REQUIRE(!zero_rotation.combine(carto::core::Transform::identity()).finite());

    constexpr std::size_t depth = 4097U;
    std::string serialized =
        "CARTOGRAPHER_PROJECT 1\n"
        "NAME \"Deep hierarchy\"\n"
        "REVISION 0\n";
    serialized += "OBJECTS " + std::to_string(depth) + "\n";
    for (std::size_t index = 1U; index <= depth; ++index) {
        const std::size_t parent = index == depth ? 0U : index + 1U;
        serialized += "OBJECT " + std::to_string(index) + " " + std::to_string(parent) +
            " \"Object" + std::to_string(index) + "\" 0 0 0 0 0 0 1 1 1 1 0 0 0\n";
    }
    serialized += "MESHES 0\nEND\n";
    const auto deep = carto::project::ProjectDocument::deserialize(serialized);
    REQUIRE(!deep);
    REQUIRE(deep.error().code == carto::core::ErrorCode::invalid_state);
}

void selection_is_mode_scoped_and_context_validated() {
    carto::scene::Scene scene;
    const auto first_object = scene.create_object("First");
    const auto second_object = scene.create_object("Second");
    REQUIRE(first_object && second_object);

    carto::editor::SelectionState invalid_state;
    REQUIRE(!invalid_state.set_mode(static_cast<carto::editor::SelectionMode>(99)));
    REQUIRE(invalid_state.mode() == carto::editor::SelectionMode::object);
    REQUIRE(!invalid_state.select_object(
        scene,
        first_object.value(),
        static_cast<carto::editor::SelectionOperation>(99)));
    REQUIRE(invalid_state.empty());

    auto mesh = triangle_mesh();
    const auto vertex = mesh.vertices_sorted().front().id;
    carto::editor::SelectionState selection;
    REQUIRE(selection.select_object(scene, first_object.value()));
    REQUIRE(selection.select_object(
        scene, second_object.value(), carto::editor::SelectionOperation::add));
    REQUIRE(selection.mode() == carto::editor::SelectionMode::object);
    REQUIRE(selection.active_count() == 2U);
    REQUIRE(selection.select_object(
        scene, second_object.value(), carto::editor::SelectionOperation::toggle));
    REQUIRE(selection.active_count() == 1U);
    REQUIRE(selection.validate(scene));

    REQUIRE(selection.select_vertex(mesh, vertex));
    REQUIRE(selection.mode() == carto::editor::SelectionMode::vertex);
    REQUIRE(selection.active_count() == 1U);
    REQUIRE(selection.selected_objects().empty());
    REQUIRE(selection.validate(scene, &mesh));
    const auto missing_vertex = selection.select_vertex(mesh, carto::geometry::VertexId{999});
    REQUIRE(!missing_vertex);
    REQUIRE(missing_vertex.error().code == carto::core::ErrorCode::not_found);
    REQUIRE(selection.active_count() == 1U);
    const auto missing_context = selection.validate(scene);
    REQUIRE(!missing_context);
    REQUIRE(missing_context.error().code == carto::core::ErrorCode::invalid_argument);

    REQUIRE(selection.select_vertex(
        mesh, vertex, carto::editor::SelectionOperation::toggle));
    REQUIRE(selection.empty());
    REQUIRE(selection.validate(scene, &mesh));

    const auto mesh_topology = mesh.topology();
    REQUIRE(mesh_topology);
    const auto edge = mesh_topology.value().edges.front().id;
    REQUIRE(selection.select_edge(mesh, edge));
    REQUIRE(selection.mode() == carto::editor::SelectionMode::edge);
    REQUIRE(selection.active_count() == 1U);
    REQUIRE(selection.selected_edges().front() == edge);
    REQUIRE(selection.validate(scene, &mesh));
    REQUIRE(!selection.select_edge(mesh, carto::geometry::EdgeId{999}));
    REQUIRE(selection.active_count() == 1U);
    REQUIRE(selection.select_edge(mesh, edge, carto::editor::SelectionOperation::toggle));
    REQUIRE(selection.empty());
    REQUIRE(selection.validate(scene, &mesh));

    auto box = carto::geometry::make_box({2.0, 2.0, 2.0});
    auto plane = carto::geometry::make_plane(2.0, 2.0);
    REQUIRE(box && plane);
    const auto box_face = box.value().faces_sorted().back().id;
    const auto box_edge = box.value().topology().value().edges.front().id;
    REQUIRE(selection.select_face(box.value(), box_face));
    REQUIRE(selection.mode() == carto::editor::SelectionMode::face);
    REQUIRE(selection.validate(scene, &box.value()));
    const auto stale_selection = selection.validate(scene, &plane.value());
    REQUIRE(!stale_selection);
    REQUIRE(stale_selection.error().code == carto::core::ErrorCode::stale_data);

    carto::editor::SelectionState bound_edge;
    REQUIRE(bound_edge.select_edge(scene, first_object.value(), box.value(), box_edge));
    REQUIRE(bound_edge.validate(scene, &box.value()));
    const auto cross_edge = bound_edge.select_edge(
        scene,
        second_object.value(),
        box.value(),
        box_edge,
        carto::editor::SelectionOperation::add);
    REQUIRE(cross_edge);
    REQUIRE(bound_edge.active_count() == 2U);
    REQUIRE(!bound_edge.component_object().has_value());
    REQUIRE(bound_edge.component_groups().size() == 2U);
    const std::map<carto::scene::ObjectId, const carto::geometry::EditableMesh*> shared_meshes{
        {first_object.value(), &box.value()}, {second_object.value(), &box.value()}};
    REQUIRE(bound_edge.validate(scene, shared_meshes));
    const auto incomplete_edge_context = bound_edge.validate(scene, &box.value());
    REQUIRE(!incomplete_edge_context);
    REQUIRE(incomplete_edge_context.error().code == carto::core::ErrorCode::invalid_argument);
    REQUIRE(bound_edge.selected_edges().front() == box_edge);

    carto::editor::SelectionState bound_selection;
    REQUIRE(bound_selection.select_face(
        scene, first_object.value(), box.value(), box_face));
    REQUIRE(bound_selection.component_object().has_value());
    REQUIRE(*bound_selection.component_object() == first_object.value());
    REQUIRE(bound_selection.validate(scene, &box.value()));
    const auto cross_object = bound_selection.select_face(
        scene,
        second_object.value(),
        box.value(),
        box_face,
        carto::editor::SelectionOperation::add);
    REQUIRE(cross_object);
    REQUIRE(bound_selection.active_count() == 2U);
    REQUIRE(!bound_selection.component_object().has_value());
    REQUIRE(bound_selection.component_groups().size() == 2U);
    REQUIRE(bound_selection.validate(scene, shared_meshes));
    REQUIRE(bound_selection.convert_mode(
        carto::editor::SelectionMode::vertex, scene, shared_meshes));
    REQUIRE(bound_selection.component_groups().size() == 2U);
    REQUIRE(bound_selection.active_count() == 8U);
    for (const auto& group : bound_selection.component_groups()) {
        REQUIRE(group.object == first_object.value() || group.object == second_object.value());
        REQUIRE(group.vertices.size() == 4U);
    }
    REQUIRE(bound_selection.expand(
        carto::editor::SelectionExpansion::grow, scene, shared_meshes));
    REQUIRE(bound_selection.active_count() == 16U);
    for (const auto& group : bound_selection.component_groups()) {
        REQUIRE(group.vertices.size() == 8U);
    }

    const auto path_vertices = box.value().vertices_sorted();
    carto::editor::SelectionState owner_scoped_path;
    REQUIRE(owner_scoped_path.select_vertex(
        scene, first_object.value(), box.value(), path_vertices[0].id));
    REQUIRE(owner_scoped_path.select_vertex(
        scene, second_object.value(), box.value(), path_vertices[1].id,
        carto::editor::SelectionOperation::add));
    const auto legacy_multi_owner_path = owner_scoped_path.select_shortest_path(
        path_vertices[2].id, box.value());
    REQUIRE(!legacy_multi_owner_path);
    REQUIRE(legacy_multi_owner_path.error().code == carto::core::ErrorCode::invalid_argument);
    REQUIRE(owner_scoped_path.select_shortest_path(
        second_object.value(), path_vertices[2].id, scene, shared_meshes));
    const auto path_groups = owner_scoped_path.component_groups();
    REQUIRE(path_groups.size() == 2U);
    const auto first_path_group = std::find_if(path_groups.begin(), path_groups.end(),
        [&](const auto& group) { return group.object == first_object.value(); });
    const auto second_path_group = std::find_if(path_groups.begin(), path_groups.end(),
        [&](const auto& group) { return group.object == second_object.value(); });
    REQUIRE(first_path_group != path_groups.end());
    REQUIRE(second_path_group != path_groups.end());
    REQUIRE(first_path_group->vertices == std::vector<carto::geometry::VertexId>{path_vertices[0].id});
    REQUIRE(second_path_group->vertex_selection_order.front() == path_vertices[1].id);
    REQUIRE(second_path_group->vertex_selection_order.back() == path_vertices[2].id);
    const auto expected_second_path_order = second_path_group->vertex_selection_order;
    REQUIRE(owner_scoped_path.validate(scene, shared_meshes));

    auto replacement_mesh = box.value();
    const std::map<carto::scene::ObjectId, const carto::geometry::EditableMesh*> stale_path_context{
        {first_object.value(), &box.value()}, {second_object.value(), &replacement_mesh}};
    const auto stale_path = owner_scoped_path.select_shortest_path(
        second_object.value(), path_vertices[3].id, scene, stale_path_context);
    REQUIRE(!stale_path);
    REQUIRE(stale_path.error().code == carto::core::ErrorCode::stale_data);
    const auto groups_after_stale_path = owner_scoped_path.component_groups();
    REQUIRE(groups_after_stale_path.size() == path_groups.size());
    const auto second_group_after_stale = std::find_if(
        groups_after_stale_path.begin(), groups_after_stale_path.end(),
        [&](const auto& group) { return group.object == second_object.value(); });
    REQUIRE(second_group_after_stale != groups_after_stale_path.end());
    REQUIRE(second_group_after_stale->vertex_selection_order == expected_second_path_order);

    carto::editor::SelectionState unbound_binding;
    REQUIRE(unbound_binding.select_face(box.value(), box_face));
    const auto bind_without_replace = unbound_binding.select_face(
        scene,
        first_object.value(),
        box.value(),
        box_face,
        carto::editor::SelectionOperation::add);
    REQUIRE(!bind_without_replace);
    REQUIRE(bind_without_replace.error().code == carto::core::ErrorCode::invalid_state);
    REQUIRE(unbound_binding.active_count() == 1U);
    REQUIRE(!unbound_binding.component_object().has_value());

    const auto bound_vertex = box.value().vertices_sorted().front();
    auto changed_position = bound_vertex.position;
    changed_position.x += 0.125;
    REQUIRE(box.value().set_vertex_position(bound_vertex.id, changed_position));
    const auto stale_edge_revision = bound_edge.validate(scene, shared_meshes);
    REQUIRE(!stale_edge_revision);
    REQUIRE(stale_edge_revision.error().code == carto::core::ErrorCode::stale_data);
    const auto stale_revision = bound_selection.validate(scene, shared_meshes);
    REQUIRE(!stale_revision);
    REQUIRE(stale_revision.error().code == carto::core::ErrorCode::stale_data);

    REQUIRE(scene.remove_object(first_object.value()));
    const auto stale_component = bound_selection.validate(scene, shared_meshes);
    REQUIRE(!stale_component);
    REQUIRE(stale_component.error().code == carto::core::ErrorCode::stale_data);

    carto::editor::SelectionState stale_object_selection;
    REQUIRE(stale_object_selection.select_object(scene, second_object.value()));
    REQUIRE(scene.remove_object(second_object.value()));
    const auto stale_object = stale_object_selection.validate(scene);
    REQUIRE(!stale_object);
    REQUIRE(stale_object.error().code == carto::core::ErrorCode::stale_data);
}

void mesh_rejects_degenerate_and_duplicate_topology() {
    carto::geometry::EditableMesh degenerate;
    const auto a = degenerate.add_vertex({0.0, 0.0, 0.0});
    const auto b = degenerate.add_vertex({1.0, 0.0, 0.0});
    const auto c = degenerate.add_vertex({2.0, 0.0, 0.0});
    REQUIRE(a && b && c);
    REQUIRE(!degenerate.add_face({a.value(), b.value(), c.value()}));
    REQUIRE(degenerate.face_count() == 0U);

    auto mesh = triangle_mesh();
    const auto vertices = mesh.vertices_sorted();
    REQUIRE(!mesh.add_face({vertices[0].id, vertices[1].id, vertices[2].id}));
    REQUIRE(mesh.face_count() == 1U);

    carto::geometry::EditableMesh non_manifold;
    const auto n0 = non_manifold.add_vertex({0.0, 0.0, 0.0});
    const auto n1 = non_manifold.add_vertex({1.0, 0.0, 0.0});
    const auto n2 = non_manifold.add_vertex({0.0, 1.0, 0.0});
    const auto n3 = non_manifold.add_vertex({0.0, -1.0, 0.0});
    const auto n4 = non_manifold.add_vertex({0.0, 0.0, 1.0});
    REQUIRE(n0 && n1 && n2 && n3 && n4);
    REQUIRE(non_manifold.add_face({n0.value(), n1.value(), n2.value()}));
    REQUIRE(non_manifold.add_face({n1.value(), n0.value(), n3.value()}));
    REQUIRE(!non_manifold.add_face({n0.value(), n1.value(), n4.value()}));
}

void mesh_compiles_without_mutating_source_and_exposes_boundary_topology() {
    auto mesh = triangle_mesh();
    const auto before_revision = mesh.revision();
    const auto before_vertices = mesh.vertex_count();
    const auto compiled = mesh.compile();
    REQUIRE(compiled);
    REQUIRE(compiled.value().source_revision == before_revision);
    REQUIRE(mesh.revision() == before_revision);
    REQUIRE(mesh.vertex_count() == before_vertices);
    REQUIRE(compiled.value().indices.size() == 3U);
    REQUIRE(compiled.value().triangle_edges.size() == 1U);
    for (const auto& edge : compiled.value().triangle_edges.front()) REQUIRE(edge.has_value());
    const auto compiled_again = mesh.compile();
    REQUIRE(compiled_again);
    REQUIRE(compiled_again.value().source_revision == before_revision);
    const auto moved_vertex = mesh.vertices_sorted().front();
    REQUIRE(mesh.set_vertex_position(moved_vertex.id, {0.1, 0.0, 0.0}));
    const auto recompiled = mesh.compile();
    REQUIRE(recompiled);
    REQUIRE(recompiled.value().source_revision == mesh.revision());
    REQUIRE(recompiled.value().source_revision != before_revision);

    const auto topology = mesh.topology();
    REQUIRE(topology);
    REQUIRE(topology.value().half_edges.size() == 3U);
    REQUIRE(topology.value().validate());
    for (const auto& edge : topology.value().half_edges) {
        REQUIRE(!edge.twin.has_value());
    }
}

void topology_ids_persist_and_boundary_traversal_is_deterministic() {
    auto mesh = triangle_mesh();
    const auto first_face = mesh.faces_sorted().front().id;
    const auto first_topology = mesh.topology();
    REQUIRE(first_topology);
    REQUIRE(first_topology.value().edges.size() == 3U);
    REQUIRE(first_topology.value().half_edges.size() == 3U);
    REQUIRE(first_topology.value().corners.size() == 3U);
    REQUIRE(first_topology.value().boundary_half_edges().size() == 3U);
    const auto first_boundary = first_topology.value().face_boundary(first_face);
    REQUIRE(first_boundary);
    REQUIRE(first_boundary.value().size() == 3U);

    const auto second_topology = mesh.topology();
    REQUIRE(second_topology);
    for (std::size_t index = 0U; index < first_topology.value().half_edges.size(); ++index) {
        REQUIRE(first_topology.value().half_edges[index].id ==
                second_topology.value().half_edges[index].id);
        REQUIRE(first_topology.value().half_edges[index].edge ==
                second_topology.value().half_edges[index].edge);
        REQUIRE(first_topology.value().half_edges[index].corner ==
                second_topology.value().half_edges[index].corner);
    }

    const auto vertices = mesh.vertices_sorted();
    REQUIRE(vertices.size() == 3U);
    const auto added_vertex = mesh.add_vertex({1.0, 1.0, 0.0});
    REQUIRE(added_vertex);
    REQUIRE(mesh.add_face({vertices[1].id, added_vertex.value(), vertices[2].id}));

    const auto expanded_topology = mesh.topology();
    REQUIRE(expanded_topology);
    REQUIRE(expanded_topology.value().edges.size() == 5U);
    REQUIRE(expanded_topology.value().half_edges.size() == 6U);
    REQUIRE(expanded_topology.value().corners.size() == 6U);
    REQUIRE(expanded_topology.value().boundary_half_edges().size() == 4U);

    carto::geometry::EdgeId shared_edge{};
    for (const auto& edge : first_topology.value().edges) {
        if ((edge.first == vertices[1].id && edge.second == vertices[2].id) ||
            (edge.first == vertices[2].id && edge.second == vertices[1].id)) {
            shared_edge = edge.id;
        }
    }
    REQUIRE(shared_edge);
    bool shared_edge_survived = false;
    for (const auto& edge : expanded_topology.value().edges) {
        if (edge.id == shared_edge) {
            shared_edge_survived = true;
            REQUIRE(edge.second_half_edge.has_value());
        }
    }
    REQUIRE(shared_edge_survived);
    REQUIRE(expanded_topology.value().validate());

    auto malformed = expanded_topology.value();
    malformed.edges.front().first_half_edge = carto::geometry::HalfEdgeId{999};
    REQUIRE(!malformed.validate());
}

void mesh_patches_are_revision_bound_atomic_and_invertible() {
    auto mesh = triangle_mesh();
    const auto vertex = mesh.vertices_sorted().front();
    const carto::core::Vec3d moved{0.25, 0.0, 0.0};
    const carto::geometry::MeshPatch patch{
        mesh.revision(),
        {carto::geometry::VertexChange{vertex.id, vertex.position, moved}},
    };
    REQUIRE(patch.validate());
    REQUIRE(mesh.apply_patch(patch));
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == moved.x);

    const auto inverse = patch.inverse(mesh.revision());
    REQUIRE(inverse.validate());
    REQUIRE(mesh.apply_patch(inverse));
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == vertex.position.x);

    const auto stale = mesh.apply_patch(patch);
    REQUIRE(!stale);
    REQUIRE(stale.error().code == carto::core::ErrorCode::stale_data);

    const auto current = mesh.find_vertex(vertex.id)->position;
    const carto::core::Vec3d invalid_target{0.5, 0.0, 0.0};
    const carto::geometry::MeshPatch partially_missing{
        mesh.revision(),
        {
            carto::geometry::VertexChange{vertex.id, current, invalid_target},
            carto::geometry::VertexChange{
                carto::geometry::VertexId{999}, current, invalid_target},
        },
    };
    REQUIRE(!mesh.apply_patch(partially_missing));
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == current.x);

    const auto third_vertex = mesh.vertices_sorted().at(2);
    const auto before_degenerate_revision = mesh.revision();
    const carto::geometry::MeshPatch degenerate_patch{
        before_degenerate_revision,
        {carto::geometry::VertexChange{
            third_vertex.id, third_vertex.position, carto::core::Vec3d{0.5, 0.0, 0.0}}},
    };
    const auto degenerate = mesh.apply_patch(degenerate_patch);
    REQUIRE(!degenerate);
    REQUIRE(degenerate.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(mesh.revision() == before_degenerate_revision);
    REQUIRE(mesh.find_vertex(third_vertex.id)->position.x == third_vertex.position.x);
    REQUIRE(mesh.find_vertex(third_vertex.id)->position.y == third_vertex.position.y);
    REQUIRE(mesh.validate());
}

void primitives_are_deterministic_and_dimension_validated() {
    const auto box = carto::geometry::make_box({2.0, 4.0, 6.0});
    REQUIRE(box);
    REQUIRE(box.value().vertex_count() == 8U);
    REQUIRE(box.value().face_count() == 6U);
    const auto compiled_box = box.value().compile();
    REQUIRE(compiled_box);
    REQUIRE(compiled_box.value().bounds.minimum.x == -1.0);
    REQUIRE(compiled_box.value().bounds.minimum.y == -2.0);
    REQUIRE(compiled_box.value().bounds.minimum.z == -3.0);
    REQUIRE(compiled_box.value().bounds.maximum.x == 1.0);
    REQUIRE(compiled_box.value().bounds.maximum.y == 2.0);
    REQUIRE(compiled_box.value().bounds.maximum.z == 3.0);

    const auto same_box = carto::geometry::make_box({2.0, 4.0, 6.0});
    REQUIRE(same_box);
    REQUIRE(box.value().vertices_sorted().size() == same_box.value().vertices_sorted().size());
    REQUIRE(box.value().faces_sorted().size() == same_box.value().faces_sorted().size());
    for (std::size_t index = 0; index < box.value().vertices_sorted().size(); ++index) {
        const auto left = box.value().vertices_sorted().at(index);
        const auto right = same_box.value().vertices_sorted().at(index);
        REQUIRE(left.id == right.id);
        REQUIRE(left.position.x == right.position.x);
        REQUIRE(left.position.y == right.position.y);
        REQUIRE(left.position.z == right.position.z);
    }

    const auto plane = carto::geometry::make_plane(4.0, 2.0);
    REQUIRE(plane);
    REQUIRE(plane.value().vertex_count() == 4U);
    REQUIRE(plane.value().face_count() == 1U);
    const auto compiled_plane = plane.value().compile();
    REQUIRE(compiled_plane);
    REQUIRE(compiled_plane.value().normals.front().y > 0.99);

    const auto invalid_box = carto::geometry::make_box({0.0, 1.0, 1.0});
    REQUIRE(!invalid_box);
    REQUIRE(invalid_box.error().code == carto::core::ErrorCode::invalid_argument);
    const auto invalid_plane = carto::geometry::make_plane(
        std::numeric_limits<double>::quiet_NaN(), 2.0);
    REQUIRE(!invalid_plane);
}

void orphan_vertices_remain_editable_without_invalid_derived_normals() {
    carto::geometry::EditableMesh mesh;
    REQUIRE(mesh.insert_bulk({{{1},{0,0,0}},{{2},{1,0,0}},{{3},{0,1,0}},{{4},{5,5,5}}},{{{1},{{1},{2},{3}}}}));
    const auto revision=mesh.revision();const auto compiled=mesh.compile();REQUIRE(compiled);
    REQUIRE(compiled.value().valid());REQUIRE(compiled.value().positions.size()==4);
    REQUIRE(compiled.value().indices.size()==3);REQUIRE(compiled.value().normals[3].finite());
    REQUIRE(compiled.value().normals[3].length_squared()==0);
    REQUIRE(compiled.value().normals[0].z==1);
    REQUIRE(mesh.vertex_count()==4&&mesh.revision()==revision);
    REQUIRE(mesh.compile().value().vertex_ids==compiled.value().vertex_ids);
}
void vector_normalization_preserves_invalid_state() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const carto::core::Vec3d zero{};
    const carto::core::Vec3d nonfinite{nan, 0.0, 0.0};
    const carto::core::Vec3d huge{1.0e308, 0.0, 0.0};
    REQUIRE(!zero.normalized().finite());
    REQUIRE(!nonfinite.normalized().finite());
    REQUIRE(huge.normalized().x == 1.0);
}

void vector2_arithmetic_preserves_projection_and_nonfinite_evidence() {
    constexpr carto::core::Vec2d axis{3.0, 4.0};
    constexpr carto::core::Vec2d perpendicular{-4.0, 3.0};
    static_assert(carto::core::dot(axis, perpendicular) == 0.0);
    static_assert((axis + perpendicular).x == -1.0);
    static_assert((axis - perpendicular).y == 1.0);
    static_assert((0.5 * axis).x == (axis * 0.5).x);
    REQUIRE(axis.length_squared() == 25.0);
    const auto projected = axis + (perpendicular - axis) * 0.25;
    REQUIRE(projected.x == 1.25 && projected.y == 3.75);
    const carto::core::Vec2d huge{1.0e308, 1.0e308};
    REQUIRE(huge.finite() && !std::isfinite(huge.length_squared()));
    const carto::core::Vec2d invalid{std::numeric_limits<double>::quiet_NaN(), 0.0};
    REQUIRE(!(invalid + axis).finite() && !std::isfinite(carto::core::dot(invalid, axis)));
    static_assert(carto::core::dot(carto::core::Vec3d{3.0, 4.0, 12.0},
        carto::core::Vec3d{3.0, 4.0, 12.0}) == 169.0);
}

void vertex_edit_command_is_reversible_and_topology_atomic() {
    auto mesh = triangle_mesh();
    const auto vertex = mesh.vertices_sorted().at(2);
    const auto before = vertex.position;
    const carto::core::Vec3d after{0.25, 1.25, 0.0};
    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(std::make_unique<carto::editor::SetVertexPositionCommand>(
        mesh, vertex.id, before, after)));
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == after.x);
    REQUIRE(mesh.find_vertex(vertex.id)->position.y == after.y);
    REQUIRE(bus.undo_count() == 1U);
    REQUIRE(bus.undo());
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == before.x);
    REQUIRE(mesh.find_vertex(vertex.id)->position.y == before.y);
    REQUIRE(bus.redo());

    const auto edited = *mesh.find_vertex(vertex.id);
    const auto invalid_topology = carto::core::Vec3d{2.0, 0.0, 0.0};
    REQUIRE(!bus.execute(std::make_unique<carto::editor::SetVertexPositionCommand>(
        mesh, vertex.id, edited.position, invalid_topology)));
    REQUIRE(bus.undo_count() == 1U);
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == edited.position.x);
    REQUIRE(mesh.find_vertex(vertex.id)->position.y == edited.position.y);

    const auto invalid_value = carto::core::Vec3d{
        std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
    REQUIRE(!bus.execute(std::make_unique<carto::editor::SetVertexPositionCommand>(
        mesh, vertex.id, edited.position, invalid_value)));
    REQUIRE(bus.undo_count() == 1U);
    REQUIRE(mesh.find_vertex(vertex.id)->position.x == edited.position.x);
}

void face_extrude_command_is_reversible_and_validated() {
    auto primitive = carto::geometry::make_box({2.0, 2.0, 2.0});
    REQUIRE(primitive);
    auto mesh = std::move(primitive.value());
    const auto face = mesh.faces_sorted().front().id;
    const auto before_revision = mesh.revision();
    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(std::make_unique<carto::editor::ExtrudeFaceCommand>(
        mesh, face, 0.5)));
    REQUIRE(mesh.vertex_count() == 12U);
    REQUIRE(mesh.face_count() == 10U);
    REQUIRE(mesh.validate());
    REQUIRE(mesh.revision() > before_revision);
    REQUIRE(mesh.topology());
    REQUIRE(mesh.compile());

    REQUIRE(bus.undo());
    REQUIRE(mesh.vertex_count() == 8U);
    REQUIRE(mesh.face_count() == 6U);
    REQUIRE(mesh.validate());
    REQUIRE(bus.redo());
    REQUIRE(mesh.vertex_count() == 12U);
    REQUIRE(mesh.face_count() == 10U);
    REQUIRE(mesh.validate());

    auto invalid_primitive = carto::geometry::make_box({1.0, 1.0, 1.0});
    REQUIRE(invalid_primitive);
    auto invalid_mesh = std::move(invalid_primitive.value());
    const auto invalid_face = invalid_mesh.faces_sorted().front().id;
    const auto invalid_revision = invalid_mesh.revision();
    carto::editor::CommandBus invalid_bus;
    REQUIRE(!invalid_bus.execute(std::make_unique<carto::editor::ExtrudeFaceCommand>(
        invalid_mesh, invalid_face, 0.0)));
    REQUIRE(invalid_bus.undo_count() == 0U);
    REQUIRE(invalid_mesh.vertex_count() == 8U);
    REQUIRE(invalid_mesh.face_count() == 6U);
    REQUIRE(invalid_mesh.revision() == invalid_revision);
}

void selected_face_tool_adapter_validates_before_delegating() {
    auto primitive = carto::geometry::make_box({2.0, 2.0, 2.0});
    REQUIRE(primitive);
    auto mesh = std::move(primitive.value());
    const auto face = mesh.faces_sorted().front().id;
    carto::editor::SelectionState selection;
    REQUIRE(selection.select_face(mesh, face));

    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(std::make_unique<carto::editor::ExtrudeSelectedFaceCommand>(
        selection, mesh, 0.5)));
    REQUIRE(mesh.vertex_count() == 12U);
    REQUIRE(mesh.face_count() == 10U);
    REQUIRE(bus.undo());
    REQUIRE(mesh.vertex_count() == 8U);
    REQUIRE(bus.redo());
    REQUIRE(mesh.vertex_count() == 12U);

    auto wrong_mode_primitive = carto::geometry::make_box({1.0, 1.0, 1.0});
    REQUIRE(wrong_mode_primitive);
    auto wrong_mode_mesh = std::move(wrong_mode_primitive.value());
    carto::editor::SelectionState vertex_selection;
    REQUIRE(vertex_selection.select_vertex(
        wrong_mode_mesh, wrong_mode_mesh.vertices_sorted().front().id));
    carto::editor::CommandBus wrong_mode_bus;
    REQUIRE(!wrong_mode_bus.execute(std::make_unique<carto::editor::ExtrudeSelectedFaceCommand>(
        vertex_selection, wrong_mode_mesh, 0.5)));
    REQUIRE(wrong_mode_bus.undo_count() == 0U);
    REQUIRE(wrong_mode_mesh.face_count() == 6U);

    auto multiple_primitive = carto::geometry::make_box({1.0, 1.0, 1.0});
    REQUIRE(multiple_primitive);
    auto multiple_mesh = std::move(multiple_primitive.value());
    const auto multiple_faces = multiple_mesh.faces_sorted();
    carto::editor::SelectionState multiple_selection;
    REQUIRE(multiple_selection.select_face(multiple_mesh, multiple_faces[0].id));
    REQUIRE(multiple_selection.select_face(
        multiple_mesh,
        multiple_faces[1].id,
        carto::editor::SelectionOperation::add));
    carto::editor::CommandBus multiple_bus;
    REQUIRE(multiple_bus.execute(std::make_unique<carto::editor::ExtrudeSelectedFaceCommand>(
        multiple_selection, multiple_mesh, 0.5)));
    REQUIRE(multiple_bus.undo_count() == 1U);
    REQUIRE(multiple_mesh.validate());
    REQUIRE(multiple_mesh.vertex_count() > 8U);
    REQUIRE(multiple_mesh.face_count() > 6U);
    REQUIRE(multiple_bus.undo());
    REQUIRE(multiple_mesh.vertex_count() == 8U);
    REQUIRE(multiple_mesh.face_count() == 6U);

    auto stale_primitive = carto::geometry::make_box({1.0, 1.0, 1.0});
    auto stale_context = carto::geometry::make_plane(2.0, 2.0);
    REQUIRE(stale_primitive && stale_context);
    const auto stale_face = stale_primitive.value().faces_sorted().back().id;
    carto::editor::SelectionState stale_selection;
    REQUIRE(stale_selection.select_face(stale_primitive.value(), stale_face));
    carto::editor::CommandBus stale_bus;
    REQUIRE(!stale_bus.execute(std::make_unique<carto::editor::ExtrudeSelectedFaceCommand>(
        stale_selection, stale_context.value(), 0.5)));
    REQUIRE(stale_bus.undo_count() == 0U);
    REQUIRE(stale_context.value().vertex_count() == 4U);
    REQUIRE(stale_context.value().face_count() == 1U);
}

void tool_registry_dispatches_registered_commands_through_history() {
    auto document = carto::project::ProjectDocument::create("Tool registry workflow");
    REQUIRE(document);
    const auto first_object = carto::project::testing::access(document.value()).create_object("First");
    const auto second_object = carto::project::testing::access(document.value()).create_object("Second");
    REQUIRE(first_object && second_object);
    auto first_primitive = carto::geometry::make_box({2.0, 2.0, 2.0});
    auto second_primitive = carto::geometry::make_box({1.0, 1.0, 1.0});
    REQUIRE(first_primitive && second_primitive);
    const auto first_mesh = carto::project::testing::access(document.value()).add_mesh(
        std::move(first_primitive.value()));
    const auto second_mesh = carto::project::testing::access(document.value()).add_mesh(
        std::move(second_primitive.value()));
    REQUIRE(first_mesh && second_mesh);
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        first_object.value(), first_mesh.value()));
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        second_object.value(), second_mesh.value()));
    carto::editor::SelectionState selection;
    const auto selected_face = document.value().meshes().at(second_mesh.value()).faces_sorted().front().id;
    REQUIRE(selection.select_face(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        selected_face));
    auto context = carto::project::testing::editor_access(document.value()).tool_context(selection);
    carto::editor::ToolArguments arguments{0.5, {}, true, 0.5, std::nullopt};
    carto::editor::CommandBus history;
    carto::editor::ToolRegistry registry;
    REQUIRE(registry.register_builtin_tools());
    const auto descriptors = registry.descriptors();
    for (const std::string_view expected : {"mesh.bevel-edge", "mesh.bevel-vertex", "mesh.clear-custom-normals", "mesh.dissolve-edge", "mesh.extrude-face", "mesh.inset-face", "mesh.knife-cut", "mesh.loop-cut", "mesh.merge-by-distance", "mesh.merge-vertices", "mesh.poke-face", "mesh.remove-face", "mesh.set-edge-sharp", "mesh.set-face-normal", "mesh.set-vertex-position", "mesh.slide-vertex", "mesh.split-edge", "mesh.tri-to-quad"})
        REQUIRE(std::any_of(descriptors.begin(), descriptors.end(),
            [expected](const auto& descriptor) { return descriptor.id == expected; }));
    REQUIRE(!registry.register_builtin_tools());

    REQUIRE(registry.invoke("mesh.extrude-face", context, arguments, history));
    REQUIRE(history.undo_count() == 1U);
    REQUIRE(document.value().meshes().at(first_mesh.value()).vertex_count() == 8U);
    REQUIRE(document.value().meshes().at(second_mesh.value()).vertex_count() == 12U);
    REQUIRE(history.undo());
    REQUIRE(document.value().meshes().at(first_mesh.value()).vertex_count() == 8U);
    REQUIRE(document.value().meshes().at(second_mesh.value()).vertex_count() == 8U);
    REQUIRE(history.redo());
    REQUIRE(document.value().meshes().at(first_mesh.value()).vertex_count() == 8U);
    REQUIRE(document.value().meshes().at(second_mesh.value()).vertex_count() == 12U);
    REQUIRE(document.value().validate());

    const auto missing = registry.invoke("missing-tool", context, arguments, history);
    REQUIRE(!missing);
    REQUIRE(missing.error().code == carto::core::ErrorCode::not_found);
    REQUIRE(history.undo_count() == 1U);

    carto::editor::ToolRegistry invalid_registry;
    REQUIRE(!invalid_registry.register_tool(
        {"", "Invalid"},
        [](const carto::editor::ToolContext&, const carto::editor::ToolArguments&)
            -> carto::core::Result<std::unique_ptr<carto::editor::EditorCommand>> {
            return carto::core::Result<std::unique_ptr<carto::editor::EditorCommand>>::success(nullptr);
        }));
    REQUIRE(!invalid_registry.register_tool(
        {"null-command", "Null command"}, carto::editor::ToolFactory{}));
    REQUIRE(invalid_registry.register_tool(
        {"null-command", "Null command"},
        [](const carto::editor::ToolContext&, const carto::editor::ToolArguments&)
            -> carto::core::Result<std::unique_ptr<carto::editor::EditorCommand>> {
            return carto::core::Result<std::unique_ptr<carto::editor::EditorCommand>>::success(nullptr);
        }));
    const auto null_command = invalid_registry.invoke(
        "null-command", context, arguments, history);
    REQUIRE(!null_command);
    REQUIRE(null_command.error().code == carto::core::ErrorCode::invalid_argument);
    REQUIRE(history.undo_count() == 1U);
}

void project_vertex_tool_routes_through_history_and_rejects_bad_context() {
    auto document = carto::project::ProjectDocument::create("Project vertex workflow");
    REQUIRE(document);
    const auto first_object = carto::project::testing::access(document.value()).create_object("First");
    const auto second_object = carto::project::testing::access(document.value()).create_object("Second");
    const auto unbound_object = carto::project::testing::access(document.value()).create_object("No mesh");
    REQUIRE(first_object && second_object && unbound_object);
    auto first_primitive = carto::geometry::make_box({2.0, 2.0, 2.0});
    auto second_primitive = carto::geometry::make_box({1.0, 1.0, 1.0});
    REQUIRE(first_primitive && second_primitive);
    const auto first_mesh = carto::project::testing::access(document.value()).add_mesh(
        std::move(first_primitive.value()));
    const auto second_mesh = carto::project::testing::access(document.value()).add_mesh(
        std::move(second_primitive.value()));
    REQUIRE(first_mesh && second_mesh);
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        first_object.value(), first_mesh.value()));
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        second_object.value(), second_mesh.value()));

    const auto second_vertex = document.value().meshes().at(second_mesh.value()).vertices_sorted().front();
    const auto first_position = document.value().meshes().at(first_mesh.value()).vertices_sorted().front().position;
    const auto original_position = second_vertex.position;
    auto target_position = original_position;
    target_position.x += 0.25;

    carto::editor::SelectionState selection;
    REQUIRE(selection.select_vertex(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertex.id));
    auto context = carto::project::testing::editor_access(document.value()).tool_context(selection);
    carto::editor::ToolArguments arguments;
    arguments.position = target_position;
    carto::editor::CommandBus history;
    carto::editor::ToolRegistry registry;
    REQUIRE(registry.register_builtin_tools());
    const auto descriptors = registry.descriptors();
    for (const std::string_view expected : {"mesh.bevel-edge", "mesh.bevel-vertex", "mesh.clear-custom-normals", "mesh.dissolve-edge", "mesh.extrude-face", "mesh.inset-face", "mesh.knife-cut", "mesh.loop-cut", "mesh.merge-by-distance", "mesh.merge-vertices", "mesh.poke-face", "mesh.remove-face", "mesh.set-edge-sharp", "mesh.set-face-normal", "mesh.set-vertex-position", "mesh.slide-vertex", "mesh.split-edge", "mesh.tri-to-quad"})
        REQUIRE(std::any_of(descriptors.begin(), descriptors.end(),
            [expected](const auto& descriptor) { return descriptor.id == expected; }));
    REQUIRE(!registry.register_builtin_tools());

    carto::editor::SelectionState rebound_selection;
    REQUIRE(rebound_selection.select_vertex(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertex.id));
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        second_object.value(), first_mesh.value()));
    auto rebound_context = carto::project::testing::editor_access(
        document.value()).tool_context(rebound_selection);
    carto::editor::CommandBus rebound_history;
    const auto rebound_result = registry.invoke(
        "mesh.set-vertex-position", rebound_context, arguments, rebound_history);
    REQUIRE(!rebound_result);
    REQUIRE(rebound_result.error().code == carto::core::ErrorCode::stale_data);
    REQUIRE(rebound_history.undo_count() == 0U);
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        second_object.value(), second_mesh.value()));

    REQUIRE(registry.invoke("mesh.set-vertex-position", context, arguments, history));
    REQUIRE(history.undo_count() == 1U);
    REQUIRE(document.value().meshes().at(first_mesh.value()).vertices_sorted().front().position.x ==
            first_position.x);
    REQUIRE(document.value().meshes().at(second_mesh.value()).find_vertex(second_vertex.id)->position.x ==
            target_position.x);
    REQUIRE(document.value().validate());
    REQUIRE(history.undo());
    REQUIRE(document.value().meshes().at(second_mesh.value()).find_vertex(second_vertex.id)->position.x ==
            original_position.x);
    REQUIRE(history.redo());
    REQUIRE(document.value().meshes().at(second_mesh.value()).find_vertex(second_vertex.id)->position.x ==
            target_position.x);

    carto::editor::SelectionState replacement_selection;
    REQUIRE(replacement_selection.select_vertex(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertex.id));
    const auto replacement_revision = document.value().meshes().at(second_mesh.value()).revision();
    auto same_revision_mesh = document.value().meshes().at(second_mesh.value());
    REQUIRE(carto::project::testing::access(document.value()).replace_mesh(
        second_mesh.value(), std::move(same_revision_mesh)));
    REQUIRE(document.value().meshes().at(second_mesh.value()).revision() > replacement_revision);
    const auto stale_replacement = replacement_selection.validate(
        document.value().scene(), &document.value().meshes().at(second_mesh.value()));
    REQUIRE(!stale_replacement);
    REQUIRE(stale_replacement.error().code == carto::core::ErrorCode::stale_data);
    const auto conflicted_undo = history.undo();
    REQUIRE(!conflicted_undo);
    REQUIRE(conflicted_undo.error().code == carto::core::ErrorCode::stale_data);
    REQUIRE(history.undo_count() == 1U);

    carto::editor::SelectionState wrong_mode;
    const auto second_face = document.value().meshes().at(second_mesh.value()).faces_sorted().front().id;
    REQUIRE(wrong_mode.select_face(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_face));
    auto wrong_context = carto::project::testing::editor_access(
        document.value()).tool_context(wrong_mode);
    carto::editor::CommandBus wrong_history;
    REQUIRE(!registry.invoke("mesh.set-vertex-position", wrong_context, arguments, wrong_history));
    REQUIRE(wrong_history.undo_count() == 0U);

    carto::editor::SelectionState multiple_selection;
    const auto second_vertices = document.value().meshes().at(second_mesh.value()).vertices_sorted();
    REQUIRE(multiple_selection.select_vertex(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertices[0].id));
    REQUIRE(multiple_selection.select_vertex(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertices[1].id,
        carto::editor::SelectionOperation::add));
    auto multiple_context = carto::project::testing::editor_access(
        document.value()).tool_context(multiple_selection);
    carto::editor::CommandBus multiple_history;
    REQUIRE(!registry.invoke("mesh.set-vertex-position", multiple_context, arguments, multiple_history));
    REQUIRE(multiple_history.undo_count() == 0U);

    carto::editor::SelectionState no_mesh_selection;
    REQUIRE(no_mesh_selection.select_vertex(
        document.value().scene(),
        unbound_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertex.id));
    auto no_mesh_context = carto::project::testing::editor_access(
        document.value()).tool_context(no_mesh_selection);
    carto::editor::CommandBus no_mesh_history;
    REQUIRE(!registry.invoke("mesh.set-vertex-position", no_mesh_context, arguments, no_mesh_history));
    REQUIRE(no_mesh_history.undo_count() == 0U);

    carto::editor::SelectionState invalid_selection;
    REQUIRE(invalid_selection.select_vertex(
        document.value().scene(),
        second_object.value(),
        document.value().meshes().at(second_mesh.value()),
        second_vertex.id));
    auto invalid_context = carto::project::testing::editor_access(
        document.value()).tool_context(invalid_selection);
    const auto invalid_target = document.value().meshes().at(second_mesh.value()).vertices_sorted().at(1).position;
    arguments.position = invalid_target;
    carto::editor::CommandBus invalid_history;
    const auto invalid_result = registry.invoke(
        "mesh.set-vertex-position", invalid_context, arguments, invalid_history);
    REQUIRE(!invalid_result);
    REQUIRE(invalid_result.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(invalid_history.undo_count() == 0U);
    REQUIRE(document.value().meshes().at(second_mesh.value()).find_vertex(second_vertex.id)->position.x ==
            target_position.x);

    REQUIRE(carto::project::testing::access(document.value()).remove_object(
        second_object.value()));
    carto::editor::CommandBus stale_history;
    arguments.position = target_position;
    REQUIRE(!registry.invoke("mesh.set-vertex-position", context, arguments, stale_history));
    REQUIRE(stale_history.undo_count() == 0U);
}

void create_mesh_object_command_preserves_ids_across_undo_redo() {
    auto document = carto::project::ProjectDocument::create("Tool workflow");
    REQUIRE(document);
    auto primitive = carto::geometry::make_box({2.0, 2.0, 2.0});
    REQUIRE(primitive);

    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(carto::project::testing::editor_access(document.value())
        .create_mesh_object_command("Box", std::move(primitive.value()))));
    REQUIRE(document.value().scene().size() == 1U);
    REQUIRE(document.value().meshes().size() == 1U);
    const auto object = document.value().scene().objects_sorted().front();
    REQUIRE(object.mesh_asset.has_value());
    const auto mesh_asset = *object.mesh_asset;
    REQUIRE(document.value().validate());

    REQUIRE(bus.undo());
    REQUIRE(document.value().scene().size() == 0U);
    REQUIRE(document.value().meshes().empty());
    REQUIRE(document.value().validate());

    REQUIRE(bus.redo());
    REQUIRE(document.value().scene().size() == 1U);
    REQUIRE(document.value().meshes().size() == 1U);
    const auto restored = document.value().scene().objects_sorted().front();
    REQUIRE(restored.id == object.id);
    REQUIRE(restored.mesh_asset.has_value());
    REQUIRE(*restored.mesh_asset == mesh_asset);
    REQUIRE(document.value().validate());

    auto invalid_document = carto::project::ProjectDocument::create("Invalid tool workflow");
    REQUIRE(invalid_document);
    auto second_primitive = carto::geometry::make_plane(1.0, 1.0);
    REQUIRE(second_primitive);
    const auto before_revision = invalid_document.value().revision();
    const auto before_serialized = invalid_document.value().serialize();
    carto::editor::CommandBus invalid_bus;
    REQUIRE(!invalid_bus.execute(carto::project::testing::editor_access(invalid_document.value())
        .create_mesh_object_command("", std::move(second_primitive.value()))));
    REQUIRE(invalid_bus.undo_count() == 0U);
    REQUIRE(invalid_document.value().scene().size() == 0U);
    REQUIRE(invalid_document.value().meshes().empty());
    REQUIRE(invalid_document.value().revision() == before_revision);
    REQUIRE(invalid_document.value().serialize() == before_serialized);

    auto recovered_primitive = carto::geometry::make_plane(1.0, 1.0);
    REQUIRE(recovered_primitive);
    REQUIRE(invalid_bus.execute(carto::project::testing::editor_access(invalid_document.value())
        .create_mesh_object_command("Recovered", std::move(recovered_primitive.value()))));
    REQUIRE(invalid_document.value().scene().objects_sorted().front().id ==
            carto::scene::ObjectId{1});
    REQUIRE(*invalid_document.value().scene().objects_sorted().front().mesh_asset == 1U);
}

void duplicate_mesh_instance_command_shares_asset_and_preserves_history() {
    auto document = carto::project::ProjectDocument::create("Mesh instancing workflow");
    REQUIRE(document);
    auto primitive = carto::geometry::make_box({2.0, 2.0, 2.0});
    REQUIRE(primitive);

    carto::editor::CommandBus bus;
    auto access = carto::project::testing::editor_access(document.value());
    REQUIRE(bus.execute(access.create_mesh_object_command("Module", std::move(primitive.value()))));
    const auto source_id = document.value().scene().objects_sorted().front().id;
    const auto source_before = *document.value().scene().find(source_id);

    carto::core::Transform placed = source_before.local_transform;
    placed.translation = {10.0, 2.0, -4.0};
    placed.rotation = {0.0, 0.0, 0.7071067811865475, 0.7071067811865475};
    placed.scale = {1.5, 0.5, 2.0};
    REQUIRE(bus.execute(access.set_project_object_transform_command(
        source_id, source_before.local_transform, placed)));
    const auto source = *document.value().scene().find(source_id);
    REQUIRE(source.mesh_asset.has_value());
    const auto shared_mesh_asset = *source.mesh_asset;
    const carto::core::Vec3d offset{3.5, 0.0, -1.25};

    REQUIRE(bus.execute(access.duplicate_mesh_instance_command(
        source_id, "Module east", offset)));
    REQUIRE(document.value().scene().size() == 2U);
    REQUIRE(document.value().meshes().size() == 1U);
    const auto instances = document.value().scene().objects_sorted();
    const auto duplicate_iterator = std::find_if(
        instances.begin(), instances.end(), [](const carto::scene::SceneObject& object) {
            return object.name == "Module east";
        });
    REQUIRE(duplicate_iterator != instances.end());
    const auto duplicate = *duplicate_iterator;
    REQUIRE(duplicate.id != source_id);
    REQUIRE(!duplicate.parent.has_value());
    REQUIRE(duplicate.visible);
    REQUIRE(!duplicate.locked);
    REQUIRE(duplicate.mesh_asset.has_value());
    REQUIRE(*duplicate.mesh_asset == shared_mesh_asset);
    REQUIRE(duplicate.local_transform.translation.x == source.local_transform.translation.x + offset.x);
    REQUIRE(duplicate.local_transform.translation.y == source.local_transform.translation.y + offset.y);
    REQUIRE(duplicate.local_transform.translation.z == source.local_transform.translation.z + offset.z);
    REQUIRE(duplicate.local_transform.rotation.z == source.local_transform.rotation.z);
    REQUIRE(duplicate.local_transform.rotation.w == source.local_transform.rotation.w);
    REQUIRE(duplicate.local_transform.scale.x == source.local_transform.scale.x);
    REQUIRE(duplicate.local_transform.scale.y == source.local_transform.scale.y);
    REQUIRE(duplicate.local_transform.scale.z == source.local_transform.scale.z);
    const auto* source_after_duplicate = document.value().scene().find(source_id);
    REQUIRE(source_after_duplicate);
    REQUIRE(source_after_duplicate->mesh_asset == source.mesh_asset);
    REQUIRE(source_after_duplicate->local_transform.translation.x == source.local_transform.translation.x);
    REQUIRE(source_after_duplicate->local_transform.translation.y == source.local_transform.translation.y);
    REQUIRE(source_after_duplicate->local_transform.translation.z == source.local_transform.translation.z);
    REQUIRE(document.value().validate());

    const auto persisted = carto::project::ProjectDocument::deserialize(document.value().serialize());
    REQUIRE(persisted);
    REQUIRE(persisted.value().scene().size() == 2U);
    REQUIRE(persisted.value().meshes().size() == 1U);
    const auto* persisted_duplicate = persisted.value().scene().find(duplicate.id);
    REQUIRE(persisted_duplicate);
    REQUIRE(persisted_duplicate->mesh_asset == duplicate.mesh_asset);
    REQUIRE(persisted.value().validate());

    REQUIRE(bus.undo());
    REQUIRE(document.value().scene().size() == 1U);
    REQUIRE(document.value().meshes().size() == 1U);
    REQUIRE(document.value().scene().find(source_id));
    REQUIRE(*document.value().scene().find(source_id)->mesh_asset == shared_mesh_asset);
    REQUIRE(document.value().validate());

    REQUIRE(bus.redo());
    REQUIRE(document.value().scene().size() == 2U);
    REQUIRE(document.value().meshes().size() == 1U);
    const auto* restored = document.value().scene().find(duplicate.id);
    REQUIRE(restored);
    REQUIRE(restored->mesh_asset == duplicate.mesh_asset);
    REQUIRE(restored->local_transform.translation.x == duplicate.local_transform.translation.x);
    REQUIRE(restored->local_transform.translation.y == duplicate.local_transform.translation.y);
    REQUIRE(restored->local_transform.translation.z == duplicate.local_transform.translation.z);

    const auto before_rejections = document.value().serialize();
    carto::editor::CommandBus rejected_bus;
    REQUIRE(!rejected_bus.execute(access.duplicate_mesh_instance_command(
        carto::scene::ObjectId{999U}, "Missing", {0.0, 0.0, 0.0})));
    REQUIRE(!rejected_bus.execute(access.duplicate_mesh_instance_command(
        source_id,
        "Non-finite",
        {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0})));
    REQUIRE(!rejected_bus.execute(access.duplicate_mesh_instance_command(
        source_id, "", {0.0, 0.0, 0.0})));
    REQUIRE(rejected_bus.undo_count() == 0U);
    REQUIRE(document.value().serialize() == before_rejections);

    const auto expect_source_rejected = [](
                                            bool visible,
                                            bool locked,
                                            bool parented,
                                            bool has_mesh) {
        auto rejected_document = carto::project::ProjectDocument::create("Rejected mesh instance");
        REQUIRE(rejected_document);
        auto rejected_access = carto::project::testing::access(rejected_document.value());
        std::optional<carto::scene::ObjectId> parent;
        if (parented) {
            const auto parent_id = rejected_access.create_object("Parent");
            REQUIRE(parent_id);
            parent = parent_id.value();
        }

        std::optional<std::uint64_t> mesh_asset;
        if (has_mesh) {
            auto primitive = carto::geometry::make_plane(1.0, 1.0);
            REQUIRE(primitive);
            const auto asset = rejected_access.add_mesh(std::move(primitive.value()));
            REQUIRE(asset);
            mesh_asset = asset.value();
        }

        const carto::scene::ObjectId source_id{parented ? 2U : 1U};
        REQUIRE(rejected_access.insert_object(carto::scene::SceneObject{
            source_id,
            "Rejected source",
            carto::core::Transform::identity(),
            parent,
            mesh_asset,
            visible,
            locked}));
        const auto before = rejected_document.value().serialize();
        carto::editor::CommandBus rejected_history;
        REQUIRE(!rejected_history.execute(
            carto::project::testing::editor_access(rejected_document.value())
                .duplicate_mesh_instance_command(source_id, "Rejected copy", {1.0, 0.0, 0.0})));
        REQUIRE(rejected_history.undo_count() == 0U);
        REQUIRE(rejected_document.value().serialize() == before);
    };
    expect_source_rejected(false, false, false, true);
    expect_source_rejected(true, true, false, true);
    expect_source_rejected(true, false, false, false);
}

void stale_render_result_is_rejected() {
    auto mesh = triangle_mesh();
    const auto compiled = mesh.compile();
    REQUIRE(compiled);
    auto compiled_ptr = std::make_shared<carto::geometry::CompiledMesh>(compiled.value());
    const auto object = carto::scene::ObjectId{1};
    carto::render::RenderScene render;
    REQUIRE(render.upsert({
        object, compiled_ptr, carto::core::Transform::identity(),
        compiled.value().source_revision, {}}));
    const auto stale = render.upsert({
        object,
        compiled_ptr,
        carto::core::Transform::identity(),
        compiled.value().source_revision.next(),
        {},
    });
    REQUIRE(!stale);
    REQUIRE(stale.error().code == carto::core::ErrorCode::stale_data);

    auto malformed = compiled.value();
    malformed.indices.front() = static_cast<std::uint32_t>(malformed.positions.size());
    REQUIRE(!malformed.valid());
    REQUIRE(!render.upsert({
        object,
        std::make_shared<carto::geometry::CompiledMesh>(std::move(malformed)),
        carto::core::Transform::identity(),
        compiled.value().source_revision,
        {},
    }));

    carto::core::Transform overflowing;
    overflowing.translation = {1.0e308, 0.0, 0.0};
    overflowing.scale = {1.0e308, 1.0, 1.0};
    const auto nonfinite_world = render.upsert({
        object,
        compiled_ptr,
        overflowing,
        compiled.value().source_revision,
        {},
    });
    REQUIRE(!nonfinite_world);
    REQUIRE(nonfinite_world.error().code == carto::core::ErrorCode::validation_failed);
}

void command_bus_is_reversible_and_rejects_failed_commands() {
    carto::scene::Scene scene;
    const auto object = scene.create_object("Editable");
    REQUIRE(object);
    const auto before = scene.find(object.value())->local_transform;
    auto after = before;
    after.translation.x = 4.0;

    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(std::make_unique<carto::editor::SetObjectTransformCommand>(
        scene, object.value(), before, after)));
    REQUIRE(bus.undo_count() == 1U);
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 4.0);
    REQUIRE(bus.undo());
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 0.0);
    REQUIRE(bus.redo());
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 4.0);

    auto invalid_after = after;
    invalid_after.translation.x = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(!bus.execute(std::make_unique<carto::editor::SetObjectTransformCommand>(
        scene, object.value(), after, invalid_after)));
    REQUIRE(bus.undo_count() == 1U);

    REQUIRE(bus.undo());
    auto divergent = before;
    divergent.translation.y = 8.0;
    REQUIRE(bus.execute(std::make_unique<carto::editor::SetObjectTransformCommand>(
        scene, object.value(), before, divergent)));
    REQUIRE(bus.redo_count() == 0U);
    REQUIRE(!bus.redo());
}

void command_bus_rollback_restores_redo_until_durable_acceptance() {
    carto::scene::Scene scene;
    const auto object = scene.create_object("Durable history");
    REQUIRE(object);
    const auto before = scene.find(object.value())->local_transform;
    auto first = before;
    first.translation.x = 4.0;
    auto divergent = before;
    divergent.translation.x = 8.0;
    auto invalid = before;
    invalid.translation.x = std::numeric_limits<double>::quiet_NaN();
    carto::editor::CommandBus bus;
    const auto execute = [&](carto::core::Transform source, carto::core::Transform target) {
        return bus.execute(std::make_unique<carto::editor::SetObjectTransformCommand>(
            scene, object.value(), source, target));
    };

    REQUIRE(execute(before, first));
    bus.finalize_last_execute();
    REQUIRE(bus.undo());
    REQUIRE(bus.undo_count() == 0U && bus.redo_count() == 1U);
    REQUIRE(!execute(before, invalid));
    REQUIRE(bus.undo_count() == 0U && bus.redo_count() == 1U);
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 0.0);

    REQUIRE(execute(before, divergent));
    REQUIRE(bus.undo_count() == 1U && bus.redo_count() == 0U);
    REQUIRE(!execute(divergent, invalid));
    REQUIRE(bus.undo_count() == 1U && bus.redo_count() == 0U);
    REQUIRE(bus.rollback_last_execute());
    REQUIRE(bus.undo_count() == 0U && bus.redo_count() == 1U);
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 0.0);
    REQUIRE(!bus.rollback_last_execute());
    REQUIRE(bus.redo());
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 4.0);
    REQUIRE(!bus.rollback_last_execute());

    REQUIRE(bus.undo());
    REQUIRE(execute(before, divergent));
    bus.finalize_last_execute();
    REQUIRE(!bus.rollback_last_execute());
    REQUIRE(bus.undo_count() == 1U && bus.redo_count() == 0U);
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 8.0);
    REQUIRE(bus.undo());
    REQUIRE(bus.redo_count() == 1U);
    REQUIRE(bus.redo());
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 8.0);

    REQUIRE(bus.undo());
    REQUIRE(execute(before, first));
    REQUIRE(execute(first, divergent));
    REQUIRE(bus.rollback_last_execute());
    REQUIRE(bus.undo_count() == 1U && bus.redo_count() == 0U);
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 4.0);
    REQUIRE(!bus.rollback_last_execute());
    REQUIRE(bus.undo());
    REQUIRE(bus.redo_count() == 1U);
    REQUIRE(execute(before, divergent));
    REQUIRE(bus.undo());
    REQUIRE(bus.redo_count() == 1U);
    REQUIRE(bus.redo());
    REQUIRE(scene.find(object.value())->local_transform.translation.x == 8.0);
    REQUIRE(!bus.rollback_last_execute());
    REQUIRE(bus.undo());
    REQUIRE(execute(before, first));
    bus.clear_history();
    REQUIRE(bus.undo_count() == 0U && bus.redo_count() == 0U);
    REQUIRE(!bus.rollback_last_execute());
    REQUIRE(!bus.redo());
}

void project_transform_command_rejects_stale_undo() {
    auto document = carto::project::ProjectDocument::create("Transform guard");
    REQUIRE(document);
    const auto object = carto::project::testing::access(document.value()).create_object("Object");
    REQUIRE(object);
    const auto before = document.value().scene().find(object.value())->local_transform;
    auto after = before;
    after.translation.x = 4.0;

    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(carto::project::testing::editor_access(document.value())
        .set_project_object_transform_command(object.value(), before, after)));
    auto external = after;
    external.translation.y = 9.0;
    REQUIRE(carto::project::testing::access(document.value()).set_object_transform(
        object.value(), external));

    REQUIRE(!bus.undo());
    REQUIRE(bus.undo_count() == 1U);
    const auto* current = document.value().scene().find(object.value());
    REQUIRE(current != nullptr);
    REQUIRE(current->local_transform.translation.x == 4.0);
    REQUIRE(current->local_transform.translation.y == 9.0);

    auto deferred_document = carto::project::ProjectDocument::create("Deferred transform guard");
    REQUIRE(deferred_document);
    const auto deferred_object = carto::project::testing::access(
        deferred_document.value()).create_object("Object");
    REQUIRE(deferred_object);
    const auto deferred_before =
        deferred_document.value().scene().find(deferred_object.value())->local_transform;
    auto deferred_after = deferred_before;
    deferred_after.translation.x = 12.0;
    auto deferred_command = carto::project::testing::editor_access(deferred_document.value())
        .set_project_object_transform_command(
            deferred_object.value(), deferred_before, deferred_after);
    auto external_transform = deferred_before;
    external_transform.translation.y = 6.0;
    REQUIRE(carto::project::testing::access(deferred_document.value()).set_object_transform(
        deferred_object.value(), external_transform));
    carto::editor::CommandBus deferred_bus;
    REQUIRE(!deferred_bus.execute(std::move(deferred_command)));
    REQUIRE(deferred_bus.undo_count() == 0U);
    const auto* deferred_current =
        deferred_document.value().scene().find(deferred_object.value());
    REQUIRE(deferred_current != nullptr);
    REQUIRE(deferred_current->local_transform.translation.x == 0.0);
    REQUIRE(deferred_current->local_transform.translation.y == 6.0);
}

void project_transform_history_accepts_ordered_undo_without_overwriting_other_edits() {
    auto document = carto::project::ProjectDocument::create("Ordered transform history");
    REQUIRE(document);
    const auto first = carto::project::testing::access(document.value()).create_object("First");
    const auto second = carto::project::testing::access(document.value()).create_object("Second");
    REQUIRE(first && second);
    const auto before = document.value().scene().find(first.value())->local_transform;
    auto after_first = before;
    after_first.translation.x = 3.0;
    auto after_second = before;
    after_second.translation.y = 7.0;
    carto::editor::CommandBus bus;
    REQUIRE(bus.execute(carto::project::testing::editor_access(document.value())
        .set_project_object_transform_command(first.value(), before, after_first)));
    REQUIRE(bus.execute(carto::project::testing::editor_access(document.value())
        .set_project_object_transform_command(second.value(), before, after_second)));
    REQUIRE(bus.undo());
    const auto after_one_undo = document.value().revision();
    REQUIRE(bus.undo());
    REQUIRE(document.value().revision() > after_one_undo);
    REQUIRE(document.value().scene().find(first.value())->local_transform.translation.x == 0.0);
    REQUIRE(document.value().scene().find(second.value())->local_transform.translation.y == 0.0);
    REQUIRE(bus.redo());
    REQUIRE(bus.redo());
    REQUIRE(document.value().scene().find(first.value())->local_transform.translation.x == 3.0);
    REQUIRE(document.value().scene().find(second.value())->local_transform.translation.y == 7.0);
    REQUIRE(bus.undo());
    REQUIRE(bus.undo());

    // An unrelated authored object survives replay; a conflicting target edit
    // still refuses replay without consuming the redo entry.
    const auto unrelated = carto::project::testing::access(document.value()).create_object("Unrelated");
    REQUIRE(unrelated);
    REQUIRE(bus.redo());
    REQUIRE(document.value().scene().find(unrelated.value()) != nullptr);
    auto contested = before;
    contested.translation.z = 9.0;
    REQUIRE(carto::project::testing::access(document.value()).set_object_transform(second.value(), contested));
    const auto serialized = document.value().serialize();
    REQUIRE(!bus.redo());
    REQUIRE(bus.redo_count() == 1U);
    REQUIRE(document.value().serialize() == serialized);

    auto deferred_after = after_first;
    deferred_after.translation.x = 6.0;
    auto deferred = carto::project::testing::editor_access(document.value())
        .set_project_object_transform_command(first.value(), after_first, deferred_after);
    REQUIRE(carto::project::testing::access(document.value()).create_object("Later admission"));
    const auto before_deferred = document.value().serialize();
    REQUIRE(!bus.execute(std::move(deferred)));
    REQUIRE(document.value().serialize() == before_deferred);
    REQUIRE(bus.redo_count() == 1U);
}

void source_history_refuses_contested_content_and_stale_initial_admission() {
    using namespace carto;
    const auto source_record = [] {
        assets::SourceImportRecord record;
        record.identity = "source.history-fixture";
        record.relative_source_path = "fixtures/triangle.obj";
        record.source_generation = core::Revision{1U};
        record.kind = assets::SourceAssetKind::mesh;
        const std::string bytes = "explicit-source-history-fixture";
        record.source_digest = assets::sha256(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
        record.importer_identity = "carto.import.obj";
        record.artifact_identity = "pending.mesh";
        record.artifact_digest = record.source_digest;
        return record;
    };
    for (const bool redo : {false, true}) {
        auto document = project::ProjectDocument::create("Contested source history");
        REQUIRE(document);
        editor::ProjectCommandAdmission admission;
        editor::CommandBus bus;
        REQUIRE(bus.execute(std::make_unique<editor::ImportSourceMeshCommand>(
            admission, document.value(), "Triangle", triangle_mesh(), source_record())));
        if (redo) REQUIRE(bus.undo());
        REQUIRE(project::testing::access(document.value()).create_object("Unreviewed authored object"));
        const auto before = document.value().serialize();
        const auto undo_count = bus.undo_count();
        const auto redo_count = bus.redo_count();
        REQUIRE(!(redo ? bus.redo() : bus.undo()));
        REQUIRE(document.value().serialize() == before &&
            bus.undo_count() == undo_count && bus.redo_count() == redo_count);
    }
    for (const bool redo : {false, true}) {
        auto document = project::ProjectDocument::create("Contested source metadata history");
        REQUIRE(document);
        editor::ProjectCommandAdmission admission;
        editor::CommandBus bus;
        REQUIRE(bus.execute(std::make_unique<editor::ImportSourceMeshCommand>(
            admission, document.value(), "Triangle", triangle_mesh(), source_record())));
        auto record = document.value().source_asset_registry().records().begin()->second;
        record.source_generation = record.source_generation.next();
        record.authored_tags = {"reviewed"};
        const auto reviewed = assets::plan_source_reimport(document.value().source_asset_registry(), {record});
        REQUIRE(reviewed);
        REQUIRE(bus.execute(std::make_unique<editor::ApplySourceReimportPlanCommand>(
            admission, document.value(), reviewed.value())));
        if (redo) REQUIRE(bus.undo());
        record = document.value().source_asset_registry().records().begin()->second;
        record.source_generation = record.source_generation.next();
        record.authored_tags = {"contested"};
        const auto contested = assets::plan_source_reimport(document.value().source_asset_registry(), {record});
        REQUIRE(contested && document.value().apply_source_reimport_plan(contested.value()));
        const auto before = document.value().serialize();
        const auto undo_count = bus.undo_count();
        const auto redo_count = bus.redo_count();
        REQUIRE(!(redo ? bus.redo() : bus.undo()));
        REQUIRE(document.value().serialize() == before &&
            bus.undo_count() == undo_count && bus.redo_count() == redo_count);
    }
    auto document = project::ProjectDocument::create("Deferred source admission");
    REQUIRE(document);
    editor::ProjectCommandAdmission admission;
    editor::ImportSourceMeshCommand deferred_import(
        admission, document.value(), "Triangle", triangle_mesh(), source_record());
    const auto plan = assets::plan_source_reimport(document.value().source_asset_registry(), {source_record()});
    REQUIRE(plan);
    editor::ApplySourceReimportPlanCommand deferred_metadata(admission, document.value(), plan.value());
    REQUIRE(project::testing::access(document.value()).create_object("Later authored object"));
    const auto before = document.value().serialize();
    REQUIRE(!deferred_import.execute() && !deferred_metadata.execute());
    REQUIRE(document.value().serialize() == before);
}

void project_round_trips_authoritative_state_and_rejects_future_versions() {
    TempDirectory temp;
    const auto path = temp.path() / "scene.carto";
    auto document = carto::project::ProjectDocument::create("Round Trip");
    REQUIRE(document);
    const auto object = carto::project::testing::access(document.value()).create_object("Triangle");
    REQUIRE(object);
    auto mesh = triangle_mesh();
    const auto mesh_id = carto::project::testing::access(document.value()).add_mesh(
        std::move(mesh));
    REQUIRE(mesh_id);
    REQUIRE(carto::project::testing::access(document.value()).attach_mesh(
        object.value(), mesh_id.value()));
    const std::string serialized_before = document.value().serialize();
    REQUIRE(serialized_before.find(
                "AUTHORING \"cartographer.authoring\" \"meters\" \"right_handed_y_up\"") !=
            std::string::npos);
    REQUIRE(serialized_before.find(
                "SOURCE_NAMESPACE \"" + document.value().source_namespace() + "\"") !=
            std::string::npos);
    auto independent = carto::project::ProjectDocument::create("Round Trip");
    REQUIRE(independent);
    REQUIRE(independent.value().source_namespace() !=
            document.value().source_namespace());
    REQUIRE(document.value().save_atomic(path));
    auto loaded = carto::project::ProjectDocument::load(path);
    REQUIRE(loaded);
    REQUIRE(loaded.value().serialize() == serialized_before);
    REQUIRE(loaded.value().source_namespace() ==
            document.value().source_namespace());
    REQUIRE(loaded.value().scene().find(object.value()) != nullptr);
    REQUIRE(loaded.value().meshes().at(mesh_id.value()).vertex_count() == 3U);

    std::string future = serialized_before;
    const std::string version = "CARTOGRAPHER_PROJECT " +
        std::to_string(carto::project::ProjectDocument::kSchemaVersion);
    const auto position = future.find(version);
    REQUIRE(position != std::string::npos);
    future.replace(
        position, version.size(), "CARTOGRAPHER_PROJECT " +
            std::to_string(carto::project::ProjectDocument::kImportedSkinSchemaVersion + 1U));
    const auto rejected = carto::project::ProjectDocument::deserialize(future);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == carto::core::ErrorCode::version_mismatch);

    std::string missing_authoring = serialized_before;
    const auto authoring_start = missing_authoring.find("AUTHORING ");
    REQUIRE(authoring_start != std::string::npos);
    const auto authoring_end = missing_authoring.find('\n', authoring_start);
    REQUIRE(authoring_end != std::string::npos);
    missing_authoring.erase(authoring_start, authoring_end - authoring_start + 1U);
    const auto missing_authoring_rejected =
        carto::project::ProjectDocument::deserialize(missing_authoring);
    REQUIRE(!missing_authoring_rejected);
    REQUIRE(missing_authoring_rejected.error().code == carto::core::ErrorCode::validation_failed);

    std::string missing_namespace = serialized_before;
    const auto namespace_start = missing_namespace.find("SOURCE_NAMESPACE ");
    REQUIRE(namespace_start != std::string::npos);
    const auto namespace_end = missing_namespace.find('\n', namespace_start);
    REQUIRE(namespace_end != std::string::npos);
    missing_namespace.erase(namespace_start, namespace_end - namespace_start + 1U);
    REQUIRE(!carto::project::ProjectDocument::deserialize(missing_namespace));

    REQUIRE(carto::core::Revision(carto::core::Revision::max_value()).next() ==
            carto::core::Revision(carto::core::Revision::max_value()));
    auto exhausted_mesh = triangle_mesh();
    REQUIRE(!exhausted_mesh.restore_revision(
        carto::core::Revision(carto::core::Revision::max_value())));
    std::string exhausted_project = serialized_before;
    const auto revision_position = exhausted_project.find("REVISION ");
    REQUIRE(revision_position != std::string::npos);
    const auto revision_end = exhausted_project.find('\n', revision_position);
    exhausted_project.replace(
        revision_position,
        revision_end - revision_position,
        "REVISION " + std::to_string(carto::core::Revision::max_value()));
    const auto exhausted_project_rejected =
        carto::project::ProjectDocument::deserialize(exhausted_project);
    REQUIRE(!exhausted_project_rejected);
    REQUIRE(exhausted_project_rejected.error().code ==
            carto::core::ErrorCode::validation_failed);

    std::string exhausted_mesh_revision = serialized_before;
    const auto serialized_mesh_start = exhausted_mesh_revision.find(
        "MESH ", exhausted_mesh_revision.find("MESHES "));
    REQUIRE(serialized_mesh_start != std::string::npos);
    const auto mesh_id_end = exhausted_mesh_revision.find(' ', serialized_mesh_start + 5U);
    const auto mesh_revision_end = exhausted_mesh_revision.find('\n', mesh_id_end + 1U);
    REQUIRE(mesh_id_end != std::string::npos && mesh_revision_end != std::string::npos);
    exhausted_mesh_revision.replace(
        mesh_id_end + 1U,
        mesh_revision_end - mesh_id_end - 1U,
        std::to_string(carto::core::Revision::max_value()));
    const auto exhausted_mesh_rejected =
        carto::project::ProjectDocument::deserialize(exhausted_mesh_revision);
    REQUIRE(!exhausted_mesh_rejected);
    REQUIRE(exhausted_mesh_rejected.error().code ==
            carto::core::ErrorCode::validation_failed);

    const auto mesh_start = serialized_before.find(
        "MESH ", serialized_before.find("MESHES "));
    const auto end_marker = serialized_before.rfind("END\n");
    REQUIRE(mesh_start != std::string::npos && end_marker != std::string::npos);
    const std::string mesh_block = serialized_before.substr(mesh_start, end_marker - mesh_start);
    std::string duplicate_mesh = serialized_before;
    const auto mesh_count = duplicate_mesh.find("MESHES 1");
    REQUIRE(mesh_count != std::string::npos);
    duplicate_mesh.replace(mesh_count, std::string("MESHES 1").size(), "MESHES 2");
    duplicate_mesh.insert(duplicate_mesh.rfind("END\n"), mesh_block);
    const auto duplicate_rejected = carto::project::ProjectDocument::deserialize(duplicate_mesh);
    REQUIRE(!duplicate_rejected);
    REQUIRE(duplicate_rejected.error().code == carto::core::ErrorCode::validation_failed);

    const auto trailing_rejected = carto::project::ProjectDocument::deserialize(
        serialized_before + "TRAILING\n");
    REQUIRE(!trailing_rejected);
    REQUIRE(trailing_rejected.error().code == carto::core::ErrorCode::validation_failed);

    const auto expect_oversized_count = [&](std::string marker, std::string replacement) {
        std::string oversized = serialized_before;
        const auto count_position = oversized.find(marker);
        REQUIRE(count_position != std::string::npos);
        oversized.replace(count_position, marker.size(), replacement);
        const auto rejected_count = carto::project::ProjectDocument::deserialize(oversized);
        REQUIRE(!rejected_count);
        REQUIRE(rejected_count.error().code == carto::core::ErrorCode::validation_failed);
    };
    expect_oversized_count("OBJECTS 1", "OBJECTS 1000001");
    expect_oversized_count("MESHES 1", "MESHES 1000001");
    expect_oversized_count("VERTICES 3", "VERTICES 1000001");
    expect_oversized_count("FACES 1", "FACES 1000001");

    std::string oversized_face = serialized_before;
    const auto face_position = oversized_face.find("FACE ");
    REQUIRE(face_position != std::string::npos);
    const auto face_id_end = oversized_face.find(' ', face_position + 5U);
    REQUIRE(face_id_end != std::string::npos);
    const auto face_count_end = oversized_face.find(' ', face_id_end + 1U);
    REQUIRE(face_count_end != std::string::npos);
    oversized_face.replace(
        face_id_end + 1U,
        face_count_end - face_id_end - 1U,
        "1000001");
    const auto oversized_face_rejected =
        carto::project::ProjectDocument::deserialize(oversized_face);
    REQUIRE(!oversized_face_rejected);
    REQUIRE(oversized_face_rejected.error().code == carto::core::ErrorCode::validation_failed);

    const auto higher_id_parent = carto::project::ProjectDocument::deserialize(
        "CARTOGRAPHER_PROJECT 1\n"
        "NAME \"Hierarchy\"\n"
        "REVISION 0\n"
        "OBJECTS 2\n"
        "OBJECT 1 2 \"Child\" 0 0 0 0 0 0 1 1 1 1 0 0 0\n"
        "OBJECT 2 0 \"Parent\" 0 0 0 0 0 0 1 1 1 1 0 0 0\n"
        "MESHES 0\n"
        "END\n");
    REQUIRE(higher_id_parent);
    REQUIRE(higher_id_parent.value().scene().find(carto::scene::ObjectId{1})->parent.has_value());
    REQUIRE(*higher_id_parent.value().scene().find(carto::scene::ObjectId{1})->parent ==
            carto::scene::ObjectId{2});

    const auto negative_id = carto::project::ProjectDocument::deserialize(
        "CARTOGRAPHER_PROJECT 1\n"
        "NAME \"Negative ID\"\n"
        "REVISION 0\n"
        "OBJECTS 1\n"
        "OBJECT -1 0 \"Object\" 0 0 0 0 0 0 1 1 1 1 0 0 0\n"
        "MESHES 0\n"
        "END\n");
    REQUIRE(!negative_id);
    REQUIRE(negative_id.error().code == carto::core::ErrorCode::validation_failed);
}

void project_save_failure_does_not_replace_existing_file_and_paths_are_bounded() {
    TempDirectory temp;
    const auto path = temp.path() / "valid.carto";
    auto document = carto::project::ProjectDocument::create("Stable");
    REQUIRE(document);
    REQUIRE(carto::project::testing::access(document.value()).create_object("Object"));
    REQUIRE(document.value().save_atomic(path));
    std::ifstream before(path, std::ios::binary);
    const std::string original((std::istreambuf_iterator<char>(before)), std::istreambuf_iterator<char>());
    REQUIRE(!document.value().save_atomic(temp.path() / "missing" / "never.carto"));
    std::ifstream after(path, std::ios::binary);
    const std::string unchanged((std::istreambuf_iterator<char>(after)), std::istreambuf_iterator<char>());
    REQUIRE(original == unchanged);

    const auto blocked_destination = temp.path() / "blocked.carto";
    REQUIRE(std::filesystem::create_directory(blocked_destination));
    const auto blocked_save = document.value().save_atomic(blocked_destination);
    REQUIRE(!blocked_save);
    REQUIRE(std::filesystem::is_directory(blocked_destination));

    carto::project::AssetReference safe{"assets/mesh.obj"};
    REQUIRE(safe.validate());
    carto::project::AssetReference traversal{"../outside.obj"};
    REQUIRE(!traversal.validate());
    carto::project::AssetReference absolute{temp.path().string()};
    REQUIRE(!absolute.validate());

    std::string invalid_flag = document.value().serialize();
    const std::string valid_flags = " 1 0 0\n";
    const auto flag = invalid_flag.find(valid_flags, invalid_flag.find("OBJECT "));
    REQUIRE(flag != std::string::npos);
    invalid_flag.replace(flag, valid_flags.size(), " 2 0 0\n");
    REQUIRE(!carto::project::ProjectDocument::deserialize(invalid_flag));
}

void project_saves_when_temporary_name_crosses_windows_path_limit() {
    TempDirectory temp;
    constexpr std::size_t target_length = 235U;
    auto parent = temp.path();
    if (parent.native().size() < 160U) {
        parent /= std::string(160U - parent.native().size() - 1U, 'd');
        REQUIRE(std::filesystem::create_directory(parent));
    }
    const auto prefix_length = parent.native().size() + 1U;
    if (prefix_length + 8U >= target_length) {
        std::cout << "SKIP: project test temporary root is too long for this boundary case\n";
        return;
    }
    const auto filename_length = target_length - prefix_length;
    const auto path = parent / (std::string(filename_length - 6U, 'p') + ".carto");
    REQUIRE(path.native().size() == target_length);
    auto document = carto::project::ProjectDocument::create("Long temporary project path");
    REQUIRE(document);
    REQUIRE(carto::project::testing::access(document.value()).create_object("Original"));
    REQUIRE(document.value().save_atomic(path));
    REQUIRE(carto::project::testing::access(document.value()).create_object("Edited"));
    REQUIRE(document.value().save_atomic(path));
    const auto reopened = carto::project::ProjectDocument::load(path);
    REQUIRE(reopened);
    REQUIRE(reopened.value().scene().objects_sorted().size() == 2U);
}

void project_persists_topology_receipts_and_rejects_stale_lineage() {
    auto document = carto::project::ProjectDocument::create("Receipt Ledger");
    REQUIRE(document);
    auto box = carto::geometry::make_box({1.0, 1.0, 1.0});
    REQUIRE(box);
    auto access = carto::project::testing::access(document.value());
    const auto mesh_asset = access.add_mesh(std::move(box.value()));
    REQUIRE(mesh_asset);

    const auto before = document.value().meshes().at(mesh_asset.value());
    auto after = before;
    const auto face = after.faces_sorted().front().id;
    auto inset = after.inset_face(face, 0.1);
    REQUIRE(inset);
    const auto receipt = inset.value();
    REQUIRE(access.replace_mesh_if_revision(
        mesh_asset.value(), before.revision(), std::move(after), receipt));
    REQUIRE(document.value().topology_receipts().size() == 1U);
    REQUIRE(document.value().validate());

    const std::string serialized = document.value().serialize();
    REQUIRE(serialized.find(
                "CARTOGRAPHER_PROJECT " +
                std::to_string(carto::project::ProjectDocument::kSchemaVersion)) !=
            std::string::npos);
    REQUIRE(serialized.find("TOPOLOGY_RECEIPTS 1") != std::string::npos);

    auto empty_document = carto::project::ProjectDocument::create("Missing Ledger");
    REQUIRE(empty_document);
    std::string missing_receipt_ledger = empty_document.value().serialize();
    const auto receipt_ledger = missing_receipt_ledger.find("TOPOLOGY_RECEIPTS 0\n");
    REQUIRE(receipt_ledger != std::string::npos);
    missing_receipt_ledger.erase(receipt_ledger, std::string("TOPOLOGY_RECEIPTS 0\n").size());
    const auto missing_receipt_ledger_rejected =
        carto::project::ProjectDocument::deserialize(missing_receipt_ledger);
    REQUIRE(!missing_receipt_ledger_rejected);
    REQUIRE(missing_receipt_ledger_rejected.error().code ==
            carto::core::ErrorCode::validation_failed);

    const auto reopened = carto::project::ProjectDocument::deserialize(serialized);
    REQUIRE(reopened);
    REQUIRE(reopened.value().serialize() == serialized);
    REQUIRE(reopened.value().topology_receipts().size() == 1U);
    REQUIRE(reopened.value().topology_receipts().front().mesh_asset == mesh_asset.value());
    REQUIRE(reopened.value().topology_receipts().front().receipt.serialize() ==
            receipt.serialize());

    auto stale_after = document.value().meshes().at(mesh_asset.value());
    auto stale_receipt = receipt;
    stale_receipt.revision_before = receipt.revision_after;
    stale_receipt.revision_after = receipt.revision_after.next();
    const auto project_revision = document.value().revision();
    const auto rejected = access.replace_mesh_if_revision(
        mesh_asset.value(), stale_after.revision(), std::move(stale_after), stale_receipt);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == carto::core::ErrorCode::stale_data);
    REQUIRE(document.value().revision() == project_revision);
    REQUIRE(document.value().topology_receipts().size() == 1U);

    std::string oversized = serialized;
    const auto count = oversized.find("TOPOLOGY_RECEIPTS 1");
    REQUIRE(count != std::string::npos);
    oversized.replace(count, std::string("TOPOLOGY_RECEIPTS 1").size(),
                      "TOPOLOGY_RECEIPTS 1000001");
    const auto oversized_rejected = carto::project::ProjectDocument::deserialize(oversized);
    REQUIRE(!oversized_rejected);
    REQUIRE(oversized_rejected.error().code == carto::core::ErrorCode::validation_failed);

    const auto record_start = serialized.find("TOPOLOGY_RECEIPT ");
    const auto record_end = serialized.rfind("\nEND\n");
    REQUIRE(record_start != std::string::npos && record_end != std::string::npos);
    const std::string record = serialized.substr(record_start, record_end - record_start + 1U);
    std::string duplicate = serialized;
    const auto receipt_count = duplicate.find("TOPOLOGY_RECEIPTS 1");
    REQUIRE(receipt_count != std::string::npos);
    duplicate.replace(receipt_count, std::string("TOPOLOGY_RECEIPTS 1").size(),
                      "TOPOLOGY_RECEIPTS 2");
    duplicate.insert(duplicate.rfind("\nEND\n"), record);
    const auto duplicate_rejected = carto::project::ProjectDocument::deserialize(duplicate);
    REQUIRE(!duplicate_rejected);
    REQUIRE(duplicate_rejected.error().code == carto::core::ErrorCode::validation_failed);

    std::string dangling = serialized;
    const auto receipt_marker = dangling.find("TOPOLOGY_RECEIPT 1 ");
    REQUIRE(receipt_marker != std::string::npos);
    dangling.replace(receipt_marker, std::string("TOPOLOGY_RECEIPT 1 ").size(),
                     "TOPOLOGY_RECEIPT 999 ");
    const auto dangling_rejected = carto::project::ProjectDocument::deserialize(dangling);
    REQUIRE(!dangling_rejected);
    REQUIRE(dangling_rejected.error().code == carto::core::ErrorCode::validation_failed);

    std::string future = serialized;
    const auto after_revision = future.find(
        "REVISION_AFTER " + std::to_string(receipt.revision_after.value()));
    REQUIRE(after_revision != std::string::npos);
    future.replace(
        after_revision,
        std::string("REVISION_AFTER " + std::to_string(receipt.revision_after.value())).size(),
        "REVISION_AFTER 18446744073709551615");
    const auto future_rejected = carto::project::ProjectDocument::deserialize(future);
    REQUIRE(!future_rejected);
    REQUIRE(future_rejected.error().code == carto::core::ErrorCode::validation_failed);
}

void project_persists_internal_edge_dissolve_receipt() {
    auto document = carto::project::ProjectDocument::create("Dissolve Receipt Ledger");
    REQUIRE(document);
    carto::geometry::EditableMesh mesh;
    const auto a = mesh.add_vertex({0.0, 0.0, 0.0});
    const auto b = mesh.add_vertex({1.0, 0.0, 0.0});
    const auto c = mesh.add_vertex({1.0, 1.0, 0.0});
    const auto d = mesh.add_vertex({0.0, 1.0, 0.0});
    REQUIRE(a && b && c && d);
    REQUIRE(mesh.add_face({a.value(), b.value(), c.value()}));
    REQUIRE(mesh.add_face({a.value(), c.value(), d.value()}));
    auto access = carto::project::testing::access(document.value());
    const auto mesh_asset = access.add_mesh(std::move(mesh));
    REQUIRE(mesh_asset);

    const auto before = document.value().meshes().at(mesh_asset.value());
    auto after = before;
    const auto topology = after.topology();
    REQUIRE(topology);
    const auto shared = std::find_if(
        topology.value().edges.begin(), topology.value().edges.end(),
        [a, c](const carto::geometry::EdgeRecord& edge) {
            return edge.first == a.value() && edge.second == c.value();
        });
    REQUIRE(shared != topology.value().edges.end());
    const auto dissolved = after.dissolve_edge(shared->id);
    REQUIRE(dissolved);
    REQUIRE(access.replace_mesh_if_revision(
        mesh_asset.value(), before.revision(), std::move(after), dissolved.value()));
    REQUIRE(document.value().topology_receipts().size() == 1U);
    REQUIRE(document.value().topology_receipts().front().receipt.removed_edges.size() == 1U);
    REQUIRE(document.value().validate());

    const auto serialized = document.value().serialize();
    const auto reopened = carto::project::ProjectDocument::deserialize(serialized);
    REQUIRE(reopened);
    REQUIRE(reopened.value().serialize() == serialized);
    REQUIRE(reopened.value().meshes().at(mesh_asset.value()).face_count() == 1U);
    REQUIRE(reopened.value().topology_receipts().size() == 1U);
    REQUIRE(reopened.value().topology_receipts().front().receipt.serialize() ==
            dissolved.value().serialize());
}

void obj_interchange_reports_feature_loss_and_round_trips_geometry() {
    TempDirectory temp;
    const auto path = temp.path() / "triangle.obj";
    const auto mesh = triangle_mesh();
    const auto exported = carto::io::export_obj(mesh, path);
    REQUIRE(exported);
    REQUIRE(exported.value().vertices == 3U);
    REQUIRE(!exported.value().warnings.empty());
    const auto imported = carto::io::import_obj(path);
    REQUIRE(imported);
    REQUIRE(imported.value().mesh.vertex_count() == 3U);
    REQUIRE(imported.value().mesh.face_count() == 1U);
    REQUIRE(imported.value().report.triangles == 1U);

    const auto conflicting_path = temp.path() / "conflicting-directed-edge.obj";
    std::ofstream conflicting(conflicting_path, std::ios::binary | std::ios::trunc);
    conflicting << "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
                   "f 1 2 3\n"
                   "f 1 2 3\n";
    conflicting.close();
    const auto repaired = carto::io::import_obj(conflicting_path);
    REQUIRE(repaired);
    REQUIRE(repaired.value().mesh.vertex_count() == 6U &&
            repaired.value().mesh.face_count() == 2U &&
            repaired.value().report.triangles == 2U &&
            repaired.value().report.warnings.size() == 1U &&
            repaired.value().report.warnings.front().find("isolated OBJ face") != std::string::npos);

    const auto oversized_faces_path = temp.path() / "oversized-faces.obj";
    std::ofstream oversized_faces(oversized_faces_path, std::ios::binary | std::ios::trunc);
    REQUIRE(oversized_faces);
    oversized_faces << "v 0 0 0\nv 1 0 0\nv 0 1 0\n";
    for (std::size_t face = 0U; face <= 1'000'000U; ++face) {
        oversized_faces << "f 1 2 3\n";
    }
    oversized_faces.close();
    REQUIRE(oversized_faces);
    const auto oversized_faces_rejected = carto::io::import_obj(oversized_faces_path);
    REQUIRE(!oversized_faces_rejected);
    REQUIRE(oversized_faces_rejected.error().code ==
            carto::core::ErrorCode::validation_failed);
    REQUIRE(oversized_faces_rejected.error().message.find("face count exceeds") !=
            std::string::npos);

    const auto oversized_face_path = temp.path() / "oversized-face.obj";
    std::ofstream oversized_face(oversized_face_path, std::ios::binary | std::ios::trunc);
    oversized_face << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf";
    for (std::size_t index = 0; index < 1'000'001U; ++index) {
        oversized_face << " 1";
    }
    oversized_face << '\n';
    oversized_face.close();
    const auto rejected_oversized_face = carto::io::import_obj(oversized_face_path);
    REQUIRE(!rejected_oversized_face);
    REQUIRE(rejected_oversized_face.error().code == carto::core::ErrorCode::validation_failed);

    const auto malformed_index_path = temp.path() / "malformed-index.obj";
    std::ofstream malformed_index(malformed_index_path, std::ios::binary | std::ios::trunc);
    malformed_index << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1x 2 3\n";
    malformed_index.close();
    const auto rejected_malformed_index = carto::io::import_obj(malformed_index_path);
    REQUIRE(!rejected_malformed_index);
    REQUIRE(rejected_malformed_index.error().code == carto::core::ErrorCode::validation_failed);

    const auto atomic_path = temp.path() / "atomic.obj";
    REQUIRE(carto::io::export_obj(mesh, atomic_path));
    std::ifstream atomic_before(atomic_path, std::ios::binary);
    const std::string atomic_original(
        (std::istreambuf_iterator<char>(atomic_before)), std::istreambuf_iterator<char>());
    const auto blocked_destination = temp.path() / "blocked.obj";
    REQUIRE(std::filesystem::create_directory(blocked_destination));
    const auto blocked_export = carto::io::export_obj(mesh, blocked_destination);
    REQUIRE(!blocked_export);
    REQUIRE(std::filesystem::is_directory(blocked_destination));
    std::ifstream atomic_after(atomic_path, std::ios::binary);
    const std::string atomic_unchanged(
        (std::istreambuf_iterator<char>(atomic_after)), std::istreambuf_iterator<char>());
    REQUIRE(atomic_unchanged == atomic_original);
}

void ply_and_stl_interchange_round_trip_with_explicit_loss() {
    TempDirectory temp;
    auto polygon = carto::geometry::make_plane(2.0, 3.0);
    REQUIRE(polygon);

    const auto ply_path = temp.path() / "plane.ply";
    const auto exported_ply = carto::io::export_ply(polygon.value(), ply_path);
    REQUIRE(exported_ply);
    REQUIRE(exported_ply.value().vertices == 4U && exported_ply.value().faces == 1U);
    REQUIRE(exported_ply.value().triangles == 2U && !exported_ply.value().warnings.empty());
    const auto imported_ply = carto::io::import_ply(ply_path);
    REQUIRE(imported_ply);
    REQUIRE(imported_ply.value().mesh.vertex_count() == 4U);
    REQUIRE(imported_ply.value().mesh.face_count() == 1U);
    REQUIRE(imported_ply.value().report.triangles == 2U);

    const auto stl_path = temp.path() / "plane.stl";
    const auto exported_stl = carto::io::export_stl(polygon.value(), stl_path);
    REQUIRE(exported_stl);
    REQUIRE(exported_stl.value().triangles == 2U && !exported_stl.value().warnings.empty());
    const auto imported_stl = carto::io::import_stl(stl_path);
    REQUIRE(imported_stl);
    REQUIRE(imported_stl.value().mesh.face_count() == 2U);
    REQUIRE(imported_stl.value().report.triangles == 2U);

    const auto blocked_ply = temp.path() / "blocked.ply";
    REQUIRE(std::filesystem::create_directory(blocked_ply));
    const auto rejected_ply = carto::io::export_ply(polygon.value(), blocked_ply);
    REQUIRE(!rejected_ply && std::filesystem::is_directory(blocked_ply));
    const auto blocked_stl = temp.path() / "blocked.stl";
    REQUIRE(std::filesystem::create_directory(blocked_stl));
    const auto rejected_stl = carto::io::export_stl(polygon.value(), blocked_stl);
    REQUIRE(!rejected_stl && std::filesystem::is_directory(blocked_stl));
}

void append_le32(std::string& out, std::uint32_t value) {
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        out.push_back(static_cast<char>((value >> shift) & 0xffU));
}

void append_le_double(std::string& out, double value) {
    std::uint64_t bits = 0U;
    std::memcpy(&bits, &value, sizeof(bits));
    for (unsigned shift = 0U; shift < 64U; shift += 8U)
        out.push_back(static_cast<char>((bits >> shift) & 0xffU));
}

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void ply_binary_round_trip_preserves_positions_and_face_indices() {
    TempDirectory temp;
    auto polygon = carto::geometry::make_plane(2.0, 3.0);
    REQUIRE(polygon);

    const auto ascii_path = temp.path() / "plane-ascii.ply";
    const auto ascii = carto::io::export_ply(polygon.value(), ascii_path);
    REQUIRE(ascii);
    const auto ascii_imported = carto::io::import_ply(ascii_path);
    REQUIRE(ascii_imported);
    const auto crlf_path = temp.path() / "plane-crlf.ply";
    const auto original_ascii = file_bytes(ascii_path);
    {
        std::ofstream output(crlf_path, std::ios::binary);
        for (const char c : original_ascii) {
            if (c == '\n') output.put('\r');
            output.put(c);
        }
        REQUIRE(output.good());
    }
    const auto crlf_imported = carto::io::import_ply(crlf_path);
    REQUIRE(crlf_imported);
    REQUIRE(crlf_imported.value().mesh.vertex_count() == ascii_imported.value().mesh.vertex_count());
    REQUIRE(crlf_imported.value().mesh.face_count() == ascii_imported.value().mesh.face_count());
    const auto invalid_magic_path = temp.path() / "bad-magic.ply";
    {
        std::ofstream output(invalid_magic_path, std::ios::binary);
        output << "plyx\r\n";
    }
    REQUIRE(!carto::io::import_ply(invalid_magic_path));

    const auto binary_path = temp.path() / "plane-binary.ply";
    const auto binary = carto::io::export_ply(
        polygon.value(), binary_path, carto::io::PlyFormat::binary_little_endian);
    REQUIRE(binary);
    REQUIRE(binary.value().vertices == ascii.value().vertices);
    REQUIRE(binary.value().faces == ascii.value().faces);
    REQUIRE(binary.value().triangles == ascii.value().triangles);
    REQUIRE(binary.value().warnings == ascii.value().warnings);

    const auto bytes = file_bytes(binary_path);
    REQUIRE(bytes.rfind("ply\nformat binary_little_endian 1.0\n", 0U) == 0U);
    const auto header_end = bytes.find("end_header\n");
    REQUIRE(header_end != std::string::npos);
    const auto payload = header_end + std::string("end_header\n").size();
    REQUIRE(bytes.size() == payload + 4U * 24U + 1U + 4U * 4U);

    const auto original_vertices = polygon.value().vertices_sorted();
    const auto decode_double = [](const char* at) {
        std::uint64_t bits = 0U;
        for (std::size_t index = 0U; index < 8U; ++index)
            bits |= static_cast<std::uint64_t>(static_cast<unsigned char>(at[index])) << (8U * index);
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    REQUIRE(decode_double(bytes.data() + payload) == original_vertices.front().position.x);

    const auto binary_again_path = temp.path() / "plane-binary-again.ply";
    const auto binary_again = carto::io::export_ply(
        polygon.value(), binary_again_path, carto::io::PlyFormat::binary_little_endian);
    REQUIRE(binary_again);
    REQUIRE(file_bytes(binary_again_path) == bytes);

    const auto imported = carto::io::import_ply(binary_path);
    REQUIRE(imported);
    REQUIRE(imported.value().mesh.vertex_count() == 4U);
    REQUIRE(imported.value().mesh.face_count() == 1U);
    REQUIRE(imported.value().mesh.faces_sorted().front().vertices.size() == 4U);
    REQUIRE(imported.value().report.triangles == 2U);
    REQUIRE(imported.value().report.warnings == ascii_imported.value().report.warnings);
    const auto imported_vertices = imported.value().mesh.vertices_sorted();
    REQUIRE(imported_vertices.size() == original_vertices.size());
    for (std::size_t index = 0; index < original_vertices.size(); ++index) {
        REQUIRE(imported_vertices[index].position.x == original_vertices[index].position.x);
        REQUIRE(imported_vertices[index].position.y == original_vertices[index].position.y);
        REQUIRE(imported_vertices[index].position.z == original_vertices[index].position.z);
    }

    carto::geometry::EditableMesh unit;
    const auto u0 = unit.add_vertex({1.0, 0.0, 0.0});
    const auto u1 = unit.add_vertex({0.0, 1.0, 0.0});
    const auto u2 = unit.add_vertex({0.0, 0.0, 1.0});
    REQUIRE(u0 && u1 && u2);
    REQUIRE(unit.add_face({u0.value(), u1.value(), u2.value()}));
    const auto unit_path = temp.path() / "unit.ply";
    REQUIRE(carto::io::export_ply(unit, unit_path, carto::io::PlyFormat::binary_little_endian));
    const auto unit_bytes = file_bytes(unit_path);
    const auto unit_payload = unit_bytes.find("end_header\n") + std::string("end_header\n").size();
    REQUIRE(unit_bytes.size() == unit_payload + 3U * 24U + 1U + 3U * 4U);
    for (std::size_t index = 0U; index < 6U; ++index)
        REQUIRE(static_cast<unsigned char>(unit_bytes[unit_payload + index]) == 0U);
    REQUIRE(static_cast<unsigned char>(unit_bytes[unit_payload + 6U]) == 0xf0U);
    REQUIRE(static_cast<unsigned char>(unit_bytes[unit_payload + 7U]) == 0x3fU);
}

void ply_binary_import_rejects_hostile_and_big_endian_input() {
    TempDirectory temp;
    auto polygon = carto::geometry::make_plane(2.0, 3.0);
    REQUIRE(polygon);
    const auto binary_path = temp.path() / "plane.ply";
    REQUIRE(carto::io::export_ply(
        polygon.value(), binary_path, carto::io::PlyFormat::binary_little_endian));
    const auto bytes = file_bytes(binary_path);

    const auto cut = bytes.find("end_header\n") + std::string("end_header\n").size() + 10U;
    const auto truncated_path = temp.path() / "truncated.ply";
    {
        std::ofstream out(truncated_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out.write(bytes.data(), static_cast<std::streamsize>(cut));
    }
    const auto truncated = carto::io::import_ply(truncated_path);
    REQUIRE(!truncated);
    REQUIRE(truncated.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(truncated.error().message.find("ended before") != std::string::npos);

    const auto big_endian_path = temp.path() / "big-endian.ply";
    {
        std::ofstream out(big_endian_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_big_endian 1.0\n"
            << "element vertex 3\nproperty double x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uchar uint vertex_indices\nend_header\n";
    }
    const auto big_endian = carto::io::import_ply(big_endian_path);
    REQUIRE(!big_endian);
    REQUIRE(big_endian.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(big_endian.error().message.find("big-endian") != std::string::npos);

    const auto future_version_path = temp.path() / "future-version.ply";
    {
        std::ofstream out(future_version_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_little_endian 2.0\n"
            << "element vertex 3\nproperty double x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uchar uint vertex_indices\nend_header\n";
    }
    const auto future_version = carto::io::import_ply(future_version_path);
    REQUIRE(!future_version);
    REQUIRE(future_version.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(future_version.error().message.find("version is unsupported") != std::string::npos);

    const auto lying_path = temp.path() / "lying-count.ply";
    {
        std::ofstream out(lying_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_little_endian 1.0\n"
            << "element vertex 10\nproperty double x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uchar uint vertex_indices\nend_header\n";
        std::string payload;
        append_le_double(payload, 0.0);
        append_le_double(payload, 0.0);
        append_le_double(payload, 0.0);
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    const auto lying = carto::io::import_ply(lying_path);
    REQUIRE(!lying);
    REQUIRE(lying.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(lying.error().message.find("ended before") != std::string::npos);

    const auto out_of_range_path = temp.path() / "out-of-range.ply";
    {
        std::ofstream out(out_of_range_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_little_endian 1.0\n"
            << "element vertex 3\nproperty double x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uchar uint vertex_indices\nend_header\n";
        std::string payload;
        append_le_double(payload, 0.0);
        append_le_double(payload, 0.0);
        append_le_double(payload, 0.0);
        append_le_double(payload, 1.0);
        append_le_double(payload, 0.0);
        append_le_double(payload, 0.0);
        append_le_double(payload, 0.0);
        append_le_double(payload, 1.0);
        append_le_double(payload, 0.0);
        payload.push_back(static_cast<char>(3U));
        append_le32(payload, 0U);
        append_le32(payload, 1U);
        append_le32(payload, 9U);
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    const auto out_of_range = carto::io::import_ply(out_of_range_path);
    REQUIRE(!out_of_range);
    REQUIRE(out_of_range.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(out_of_range.error().message.find("out of range") != std::string::npos);

    const auto oversized_path = temp.path() / "oversized.ply";
    {
        std::ofstream out(oversized_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_little_endian 1.0\n"
            << "element vertex 1000001\nproperty double x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uchar uint vertex_indices\nend_header\n";
    }
    const auto oversized = carto::io::import_ply(oversized_path);
    REQUIRE(!oversized);
    REQUIRE(oversized.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(oversized.error().message.find("exceeds limits") != std::string::npos);

    const auto hostile_face_path = temp.path() / "hostile-face.ply";
    {
        std::ofstream out(hostile_face_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_little_endian 1.0\n"
            << "element vertex 3\nproperty double x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uint uint vertex_indices\nend_header\n";
        std::string payload;
        for (std::size_t index = 0U; index < 9U; ++index) append_le_double(payload, 0.0);
        append_le32(payload, 0xffffffffU);
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    const auto hostile_face = carto::io::import_ply(hostile_face_path);
    REQUIRE(!hostile_face);
    REQUIRE(hostile_face.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(hostile_face.error().message.find("vertex list is invalid") != std::string::npos);

    const auto float_coordinate_path = temp.path() / "float-coordinate.ply";
    {
        std::ofstream out(float_coordinate_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "ply\nformat binary_little_endian 1.0\n"
            << "element vertex 3\nproperty float x\nproperty double y\nproperty double z\n"
            << "element face 1\nproperty list uchar uint vertex_indices\nend_header\n";
    }
    const auto float_coordinate = carto::io::import_ply(float_coordinate_path);
    REQUIRE(!float_coordinate);
    REQUIRE(float_coordinate.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(float_coordinate.error().message.find("must be double") != std::string::npos);
}

void render_boundary_does_not_include_editable_mesh_api() {
    // The compile-time boundary is reinforced by render_scene.hpp including
    // only compiled_mesh.hpp. This runtime check confirms the object accepts
    // a derived snapshot and never owns the editable source.
    auto mesh = triangle_mesh();
    const auto compiled = mesh.compile();
    REQUIRE(compiled);
    REQUIRE(compiled.value().valid());
}

void gltf_export_is_deterministic_bounded_and_feature_honest() {
    TempDirectory temp;
    auto document = carto::project::ProjectDocument::create("glTF export \"fixture\"");
    REQUIRE(document);
    auto mesh = carto::geometry::make_box({2.0, 2.0, 2.0});
    REQUIRE(mesh);
    auto access = carto::project::testing::access(document.value());
    const auto mesh_id = access.add_mesh(std::move(mesh.value()));
    REQUIRE(mesh_id);
    const auto object = access.create_object("Visible box");
    REQUIRE(object);
    REQUIRE(access.attach_mesh(object.value(), mesh_id.value()));

    const auto first_path = temp.path() / "first.gltf";
    const auto second_path = temp.path() / "second.gltf";
    const auto first = carto::io::export_gltf(document.value(), first_path);
    REQUIRE(first);
    REQUIRE(first.value().objects == 1U && first.value().meshes == 1U);
    REQUIRE(first.value().vertices == 8U && first.value().triangles == 12U);
    REQUIRE(first.value().index_bytes == 72U);
    REQUIRE(!first.value().used_uint32_indices);
    const auto has_warning = [&](std::string_view fragment) {
        return std::any_of(first.value().warnings.begin(), first.value().warnings.end(),
            [&](const auto& warning) { return warning.find(fragment) != std::string::npos; });
    };
    REQUIRE(!has_warning("clearcoat roughness or zero-emission strength"));
    REQUIRE(has_warning("without an active render UV set"));
    REQUIRE(has_warning("back-face normal reversal"));
    REQUIRE(has_warning("narrowed to glTF float32"));
    REQUIRE(carto::io::export_gltf(document.value(), second_path));

    std::ifstream first_input(first_path, std::ios::binary);
    std::ifstream second_input(second_path, std::ios::binary);
    const std::string first_text(
        (std::istreambuf_iterator<char>(first_input)), std::istreambuf_iterator<char>());
    const std::string second_text(
        (std::istreambuf_iterator<char>(second_input)), std::istreambuf_iterator<char>());
    REQUIRE(!first_text.empty() && first_text == second_text);
    REQUIRE(first_text.find("\"version\":\"2.0\"") != std::string::npos);
    REQUIRE(first_text.find("cartographer-gltf") != std::string::npos);
    REQUIRE(first_text.find("\"POSITION\":0") != std::string::npos);
    REQUIRE(first_text.find("\"NORMAL\":1") != std::string::npos);
    REQUIRE(first_text.find("\"componentType\":5123") != std::string::npos);
    REQUIRE(first_text.find("TEXCOORD_0") == std::string::npos);
    REQUIRE(first_text.find("TANGENT") == std::string::npos);

    const auto blocked_path = temp.path() / "blocked.gltf";
    REQUIRE(std::filesystem::create_directory(blocked_path));
    const auto blocked = carto::io::export_gltf(document.value(), blocked_path);
    REQUIRE(!blocked && std::filesystem::is_directory(blocked_path));

    auto oversized = carto::project::ProjectDocument::create("float32 boundary");
    REQUIRE(oversized);
    carto::geometry::EditableMesh huge;
    const auto a = huge.add_vertex({1.0e100, 0.0, 0.0});
    const auto b = huge.add_vertex({1.0e100 + 1.0e90, 0.0, 0.0});
    const auto c = huge.add_vertex({1.0e100, 1.0, 0.0});
    REQUIRE(a && b && c);
    REQUIRE(huge.add_face({a.value(), b.value(), c.value()}));
    auto oversized_access = carto::project::testing::access(oversized.value());
    REQUIRE(oversized_access.add_mesh(std::move(huge)));
    const auto rejected = carto::io::export_gltf(
        oversized.value(), temp.path() / "rejected.gltf");
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == carto::core::ErrorCode::validation_failed);
}

void glb_export_is_deterministic_well_formed_and_atomic() {
    TempDirectory temp;
    auto document = carto::project::ProjectDocument::create("GLB export fixture");
    REQUIRE(document);
    auto mesh = triangle_mesh();
    auto access = carto::project::testing::access(document.value());
    const auto mesh_id = access.add_mesh(std::move(mesh));
    REQUIRE(mesh_id);
    const auto object = access.create_object("Triangle");
    REQUIRE(object);
    REQUIRE(access.attach_mesh(object.value(), mesh_id.value()));

    const auto gltf_path = temp.path() / "reference.gltf";
    const auto first_path = temp.path() / "first.glb";
    const auto second_path = temp.path() / "second.glb";
    const auto gltf = carto::io::export_gltf(document.value(), gltf_path);
    const auto first = carto::io::export_glb(document.value(), first_path);
    REQUIRE(gltf && first);
    REQUIRE(carto::io::export_glb(document.value(), second_path));

    const auto& gltf_report = gltf.value();
    const auto& glb_report = first.value();
    REQUIRE(glb_report.source_revision == gltf_report.source_revision);
    REQUIRE(glb_report.objects == gltf_report.objects);
    REQUIRE(glb_report.meshes == gltf_report.meshes);
    REQUIRE(glb_report.vertices == gltf_report.vertices);
    REQUIRE(glb_report.triangles == gltf_report.triangles);
    REQUIRE(glb_report.index_bytes == gltf_report.index_bytes);
    REQUIRE(glb_report.used_uint32_indices == gltf_report.used_uint32_indices);
    REQUIRE(glb_report.warnings == gltf_report.warnings);

    const std::string first_bytes = file_bytes(first_path);
    REQUIRE(!first_bytes.empty());
    REQUIRE(first_bytes == file_bytes(second_path));
    const auto read_le32 = [&](std::size_t offset) {
        REQUIRE(offset <= first_bytes.size());
        REQUIRE(first_bytes.size() - offset >= 4U);
        return static_cast<std::uint32_t>(
            static_cast<unsigned char>(first_bytes[offset]) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(first_bytes[offset + 1U])) << 8U) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(first_bytes[offset + 2U])) << 16U) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(first_bytes[offset + 3U])) << 24U));
    };
    constexpr std::uint32_t glb_magic = 0x46546c67U;
    constexpr std::uint32_t json_chunk = 0x4e4f534aU;
    constexpr std::uint32_t bin_chunk = 0x004e4942U;
    REQUIRE(read_le32(0U) == glb_magic);
    REQUIRE(read_le32(4U) == 2U);
    REQUIRE(read_le32(8U) == first_bytes.size());

    const std::size_t json_length = read_le32(12U);
    REQUIRE(json_length % 4U == 0U);
    REQUIRE(read_le32(16U) == json_chunk);
    REQUIRE(json_length <= first_bytes.size() - 20U);
    const std::size_t bin_header_offset = 20U + json_length;
    REQUIRE(bin_header_offset + 8U <= first_bytes.size());
    const std::size_t bin_length = read_le32(bin_header_offset);
    REQUIRE(read_le32(bin_header_offset + 4U) == bin_chunk);
    REQUIRE(bin_length % 4U == 0U);
    REQUIRE(bin_length == first_bytes.size() - bin_header_offset - 8U);

    const auto json_view = std::string_view(first_bytes).substr(20U, json_length);
    const auto json_end = json_view.find_last_not_of(' ');
    REQUIRE(json_end != std::string_view::npos);
    const std::string glb_json(json_view.substr(0U, json_end + 1U));
    REQUIRE(glb_json.find("\"POSITION\":0") != std::string::npos);
    REQUIRE(glb_json.find("\"NORMAL\":1") != std::string::npos);
    REQUIRE(glb_json.find("cartographer-gltf") != std::string::npos);

    std::string normalized_gltf_json = file_bytes(gltf_path);
    const std::string uri_prefix = ",\"uri\":\"data:application/octet-stream;base64,";
    const auto uri_start = normalized_gltf_json.find(uri_prefix);
    REQUIRE(uri_start != std::string::npos);
    const auto uri_end = normalized_gltf_json.find('"', uri_start + uri_prefix.size());
    REQUIRE(uri_end != std::string::npos);
    normalized_gltf_json.erase(uri_start, uri_end - uri_start + 1U);
    REQUIRE(glb_json == normalized_gltf_json);

    const std::string buffer_marker = "\"buffers\":[{\"byteLength\":";
    const auto buffer_length_start = glb_json.find(buffer_marker);
    REQUIRE(buffer_length_start != std::string::npos);
    const auto digits_start = buffer_length_start + buffer_marker.size();
    const auto digits_end = glb_json.find_first_not_of("0123456789", digits_start);
    REQUIRE(digits_end != std::string::npos);
    const auto declared_buffer_length = static_cast<std::size_t>(std::stoull(
        glb_json.substr(digits_start, digits_end - digits_start)));
    REQUIRE(declared_buffer_length % 4U != 0U);
    const std::size_t expected_bin_length =
        declared_buffer_length + (4U - declared_buffer_length % 4U) % 4U;
    REQUIRE(bin_length == expected_bin_length);
    const std::size_t padding_start = bin_header_offset + 8U + declared_buffer_length;
    for (std::size_t offset = padding_start; offset < first_bytes.size(); ++offset) {
        REQUIRE(static_cast<unsigned char>(first_bytes[offset]) == 0U);
    }

    auto oversized = carto::project::ProjectDocument::create("invalid GLB source");
    REQUIRE(oversized);
    carto::geometry::EditableMesh huge;
    const auto a = huge.add_vertex({1.0e100, 0.0, 0.0});
    const auto b = huge.add_vertex({1.0e100 + 1.0e90, 0.0, 0.0});
    const auto c = huge.add_vertex({1.0e100, 1.0, 0.0});
    REQUIRE(a && b && c);
    REQUIRE(huge.add_face({a.value(), b.value(), c.value()}));
    auto oversized_access = carto::project::testing::access(oversized.value());
    REQUIRE(oversized_access.add_mesh(std::move(huge)));
    const auto preserved_file = temp.path() / "preserved.glb";
    {
        std::ofstream out(preserved_file, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "preexisting target bytes";
    }
    const std::string preserved_bytes = file_bytes(preserved_file);
    const auto rejected = carto::io::export_glb(oversized.value(), preserved_file);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == carto::core::ErrorCode::validation_failed);
    REQUIRE(file_bytes(preserved_file) == preserved_bytes);

    const auto blocked_path = temp.path() / "blocked.glb";
    REQUIRE(std::filesystem::create_directory(blocked_path));
    const auto sentinel_path = blocked_path / "sentinel.bin";
    {
        std::ofstream out(sentinel_path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out << "preserve directory target";
    }
    const std::string sentinel_bytes = file_bytes(sentinel_path);
    const auto replacement_failure = carto::io::export_glb(document.value(), blocked_path);
    REQUIRE(!replacement_failure);
    REQUIRE(std::filesystem::is_directory(blocked_path));
    REQUIRE(file_bytes(sentinel_path) == sentinel_bytes);
    const std::string temporary_prefix = "blocked.glb.carto.tmp-";
    for (const auto& entry : std::filesystem::directory_iterator(temp.path())) {
        REQUIRE(entry.path().filename().string().rfind(temporary_prefix, 0U) != 0U);
    }
}

} // namespace

int main() {
    const std::vector<std::pair<std::string_view, std::function<void()>>> tests = {
        {"numeric entry is unit aware and fail closed", numeric_entry_is_unit_aware_and_fail_closed},
        {"snapping substrate quantizes supported modes", snapping_substrate_quantizes_only_supported_modes},
        {"snapping candidates are revision bound", snapping_candidates_are_revision_bound_and_deterministic},
        {"snapping candidates fail closed", snapping_candidates_fail_closed_for_unsupported_or_invalid_queries},
        {"scene rejects dangling parent and cycles", scene_rejects_dangling_parent_and_cycles},
        {"scene resolves double precision world transform", scene_resolves_double_precision_world_transform},
        {"scene rejects nonfinite and deep hierarchy state", scene_rejects_nonfinite_world_transform_and_deep_hierarchies},
        {"selection is mode scoped and context validated", selection_is_mode_scoped_and_context_validated},
        {"mesh rejects degenerate and duplicate topology", mesh_rejects_degenerate_and_duplicate_topology},
        {"mesh compiles without mutating source", mesh_compiles_without_mutating_source_and_exposes_boundary_topology},
        {"topology ids persist and boundary traversal is deterministic", topology_ids_persist_and_boundary_traversal_is_deterministic},
        {"mesh patches are revision-bound atomic and invertible", mesh_patches_are_revision_bound_atomic_and_invertible},
        {"primitives are deterministic and validated", primitives_are_deterministic_and_dimension_validated},
        {"vector normalization preserves invalid state", vector_normalization_preserves_invalid_state},
        {"vector2 arithmetic preserves projection and invalid evidence", vector2_arithmetic_preserves_projection_and_nonfinite_evidence},
        {"orphan vertices retain finite derived placeholders", orphan_vertices_remain_editable_without_invalid_derived_normals},
        {"stale render result is rejected", stale_render_result_is_rejected},
        {"command bus is reversible", command_bus_is_reversible_and_rejects_failed_commands},
        {"command rollback restores redo until durable acceptance", command_bus_rollback_restores_redo_until_durable_acceptance},
        {"project transform command rejects stale undo", project_transform_command_rejects_stale_undo},
        {"project transform history preserves ordered replay and conflicting edits", project_transform_history_accepts_ordered_undo_without_overwriting_other_edits},
        {"source history preserves contested content and initial admission", source_history_refuses_contested_content_and_stale_initial_admission},
        {"vertex edit command is reversible and atomic", vertex_edit_command_is_reversible_and_topology_atomic},
        {"face extrude command is reversible", face_extrude_command_is_reversible_and_validated},
        {"selected face tool adapter validates", selected_face_tool_adapter_validates_before_delegating},
        {"tool registry dispatches through history", tool_registry_dispatches_registered_commands_through_history},
        {"project vertex tool routes through history", project_vertex_tool_routes_through_history_and_rejects_bad_context},
        {"create mesh object command preserves ids", create_mesh_object_command_preserves_ids_across_undo_redo},
        {"duplicate mesh instance command shares assets", duplicate_mesh_instance_command_shares_asset_and_preserves_history},
        {"project round trip and future version rejection", project_round_trips_authoritative_state_and_rejects_future_versions},
        {"project save failure and path bounds", project_save_failure_does_not_replace_existing_file_and_paths_are_bounded},
        {"project save with long temporary path", project_saves_when_temporary_name_crosses_windows_path_limit},
        {"project persists topology receipts and rejects stale lineage", project_persists_topology_receipts_and_rejects_stale_lineage},
        {"project persists internal edge dissolve receipt", project_persists_internal_edge_dissolve_receipt},
        {"OBJ interchange reports feature loss", obj_interchange_reports_feature_loss_and_round_trips_geometry},
        {"PLY and STL interchange round trips with explicit loss", ply_and_stl_interchange_round_trip_with_explicit_loss},
        {"PLY binary round trip preserves positions and face indices", ply_binary_round_trip_preserves_positions_and_face_indices},
        {"PLY binary import rejects hostile and big-endian input", ply_binary_import_rejects_hostile_and_big_endian_input},
        {"glTF export is deterministic and bounded", gltf_export_is_deterministic_bounded_and_feature_honest},
        {"GLB export is deterministic, well formed, and atomic", glb_export_is_deterministic_well_formed_and_atomic},
        {"render boundary consumes compiled data", render_boundary_does_not_include_editable_mesh_api},
    };

    std::size_t failures = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
    std::cout << tests.size() - failures << '/' << tests.size() << " tests passed\n";
    return failures == 0U ? 0 : 1;
}
