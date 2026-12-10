#include <carto/geometry/primitives.hpp>
#include <carto/geometry/boolean.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace carto::geometry {

namespace {

using core::Diagnostic;
using core::ErrorCode;

constexpr double kSketchCutClearance = 1.0e-4;

struct CutFootprint {
    core::Vec2d minimum;
    core::Vec2d maximum;
    double diameter = 0.0;
};

bool footprints_overlap(const CutFootprint& a, const CutFootprint& b, double clearance) {
    if (a.minimum.x > b.maximum.x + clearance || b.minimum.x > a.maximum.x + clearance ||
        a.minimum.y > b.maximum.y + clearance || b.minimum.y > a.maximum.y + clearance)
        return false;
    if (a.diameter == 0.0 && b.diameter == 0.0) return true;
    const auto& circle = a.diameter > 0.0 ? a : b;
    const auto& other = a.diameter > 0.0 ? b : a;
    const auto center = (circle.minimum + circle.maximum) * 0.5;
    // The continuous circle encloses the inscribed polygon at every resolution.
    const auto nearest = other.diameter > 0.0 ? (other.minimum + other.maximum) * 0.5
        : core::Vec2d{std::clamp(center.x, other.minimum.x, other.maximum.x),
                      std::clamp(center.y, other.minimum.y, other.maximum.y)};
    const auto separation = center - nearest;
    return std::hypot(separation.x, separation.y) <= (circle.diameter + other.diameter) * 0.5 + clearance;
}

core::Result<void> require_positive_dimensions(core::Vec3d dimensions, const char* label) {
    if (!dimensions.finite() || dimensions.x <= 0.0 || dimensions.y <= 0.0 ||
        dimensions.z <= 0.0) {
        return core::Result<void>::failure(Diagnostic(
            ErrorCode::invalid_argument,
            std::string(label) + " dimensions must be finite and strictly positive"));
    }
    return core::Result<void>::success();
}

core::Result<EditableMesh> build_mesh(
    const std::vector<core::Vec3d>& positions,
    const std::vector<std::vector<std::size_t>>& faces) {
    EditableMesh mesh;
    std::vector<VertexId> vertices;
    vertices.reserve(positions.size());
    for (const auto position : positions) {
        auto added = mesh.add_vertex(position);
        if (!added) {
            return core::Result<EditableMesh>::failure(added.error());
        }
        vertices.push_back(added.value());
    }
    for (const auto& face : faces) {
        std::vector<VertexId> ids;
        ids.reserve(face.size());
        for (const std::size_t index : face) {
            if (index >= vertices.size()) {
                return core::Result<EditableMesh>::failure(Diagnostic(
                    ErrorCode::invalid_state,
                    "primitive face references an out-of-range generated vertex"));
            }
            ids.push_back(vertices[index]);
        }
        auto added = mesh.add_face(std::move(ids));
        if (!added) {
            return core::Result<EditableMesh>::failure(
                added.error().with_context("generated primitive face"));
        }
    }
    return core::Result<EditableMesh>::success(std::move(mesh));
}

core::Result<EditableMesh> finish_closed_primitive(std::vector<Vertex> vertices, std::vector<Face> faces,
    std::vector<attributes::AttributeValue> corner_uvs, std::string uv_name, std::string uv_layer) {
    EditableMesh mesh;
    if (auto inserted = mesh.insert_bulk(std::move(vertices), std::move(faces)); !inserted) {
        return core::Result<EditableMesh>::failure(inserted.error().with_context("primitive topology"));
    }
    if (!corner_uvs.empty()) {
        constexpr auto corner = attributes::AttributeDomain::corner;
        auto payload = mesh.attributes();
        attributes::UvSetTable sets;
        if (auto count = payload.set_domain_count(corner, corner_uvs.size()); !count) {
            return core::Result<EditableMesh>::failure(count.error());
        }
        if (auto layer = payload.add_layer({{uv_layer, corner, attributes::AttributeType::vec2},
                std::move(corner_uvs)}); !layer) {
            return core::Result<EditableMesh>::failure(layer.error());
        }
        if (auto set = sets.add({1U, std::move(uv_name), std::move(uv_layer), true, true}); !set) {
            return core::Result<EditableMesh>::failure(set.error());
        }
        if (auto applied = mesh.set_attribute_payload(std::move(payload), std::move(sets)); !applied) {
            return core::Result<EditableMesh>::failure(applied.error());
        }
    }
    const auto topology = mesh.topology();
    if (!topology) return core::Result<EditableMesh>::failure(topology.error());
    if (!topology.value().boundary_half_edges().empty()) {
        return core::Result<EditableMesh>::failure(Diagnostic(ErrorCode::invalid_state, "primitive outline failed to close"));
    }
    if (auto compiled = mesh.compile(); !compiled) {
        return core::Result<EditableMesh>::failure(compiled.error().with_context("primitive mesh admission"));
    }
    return core::Result<EditableMesh>::success(std::move(mesh));
}

core::Result<EditableMesh> profile_solid(const std::vector<core::Vec2d>& points,
    const std::vector<std::vector<std::size_t>>& cells, double thickness, bool stair_axes, bool generate_uv) {
    // Cancel opposite cap edges. The remaining directed perimeter receives
    // wall quads; the cap seams remain shared and never create interior walls.
    std::set<std::pair<std::size_t, std::size_t>> boundary_edges;
    for (const auto& cell : cells) {
        for (std::size_t i = 0U; i < cell.size(); ++i) {
            const auto a = cell[i], b = cell[(i + 1U) % cell.size()];
            if (boundary_edges.erase({b, a}) == 0U && !boundary_edges.emplace(a, b).second) {
                return core::Result<EditableMesh>::failure(Diagnostic(
                    ErrorCode::invalid_state, "generated profile has duplicate directed cap edges"));
            }
        }
    }
    const auto invalid_outline = [] {
        return core::Result<EditableMesh>::failure(Diagnostic(
            ErrorCode::invalid_state, "generated profile must have one closed perimeter"));
    };
    std::map<std::size_t, std::size_t> next;
    for (const auto& [a, b] : boundary_edges) {
        if (!next.emplace(a, b).second) return invalid_outline();
    }
    if (next.empty()) return invalid_outline();
    std::vector<std::size_t> perimeter;
    std::vector<double> distance{0.0};
    const auto first = next.begin()->first;
    auto current = first;
    do {
        const auto edge = next.find(current);
        if (edge == next.end()) return invalid_outline();
        const auto to = edge->second;
        perimeter.push_back(current);
        const auto segment = points[to] - points[current];
        distance.push_back(distance.back() + std::hypot(segment.x, segment.y));
        next.erase(edge);
        current = to;
    } while (current != first);
    if (!next.empty()) return invalid_outline();

    auto minimum = points.front(), maximum = points.front();
    for (const auto point : points) {
        minimum = {std::min(minimum.x, point.x), std::min(minimum.y, point.y)};
        maximum = {std::max(maximum.x, point.x), std::max(maximum.y, point.y)};
    }
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
    std::vector<attributes::AttributeValue> corner_uvs;
    const auto vertex = [&](std::size_t index, bool rear) {
        return VertexId{static_cast<std::uint64_t>(index + 1U + (rear ? points.size() : 0U))};
    };
    for (const bool rear : {false, true}) {
        const double z = (rear ? -0.5 : 0.5) * thickness;
        for (std::size_t i = 0U; i < points.size(); ++i) {
            const auto p = points[i];
            const core::Vec3d position = stair_axes ? core::Vec3d{-z, p.y, p.x} : core::Vec3d{p.x, p.y, z};
            vertices.push_back({vertex(i, rear), position});
        }
    }
    const auto uv = [&](std::size_t chart, double u, double v) {
        if (generate_uv) corner_uvs.emplace_back(core::Vec2d{(chart % 2U) * 0.5 + 0.015 + u * 0.47,
            (chart / 2U) * 0.5 + 0.015 + v * 0.47});
    };
    for (const auto& cell : cells) {
        for (const bool rear : {false, true}) {
            Face face{FaceId{static_cast<std::uint64_t>(faces.size() + 1U)}, {}};
            for (std::size_t i = 0U; i < cell.size(); ++i) {
                const auto index = cell[rear ? cell.size() - 1U - i : i];
                face.vertices.push_back(vertex(index, rear));
                const auto point = points[index];
                const double u = (point.x - minimum.x) / (maximum.x - minimum.x);
                uv(rear ? 1U : 0U, rear ? 1.0 - u : u, (point.y - minimum.y) / (maximum.y - minimum.y));
            }
            faces.push_back(std::move(face));
        }
    }
    for (std::size_t i = 0U; i < perimeter.size(); ++i) {
        const auto a = perimeter[i], b = perimeter[(i + 1U) % perimeter.size()];
        faces.push_back({FaceId{static_cast<std::uint64_t>(faces.size() + 1U)},
            {vertex(a, true), vertex(b, true), vertex(b, false), vertex(a, false)}});
        const double u0 = distance[i] / distance.back(), u1 = distance[i + 1U] / distance.back();
        uv(2U, u0, 0.0);
        uv(2U, u1, 0.0);
        uv(2U, u1, 1.0);
        uv(2U, u0, 1.0);
    }

    return finish_closed_primitive(std::move(vertices), std::move(faces), std::move(corner_uvs),
        "Module UV", "cartographer.module_uv");
}

std::vector<core::Vec2d> round_profile(double radius, std::size_t sides) {
    std::vector<core::Vec2d> ring;
    ring.reserve(sides);
    for (std::size_t i = 0U; i < sides; ++i) {
        const double angle = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(sides);
        ring.push_back({radius * std::cos(angle), radius * std::sin(angle)});
    }
    return ring;
}

core::Result<EditableMesh> profile_cutter(const std::vector<core::Vec2d>& ring, double depth) {
    std::vector<std::size_t> face(ring.size());
    std::iota(face.begin(), face.end(), std::size_t{0U});
    return profile_solid(ring, {std::move(face)}, depth, false, false);
}

} // namespace

