#pragma once

#include <carto/geometry/mesh.hpp>

namespace carto::geometry {

struct SubdivisionOptions {
    static constexpr std::uint32_t max_levels = 3U;
    static constexpr std::size_t max_faces = 65'536U;

    std::uint32_t levels = 1U;
    bool use_sharp_edges = true;
};

// Catmull–Clark with boundary rules and optional infinitely sharp authored
// edge creases. Registered UVs and corner-domain color4 layers are
// interpolated independently per face, retaining discontinuities. Vertex
// color4 layers use the geometry's boundary/crease subdivision stencils.
// Color components are interpolated as authored without color-space conversion.
// Normals are derived on the new surface and unsupported attributes refuse.
[[nodiscard]] core::Result<EditableMesh> subdivide_mesh(
    const EditableMesh& source, const SubdivisionOptions& options);

} // namespace carto::geometry
