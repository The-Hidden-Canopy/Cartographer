#pragma once

#include "uv_inspector.hpp"

#include <carto/biological/fur_coat_texture.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace carto::studio {

// Clip a line segment against the three half planes of an inspected UV triangle.
[[nodiscard]] inline std::optional<std::pair<double, double>> clip_fur_guide_segment(
    const desktop::UvInspectionTriangle& triangle, core::Vec2d start, core::Vec2d end) noexcept {
    if (std::max(start.x, end.x) < triangle.minimum_u || std::min(start.x, end.x) > triangle.maximum_u ||
        std::max(start.y, end.y) < triangle.minimum_v || std::min(start.y, end.y) > triangle.maximum_v) return std::nullopt;
    const auto cross = [](core::Vec2d a, core::Vec2d b) { return a.x * b.y - a.y * b.x; };
    const auto& uv = triangle.coordinates;
    const double area = cross(uv[1] - uv[0], uv[2] - uv[0]);
    if (!std::isfinite(area) || std::abs(area) <= 1.0e-15) return std::nullopt;
    const double winding = area > 0.0 ? 1.0 : -1.0;
    const double epsilon = std::abs(area) * 1.0e-12;
    double lower = 0.0, upper = 1.0;
    for (std::size_t face_edge = 0U; face_edge < uv.size(); ++face_edge) {
        const auto origin = uv[face_edge];
        const auto edge = uv[(face_edge + 1U) % uv.size()] - origin;
        const double first = winding * cross(edge, start - origin);
        const double last = winding * cross(edge, end - origin);
        if (first < -epsilon && last < -epsilon) return std::nullopt;
        if (first < -epsilon) lower = std::max(lower, std::clamp(first / (first - last), 0.0, 1.0));
        if (last < -epsilon) upper = std::min(upper, std::clamp(first / (first - last), 0.0, 1.0));
        if (lower > upper) return std::nullopt;
    }
    return std::pair{lower, upper};
}

struct FurGuideFootprint {
    core::Vec2d texel_extent;
    double root_width;
    double tip_width;
};

[[nodiscard]] inline double fur_point_segment_distance_squared(
    core::Vec2d point, core::Vec2d a, core::Vec2d b) noexcept {
    const auto axis = b - a;
    const auto offset = point - a;
    const double length_squared = axis.length_squared();
    if (length_squared == 0.0) return offset.length_squared();
    const double t = std::clamp(core::dot(offset, axis) / length_squared, 0.0, 1.0);
    return (offset - axis * t).length_squared();
}

// The caller has established that the centerline misses the triangle. In
// that case the closest pair consists of an endpoint and an opposing edge.
[[nodiscard]] inline bool fur_segment_footprint_reaches_triangle(
    const desktop::UvInspectionTriangle& triangle, core::Vec2d a, core::Vec2d b,
    core::Vec2d extent, double radius) noexcept {
    const auto pixels = [extent](core::Vec2d uv) { return core::Vec2d{uv.x * extent.x, uv.y * extent.y}; };
    const auto start = pixels(a);
    const auto end = pixels(b);
    const double radius_squared = radius * radius;
    for (std::size_t i = 0U; i < triangle.coordinates.size(); ++i) {
        const auto edge_start = pixels(triangle.coordinates[i]);
        const auto edge_end = pixels(triangle.coordinates[(i + 1U) % triangle.coordinates.size()]);
        if (fur_point_segment_distance_squared(edge_start, start, end) <= radius_squared ||
            fur_point_segment_distance_squared(start, edge_start, edge_end) <= radius_squared ||
            fur_point_segment_distance_squared(end, edge_start, edge_end) <= radius_squared) return true;
    }
    return false;
}

[[nodiscard]] inline bool fur_chart_contains_face(const desktop::UvInspectionIsland& chart, geometry::FaceId face) {
    return std::binary_search(chart.faces.begin(), chart.faces.end(), face);
}