core::Result<EditableMesh> make_box(core::Vec3d size) {
    if (auto result = require_positive_dimensions(size, "box"); !result) {
        return core::Result<EditableMesh>::failure(result.error());
    }
    const core::Vec3d half{size.x * 0.5, size.y * 0.5, size.z * 0.5};
    const std::vector<core::Vec3d> positions = {
        {-half.x, -half.y, -half.z},
        {half.x, -half.y, -half.z},
        {half.x, half.y, -half.z},
        {-half.x, half.y, -half.z},
        {-half.x, -half.y, half.z},
        {half.x, -half.y, half.z},
        {half.x, half.y, half.z},
        {-half.x, half.y, half.z},
    };
    const std::vector<std::vector<std::size_t>> faces = {
        {0, 3, 2, 1},
        {4, 5, 6, 7},
        {0, 1, 5, 4},
        {3, 7, 6, 2},
        {0, 4, 7, 3},
        {1, 2, 6, 5},
    };
    return build_mesh(positions, faces);
}

core::Result<EditableMesh> make_plane(double width, double depth) {
    if (auto result = require_positive_dimensions({width, 1.0, depth}, "plane"); !result) {
        return core::Result<EditableMesh>::failure(result.error());
    }
    const double half_width = width * 0.5;
    const double half_depth = depth * 0.5;
    const std::vector<core::Vec3d> positions = {
        {-half_width, 0.0, -half_depth},
        {half_width, 0.0, -half_depth},
        {half_width, 0.0, half_depth},
        {-half_width, 0.0, half_depth},
    };
    // Viewed from +Y, this winding produces an upward normal.
    const std::vector<std::vector<std::size_t>> faces = {{0, 3, 2, 1}};
    return build_mesh(positions, faces);
}

namespace {

double panel_clearance(core::Vec3d size) {
    return std::max(1.0e-6, std::max({size.x, size.y, size.z}) * 1.0e-7);
}

core::Vec2d panel_opening_uv(std::size_t index, std::size_t count, double u, double v) {
    const double row_height = 0.5 / static_cast<double>(count);
    return {0.515 + 0.47 * u, 0.5 + row_height * (static_cast<double>(index) + 0.03 + 0.94 * v)};
}

core::Result<EditableMesh> make_panel_primary(const PanelOpeningParameters& parameters) {
    const auto refuse = [](std::string message) {
        return core::Result<EditableMesh>::failure(Diagnostic(ErrorCode::invalid_argument, std::move(message)));
    };
    const auto size = parameters.panel_size;
    const auto center = parameters.center;
    if (auto valid = require_positive_dimensions(size, "panel"); !valid) {
        return core::Result<EditableMesh>::failure(valid.error());
    }
    const double scale = std::max({size.x, size.y, size.z});
    const double clearance = panel_clearance(size);
    if (scale > 1.0e5 || std::min({size.x, size.y, size.z}) <= clearance) {
        return refuse("panel dimensions are outside the supported authoring extent");
    }
    if (parameters.shape == PanelOpeningShape::solid_wall) {
        const double x = size.x * 0.5, y = size.y * 0.5;
        return profile_solid({{-x, -y}, {x, -y}, {x, y}, {-x, y}}, {{0U, 1U, 2U, 3U}},
            size.z, false, parameters.generate_uv);
    }

    if (parameters.shape == PanelOpeningShape::doorway) {
        const auto opening = parameters.rectangle_size;
        const double left = -size.x * 0.5, right = size.x * 0.5;
        const double bottom = -size.y * 0.5, top = size.y * 0.5;
        const double jamb_left = center.x - opening.x * 0.5, jamb_right = center.x + opening.x * 0.5;
        const double lintel = bottom + opening.y;
        if (!std::isfinite(center.x) || !opening.finite() || opening.x <= clearance || opening.y <= clearance ||
            jamb_left <= left + clearance || jamb_right >= right - clearance || lintel >= top - clearance) {
            return refuse("doorway must leave solid side jambs and a lintel");
        }
        const std::vector<core::Vec2d> profile{
            {left, bottom}, {jamb_left, bottom}, {jamb_left, lintel}, {jamb_right, lintel},
            {jamb_right, bottom}, {right, bottom}, {right, lintel}, {right, top},
            {left, top}, {left, lintel}, {jamb_left, top}, {jamb_right, top}};
        return profile_solid(profile, {{0U, 1U, 2U, 9U}, {4U, 5U, 6U, 3U},
            {9U, 2U, 10U, 8U}, {2U, 3U, 11U, 10U}, {3U, 6U, 7U, 11U}}, size.z, false, parameters.generate_uv);
    }
    if (!center.finite()) return refuse("panel opening requires a finite center");
    const bool circular = parameters.shape == PanelOpeningShape::circular;
    if (!circular && parameters.shape != PanelOpeningShape::rectangular) {
        return refuse("panel opening shape is unsupported");
    }
    const core::Vec2d outer_half{size.x * 0.5, size.y * 0.5};
    const core::Vec2d opening_half = circular ? core::Vec2d{parameters.radius, parameters.radius}
                                             : parameters.rectangle_size * 0.5;
    if (!opening_half.finite() || opening_half.x <= clearance || opening_half.y <= clearance ||
        std::abs(center.x) + opening_half.x + clearance >= outer_half.x ||
        std::abs(center.y) + opening_half.y + clearance >= outer_half.y) {
        return refuse("opening must have positive dimensions and clear every panel edge");
    }
    if (circular && (parameters.segments < 8U || parameters.segments > 256U)) {
        return refuse("circular openings support 8 to 256 sides before panel-corner alignment");
    }

    // Both loops use the same rays. Include each rectangle corner exactly,
    // so no face crosses a turn in either outline. Extra circle samples
    // stay on the requested radius, including for an offset aperture.
    constexpr double turn = 2.0 * std::numbers::pi;
    constexpr double angle_epsilon = 1.0e-10;
    struct Ray {
        double angle;
        std::optional<core::Vec2d> outer_corner{};
        std::optional<core::Vec2d> inner_corner{};
    };
    const std::array<core::Vec2d, 4U> signs{{{1.0, 1.0}, {-1.0, 1.0}, {-1.0, -1.0}, {1.0, -1.0}}};
    const auto angle_of = [center](core::Vec2d point) {
        const auto vector = point - center;
        const double angle = std::atan2(vector.y, vector.x);
        return angle < 0.0 ? angle + turn : angle;
    };
    std::vector<Ray> rays;
    for (const auto sign : signs) {
        const core::Vec2d outer{sign.x * outer_half.x, sign.y * outer_half.y};
        rays.push_back({angle_of(outer), outer, std::nullopt});
        if (!circular) {
            const auto inner = center + core::Vec2d{sign.x * opening_half.x, sign.y * opening_half.y};
            rays.push_back({angle_of(inner), std::nullopt, inner});
        }
    }
    if (circular) {
        for (std::uint32_t index = 0; index < parameters.segments; ++index) {
            rays.push_back({turn * index / parameters.segments});
        }
    }
    std::stable_sort(rays.begin(), rays.end(), [](const auto& left, const auto& right) {
        return left.angle < right.angle;
    });
    const auto merge_corners = [](Ray& target, const Ray& source) {
        if (!target.outer_corner && !target.inner_corner && (source.outer_corner || source.inner_corner)) {
            target.angle = source.angle;
        }
        if (source.outer_corner) target.outer_corner = source.outer_corner;
        if (source.inner_corner) target.inner_corner = source.inner_corner;
    };
    std::vector<Ray> outline;
    for (const auto& ray : rays) {
        if (!outline.empty() && ray.angle - outline.back().angle <= angle_epsilon) merge_corners(outline.back(), ray);
        else outline.push_back(ray);
    }
    if (outline.size() > 1U && outline.front().angle + turn - outline.back().angle <= angle_epsilon) {
        const double first_angle = outline.front().angle;
        merge_corners(outline.front(), outline.back());
        outline.front().angle = first_angle;
        outline.pop_back();
    }

    const auto intersect_rectangle = [](core::Vec2d origin, core::Vec2d direction,
                                       core::Vec2d rectangle_center, core::Vec2d half) {
        const auto local = origin - rectangle_center;
        constexpr double infinity = std::numeric_limits<double>::infinity();
        const double x = direction.x == 0.0 ? infinity :
            (std::copysign(half.x, direction.x) - local.x) / direction.x;
        const double y = direction.y == 0.0 ? infinity :
            (std::copysign(half.y, direction.y) - local.y) / direction.y;
        return origin + direction * std::min(x, y);
    };
    std::vector<core::Vec2d> outer, inner;
    for (const auto& ray : outline) {
        const core::Vec2d direction{std::cos(ray.angle), std::sin(ray.angle)};
        outer.push_back(ray.outer_corner.value_or(intersect_rectangle(center, direction, {}, outer_half)));
        inner.push_back(ray.inner_corner.value_or(circular ? center + direction * parameters.radius :
            intersect_rectangle(center, direction, center, opening_half)));
    }

    const std::size_t sections = outline.size();
    const auto perimeter = [sections](const std::vector<core::Vec2d>& loop) {
        std::vector<double> distance(sections + 1U, 0.0);
        for (std::size_t index = 0; index < sections; ++index) {
            const auto edge = loop[(index + 1U) % sections] - loop[index];
            distance[index + 1U] = distance[index] + std::hypot(edge.x, edge.y);
        }
        return distance;
    };
    const auto exterior_distance = perimeter(outer);
    const auto opening_distance = perimeter(inner);

    std::vector<Vertex> vertices;
    std::vector<Face> faces;
    std::vector<attributes::AttributeValue> corner_uvs;
    vertices.reserve(sections * 4U);
    faces.reserve(sections * 4U);
    if (parameters.generate_uv) corner_uvs.reserve(sections * 16U);
    enum Ring : std::size_t { front_outer, front_inner, rear_outer, rear_inner };
    const auto vertex_id = [sections](Ring ring, std::size_t index) {
        return VertexId{static_cast<std::uint64_t>(ring * sections + index + 1U)};
    };
    const auto append_ring = [&](Ring ring, const std::vector<core::Vec2d>& loop, double z) {
        for (std::size_t index = 0; index < sections; ++index) {
            vertices.push_back({vertex_id(ring, index), {loop[index].x, loop[index].y, z}});
        }
    };
    append_ring(front_outer, outer, size.z * 0.5);
    append_ring(front_inner, inner, size.z * 0.5);
    append_ring(rear_outer, outer, -size.z * 0.5);
    append_ring(rear_inner, inner, -size.z * 0.5);

    const auto planar_uv = [size](core::Vec2d point) {
        return core::Vec2d{point.x / size.x + 0.5, point.y / size.y + 0.5};
    };
    const auto append_face = [&](std::vector<VertexId> corners, std::size_t chart,
                                 std::array<core::Vec2d, 4U> uvs) {
        faces.push_back({FaceId{static_cast<std::uint64_t>(faces.size() + 1U)}, std::move(corners)});
        if (!parameters.generate_uv) return;
        constexpr double padding = 0.015;
        constexpr double span = 0.5 - 2.0 * padding;
        for (const auto uv : uvs) {
            if (chart == 3U && !parameters.additional_openings.empty()) {
                corner_uvs.emplace_back(panel_opening_uv(0U, parameters.additional_openings.size() + 1U, uv.x, uv.y));
                continue;
            }
            corner_uvs.emplace_back(core::Vec2d{(chart % 2U) * 0.5 + padding + span * uv.x,
                (chart / 2U) * 0.5 + padding + span * uv.y});
        }
    };
    for (std::size_t index = 0; index < sections; ++index) {
        const auto next = (index + 1U) % sections;
        const auto a = planar_uv(outer[index]), b = planar_uv(outer[next]);
        const auto c = planar_uv(inner[next]), d = planar_uv(inner[index]);
        append_face({vertex_id(front_outer, index), vertex_id(front_outer, next),
                     vertex_id(front_inner, next), vertex_id(front_inner, index)}, 0U, {a, b, c, d});
        append_face({vertex_id(rear_outer, next), vertex_id(rear_outer, index),
                     vertex_id(rear_inner, index), vertex_id(rear_inner, next)}, 1U,
                    {{{1.0 - b.x, b.y}, {1.0 - a.x, a.y}, {1.0 - d.x, d.y}, {1.0 - c.x, c.y}}});
        const auto outer_begin = exterior_distance[index] / exterior_distance.back();
        const auto outer_end = exterior_distance[index + 1U] / exterior_distance.back();
        append_face({vertex_id(rear_outer, index), vertex_id(rear_outer, next),
                     vertex_id(front_outer, next), vertex_id(front_outer, index)}, 2U,
                    {{{outer_begin, 0.0}, {outer_end, 0.0}, {outer_end, 1.0}, {outer_begin, 1.0}}});
        const auto inner_begin = opening_distance[index] / opening_distance.back();
        const auto inner_end = opening_distance[index + 1U] / opening_distance.back();
        append_face({vertex_id(front_inner, index), vertex_id(front_inner, next),
                     vertex_id(rear_inner, next), vertex_id(rear_inner, index)}, 3U,
                    {{{inner_begin, 0.0}, {inner_end, 0.0}, {inner_end, 1.0}, {inner_begin, 1.0}}});
    }

    return finish_closed_primitive(std::move(vertices), std::move(faces), std::move(corner_uvs),
        "Panel UV", "cartographer.panel_uv");
}

} // namespace

