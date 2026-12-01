#pragma once

#include <carto/geometry/mesh.hpp>
#include <cstdint>
#include <span>
#include <string>

namespace carto::production {

inline constexpr std::size_t kMaxUvRelaxationPins = 256U;

// Headless uniform Laplacian relaxation using the mesh's compiled triangles.
// Chart connectivity follows the authored edges of the input polygons.
// A new UV set is returned on a copy; source and active-set choices are unchanged.
// Boundaries, explicit seams, UV discontinuities and pinned chart nodes are fixed.
// Pin corner identities must be sorted and unique. Source polygons require
// consistent winding across their compiled UV triangles. Every iteration
// rejects UV triangles with absolute doubled area <= 1e-14 or flipped winding;
// world triangles with squared cross-product magnitude <= 1e-28 are rejected.
// This is not an unwrap, overlap
// solver, distortion optimum, transaction, or asynchronous stale-data receipt.
[[nodiscard]] core::Result<geometry::EditableMesh>
relax_uv_triangles(const geometry::EditableMesh &source, attributes::UvSetId source_uv_set,
                   attributes::UvSetId output_uv_set, std::string output_name,
                   std::string output_layer_id, std::uint32_t iterations, double strength,
                   std::span<const geometry::CornerId> pins = {});

} // namespace carto::production
