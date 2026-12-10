#include <carto/geometry/mesh.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace carto;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

geometry::EditableMesh tetrahedron() {
    geometry::EditableMesh mesh;
    const auto a = mesh.add_vertex({0.0, 0.0, 0.0});
    const auto b = mesh.add_vertex({2.0, 0.0, 0.0});
    const auto c = mesh.add_vertex({0.0, 2.0, 0.0});
    const auto d = mesh.add_vertex({0.0, 0.0, 2.0});
    require(a && b && c && d, "tetrahedron vertices");
    require(static_cast<bool>(mesh.add_face({a.value(), c.value(), b.value()})), "base");
    require(static_cast<bool>(mesh.add_face({a.value(), b.value(), d.value()})), "side 1");
    require(static_cast<bool>(mesh.add_face({a.value(), d.value(), c.value()})), "side 2");
    require(static_cast<bool>(mesh.add_face({b.value(), c.value(), d.value()})), "side 3");
    return mesh;
}

void adjacent_cuts_are_a_closed_convex_solid() {
    auto mesh = tetrahedron();
    require(static_cast<bool>(mesh.bevel_vertex(geometry::VertexId{1U}, 0.25)), "first cut");
    require(static_cast<bool>(mesh.bevel_vertex(geometry::VertexId{2U}, 0.25)), "adjacent cut");
    require(static_cast<bool>(mesh.validate()), "valid topology");
    require(mesh.vertex_count() == 8U && mesh.edge_count() == 12U && mesh.face_count() == 6U,
        "Euler counts");
    for (const auto& edge : mesh.edges_sorted(mesh.edge_count()))
        require(edge.second_half_edge.has_value(), "closed manifold edge");

    double signed_volume_six = 0.0;
    const auto vertices = mesh.vertices_sorted();
    for (const auto& face : mesh.faces_sorted()) {
        require(face.vertices.size() >= 3U, "face has at least three corners");
        const auto* a = mesh.find_vertex(face.vertices[0]);
        const auto* b = mesh.find_vertex(face.vertices[1]);
        const auto* c = mesh.find_vertex(face.vertices[2]);
        require(a && b && c, "face references existing vertices");
        const auto normal = core::cross(b->position - a->position, c->position - a->position);
        require(normal.length() > 1e-12, "nondegenerate face normal");
        for (const auto id : face.vertices) {
            const auto* point = mesh.find_vertex(id);
            require(point && std::abs(core::dot(normal, point->position - a->position)) < 1e-10,
                "face is planar");
        }
        for (const auto& point : vertices)
            require(core::dot(normal, point.position - a->position) <= 1e-10,
                "outward oriented convex face");
        for (std::size_t i = 1; i + 1 < face.vertices.size(); ++i) {
            const auto* p = mesh.find_vertex(face.vertices[i]);
            const auto* q = mesh.find_vertex(face.vertices[i + 1]);
            require(p && q, "triangulation vertices");
            signed_volume_six += core::dot(a->position, core::cross(p->position, q->position));
        }
    }
    // Original volume 8/6; the two corner tetrahedra remove h^3/6 and
    // h^3/12, respectively, because the second pair of edges is diagonal.
    constexpr double expected_volume = 8.0 / 6.0 - 0.25 * 0.25 * 0.25 / 4.0;
    require(std::abs(signed_volume_six / 6.0 - expected_volume) < 1e-10,
        "signed volume matches analytic cuts");
}

void second_cut_limit_is_real() {
    auto mesh = tetrahedron();
    require(static_cast<bool>(mesh.bevel_vertex(geometry::VertexId{1U}, 0.9)),
        "first large cut is valid");
    const auto before = mesh.revision();
    require(!mesh.bevel_vertex(geometry::VertexId{2U}, 0.9),
        "adjacent second large cut is refused");
    require(mesh.revision() == before && static_cast<bool>(mesh.validate()),
        "failed second cut leaves mesh valid");
}
}

int main() {
    try {
        adjacent_cuts_are_a_closed_convex_solid();
        second_cut_limit_is_real();
        std::cout << "adjacent bevel reference tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