core::Result<EditableMesh> make_panel_with_opening(const PanelOpeningParameters& parameters) {
    using Result = core::Result<EditableMesh>;
    if (parameters.additional_openings.size() > PanelOpeningParameters::kMaxAdditionalOpenings) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "a measured panel supports up to seven extra openings"));
    }
    auto panel = make_panel_primary(parameters);
    if (!panel || parameters.additional_openings.empty()) return panel;

    const auto size = parameters.panel_size;
    const auto center = parameters.center;
    const double clearance = panel_clearance(size);
    const bool has_enclosed_primary = parameters.shape == PanelOpeningShape::circular ||
        parameters.shape == PanelOpeningShape::rectangular;
    std::vector<CutFootprint> footprints;
    if (has_enclosed_primary) {
        const bool circular = parameters.shape == PanelOpeningShape::circular;
        const auto half_size = circular ? core::Vec2d{parameters.radius, parameters.radius}
                                        : parameters.rectangle_size * 0.5;
        footprints.push_back({center - half_size, center + half_size, circular ? parameters.radius * 2.0 : 0.0});
    } else if (parameters.shape == PanelOpeningShape::doorway) {
        const double bottom = -size.y * 0.5;
        const double half_width = parameters.rectangle_size.x * 0.5;
        footprints.push_back({{center.x - half_width, bottom},
                              {center.x + half_width, bottom + parameters.rectangle_size.y}});
    }

    const auto opening_error = [](std::size_t index, std::string_view reason) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument,
            "Extra opening " + std::to_string(index + 1U) + ": " + std::string(reason)));
    };
    for (std::size_t i = 0U; i < parameters.additional_openings.size(); ++i) {
        const auto& opening = parameters.additional_openings[i];
        const bool circular = opening.shape == PanelOpeningShape::circular;
        if (!circular && opening.shape != PanelOpeningShape::rectangular)
            return opening_error(i, "choose a round or rectangular through-opening.");
        if (circular && (opening.segments < PanelThroughOpening::kMinSegments ||
                         opening.segments > PanelThroughOpening::kMaxSegments))
            return opening_error(i, "round openings require 8 to 96 sides.");
        const auto half_size = circular ? core::Vec2d{opening.radius, opening.radius} : opening.rectangle_size * 0.5;
        if (!opening.center.finite() || !half_size.finite() || half_size.x <= clearance || half_size.y <= clearance ||
            std::abs(opening.center.x) + half_size.x + clearance >= size.x * 0.5 ||
            std::abs(opening.center.y) + half_size.y + clearance >= size.y * 0.5) {
            return opening_error(i, "use finite positive dimensions and leave clearance from every edge.");
        }
        const CutFootprint footprint{opening.center - half_size, opening.center + half_size,
                                     circular ? opening.radius * 2.0 : 0.0};
        if (std::any_of(footprints.begin(), footprints.end(), [&](const auto& prior) {
                return footprints_overlap(prior, footprint, clearance);
            })) {
            return opening_error(i, "leave clearance from every other opening.");
        }
        footprints.push_back(footprint);
    }

    const double cutter_depth = size.z + 2.0 * std::max(clearance, size.z * 0.05);
    const std::size_t first_chart = has_enclosed_primary ? 1U : 0U;
    const std::size_t chart_count = first_chart + parameters.additional_openings.size();
    for (std::size_t i = 0U; i < parameters.additional_openings.size(); ++i) {
        const auto& opening = parameters.additional_openings[i];
        const bool circular = opening.shape == PanelOpeningShape::circular;
        const auto half = opening.rectangle_size * 0.5;
        const auto ring = circular ? round_profile(opening.radius, opening.segments) : std::vector<core::Vec2d>{
            {-half.x, -half.y}, {half.x, -half.y}, {half.x, half.y}, {-half.x, half.y}};
        const auto cutter = profile_cutter(ring, cutter_depth);
        if (!cutter) return Result::failure(cutter.error().with_context("extra panel opening " + std::to_string(i + 1U)));

        std::vector<double> distances;
        MeshSubtractOptions options;
        options.cutter_world.translation = {opening.center.x, opening.center.y, 0.0};
        if (parameters.generate_uv) {
            distances.resize(ring.size() + 1U, 0.0);
            for (std::size_t side = 0U; side < ring.size(); ++side) {
                const auto delta = ring[(side + 1U) % ring.size()] - ring[side];
                distances[side + 1U] = distances[side] + std::hypot(delta.x, delta.y);
            }
            options.project_cut_uv = [&](core::Vec3d point, core::Vec3d normal) {
                // Use the wall face's inward normal to choose the side,
                // keeping the first and last chart corners on different UVs.
                std::size_t side;
                if (circular) {
                    const auto count = static_cast<long>(ring.size());
                    const double angle = std::atan2(-normal.y, -normal.x);
                    const long edge = std::lround(angle * count / (2.0 * std::numbers::pi) - 0.5);
                    side = static_cast<std::size_t>((edge + count) % count);
                } else if (std::abs(normal.y) >= std::abs(normal.x)) {
                    side = normal.y > 0.0 ? 0U : 2U;
                } else {
                    side = normal.x < 0.0 ? 1U : 3U;
                }
                const auto direction = ring[(side + 1U) % ring.size()] - ring[side];
                const auto local = core::Vec2d{point.x, point.y} - opening.center - ring[side];
                const double t = std::clamp((local.x * direction.x + local.y * direction.y) /
                    direction.length_squared(), 0.0, 1.0);
                const double u = (distances[side] + t * (distances[side + 1U] - distances[side])) / distances.back();
                const double v = std::clamp(0.5 - point.z / size.z, 0.0, 1.0);
                return panel_opening_uv(first_chart + i, chart_count, u, v);
            };
        }
        auto difference = subtract_mesh(panel.value(), cutter.value(), options);
        if (!difference) {
            return Result::failure(difference.error().with_context("extra panel opening " + std::to_string(i + 1U)));
        }
        panel = std::move(difference);
    }
    if (const auto compiled = panel.value().compile(); !compiled)
        return Result::failure(compiled.error().with_context("panel mesh admission"));
    return panel;
}

