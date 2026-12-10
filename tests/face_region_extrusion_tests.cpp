#include <carto/mesh_attributes/provenance.hpp>

#include <iostream>
#include <stdexcept>

namespace {
using namespace carto;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
void face_region_transfer() {
    geometry::EditableMesh mesh;
    const auto a = mesh.add_vertex({0, 0, 0});
    const auto b = mesh.add_vertex({1, 0, 0});
    const auto c = mesh.add_vertex({1, 1, 0});
    const auto d = mesh.add_vertex({0, 1, 0});
    check(a && b && c && d, "create vertices");
    const auto face = mesh.add_face({a.value(), b.value(), c.value(), d.value()});
    check(static_cast<bool>(face), "create face");
    const auto topology = mesh.topology();
    check(static_cast<bool>(topology), "source topology");
    attributes::AttributeSet attrs({
        {attributes::AttributeDomain::vertex, mesh.vertex_count()},
        {attributes::AttributeDomain::edge, topology.value().edges.size()},
        {attributes::AttributeDomain::face, mesh.face_count()},
        {attributes::AttributeDomain::corner, topology.value().corners.size()}});
    check(static_cast<bool>(attrs.add_layer({
        {"region", attributes::AttributeDomain::face, attributes::AttributeType::uint32},
        {std::uint32_t{42}}})), "add face region");
    check(static_cast<bool>(mesh.set_attribute_payload(std::move(attrs), {})), "assign payload");
    const auto result = mesh_attributes::extrude_face_with_attribute_transfer(mesh, face.value(), 0.5);
    check(static_cast<bool>(result), "extrusion accepts face-domain region");
    check(static_cast<bool>(mesh.validate()), "extruded mesh validates");
    const auto* region = mesh.attributes().find("region");
    check(region && region->values.size() == mesh.face_count() && mesh.face_count() == 5U,
        "region exists on every destination face");
    for (const auto& value : region->values)
        check(std::get<std::uint32_t>(value) == 42U, "face region preserved");
}
}
int main() {
    try { face_region_transfer(); std::cout << "face region extrusion passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
