#pragma once

#include <carto/core/math.hpp>
#include <carto/core/result.hpp>
#include <carto/geometry/ids.hpp>

#include <array>
#include <span>
#include <stop_token>

namespace carto::geometry {

struct SurfaceContactTriangle {
    FaceId face;
    std::array<VertexId, 3U> vertices{};
    std::array<core::Vec3d, 3U> points{};
};

// Points sharing a stable vertex ID must have the same position. Admits
// contact along shared vertices and edges. Reports the first pair that
// intersects beyond that contact or refuses when the work budget runs out.
[[nodiscard]] core::Result<void> validate_surface_self_contacts(
    std::span<const SurfaceContactTriangle> triangles, std::stop_token stop_token = {});

// Requires two distinct surfaces to be disjoint, even when their stable IDs
// match. Reports the first contact, with faces identified by input surface.
[[nodiscard]] core::Result<void> validate_surface_clearance(
    std::span<const SurfaceContactTriangle> first, std::span<const SurfaceContactTriangle> second,
    std::stop_token stop_token = {});

// The caller supplies a self-contact-checked, consistently oriented closed
// boundary. Requires clearance and puts every connected component of the
// subject inside the boundary, using even-odd semantics for nested shells.
[[nodiscard]] core::Result<void> validate_surface_enclosure(
    std::span<const SurfaceContactTriangle> boundary, std::span<const SurfaceContactTriangle> subject,
    std::stop_token stop_token = {});

} // namespace carto::geometry