namespace {

struct MeasuredStairProfile {
    SolidStairMeasurements size;
    std::array<double, SolidStairParameters::kMaxSteps> extensions{};
};

core::Result<MeasuredStairProfile> measure_stair_profile(const SolidStairParameters& parameters) {
    using Result = core::Result<MeasuredStairProfile>;
    const auto steps = parameters.steps;
    const double width = parameters.width, riser = parameters.riser, tread = parameters.tread;
    const auto& landings = parameters.landings;
    MeasuredStairProfile profile{{riser * steps, tread * steps}, {}};
    if (steps == 0U || steps > SolidStairParameters::kMaxSteps || !std::isfinite(width) ||
        !std::isfinite(profile.size.run) || !std::isfinite(profile.size.rise) ||
        std::min({width, riser, tread}) < 1.0e-4 ||
        std::max({width, profile.size.run, profile.size.rise}) > 1.0e4) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument,
            "stair dimensions must be positive and bounded, with 1 to 128 steps"));
    }
    if (landings.size() > SolidStairParameters::kMaxLandings) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "a flight supports up to eight landings"));
    }
    for (const auto& landing : landings) {
        if (landing.step == 0U || landing.step > steps || !std::isfinite(landing.run) || landing.run <= tread ||
            landing.run > 1.0e4) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument,
                "each landing needs an existing step and a finite run greater than the tread depth"));
        }
        auto& extension = profile.extensions[landing.step - 1U];
        if (extension != 0.0) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument, "only one landing is allowed per step"));
        }
        extension = landing.run - tread;
    }
    if (const auto& turn = parameters.turn) {
        if (turn->after_step == 0U || turn->after_step >= steps ||
            (turn->direction != SolidStairTurnDirection::left && turn->direction != SolidStairTurnDirection::right)) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument, "a turn requires a step before the end of the flight"));
        }
        auto& extension = profile.extensions[turn->after_step - 1U];
        const double landing = tread + extension;
        if (extension != 0.0 && landing < width) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument,
                "the selected turn landing run must cover the full flight width"));
        }
        if (landing > width && landing - width < 1.0e-4) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument,
                "the turn landing must match the flight width or exceed it by at least 0.0001 m"));
        }
        extension = std::max(extension, width - tread);
    }
    profile.size.run += std::accumulate(profile.extensions.begin(), profile.extensions.begin() + steps, 0.0);
    if (profile.size.run > 1.0e4) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "stair run including landings exceeds 10000 m"));
    }
    return Result::success(profile);
}

core::Result<EditableMesh> make_turned_solid_stair(
    const SolidStairParameters& parameters, const MeasuredStairProfile& profile) {
    const auto turn = *parameters.turn;
    const bool left = turn.direction == SolidStairTurnDirection::left;
    const auto step_run = [&](std::uint32_t step) { return parameters.tread + profile.extensions[step - 1U]; };
    const int upper_steps = static_cast<int>(parameters.steps - turn.after_step);
    std::vector<double> across{0.0, parameters.width};
    double upper_run = 0.0;
    for (std::uint32_t step = turn.after_step + 1U; step <= parameters.steps; ++step) {
        upper_run += step_run(step);
        across.push_back(left ? -upper_run : parameters.width + upper_run);
    }
    if (left) std::sort(across.begin(), across.end());
    const int lower_column = left ? upper_steps : 0;

    std::vector<double> forward{0.0};
    std::vector<std::uint32_t> lower_levels;
    for (std::uint32_t step = 1U; step < turn.after_step; ++step) {
        forward.push_back(forward.back() + step_run(step));
        lower_levels.push_back(step);
    }
    const double padding = step_run(turn.after_step) - parameters.width;
    if (padding >= 1.0e-4) {
        forward.push_back(forward.back() + padding);
        lower_levels.push_back(turn.after_step);
    }
    forward.push_back(forward.back() + parameters.width);
    lower_levels.push_back(turn.after_step);
    const int corner_row = static_cast<int>(lower_levels.size()) - 1;
    const int columns = static_cast<int>(across.size()) - 1;

    const auto level = [&](int x, int z) -> std::uint32_t {
        if (x < 0 || x >= columns || z < 0 || z > corner_row) return 0U;
        if (x == lower_column) return lower_levels[static_cast<std::size_t>(z)];
        if (z != corner_row) return 0U;
        return turn.after_step + static_cast<std::uint32_t>(std::abs(x - lower_column));
    };
    const double center_x = (across.front() + across.back()) * 0.5;
    const double center_z = forward.back() * 0.5;
    const double extent_x = across.back() - across.front();
    struct GridPoint { int x, z; };
    struct Wall { GridPoint a, b; std::uint32_t low, high; };
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
    std::vector<attributes::AttributeValue> uvs;
    std::vector<Wall> walls;
    std::map<std::tuple<int, int, std::uint32_t>, VertexId> grid_vertices;
    const auto add_vertex = [&](core::Vec3d p) {
        const VertexId id{static_cast<std::uint64_t>(vertices.size() + 1U)};
        vertices.push_back({id, p});
        return id;
    };
    const auto position = [&](GridPoint point, std::uint32_t elevation) {
        return core::Vec3d{across[static_cast<std::size_t>(point.x)] - center_x, elevation * parameters.riser, forward[static_cast<std::size_t>(point.z)] - center_z};
    };
    const auto vertex = [&](GridPoint point, std::uint32_t elevation) {
        auto [found, inserted] = grid_vertices.try_emplace({point.x, point.z, elevation});
        if (inserted) found->second = add_vertex(position(point, elevation));
        return found->second;
    };
    const auto add_face = [&](std::vector<VertexId> ids) {
        faces.push_back({FaceId{static_cast<std::uint64_t>(faces.size() + 1U)}, std::move(ids)});
    };
    constexpr std::array<GridPoint, 4U> neighbors{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};
    for (int x = 0; x < columns; ++x) {
        for (int z = 0; z <= corner_row; ++z) {
            const auto height = level(x, z);
            if (height == 0U) continue;
            const std::array<GridPoint, 4U> corners{{{x, z}, {x + 1, z}, {x + 1, z + 1}, {x, z + 1}}};
            for (const bool top : {false, true}) {
                std::vector<VertexId> ids;
                for (std::size_t i = 0U; i < corners.size(); ++i) {
                    const auto p = corners[top ? corners.size() - i - 1U : i];
                    ids.push_back(vertex(p, top ? height : 0U));
                    if (parameters.generate_uv) {
                        const double u = (across[static_cast<std::size_t>(p.x)] - across.front()) / extent_x;
                        const double v = forward[static_cast<std::size_t>(p.z)] / forward.back();
                        uvs.emplace_back(core::Vec2d{(top ? 0.5 : 0.0) + 0.015 + (top ? 1.0 - u : u) * 0.47,
                            0.015 + v * 0.47});
                    }
                }
                add_face(std::move(ids));
            }
            for (std::size_t i = 0U; i < corners.size(); ++i) {
                const auto other = level(x + neighbors[i].x, z + neighbors[i].z);
                if (other < height) walls.push_back({corners[i], corners[(i + 1U) % corners.size()], other, height});
            }
        }
    }

    // Split vertical wall edges wherever an adjacent top surface meets the
    // corner. Both walls meeting there then use identical vertex and edge IDs.
    const auto wall_levels = [&](GridPoint point) {
        std::array<std::uint32_t, 4U> levels{level(point.x - 1, point.z - 1), level(point.x, point.z - 1),
            level(point.x - 1, point.z), level(point.x, point.z)};
        std::sort(levels.begin(), levels.end());
        return levels;
    };
    const auto chart_columns = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(walls.size()) * 2.0)));
    const auto chart_rows = (walls.size() + chart_columns - 1U) / chart_columns;
    for (std::size_t i = 0U; i < walls.size(); ++i) {
        const auto& wall = walls[i];
        struct WallCorner { VertexId vertex; double u, v; };
        std::vector<WallCorner> ring;
        const auto append = [&](GridPoint point, std::uint32_t elevation, double u) {
            const double v = static_cast<double>(elevation - wall.low) / (wall.high - wall.low);
            const auto id = vertex(point, elevation);
            if (ring.empty() || ring.back().vertex != id) ring.push_back({id, u, v});
        };
        append(wall.b, wall.low, 0.0);
        append(wall.a, wall.low, 1.0);
        for (const auto elevation : wall_levels(wall.a)) {
            if (elevation > wall.low && elevation < wall.high) append(wall.a, elevation, 1.0);
        }
        append(wall.a, wall.high, 1.0);
        append(wall.b, wall.high, 0.0);
        const auto b_levels = wall_levels(wall.b);
        for (auto elevation = b_levels.rbegin(); elevation != b_levels.rend(); ++elevation) {
            if (*elevation > wall.low && *elevation < wall.high) append(wall.b, *elevation, 0.0);
        }
        const auto tile_uv = [&](double u, double v) {
            if (parameters.generate_uv)
                uvs.emplace_back(core::Vec2d{(i % chart_columns + 0.05 + 0.90 * u) / chart_columns,
                    0.5 + 0.5 * (i / chart_columns + 0.05 + 0.90 * v) / chart_rows});
        };
        if (ring.size() == 4U) {
            add_face({ring[0].vertex, ring[1].vertex, ring[2].vertex, ring[3].vertex});
            for (const auto& corner : ring) tile_uv(corner.u, corner.v);
            continue;
        }
        const auto center = add_vertex((position(wall.a, wall.low) + position(wall.b, wall.high)) * 0.5);
        for (std::size_t corner = 0U; corner < ring.size(); ++corner) {
            const auto& a = ring[corner];
            const auto& b = ring[(corner + 1U) % ring.size()];
            add_face({a.vertex, b.vertex, center});
            tile_uv(a.u, a.v);
            tile_uv(b.u, b.v);
            tile_uv(0.5, 0.5);
        }
    }
    return finish_closed_primitive(std::move(vertices), std::move(faces), std::move(uvs),
        "Module UV", "cartographer.module_uv");
}

} // namespace

