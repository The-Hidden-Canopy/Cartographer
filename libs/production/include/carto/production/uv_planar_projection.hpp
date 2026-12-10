#pragma once

#include <carto/geometry/mesh.hpp>
#include <cstdint>
#include <string>

namespace carto::production {

enum class UvProjectionPlane : std::uint32_t { xy = 0U, yz = 1U, zx = 2U };

struct UvPlanarProjection {
    UvProjectionPlane plane = UvProjectionPlane::xy;
    core::Vec2d origin{};
    double scale = 1.0;
    core::Vec2d offset{};
    attributes::UvSetId output_uv_set = 0U;
    std::string output_name;
    std::string output_layer_id;
};

// Creates a new, inactive corner UV set on a copy. Every occurrence of a vertex
// gets the same projection: ((plane_coordinate - origin) * scale) + offset.
// Compiled surface triangles must have absolute doubled area above 1e-14
// and consistent winding within each projected face. Separate faces can
// overlap. Existing UVs and seams are untouched. The new projection has no
// authored seam marks and the caller owns the project transaction.
[[nodiscard]] core::Result<geometry::EditableMesh>
project_uv_planar(const geometry::EditableMesh &source, const UvPlanarProjection &settings);

} // namespace carto::production
