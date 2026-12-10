#include <carto/attributes/set.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/geometry/subdivision.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <variant>
#include <vector>

namespace {
using namespace carto;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

bool near(core::Vec4d a, core::Vec4d b) {
    return std::abs(a.x-b.x) < 1e-12 && std::abs(a.y-b.y) < 1e-12 &&
        std::abs(a.z-b.z) < 1e-12 && std::abs(a.w-b.w) < 1e-12;
}

geometry::EditableMesh colored_pair() {
    geometry::EditableMesh mesh;
    check(static_cast<bool>(mesh.insert_bulk(
        {{geometry::VertexId{1}, {0,0,0}}, {geometry::VertexId{2}, {1,0,0}},
         {geometry::VertexId{3}, {1,1,0}}, {geometry::VertexId{4}, {0,1,0}},
         {geometry::VertexId{5}, {2,0,0}}, {geometry::VertexId{6}, {2,1,0}}},
        {{geometry::FaceId{1}, {geometry::VertexId{1},geometry::VertexId{2},geometry::VertexId{3},geometry::VertexId{4}}},
         {geometry::FaceId{2}, {geometry::VertexId{2},geometry::VertexId{5},geometry::VertexId{6},geometry::VertexId{3}}}})),
        "pair topology");
    const auto topology = mesh.topology();
    check(static_cast<bool>(topology), "pair topology snapshot");
    attributes::AttributeSet payload({{attributes::AttributeDomain::corner, topology.value().corners.size()},
                                      {attributes::AttributeDomain::face, 2U}});
    std::vector<attributes::AttributeValue> colors;
    std::vector<attributes::AttributeValue> uvs;
    std::vector<attributes::AttributeValue> detail_uvs;
    for (const auto& corner : topology.value().corners) {
        const auto* face = mesh.find_face(corner.face);
        const auto slot = std::find(face->vertices.begin(), face->vertices.end(), corner.vertex) - face->vertices.begin();
        const core::Vec4d first[] = {{1,0,0,1},{0,1,0,0.5},{0,0,1,0},{1,1,1,1}};
        const core::Vec2d coordinates[] = {{0,0},{1,0},{1,1},{0,1}};
        colors.emplace_back(corner.face == geometry::FaceId{1} ? first[slot] : core::Vec4d{0.2,0.3,0.4,0.7});
        uvs.emplace_back(coordinates[slot]);
        detail_uvs.emplace_back(core::Vec2d{2.0-coordinates[slot].x, 2.0-coordinates[slot].y});
    }
    check(static_cast<bool>(payload.add_layer({{"gltf.color0", attributes::AttributeDomain::corner,
        attributes::AttributeType::color4}, std::move(colors)})), "color layer");
    check(static_cast<bool>(payload.add_layer({{"uv.source", attributes::AttributeDomain::corner,
        attributes::AttributeType::vec2}, std::move(uvs)})), "UV layer");
    check(static_cast<bool>(payload.add_layer({{"uv.detail", attributes::AttributeDomain::corner,
        attributes::AttributeType::vec2}, std::move(detail_uvs)})), "second UV layer");
    check(static_cast<bool>(payload.add_layer({{"cartographer.material_slot", attributes::AttributeDomain::face,
        attributes::AttributeType::uint32}, {std::uint32_t{3},std::uint32_t{7}}})), "material regions");
    attributes::UvSetTable sets;
    check(static_cast<bool>(sets.add({7U,"UV","uv.source",true,true,false,1U})), "UV set");
    check(static_cast<bool>(sets.add({9U,"Detail","uv.detail",false,false,false,1U})), "detail UV set");
    check(static_cast<bool>(mesh.set_attribute_payload(std::move(payload), std::move(sets))), "color and UV payload");
    return mesh;
}

void colored_faces_subdivide_with_face_varying_interpolation() {
    auto source = colored_pair();
    const auto output = geometry::subdivide_mesh(source, {});
    check(static_cast<bool>(output), "subdivision supports imported corner colors");
    const auto repeated = geometry::subdivide_mesh(source, {});
    check(static_cast<bool>(repeated), "repeated subdivision succeeds");
    const auto& result = output.value();
    const auto* layer = result.attributes().find("gltf.color0");
    const auto* second = repeated.value().attributes().find("gltf.color0");
    check(layer && second && layer->values.size() == 32, "all child corners retain color");
    const auto* uv_layer = result.attributes().find("uv.source");
    const auto* detail_layer = result.attributes().find("uv.detail");
    const auto* material = result.attributes().find("cartographer.material_slot");
    check(uv_layer && detail_layer && result.uv_sets().descriptors().size() == 2,
        "both registered UV sets survive alongside color");
    check(material && material->values.size() == 8, "all child faces retain material regions");
    for (std::size_t i = 0; i < material->values.size(); ++i)
        check(std::get<std::uint32_t>(material->values[i]) == (i < 4 ? 3U : 7U), "material regions remain face-local");
    const core::Vec4d expected[] = {{1,0,0,1},{0.5,0.5,0,0.75},{0.5,0.5,0.5,0.625},{1,0.5,0.5,1}};
    const core::Vec2d expected_uv[] = {{0,0},{0.5,0},{0.5,0.5},{0,0.5}};
    auto topology = result.topology();
    check(static_cast<bool>(topology), "result topology");
    for (std::size_t i=0; i<topology.value().corners.size(); ++i) {
        const auto& corner = topology.value().corners[i];
        const auto value = std::get<core::Vec4d>(layer->values[i]);
        const auto repeat = std::get<core::Vec4d>(second->values[i]);
        check(value.x == repeat.x && value.y == repeat.y && value.z == repeat.z && value.w == repeat.w,
            "deterministic color result");
        if (corner.face == geometry::FaceId{1}) {
            const auto* face = result.find_face(corner.face);
            const auto slot = std::find(face->vertices.begin(), face->vertices.end(), corner.vertex) - face->vertices.begin();
            check(near(value, expected[slot]), "independent face-varying interpolation reference");
            const auto uv = std::get<core::Vec2d>(uv_layer->values[i]);
            check(uv.x == expected_uv[slot].x && uv.y == expected_uv[slot].y,
                "UV interpolation remains correct alongside color");
            const auto detail = std::get<core::Vec2d>(detail_layer->values[i]);
            check(detail.x == 2.0-expected_uv[slot].x && detail.y == 2.0-expected_uv[slot].y,
                "second UV set preserves its independent coordinates");
        }
        if (corner.face.value >= 5) check(near(value, {0.2,0.3,0.4,0.7}), "color seam remains face-local");
    }
    check(source.face_count() == 2 && result.face_count() == 8, "source preserved and quad count correct");
    auto twice = geometry::subdivide_mesh(source, {2, true});
    check(twice && twice.value().attributes().find("gltf.color0") && twice.value().face_count() == 32,
        "color survives two subdivision levels");
}

void unsupported_data_refuses() {
    auto mesh = colored_pair();
    auto payload = mesh.attributes();
    auto sets = mesh.uv_sets();
    check(static_cast<bool>(payload.add_layer({{"corner.category", attributes::AttributeDomain::corner,
        attributes::AttributeType::int32}, std::vector<attributes::AttributeValue>(8, std::int32_t{1})})), "category layer");
    check(static_cast<bool>(mesh.set_attribute_payload(std::move(payload), std::move(sets))), "category payload");
    check(!geometry::subdivide_mesh(mesh, {}), "discrete corner data refuses instead of being invented");
}

void vertex_colors_follow_subdivision_stencils() {
    auto mesh = colored_pair();
    auto payload = mesh.attributes();
    auto sets = mesh.uv_sets();
    check(static_cast<bool>(payload.set_domain_count(attributes::AttributeDomain::vertex, 6)), "vertex domain");
    check(static_cast<bool>(payload.add_layer({{"vertex.tint", attributes::AttributeDomain::vertex,
        attributes::AttributeType::color4}, {core::Vec4d{1,0,0,1},core::Vec4d{0,1,0,1},
        core::Vec4d{0,0,1,1},core::Vec4d{1,1,1,1},core::Vec4d{0,0,0,1},core::Vec4d{0,0,0,1}}})),
        "vertex color layer");
    check(static_cast<bool>(mesh.set_attribute_payload(std::move(payload), std::move(sets))), "vertex color payload");
    const auto topology = mesh.topology();
    check(static_cast<bool>(topology), "source topology");
    const auto result = geometry::subdivide_mesh(mesh, {});
    check(static_cast<bool>(result), "vertex colors are supported");
    const auto* colors = result.value().attributes().find("vertex.tint");
    check(colors && colors->values.size() == result.value().vertex_count(), "all child vertices retain colors");
    check(near(std::get<core::Vec4d>(colors->values[0]), {0.875,0.25,0.125,1}),
        "boundary vertex uses independent Catmull-Clark reference");
    const auto face_center = mesh.vertex_count() + topology.value().edges.size();
    check(near(std::get<core::Vec4d>(colors->values[face_center]), {0.5,0.5,0.5,1}),
        "face point uses independent Catmull-Clark reference");
    check(static_cast<bool>(geometry::subdivide_mesh(mesh, {2, true})), "vertex colors survive multiple levels");
}

void vertex_colors_follow_interior_and_crease_rules() {
    auto made = geometry::make_box({2,2,2});
    check(static_cast<bool>(made), "cube fixture");
    auto mesh = std::move(made).value();
    const auto vertices = mesh.vertices_sorted();
    const auto topology = mesh.topology();
    check(static_cast<bool>(topology), "cube topology");
    attributes::AttributeSet payload({{attributes::AttributeDomain::vertex, vertices.size()},
        {attributes::AttributeDomain::edge, topology.value().edges.size()}});
    std::vector<attributes::AttributeValue> colors, sharp;
    for (const auto& vertex : vertices) colors.emplace_back(core::Vec4d{
        (vertex.position.x + 1) / 2, (vertex.position.y + 1) / 2, (vertex.position.z + 1) / 2, 1});
    std::vector<geometry::VertexId> neighbors;
    for (const auto& edge : topology.value().edges) {
        const bool incident = edge.first == vertices[0].id || edge.second == vertices[0].id;
        const bool mark = incident && neighbors.size() < 2;
        if (mark) neighbors.push_back(edge.first == vertices[0].id ? edge.second : edge.first);
        sharp.emplace_back(mark);
    }
    check(neighbors.size() == 2, "two creases meet at the cube corner");
    check(static_cast<bool>(payload.add_layer({{"vertex.tint", attributes::AttributeDomain::vertex,
        attributes::AttributeType::color4}, std::move(colors)})), "cube vertex colors");
    check(static_cast<bool>(payload.add_layer({{std::string(geometry::kEdgeSharpLayerId), attributes::AttributeDomain::edge,
        attributes::AttributeType::boolean}, std::move(sharp)})), "cube crease layer");
    check(static_cast<bool>(mesh.set_attribute_payload(std::move(payload), {})), "cube attributes");
    const auto smooth = geometry::subdivide_mesh(mesh, {1, false});
    const auto creased = geometry::subdivide_mesh(mesh, {1, true});
    check(smooth && creased, "smooth and creased subdivision succeed");
    const auto smooth_color = std::get<core::Vec4d>(smooth.value().attributes().find("vertex.tint")->values[0]);
    const auto p = vertices[0].position;
    check(near(smooth_color, {0.5 + p.x * (5.0/18.0),0.5 + p.y * (5.0/18.0),
                              0.5 + p.z * (5.0/18.0),1}), "cube interior rule matches analytic reference");
    const auto neighbor_color = [&](geometry::VertexId id) {
        const auto q = mesh.find_vertex(id)->position;
        return core::Vec4d{(q.x+1)/2,(q.y+1)/2,(q.z+1)/2,1};
    };
    const core::Vec4d center{(p.x+1)/2,(p.y+1)/2,(p.z+1)/2,1};
    const auto a = neighbor_color(neighbors[0]), b = neighbor_color(neighbors[1]);
    const core::Vec4d expected{0.75*center.x + 0.125*(a.x+b.x),0.75*center.y + 0.125*(a.y+b.y),
        0.75*center.z + 0.125*(a.z+b.z),1};
    check(near(std::get<core::Vec4d>(creased.value().attributes().find("vertex.tint")->values[0]), expected),
        "crease color matches analytic two-edge reference");
}
}

int main() {
    try {
        colored_faces_subdivide_with_face_varying_interpolation();
        vertex_colors_follow_subdivision_stencils();
        vertex_colors_follow_interior_and_crease_rules();
        unsupported_data_refuses();
        std::cout << "subdivision color tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