core::Result<SolidStairMeasurements> measure_solid_stair(const SolidStairParameters& parameters) {
    const auto profile = measure_stair_profile(parameters);
    return profile ? core::Result<SolidStairMeasurements>::success(profile.value().size)
                   : core::Result<SolidStairMeasurements>::failure(profile.error());
}

core::Result<EditableMesh> make_solid_stair(const SolidStairParameters& parameters) {
    const auto profile = measure_stair_profile(parameters);
    if (!profile) return core::Result<EditableMesh>::failure(profile.error());
    if (parameters.turn) return make_turned_solid_stair(parameters, profile.value());
    const auto steps = parameters.steps;
    const double riser = parameters.riser, tread = parameters.tread;
    const double total_run = profile.value().size.run;
    std::vector<core::Vec2d> points;
    std::vector<std::vector<std::size_t>> cells;
    struct Station { std::size_t floor, lower, upper; };
    std::vector<Station> stations;
    stations.reserve(steps + 1U);
    const auto append = [&](double x, double y) {
        points.push_back({x, y});
        return points.size() - 1U;
    };
    double extension = 0.0;
    for (std::uint32_t i = 0U; i <= steps; ++i) {
        if (i > 0U) extension += profile.value().extensions[i - 1U];
        const double x = (tread * i + extension) - total_run * 0.5;
        const auto floor = append(x, 0.0);
        const auto lower = i == 0U ? floor : append(x, riser * i);
        const auto upper = i == steps ? lower : append(x, riser * (i + 1U));
        stations.push_back({floor, lower, upper});
    }
    for (std::uint32_t i = 0U; i < steps; ++i) {
        const auto left = stations[i], right = stations[i + 1U];
        cells.push_back({right.floor, right.lower, left.upper});
        if (left.lower != left.floor) {
            cells.push_back({right.floor, left.upper, left.lower});
            cells.push_back({right.floor, left.lower, left.floor});
        } else {
            cells.push_back({right.floor, left.upper, left.floor});
        }
    }
    return profile_solid(points, cells, parameters.width, true, parameters.generate_uv);
}

core::Result<std::vector<double>> solve_sketch_axes(
    std::span<const double> axes, std::span<const SketchAxisDimension> dimensions) {
    using Result = core::Result<std::vector<double>>;
    const auto reject = [](std::string message) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, std::move(message)));
    };
    constexpr double coordinate_limit = 1.0e4;
    constexpr double minimum_spacing = 1.0e-4;
    if (axes.size() < 2U || axes.size() > 128U || dimensions.size() >= axes.size())
        return reject("Use 2 to 128 axes and fewer dimensions than axes.");
    const auto bounded = [](double position) { return std::isfinite(position) && std::abs(position) <= coordinate_limit; };
    if (!std::all_of(axes.begin(), axes.end(), bounded)) return reject("Axis coordinates must be finite and within ±10000 m.");
    std::vector<const SketchAxisDimension*> drivers(axes.size(), nullptr);
    for (const auto& dimension : dimensions) {
        if (dimension.anchor >= axes.size() || dimension.driven >= axes.size() || dimension.anchor == dimension.driven)
            return reject("A dimension must reference two distinct existing axes.");
        if (dimension.midpoint_end && (*dimension.midpoint_end >= axes.size() ||
                *dimension.midpoint_end <= dimension.anchor || *dimension.midpoint_end == dimension.driven))
            return reject("A two-anchor dimension needs ordered, distinct anchors and a third driven axis.");
        if (dimension.anchor_fraction && (!dimension.midpoint_end || !std::isfinite(*dimension.anchor_fraction) ||
                *dimension.anchor_fraction <= 0.0 || *dimension.anchor_fraction >= 1.0 || *dimension.anchor_fraction == 0.5))
            return reject("A proportional dimension needs two anchors and a fraction between 0 and 1. Use the midpoint rule for 0.5.");
        if (!std::isfinite(dimension.offset) || (!dimension.midpoint_end && std::abs(dimension.offset) < minimum_spacing) ||
            std::abs(dimension.offset) > 2.0 * coordinate_limit)
            return reject("The signed dimension offset must be finite and within the sketch bounds.");
        if (drivers[dimension.driven] != nullptr)
            return reject("Axis " + std::to_string(dimension.driven + 1U) + " has more than one dimension driver.");
        drivers[dimension.driven] = &dimension;
    }

    enum class State : std::uint8_t { unseen, visiting, solved };
    std::vector<State> states(axes.size(), State::unseen);
    std::vector<double> resolved(axes.begin(), axes.end());
    std::size_t cycle_axis = 0U;
    const auto resolve = [&](auto&& self, std::size_t axis) -> bool {
        if (states[axis] == State::solved) return true;
        if (states[axis] == State::visiting) {
            cycle_axis = axis;
            return false;
        }
        states[axis] = State::visiting;
        if (const auto* driver = drivers[axis]) {
            if (!self(self, driver->anchor)) return false;
            double basis = resolved[driver->anchor];
            if (driver->midpoint_end) {
                if (!self(self, *driver->midpoint_end)) return false;
                const double second = resolved[*driver->midpoint_end];
                basis = driver->anchor_fraction ? std::lerp(basis, second, *driver->anchor_fraction)
                                                : std::midpoint(basis, second);
            }
            resolved[axis] = basis + driver->offset;
        }
        states[axis] = State::solved;
        return true;
    };
    for (std::size_t axis = 0U; axis < axes.size(); ++axis) {
        if (!resolve(resolve, axis))
            return reject("Axis " + std::to_string(cycle_axis + 1U) + " participates in a dimension cycle.");
    }
    for (std::size_t i = 0U; i < resolved.size(); ++i) {
        if (!bounded(resolved[i]) || (i > 0U && resolved[i] - resolved[i - 1U] < minimum_spacing))
            return reject("Solved axis " + std::to_string(i + 1U) + " is out of bounds, reversed or too close to its neighbour.");
    }
    return Result::success(std::move(resolved));
}

