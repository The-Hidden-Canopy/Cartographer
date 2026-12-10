#include <carto/geometry/surface_contacts.hpp>

#include <array>
#include <iostream>
#include <stdexcept>
#include <stop_token>

namespace {
using namespace carto;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
using Triangle = geometry::SurfaceContactTriangle;

Triangle first() {
    return {geometry::FaceId{1}, {geometry::VertexId{1},geometry::VertexId{2},geometry::VertexId{3}},
        {core::Vec3d{0,0,0},core::Vec3d{1,0,0},core::Vec3d{0,1,0}}};
}

void identity_contract() {
    const Triangle adjacent{geometry::FaceId{2}, {geometry::VertexId{2},geometry::VertexId{4},geometry::VertexId{3}},
        {core::Vec3d{1,0,0},core::Vec3d{1,1,0},core::Vec3d{0,1,0}}};
    const std::array good{first(), adjacent};
    check(static_cast<bool>(geometry::validate_surface_self_contacts(good)), "shared edge remains valid");

    // The second triangle touches the first at an unrelated vertex. Its forged
    // shared ID is located elsewhere; it must not authorize that contact.
    const Triangle spoofed{geometry::FaceId{3}, {geometry::VertexId{1},geometry::VertexId{4},geometry::VertexId{5}},
        {core::Vec3d{0,0,1},core::Vec3d{0,0,0},core::Vec3d{-1,0,1}}};
    const std::array forged_contact{first(), spoofed};
    check(!geometry::validate_surface_self_contacts(forged_contact), "forged shared ID cannot excuse an unrelated contact");

    auto forged = adjacent;
    forged.points[0] = {4,0,0};
    forged.points[1] = {5,0,0};
    forged.points[2] = {4,1,0};
    const std::array inconsistent{first(), forged};
    const auto rejected = geometry::validate_surface_self_contacts(inconsistent);
    check(!rejected && rejected.error().code == core::ErrorCode::validation_failed &&
        rejected.error().message.find("vertex 2") != std::string::npos,
        "reused vertex IDs with changed positions report the conflicting identity even when disjoint");
    const std::array separate{forged};
    const std::array reference{first()};
    check(static_cast<bool>(geometry::validate_surface_clearance(reference, separate)),
        "independent surfaces may reuse IDs at different positions");

    auto crossing = adjacent;
    crossing.vertices = {geometry::VertexId{4},geometry::VertexId{5},geometry::VertexId{6}};
    crossing.points = {core::Vec3d{0.25,0.25,-1},core::Vec3d{0.25,0.25,1},core::Vec3d{0.75,0.25,0}};
    const std::array intersects{first(), crossing};
    check(!geometry::validate_surface_self_contacts(intersects), "unrelated intersecting triangles still refuse");
    std::stop_source cancelled;
    cancelled.request_stop();
    check(!geometry::validate_surface_self_contacts(good, cancelled.get_token()), "cancellation still refuses");
}
}

int main() {
    try { identity_contract(); std::cout << "surface contact identity tests passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