[[nodiscard]] inline const desktop::UvInspectionIsland* fur_guide_root_chart(
    const desktop::UvSetInspectionReport& report, core::Vec2d root,
    const desktop::UvInspectionIsland* expected = nullptr) {
    if (!root.finite() || report.triangles.size() > desktop::kMaxUvInspectionTriangles) return nullptr;
    const desktop::UvInspectionIsland* chart = expected;
    bool found_root = false;
    for (const auto& triangle : report.triangles) {
        if (!clip_fur_guide_segment(triangle, root, root)) continue;
        found_root = true;
        if (!chart) {
            const auto root_chart = std::find_if(report.islands.begin(), report.islands.end(),
                [&](const auto& island) { return fur_chart_contains_face(island, triangle.face); });
            if (root_chart == report.islands.end()) return nullptr;
            chart = &*root_chart;
        } else if (!fur_chart_contains_face(*chart, triangle.face)) {
            return nullptr;
        }
    }
    return found_root ? chart : nullptr;
}

[[nodiscard]] inline const desktop::UvInspectionIsland* fur_guide_chart(
    const desktop::UvSetInspectionReport& report, std::span<const core::Vec2d> path,
    const desktop::UvInspectionIsland* expected = nullptr,
    std::optional<FurGuideFootprint> footprint = std::nullopt) {
    if (path.size() < 2U || path.size() > biological::FurUvStrand::kMaxPathPoints ||
        report.triangles.size() > desktop::kMaxUvInspectionTriangles ||
        !std::all_of(path.begin(), path.end(), [](auto uv) { return uv.finite(); })) return nullptr;
    std::array<double, biological::FurUvStrand::kMaxPathPoints> distance{};
    if (footprint) {
        const auto extent = footprint->texel_extent;
        if (!extent.finite() || extent.x <= 0.0 || extent.y <= 0.0 ||
            !std::isfinite(footprint->root_width) || !std::isfinite(footprint->tip_width) ||
            footprint->root_width <= 0.0 || footprint->tip_width < 0.0 ||
            footprint->tip_width > footprint->root_width) return nullptr;
        for (std::size_t i = 1U; i < path.size(); ++i) {
            const core::Vec2d delta{path[i].x * extent.x - path[i - 1U].x * extent.x,
                                   path[i].y * extent.y - path[i - 1U].y * extent.y};
            distance[i] = distance[i - 1U] + std::hypot(delta.x, delta.y);
        }
        if (!std::isfinite(distance[path.size() - 1U]) || distance[path.size() - 1U] <= 0.0) return nullptr;
    }
    const auto* chart = fur_guide_root_chart(report, path.front(), expected);
    if (!chart) return nullptr;

    std::vector<std::pair<double, double>> covered;
    constexpr double parameter_epsilon = 1.0e-9;
    for (std::size_t i = 1U; i < path.size(); ++i) {
        covered.clear();
        const auto a = path[i - 1U];
        const auto b = path[i];
        double radius = 0.0;
        core::Vec2d uv_margin{};
        if (footprint) {
            // The width decreases along the path. Its value at the start
            // is a conservative bound for this complete segment.
            const double width = std::lerp(footprint->root_width, footprint->tip_width,
                distance[i - 1U] / distance[path.size() - 1U]);
            radius = biological::FurUvStrand::coverage_radius_texels(width);
            uv_margin = {radius / footprint->texel_extent.x, radius / footprint->texel_extent.y};
        }
        const double minimum_u = std::min(a.x, b.x) - uv_margin.x;
        const double maximum_u = std::max(a.x, b.x) + uv_margin.x;
        const double minimum_v = std::min(a.y, b.y) - uv_margin.y;
        const double maximum_v = std::max(a.y, b.y) + uv_margin.y;
        for (const auto& triangle : report.triangles) {
            if (maximum_u < triangle.minimum_u || minimum_u > triangle.maximum_u ||
                maximum_v < triangle.minimum_v || minimum_v > triangle.maximum_v) continue;
            const auto interval = clip_fur_guide_segment(triangle, a, b);
            const bool covers_centerline = interval && interval->second - interval->first > parameter_epsilon;
            if (!footprint && !covers_centerline) continue;
            if (fur_chart_contains_face(*chart, triangle.face)) {
                if (covers_centerline) covered.push_back(*interval);
            } else if (covers_centerline || (footprint && (interval || triangle.uv_area <= 5.0e-16 ||
                fur_segment_footprint_reaches_triangle(triangle, a, b, footprint->texel_extent, radius)))) {
                return nullptr;
            }
        }
        std::sort(covered.begin(), covered.end());
        double reach = 0.0;
        for (const auto& [first, last] : covered) {
            if (first > reach + parameter_epsilon) return nullptr;
            reach = std::max(reach, last);
        }
        if (reach < 1.0 - parameter_epsilon) return nullptr;
    }
    return chart;
}

} // namespace carto::studio