core::Result<std::vector<core::Vec2d>> solve_dimensioned_sketch(const DimensionedSketch& sketch) {
    using Result = core::Result<std::vector<core::Vec2d>>;
    const auto reject = [](std::string message) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, std::move(message)));
    };
    constexpr std::size_t max_corners = 256U;
    const auto x = solve_sketch_axes(sketch.x_axes, sketch.x_dimensions);
    if (!x) return Result::failure(x.error().with_context("X sketch axes"));
    const auto y = solve_sketch_axes(sketch.y_axes, sketch.y_dimensions);
    if (!y) return Result::failure(y.error().with_context("Y sketch axes"));
    const auto& corners = sketch.corners;
    if (corners.size() < 4U || corners.size() > max_corners) {
        return reject("Sketch outlines require 4 to 256 corners.");
    }
    const auto next = [&](std::size_t index) { return (index + 1U) % corners.size(); };
    std::vector<core::Vec2d> points;
    points.reserve(corners.size());
    std::set<std::pair<std::size_t, std::size_t>> seen;
    std::size_t first_on_floor = 0U;
    for (std::size_t i = 0U; i < corners.size(); ++i) {
        const auto corner = corners[i];
        if (corner.x_axis >= sketch.x_axes.size() || corner.y_axis >= sketch.y_axes.size()) {
            return reject("Sketch corner " + std::to_string(i + 1U) + " references a missing axis.");
        }
        if (!seen.emplace(corner.x_axis, corner.y_axis).second) {
            return reject("Sketch outline repeats corner " + std::to_string(i + 1U) + ".");
        }
        const auto following = corners[next(i)];
        if (corner.x_axis != following.x_axis && corner.y_axis != following.y_axis) {
            return reject("Sketch edge " + std::to_string(i + 1U) + " must follow a single axis.");
        }
        const auto prior = corners[(i + corners.size() - 1U) % corners.size()];
        if ((prior.x_axis == corner.x_axis && following.x_axis == corner.x_axis) ||
            (prior.y_axis == corner.y_axis && following.y_axis == corner.y_axis)) {
            return reject("Sketch corner " + std::to_string(i + 1U) + " must join perpendicular edges.");
        }
        const auto floor = corners[first_on_floor];
        if (std::pair{corner.y_axis, corner.x_axis} < std::pair{floor.y_axis, floor.x_axis}) first_on_floor = i;
        points.push_back({x.value()[corner.x_axis], y.value()[corner.y_axis]});
    }

    // On ordered axis indices, intersecting closed intervals on both axes
    // characterize all contacts between orthogonal segments, including T joins.
    const auto overlaps = [](std::size_t a, std::size_t b, std::size_t c, std::size_t d) {
        return std::max(std::min(a, b), std::min(c, d)) <= std::min(std::max(a, b), std::max(c, d));
    };
    for (std::size_t i = 0U; i < corners.size(); ++i) {
        const auto a = corners[i], b = corners[next(i)];
        for (std::size_t j = i + 2U; j < corners.size(); ++j) {
            if (next(j) == i) continue;
            const auto c = corners[j], d = corners[next(j)];
            if (overlaps(a.x_axis, b.x_axis, c.x_axis, d.x_axis) &&
                overlaps(a.y_axis, b.y_axis, c.y_axis, d.y_axis)) {
                return reject("Sketch edges " + std::to_string(i + 1U) + " and " +
                    std::to_string(j + 1U) + " intersect.");
            }
        }
    }
    // The leftmost corner on the lowest axis is convex. A CCW outline
    // leaves it to the right, independent of the coordinate magnitude.
    if (corners[next(first_on_floor)].x_axis == corners[first_on_floor].x_axis) {
        std::reverse(points.begin() + 1, points.end());
    }
    return Result::success(std::move(points));
}

core::Result<double> solve_sketch_pad_axis_coordinate(double fixed,
    const std::optional<SketchPadAxisAnchor>& anchor, std::span<const double> solved_axes) {
    using Result = core::Result<double>;
    double value = fixed;
    if (anchor) {
        if (fixed != 0.0 || std::signbit(fixed) || anchor->axis >= solved_axes.size() || !std::isfinite(anchor->offset) ||
            std::abs(anchor->offset) > 1.0e4) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument,
                "Sketch anchor requires a current axis, a bounded offset and an unused fixed coordinate."));
        }
        value = solved_axes[anchor->axis] + anchor->offset;
    }
    if (!std::isfinite(value) || std::abs(value) > 1.0e4) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "Sketch coordinate must be finite and bounded."));
    }
    return Result::success(value);
}

core::Result<double> solve_sketch_pad_size(double fixed,
    const std::optional<SketchPadAxisSpan>& span, std::span<const double> solved_axes) {
    using Result = core::Result<double>;
    double value = fixed;
    if (span) {
        if (fixed != 0.0 || std::signbit(fixed) || span->first >= span->second || span->second >= solved_axes.size() ||
            !std::isfinite(span->offset) || std::abs(span->offset) > 1.0e4) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument,
                "Driven cut size requires two ordered sketch axes, a bounded offset and an unused fixed size."));
        }
        value = (solved_axes[span->second] - solved_axes[span->first]) + span->offset;
    }
    if (!std::isfinite(value) || value < kSketchCutClearance || value > 1.0e4) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "Cut size must be 0.0001 to 10000 m."));
    }
    return Result::success(value);
}

core::Result<double> solve_sketch_pad_pocket_depth(const SketchPadPocket& pocket, double pad_depth) {
    using Result = core::Result<double>;
    if (pocket.entry != SketchPadPocketEntry::positive_z && pocket.entry != SketchPadPocketEntry::negative_z) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "Select a valid pocket entry face."));
    }
    if (!std::isfinite(pad_depth) || pad_depth > 1.0e4 || pad_depth < kSketchCutClearance)
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "Pad depth must be 0.0001 to 10000 m."));
    if (pocket.floor_thickness && (pocket.depth != 0.0 || std::signbit(pocket.depth)))
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "A driven floor requires an unused fixed depth."));
    const double thickness = pocket.floor_thickness.value_or(pad_depth - pocket.depth);
    const double depth = pocket.floor_thickness ? pad_depth - thickness : pocket.depth;
    if (!std::isfinite(depth) || depth < kSketchCutClearance || thickness < kSketchCutClearance)
        return Result::failure(Diagnostic(ErrorCode::invalid_argument,
            "Pocket depth and remaining stock at the floor both need at least 0.0001 m."));
    return Result::success(depth);
}

