#pragma once

#include <carto/geometry/mesh.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace carto::production::detail {

[[nodiscard]] inline bool bake_uvs_in_supported_domain(
    const std::array<core::Vec2d, 3U>& uvs) noexcept {
    return std::all_of(uvs.begin(), uvs.end(), [](core::Vec2d uv) {
        return uv.x >= 0.0 && uv.x <= 10.0 && uv.y >= 0.0 && uv.y <= 100.0;
    });
}

// The caller checks strict bounding-box overlap and nonzero area. Test the
// three remaining separating axes to exclude tiles touched only by an edge
// or vertex, without creating new triangles or changing interpolation.
[[nodiscard]] inline bool bake_triangle_covers_tile(
    const std::array<core::Vec2d, 3U>& uvs, double left, double bottom,
    double signed_area) noexcept {
    const double winding = signed_area > 0.0 ? 1.0 : -1.0;
    for (std::size_t index = 0U; index < uvs.size(); ++index) {
        const auto& start = uvs[index];
        const auto edge = uvs[(index + 1U) % uvs.size()] - start;
        const core::Vec2d inward{-edge.y * winding, edge.x * winding};
        const double u = inward.x > 0.0 ? left + 1.0 : left;
        const double v = inward.y > 0.0 ? bottom + 1.0 : bottom;
        if (inward.x * (u - start.x) + inward.y * (v - start.y) <= 0.0) return false;
    }
    return true;
}

// Estimate the worst-case work of polygon validation and ear clipping before
// a synchronous authoring command requests the compiled surface.
[[nodiscard]] inline bool uv_triangulation_work_allowed(std::span<const geometry::Face> faces) noexcept {
    std::uint64_t remaining = 16'000'000U;
    for (const auto &face : faces) {
        const std::uint64_t count = face.vertices.size();
        if (count <= 3U)
            continue;
        if (remaining / count / count < count)
            return false;
        remaining -= count * count * count;
    }
    return true;
}

} // namespace carto::production::detail
