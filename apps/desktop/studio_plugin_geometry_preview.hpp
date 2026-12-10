#pragma once

#include <carto/core/result.hpp>
#include <carto/geometry/compiled_mesh.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <utility>
#include <vector>

namespace carto::studio {

enum class PluginGeometryView : std::uint8_t { isometric, top, front, side };

struct PluginGeometryPreview {
    // Pixel coordinates relative to the preview's upper-left corner.
    std::vector<core::Vec2d> vertices{};
    std::vector<std::array<std::uint32_t, 2U>> edges{};
};

// A bounded, fitted orthographic schematic of the exact compiled candidate.
// This is not a renderer, depth buffer, visibility test or selection path.
[[nodiscard]] inline core::Result<PluginGeometryPreview> project_plugin_geometry_preview(
    const geometry::CompiledMesh& mesh, PluginGeometryView view, double width, double height) {
    using Result = core::Result<PluginGeometryPreview>;
    const auto reject = [](const char* text) {
        return Result::failure({core::ErrorCode::validation_failed, text});
    };
    if (!mesh.valid() || mesh.positions.empty() || mesh.positions.size() > 1024U ||
        mesh.indices.empty() || mesh.indices.size() > 3072U ||
        !std::isfinite(width) || !std::isfinite(height) || width < 40.0 || height < 40.0 ||
        width > 4096.0 || height > 4096.0)
        return reject("Plugin geometry preview exceeds its source or canvas bounds");
    core::Vec3d right{}, up{};
    switch (view) {
    case PluginGeometryView::isometric:
        right = {0.7071067811865475, 0.0, -0.7071067811865475};
        up = {-0.4082482904638630, 0.8164965809277260, -0.4082482904638630};
        break;
    case PluginGeometryView::top: right = {1.0, 0.0, 0.0}; up = {0.0, 0.0, 1.0}; break;
    case PluginGeometryView::front: right = {1.0, 0.0, 0.0}; up = {0.0, 1.0, 0.0}; break;
    case PluginGeometryView::side: right = {0.0, 0.0, 1.0}; up = {0.0, 1.0, 0.0}; break;
    default: return reject("Plugin geometry preview view is unknown");
    }
    core::Vec3d minimum = mesh.positions.front(), maximum = minimum;
    for (const auto& p : mesh.positions) {
        minimum.x = std::min(minimum.x, p.x); minimum.y = std::min(minimum.y, p.y); minimum.z = std::min(minimum.z, p.z);
        maximum.x = std::max(maximum.x, p.x); maximum.y = std::max(maximum.y, p.y); maximum.z = std::max(maximum.z, p.z);
    }
    const core::Vec3d center{minimum.x + (maximum.x - minimum.x) * 0.5,
                             minimum.y + (maximum.y - minimum.y) * 0.5,
                             minimum.z + (maximum.z - minimum.z) * 0.5};
    if (!center.finite()) return reject("Plugin geometry preview center is not finite");
    std::vector<core::Vec2d> projected;
    projected.reserve(mesh.positions.size());
    double min_x = std::numeric_limits<double>::infinity(), min_y = min_x;
    double max_x = -min_x, max_y = -min_x;
    for (const auto& p : mesh.positions) {
        const auto relative = p - center;
        const core::Vec2d point{core::dot(relative, right), core::dot(relative, up)};
        if (!point.finite()) return reject("Plugin geometry preview projection is not finite");
        min_x = std::min(min_x, point.x); max_x = std::max(max_x, point.x);
        min_y = std::min(min_y, point.y); max_y = std::max(max_y, point.y);
        projected.push_back(point);
    }
    const double span_x = max_x - min_x, span_y = max_y - min_y;
    const double scale = std::min((width - 24.0) / std::max(span_x, 1.0e-12),
                                  (height - 24.0) / std::max(span_y, 1.0e-12));
    const double mid_x = min_x + span_x * 0.5, mid_y = min_y + span_y * 0.5;
    if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(mid_x) || !std::isfinite(mid_y))
        return reject("Plugin geometry preview fit is invalid");
    PluginGeometryPreview preview;
    preview.vertices.reserve(projected.size());
    for (const auto& point : projected) {
        const core::Vec2d pixel{width * 0.5 + (point.x - mid_x) * scale,
                                height * 0.5 - (point.y - mid_y) * scale};
        if (!pixel.finite() || pixel.x < 0.0 || pixel.x > width || pixel.y < 0.0 || pixel.y > height)
            return reject("Plugin geometry preview coordinate is outside the canvas");
        preview.vertices.push_back(pixel);
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (std::size_t i = 0U; i < mesh.indices.size(); i += 3U) {
        for (std::size_t edge = 0U; edge < 3U; ++edge) {
            const auto a = mesh.indices[i + edge], b = mesh.indices[i + ((edge + 1U) % 3U)];
            if (a == b || a >= preview.vertices.size() || b >= preview.vertices.size())
                return reject("Plugin geometry preview has an invalid edge");
            edges.emplace(std::min(a, b), std::max(a, b));
        }
    }
    preview.edges.reserve(edges.size());
    for (const auto& [a, b] : edges) preview.edges.push_back({a, b});
    return Result::success(std::move(preview));
}

} // namespace carto::studio