namespace {

struct SketchPadCutBounds : CutFootprint {
    double cutter_min_z{0.0};
    double cutter_max_z{0.0};
    std::uint32_t sides = 0U;
};

core::Result<std::vector<SketchPadCutBounds>> sketch_cut_bounds(
    const DimensionedSketch& sketch, std::span<const core::Vec2d> outline, double depth, std::span<const SketchPadCut> cuts) {
    using Result = core::Result<std::vector<SketchPadCutBounds>>;
    if (!std::isfinite(depth) || depth < 1.0e-4 || depth > 1.0e4) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "Pad depth must be 0.0001 to 10000 m."));
    }
    if (cuts.size() > kMaxSketchPadCuts) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, "A sketch pad supports up to eight cuts."));
    }
    const bool references_axes = std::any_of(cuts.begin(), cuts.end(), [](const auto& cut) {
        if (const auto* pocket = std::get_if<SketchPadPocket>(&cut)) {
            return pocket->anchors.x || pocket->anchors.y || pocket->width_span || pocket->height_span;
        }
        if (const auto* hole = std::get_if<SketchPadThroughHole>(&cut)) {
            return hole->anchors.x || hole->anchors.y || hole->diameter_x_span;
        }
        const auto& slot = std::get<SketchPadThroughSlot>(cut);
        return slot.anchors.x || slot.anchors.y || slot.width_span || slot.height_span;
    });
    std::vector<double> xs, ys;
    if (references_axes) {
        auto x = solve_sketch_axes(sketch.x_axes, sketch.x_dimensions);
        if (!x) return Result::failure(x.error());
        auto y = solve_sketch_axes(sketch.y_axes, sketch.y_dimensions);
        if (!y) return Result::failure(y.error());
        xs = std::move(x).value();
        ys = std::move(y).value();
    }
    std::vector<SketchPadCutBounds> result;
    result.reserve(cuts.size());
    const double cutter_top = depth * 0.5 + std::max(kSketchCutClearance, depth * 0.05);
    for (std::size_t index = 0U; index < cuts.size(); ++index) {
        const auto reject = [index](std::string reason) {
            return Result::failure(Diagnostic(ErrorCode::invalid_argument,
                "Pad cut " + std::to_string(index + 1U) + ": " + std::move(reason)));
        };
        const auto x = std::visit([&](const auto& cut) {
            return solve_sketch_pad_axis_coordinate(cut.center.x, cut.anchors.x, xs);
        }, cuts[index]);
        if (!x) return reject(x.error().message);
        const auto y = std::visit([&](const auto& cut) {
            return solve_sketch_pad_axis_coordinate(cut.center.y, cut.anchors.y, ys);
        }, cuts[index]);
        if (!y) return reject(y.error().message);
        const core::Vec2d center{x.value(), y.value()};
        core::Vec2d size;
        double cutter_min_z = -cutter_top;
        double cutter_max_z = cutter_top;
        double diameter = 0.0;
        std::uint32_t sides = 0U;
        if (const auto* pocket = std::get_if<SketchPadPocket>(&cuts[index])) {
            const auto width = solve_sketch_pad_size(pocket->width, pocket->width_span, xs);
            if (!width) return reject(width.error().message);
            if (pocket->shape == SketchPadPocketShape::circle) {
                if (pocket->height != 0.0 || pocket->height_span)
                    return reject("round pockets use one diameter.");
                diameter = width.value();
                size = {diameter, diameter};
                sides = pocket->sides;
                if (sides < kMinSketchPadBoreSides || sides > kMaxSketchPadBoreSides)
                    return reject("round pocket resolution must be 12 to 96 sides.");
            } else {
                if (pocket->shape != SketchPadPocketShape::rectangle || pocket->sides != kDefaultSketchPadBoreSides)
                    return reject("rectangular pockets do not use a round cutter resolution.");
                const auto height = solve_sketch_pad_size(pocket->height, pocket->height_span, ys);
                if (!height) return reject(height.error().message);
                size = {width.value(), height.value()};
            }
            const auto pocket_depth = solve_sketch_pad_pocket_depth(*pocket, depth);
            if (!pocket_depth) return reject(pocket_depth.error().message);
            const double floor_from_top = pocket->floor_thickness ? *pocket->floor_thickness - depth * 0.5
                                                                  : depth * 0.5 - pocket_depth.value();
            if (pocket->entry == SketchPadPocketEntry::negative_z) cutter_max_z = -floor_from_top;
            else cutter_min_z = floor_from_top;
        } else if (const auto* hole = std::get_if<SketchPadThroughHole>(&cuts[index])) {
            if (hole->sides < kMinSketchPadBoreSides || hole->sides > kMaxSketchPadBoreSides)
                return reject("bore resolution must be 12 to 96 sides.");
            const auto solved = solve_sketch_pad_size(hole->diameter, hole->diameter_x_span, xs);
            if (!solved) return reject(solved.error().message);
            diameter = solved.value();
            size = {diameter, diameter};
            sides = hole->sides;
        } else {
            const auto& slot = std::get<SketchPadThroughSlot>(cuts[index]);
            const auto width = solve_sketch_pad_size(slot.width, slot.width_span, xs);
            if (!width) return reject(width.error().message);
            const auto height = solve_sketch_pad_size(slot.height, slot.height_span, ys);
            if (!height) return reject(height.error().message);
            size = {width.value(), height.value()};
        }
        const SketchPadCutBounds bounds{
            {center - size * 0.5, center + size * 0.5, diameter}, cutter_min_z, cutter_max_z, sides};
        bool inside = false;
        for (std::size_t i = 0U; i < outline.size(); ++i) {
            const auto a = outline[i], b = outline[(i + 1U) % outline.size()];
            const CutFootprint side{{std::min(a.x, b.x), std::min(a.y, b.y)},
                {std::max(a.x, b.x), std::max(a.y, b.y)}};
            if (footprints_overlap(bounds, side, kSketchCutClearance))
                return reject("footprint reaches the outline or its minimum clearance.");
            if ((a.y > center.y) != (b.y > center.y) && a.x > center.x) inside = !inside;
        }
        if (!inside) return reject("footprint lies outside the solved sketch.");
        if (std::any_of(result.begin(), result.end(), [&](const auto& prior) {
                return footprints_overlap(prior, bounds, kSketchCutClearance) &&
                    prior.cutter_min_z <= bounds.cutter_max_z + kSketchCutClearance &&
                    bounds.cutter_min_z <= prior.cutter_max_z + kSketchCutClearance;
            })) {
            return reject("cutter overlaps an earlier cut or its minimum clearance.");
        }
        result.push_back(bounds);
    }
    return Result::success(std::move(result));
}

} // namespace

core::Result<void> validate_sketch_pad_cuts(
    const DimensionedSketch& sketch, double depth, std::span<const SketchPadCut> cuts) {
    const auto solved = solve_dimensioned_sketch(sketch);
    if (!solved) return core::Result<void>::failure(solved.error());
    const auto bounds = sketch_cut_bounds(sketch, solved.value(), depth, cuts);
    if (!bounds) return core::Result<void>::failure(bounds.error());
    return core::Result<void>::success();
}

core::Result<EditableMesh> make_sketch_pad(
    const DimensionedSketch& sketch, double depth, bool generate_uv, std::span<const SketchPadCut> cuts) {
    using Result = core::Result<EditableMesh>;
    const auto solved = solve_dimensioned_sketch(sketch);
    if (!solved) return Result::failure(solved.error());
    const auto bounds = sketch_cut_bounds(sketch, solved.value(), depth, cuts);
    if (!bounds) return Result::failure(bounds.error());
    std::vector<std::size_t> cap;
    cap.reserve(solved.value().size());
    for (std::size_t i = 0U; i < solved.value().size(); ++i) cap.push_back(i);
    auto pad = profile_solid(solved.value(), {std::move(cap)}, depth, false, generate_uv);
    if (!pad) return pad;
    for (std::size_t i = 0U; i < cuts.size(); ++i) {
        const auto& cut = bounds.value()[i];
        const double cutter_depth = cut.cutter_max_z - cut.cutter_min_z;
        Result cutter = [&] {
            if (cut.sides == 0U) {
                const auto size = cut.maximum - cut.minimum;
                return make_box({size.x, size.y, cutter_depth});
            }
            return profile_cutter(round_profile(cut.diameter * 0.5, cut.sides), cutter_depth);
        }();
        if (!cutter) return Result::failure(cutter.error().with_context("sketch pad cutter"));
        const auto center = (cut.minimum + cut.maximum) * 0.5;
        MeshSubtractOptions options;
        options.cutter_world.translation = {center.x, center.y, (cut.cutter_max_z + cut.cutter_min_z) * 0.5};
        auto difference = subtract_mesh(pad.value(), cutter.value(), options);
        if (!difference) {
            return Result::failure(difference.error().with_context("sketch pad cut " + std::to_string(i + 1U)));
        }
        pad = std::move(difference);
    }
    return pad;
}

namespace {

struct RadialSketch {
    std::vector<core::Vec2d> points;
    bool starts_on_negative_x;
    double axis_x;
};

core::Result<RadialSketch> radial_sketch(
    const DimensionedSketch& sketch, const SketchRevolveOptions& options) {
    using Result = core::Result<RadialSketch>;
    const auto reject = [](std::string message) {
        return Result::failure(Diagnostic(ErrorCode::invalid_argument, std::move(message)));
    };
    if (!std::isfinite(options.sweep_degrees) || options.sweep_degrees < 1.0 ||
        options.sweep_degrees > 360.0 || options.segments < 8U || options.segments > 128U) {
        return reject("Revolve needs a bounded axis, a sweep of 1 to 360 degrees, and 8 to 128 segments.");
    }
    auto solved = solve_dimensioned_sketch(sketch);
    if (!solved) return Result::failure(solved.error());
    std::vector<double> axes;
    if (options.x_anchor) {
        auto x = solve_sketch_axes(sketch.x_axes, sketch.x_dimensions);
        if (!x) return Result::failure(x.error());
        axes = std::move(x).value();
    }
    const auto axis = solve_sketch_pad_axis_coordinate(options.axis_x, options.x_anchor, axes);
    if (!axis) return Result::failure(axis.error().with_context("revolve axis"));
    const double axis_x = axis.value();
    auto& points = solved.value();
    const auto [low, high] = std::minmax_element(points.begin(), points.end(),
        [](core::Vec2d a, core::Vec2d b) { return a.x < b.x; });
    if (low->x < axis_x && high->x > axis_x) {
        return reject("The revolve axis crosses the solved sketch.");
    }
    const bool reflect = high->x <= axis_x;
    double smallest_angle = options.sweep_degrees / static_cast<double>(options.segments);
    if (options.sweep_degrees != 360.0) smallest_angle = std::min(smallest_angle, 360.0 - options.sweep_degrees);
    const double chord_factor = 2.0 * std::sin(smallest_angle * std::numbers::pi / 360.0);
    for (auto& point : points) {
        point.x = reflect ? axis_x - point.x : point.x - axis_x;
        if (point.x != 0.0 && point.x * chord_factor < 1.0e-6) {
            return reject("A profile edge is too close to the axis for this sweep resolution.");
        }
    }
    if (reflect) std::reverse(points.begin() + 1, points.end());
    return Result::success({std::move(points), reflect, axis_x});
}

} // namespace

core::Result<void> validate_sketch_revolve(
    const DimensionedSketch& sketch, const SketchRevolveOptions& options) {
    const auto profile = radial_sketch(sketch, options);
    return profile ? core::Result<void>::success() : core::Result<void>::failure(profile.error());
}

