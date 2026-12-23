#pragma once

#include <carto/geometry/mesh.hpp>

#include <cstddef>

namespace carto::geometry {

struct SolidifyOptions {
    static constexpr std::size_t max_faces = 65'536U;

    // Distance between the two shells, measured along each vertex normal.
    double thickness = 0.01;
    // Where the source surface sits inside the shell: -1 keeps it as the
    // outer shell, 0 centres it, +1 keeps it as the inner shell.
    double offset = -1.0;
};

// Gives a surface mesh thickness. The source surface is offset along
// area-weighted vertex normals into an outer shell that keeps the source
// winding and an inner shell with reversed winding; every boundary edge is
// closed by one rim quad. Outer elements keep their source IDs; inner and rim
// elements receive IDs above the source's largest ID. Non-manifold edges,
// vertices without a defined normal, and meshes carrying attribute payloads
// are refused.
[[nodiscard]] core::Result<EditableMesh> solidify_mesh(
    const EditableMesh& source, const SolidifyOptions& options);

} // namespace carto::geometry