core::Result<EditableMesh> make_sketch_revolve(
    const DimensionedSketch& sketch, const SketchRevolveOptions& options, bool generate_uv) {
    using Result = core::Result<EditableMesh>;
    const auto solved = radial_sketch(sketch, options);
    if (!solved) return Result::failure(solved.error());
    const auto& profile = solved.value().points;
    const double side = solved.value().starts_on_negative_x ? -1.0 : 1.0;
    const double axis_x = solved.value().axis_x;
    const double sweep = options.sweep_degrees * std::numbers::pi / 180.0;
    const std::size_t segments = options.segments;
    const bool full = options.sweep_degrees == 360.0;
    const std::size_t stations = segments + (full ? 0U : 1U);
    const auto next_corner = [&](std::size_t i) { return (i + 1U) % profile.size(); };
    std::vector<Vertex> vertices;
    vertices.reserve(stations * profile.size());
    std::vector<VertexId> grid(stations * profile.size());
    const auto corner = [&](std::size_t station, std::size_t index) -> VertexId& {
        return grid[station * profile.size() + index];
    };
    for (std::size_t j = 0U; j < stations; ++j) {
        const double angle = sweep * static_cast<double>(j) / static_cast<double>(segments);
        for (std::size_t i = 0U; i < profile.size(); ++i) {
            const auto p = profile[i];
            if (j != 0U && p.x == 0.0) {
                corner(j, i) = corner(0U, i);
                continue;
            }
            const VertexId id{static_cast<std::uint64_t>(vertices.size() + 1U)};
            vertices.push_back({id, {axis_x + side * p.x * std::cos(angle), p.y, side * p.x * std::sin(angle)}});
            corner(j, i) = id;
        }
    }
    std::vector<double> arc{0.0};
    arc.reserve(profile.size() + 1U);
    core::Vec2d minimum = profile.front(), maximum = minimum;
    for (std::size_t i = 0U; i < profile.size(); ++i) {
        const auto p = profile[i];
        const auto next = profile[next_corner(i)];
        arc.push_back(arc.back() + std::hypot(next.x - p.x, next.y - p.y));
        minimum = {std::min(minimum.x, p.x), std::min(minimum.y, p.y)};
        maximum = {std::max(maximum.x, p.x), std::max(maximum.y, p.y)};
    }
    std::vector<Face> faces;
    std::vector<attributes::AttributeValue> uvs;
    faces.reserve(segments * profile.size() + (full ? 0U : 2U));
    constexpr double padding = 0.015;
    const auto add_corner = [&](Face& face, VertexId id, double u, double v) {
        face.vertices.push_back(id);
        if (generate_uv) uvs.emplace_back(core::Vec2d{u, v});
    };
    for (std::size_t j = 0U; j < segments; ++j) {
        const std::size_t next_station = (j + 1U) % stations;
        const double u0 = padding + 0.97 * static_cast<double>(j) / static_cast<double>(segments);
        const double u1 = padding + 0.97 * static_cast<double>(j + 1U) / static_cast<double>(segments);
        const double u_mid = (u0 + u1) * 0.5;
        const double chart_height = full ? 0.97 : 0.47;
        for (std::size_t i = 0U; i < profile.size(); ++i) {
            const auto n = next_corner(i);
            const bool axis_a = profile[i].x == 0.0, axis_b = profile[n].x == 0.0;
            if (axis_a && axis_b) continue;
            const double v0 = padding + chart_height * arc[i] / arc.back();
            const double v1 = padding + chart_height * arc[i + 1U] / arc.back();
            Face face{FaceId{static_cast<std::uint64_t>(faces.size() + 1U)}, {}};
            add_corner(face, corner(j, i), axis_a ? u_mid : u0, v0);
            add_corner(face, corner(j, n), axis_b ? u_mid : u0, v1);
            if (!axis_b) add_corner(face, corner(next_station, n), u1, v1);
            if (!axis_a) add_corner(face, corner(next_station, i), u1, v0);
            faces.push_back(std::move(face));
        }
    }
    if (!full) {
        for (const bool start : {true, false}) {
            Face cap{FaceId{static_cast<std::uint64_t>(faces.size() + 1U)}, {}};
            for (std::size_t i = 0U; i < profile.size(); ++i) {
                const std::size_t p = start ? profile.size() - 1U - i : i;
                const double u = (profile[p].x - minimum.x) / (maximum.x - minimum.x);
                const double v = (profile[p].y - minimum.y) / (maximum.y - minimum.y);
                add_corner(cap, corner(start ? 0U : segments, p),
                    (start ? padding : 0.5 + padding) + (start ? 1.0 - u : u) * 0.47, 0.5 + padding + v * 0.47);
            }
            faces.push_back(std::move(cap));
        }
    }
    return finish_closed_primitive(std::move(vertices), std::move(faces), std::move(uvs),
        "Revolve UV", "cartographer.revolve_uv");
}

core::Result<EditableMesh> mirror_mesh(const EditableMesh& source, MeshMirrorAxis axis, double plane) {
    using Result = core::Result<EditableMesh>;
    const auto refuse = [](ErrorCode code, std::string message) {
        return Result::failure(Diagnostic(code, std::move(message)));
    };
    if (!std::isfinite(plane) || !std::isfinite(2.0 * plane) ||
        (axis != MeshMirrorAxis::x && axis != MeshMirrorAxis::y && axis != MeshMirrorAxis::z)) {
        return refuse(ErrorCode::invalid_argument, "mirror plane must have a finite local coordinate and a supported axis");
    }
    if (source.face_count() == 0U || source.vertex_count() == 0U) {
        return refuse(ErrorCode::invalid_argument, "mirror requires an authored surface mesh");
    }
    if (auto valid = source.validate(); !valid) return Result::failure(valid.error());
    const auto reflect = [axis](core::Vec3d value, double twice_plane) {
        switch (axis) {
        case MeshMirrorAxis::x: value.x = twice_plane - value.x; break;
        case MeshMirrorAxis::y: value.y = twice_plane - value.y; break;
        case MeshMirrorAxis::z: value.z = twice_plane - value.z; break;
        }
        return value;
    };
    auto vertices = source.vertices_sorted();
    for (auto& vertex : vertices) {
        vertex.position = reflect(vertex.position, 2.0 * plane);
        if (!vertex.position.finite()) return refuse(ErrorCode::invalid_argument, "mirror coordinate overflowed");
    }
    auto faces = source.faces_sorted();
    for (auto& face : faces) std::reverse(face.vertices.begin() + 1, face.vertices.end());

    EditableMesh result;
    if (auto built = result.insert_bulk(std::move(vertices), std::move(faces)); !built) {
        return Result::failure(built.error().with_context("mirrored geometry"));
    }
    if (source.has_attribute_payload()) {
        using Domain = attributes::AttributeDomain;
        using Type = attributes::AttributeType;
        attributes::AttributeSet payload(source.attributes().domain_counts());
        const auto old_topology = source.topology();
        if (!old_topology) return Result::failure(old_topology.error());
        const auto new_topology = result.topology();
        if (!new_topology) return Result::failure(new_topology.error());

        const auto edge_key = [](const EdgeRecord& edge) {
            return std::pair{std::min(edge.first, edge.second), std::max(edge.first, edge.second)};
        };
        const auto corner_key = [](const CornerRecord& corner) { return std::pair{corner.face, corner.vertex}; };
        const auto remap = [](const auto& old_records, const auto& new_records, const auto& key) {
            using Key = decltype(key(old_records.front()));
            std::map<Key, std::size_t> positions;
            for (std::size_t i = 0; i < old_records.size(); ++i) positions.emplace(key(old_records[i]), i);
            std::vector<std::size_t> order;
            order.reserve(new_records.size());
            for (const auto& record : new_records) {
                const auto found = positions.find(key(record));
                if (found == positions.end()) return std::vector<std::size_t>{};
                order.push_back(found->second);
            }
            return order;
        };
        const auto edges = remap(old_topology.value().edges, new_topology.value().edges, edge_key);
        const auto corners = remap(old_topology.value().corners, new_topology.value().corners, corner_key);
        if (edges.size() != new_topology.value().edges.size() || corners.size() != new_topology.value().corners.size()) {
            return refuse(ErrorCode::validation_failed, "mirror could not match the source edge and corner identities");
        }
        for (const auto& [name, layer] : source.attributes().layers()) {
            const auto type = layer.descriptor.type;
            const auto domain = layer.descriptor.domain;
            const bool normals = name == "cartographer.normal0" && domain == Domain::corner && type == Type::vec3;
            const auto& uv_sets = source.uv_sets().descriptors();
            const bool uv = domain == Domain::corner && std::any_of(uv_sets.begin(), uv_sets.end(),
                [&](const auto& item) { return item.second.layer_id == name; });
            if ((!uv && type == Type::vec2) || (!normals && type == Type::vec3) ||
                type == Type::vec4 || type == Type::object_id ||
                (domain != Domain::object && domain != Domain::vertex && domain != Domain::edge &&
                 domain != Domain::face && domain != Domain::corner)) {
                return refuse(ErrorCode::unsupported, "mirror has no transfer rule for attribute " + name);
            }
            attributes::AttributeLayer transferred{layer.descriptor, {}};
            const auto append = [&](std::size_t i) {
                transferred.values.push_back(normals ? attributes::AttributeValue(reflect(
                    std::get<core::Vec3d>(layer.values[i]), 0.0)) : layer.values[i]);
            };
            const auto* order = domain == Domain::edge ? &edges : domain == Domain::corner ? &corners : nullptr;
            transferred.values.reserve(layer.values.size());
            for (std::size_t i = 0U; i < layer.values.size(); ++i) append(order ? (*order)[i] : i);
            if (auto added = payload.add_layer(std::move(transferred)); !added) return Result::failure(added.error());
        }
        if (auto attached = result.set_attribute_payload(std::move(payload), source.uv_sets()); !attached) {
            return Result::failure(attached.error());
        }
    }
    return Result::success(std::move(result));
}

} // namespace carto::geometry
