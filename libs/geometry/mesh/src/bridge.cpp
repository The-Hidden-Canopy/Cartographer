#include <carto/geometry/bridge.hpp>
#include <carto/attributes/uv.hpp>
#include <carto/geometry/surface_contacts.hpp>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace carto::geometry {
namespace {

using core::Vec3d;
using Result = core::Result<EditableMesh>;
using Domain = attributes::AttributeDomain;
using Type = attributes::AttributeType;
using EdgeKey = std::pair<VertexId, VertexId>;
constexpr std::string_view kRegion = "cartographer.material_slot";
constexpr std::string_view kConditionRegion = "condition.material_region";
constexpr double kEpsilon = 1e-8;

Result refuse(std::string reason) {
    return Result::failure(core::Diagnostic(core::ErrorCode::unsupported, std::move(reason)));
}

EdgeKey edge_key(VertexId a, VertexId b) {
    return std::minmax(a, b);
}

struct Loop {
    std::vector<VertexId> vertices;
    std::vector<Vec3d> points;
};

core::Result<Loop> oriented_loop(const EditableMesh& source,
    const std::map<HalfEdgeId, const HalfEdgeRecord*>& half_edges, EdgeId seed) {
    using LoopResult = core::Result<Loop>;
    const auto* edge = source.find_edge(seed);
    if (!edge || edge->second_half_edge) {
        return LoopResult::failure({core::ErrorCode::unsupported, "bridge requires a boundary edge as each seed"});
    }
    Loop loop;
    std::set<VertexId> visited;
    const auto* start = half_edges.at(edge->first_half_edge);
    const auto* current = start;
    auto remaining = half_edges.size();
    do {
        if (loop.vertices.size() == BoundaryBridgeOptions::max_loop_edges ||
            !visited.insert(current->origin).second) {
            return LoopResult::failure({core::ErrorCode::unsupported, "bridge boundary has an inconsistent vertex fan"});
        }
        const auto* vertex = source.find_vertex(current->origin);
        if (vertex == nullptr) return LoopResult::failure({core::ErrorCode::invalid_state, "bridge boundary lost a vertex"});
        loop.vertices.push_back(current->origin);
        loop.points.push_back(vertex->position);
        const auto destination = current->destination;
        current = half_edges.at(current->next);
        while (current->twin) {
            if (remaining == 0U) {
                return LoopResult::failure({core::ErrorCode::unsupported, "bridge vertex fan did not reach a boundary"});
            }
            --remaining;
            current = half_edges.at(half_edges.at(*current->twin)->next);
        }
        if (current->origin != destination) {
            return LoopResult::failure({core::ErrorCode::invalid_state, "bridge boundary lost vertex continuity"});
        }
    } while (current != start);
    if (loop.vertices.size() < 3U) {
        return LoopResult::failure({core::ErrorCode::unsupported, "bridge requires at least three edges on each loop"});
    }
    return LoopResult::success(std::move(loop));
}

std::size_t partner(std::size_t offset, std::size_t index, std::size_t count) {
    return (count + offset - index % count) % count;
}

bool crosses(Vec3d a, Vec3d b, Vec3d c, Vec3d d) {
    const auto u = b - a;
    const auto v = d - c;
    const auto w = a - c;
    const double uu = dot(u, u), vv = dot(v, v), uv = dot(u, v);
    const auto near = [](Vec3d p, Vec3d first, Vec3d last) {
        const auto delta = last - first;
        const auto offset = p - first;
        const auto t = std::clamp(dot(delta, offset) / delta.length_squared(), 0.0, 1.0);
        return (offset - delta * t).length_squared() <= kEpsilon * kEpsilon;
    };
    if (near(a, c, d) || near(b, c, d) || near(c, a, b) || near(d, a, b)) return true;
    const double determinant = uu * vv - uv * uv;
    if (determinant <= kEpsilon * kEpsilon * uu * vv) return false;
    const double uw = dot(u, w), vw = dot(v, w);
    const double s = (uv * vw - vv * uw) / determinant;
    const double t = (uu * vw - uv * uw) / determinant;
    return s > 0.0 && s < 1.0 && t > 0.0 && t < 1.0 &&
        (w + u * s - v * t).length_squared() <= kEpsilon * kEpsilon;
}

struct BridgePanel {
    std::array<VertexId, 4U> vertices{};
    std::array<core::Vec2d, 4U> uv{};
    Vec3d normal;
    std::size_t count = 0U;
};

struct Belt {
    std::vector<BridgePanel> panels;
    EdgeKey closure;
};

[[nodiscard]] std::optional<core::Vec2d> match_strip_aspect(const Loop& a, const Loop& b, Belt& belt) {
    const auto perimeter = [](const Loop& loop) {
        double total = 0.0;
        for (std::size_t i = 0U; i < loop.points.size(); ++i)
            total += (loop.points[(i + 1U) % loop.points.size()] - loop.points[i]).length();
        return total;
    };
    const double width = 0.5 * (perimeter(a) + perimeter(b));
    std::map<VertexId, Vec3d> points;
    for (const auto* loop : {&a, &b}) {
        for (std::size_t i = 0U; i < loop->vertices.size(); ++i)
            points.emplace(loop->vertices[i], loop->points[i]);
    }
    std::set<EdgeKey> rails;
    double rail_length = 0.0;
    for (const auto& panel : belt.panels) {
        for (std::size_t i = 0U; i < panel.count; ++i) {
            const auto next = (i + 1U) % panel.count;
            if (panel.uv[i].y == panel.uv[next].y) continue;
            const auto edge = edge_key(panel.vertices[i], panel.vertices[next]);
            if (rails.insert(edge).second) rail_length += (points.at(edge.first) - points.at(edge.second)).length();
        }
    }
    if (rails.empty()) return std::nullopt;
    const double height = rail_length / static_cast<double>(rails.size());
    const double span = std::max(width, height);
    if (!std::isfinite(span) || span <= 0.0) return std::nullopt;
    const core::Vec2d extent{width / span, height / span};
    if (!extent.finite() || extent.x <= 0.0 || extent.y <= 0.0) return std::nullopt;
    for (auto& panel : belt.panels) {
        for (std::size_t i = 0U; i < panel.count; ++i) {
            panel.uv[i].x *= extent.x;
            panel.uv[i].y *= extent.y;
        }
    }
    return extent;
}

[[nodiscard]] bool valid_strip_uv(const Belt& belt) {
    for (const auto& panel : belt.panels) {
        // Either quad diagonal yields a triangle with one horizontal rim
        // edge. Check the realized UVs after any translation or scaling.
        for (std::size_t i = 0U; i < panel.count; ++i) {
            const auto& first = panel.uv[i];
            const auto& second = panel.uv[(i + 1U) % panel.count];
            if (first.y != second.y) continue;
            const auto& opposite = panel.uv[(i + 2U) % panel.count];
            const double twice_area = std::abs((first.x - second.x) * (first.y - opposite.y));
            if (!std::isfinite(twice_area) || twice_area <= attributes::kDegenerateUvTwiceArea) return false;
        }
    }
    return true;
}

[[nodiscard]] core::Result<std::uint32_t> find_bridge_strip_tile(
    const EditableMesh& source, const TopologySnapshot& topology) {
    using TileResult = core::Result<std::uint32_t>;
    const auto& sets = source.uv_sets().descriptors();
    if (sets.empty() || topology.corners.size() > 1'000'000U / sets.size()) {
        return TileResult::failure({core::ErrorCode::unsupported, "bridge UV tile scan exceeds its corner work bound"});
    }
    constexpr std::uint32_t side = 10U;
    std::bitset<side * side> occupied;
    struct Box { core::Vec2d min, max; };
    const auto tile_bound = [](double value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.0, static_cast<double>(side)));
    };
    for (const auto& entry : sets) {
        const auto* uv = source.attributes().find(entry.second.layer_id);
        if (!uv || uv->descriptor.domain != Domain::corner || uv->descriptor.type != Type::vec2 ||
            uv->values.size() != topology.corners.size()) {
            return TileResult::failure({core::ErrorCode::invalid_state, "bridge UV tile scan lost a registered set"});
        }
        std::map<FaceId, Box> faces;
        for (std::size_t i = 0U; i < topology.corners.size(); ++i) {
            const auto* point = std::get_if<core::Vec2d>(&uv->values[i]);
            if (!point || !point->finite()) {
                return TileResult::failure({core::ErrorCode::validation_failed, "bridge UV tile scan found invalid coordinates"});
            }
            auto& box = faces.try_emplace(topology.corners[i].face, Box{*point, *point}).first->second;
            box.min = {std::min(box.min.x, point->x), std::min(box.min.y, point->y)};
            box.max = {std::max(box.max.x, point->x), std::max(box.max.y, point->y)};
        }
        for (const auto& face_entry : faces) {
            const auto& box = face_entry.second;
            const auto first_u = tile_bound(std::floor(box.min.x));
            const auto last_u = tile_bound(std::ceil(box.max.x));
            const auto first_v = tile_bound(std::floor(box.min.y));
            const auto last_v = tile_bound(std::ceil(box.max.y));
            const auto row_mask = ((std::uint32_t{1U} << last_u) - 1U) ^ ((std::uint32_t{1U} << first_u) - 1U);
            for (auto v = first_v; v < last_v; ++v)
                occupied |= std::bitset<side * side>{row_mask} << (v * side);
            if (occupied.all()) break;
        }
        if (occupied.all()) break;
    }
    for (std::uint32_t tile = 0U; tile < occupied.size(); ++tile)
        if (!occupied[tile]) return TileResult::success(tile);
    return TileResult::failure({core::ErrorCode::unsupported, "no empty standard UDIM tile is shared by all source UV sets"});
}

std::optional<Belt> make_belt(const Loop& a, const Loop& b, std::size_t offset) {
    Belt belt;
    belt.closure = edge_key(a.vertices.front(), b.vertices[offset]);
    std::vector<double> u{0.0};
    const auto count = a.vertices.size();
    for (std::size_t i = 0; i < count; ++i) {
        const auto j = (i + 1U) % count;
        const auto k = partner(offset, i, count);
        const auto l = partner(offset, j, count);
        const auto& p = a.points[j];
        const auto& q = a.points[i];
        const auto& r = b.points[k];
        const auto& s = b.points[l];
        const auto n0 = cross(q - p, r - p).normalized(kEpsilon * kEpsilon);
        const auto n1 = cross(r - p, s - p).normalized(kEpsilon * kEpsilon);
        if (!n0.finite() || !n1.finite() || dot(n0, n1) <= kEpsilon ||
            (q - r).length_squared() <= kEpsilon * kEpsilon) return std::nullopt;
        belt.panels.push_back({{a.vertices[j], a.vertices[i], b.vertices[k], b.vertices[l]}, {},
            (n0 + n1).normalized(), 4U});
        u.push_back(u.back() + ((p - q).length() + (r - s).length()) * 0.5);
    }
    const double perimeter = u.back();
    if (!std::isfinite(perimeter) || perimeter <= kEpsilon) return std::nullopt;
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1U; j < count; ++j) {
            if (crosses(a.points[i], b.points[partner(offset, i, count)], a.points[j], b.points[partner(offset, j, count)])) {
                return std::nullopt;
            }
        }
    }
    for (std::size_t i = 0U; i < count; ++i) {
        const double first = u[i] / perimeter;
        const double last = u[i + 1U] / perimeter;
        belt.panels[i].uv = {{{last, 0}, {first, 0}, {first, 1}, {last, 1}}};
    }
    return belt;
}

// Walk both boundary rings monotonically. Advancing both sides makes a
// quad. Advancing only one side consumes its rim edge with a triangle.
std::optional<Belt> make_unequal_belt(const Loop& a, const Loop& b, std::size_t offset) {
    const auto n = a.vertices.size();
    const auto m = b.vertices.size();
    const auto at_a = [&](std::size_t i) { return i % n; };
    const auto at_b = [&](std::size_t j) { return partner(offset, j, m); };
    const auto arc_lengths = [](const Loop& loop, auto index) {
        std::vector<double> u{0.0};
        for (std::size_t i = 0U; i < loop.points.size(); ++i) {
            u.push_back(u.back() + (loop.points[index(i + 1U)] - loop.points[index(i)]).length());
        }
        if (!std::isfinite(u.back()) || u.back() <= kEpsilon) return std::vector<double>{};
        const auto perimeter = u.back();
        for (auto& value : u) value /= perimeter;
        return u;
    };
    const auto ua = arc_lengths(a, at_a);
    const auto ub = arc_lengths(b, at_b);
    if (ua.empty() || ub.empty()) return std::nullopt;

    constexpr unsigned step_a = 1U, step_b = 2U, step_both = step_a | step_b;
    const auto panel_for = [&](std::size_t i, std::size_t j, unsigned step) -> std::optional<BridgePanel> {
        const auto ai = at_a(i), bj = at_b(j);
        const auto next_a = at_a(i + 1U), next_b = at_b(j + 1U);
        const auto pa = a.points[ai], pb = b.points[bj];
        const auto qa = a.points[next_a], qb = b.points[next_b];
        if (step == step_both) {
            const auto n0 = cross(pa - qa, pb - qa).normalized(kEpsilon * kEpsilon);
            const auto n1 = cross(pb - qa, qb - qa).normalized(kEpsilon * kEpsilon);
            if (!n0.finite() || !n1.finite() || dot(n0, n1) <= kEpsilon) return std::nullopt;
            return BridgePanel{{a.vertices[next_a], a.vertices[ai], b.vertices[bj], b.vertices[next_b]},
                {{{ua[i + 1U], 0}, {ua[i], 0}, {ub[j], 1}, {ub[j + 1U], 1}}},
                (n0 + n1).normalized(), 4U};
        }
        if (step == step_a) {
            const auto normal = cross(pa - qa, pb - qa).normalized(kEpsilon * kEpsilon);
            if (!normal.finite()) return std::nullopt;
            return BridgePanel{{a.vertices[next_a], a.vertices[ai], b.vertices[bj], {}},
                {{{ua[i + 1U], 0}, {ua[i], 0}, {ub[j], 1}, {}}}, normal, 3U};
        }
        const auto normal = cross(pb - pa, qb - pa).normalized(kEpsilon * kEpsilon);
        if (!normal.finite()) return std::nullopt;
        return BridgePanel{{a.vertices[ai], b.vertices[bj], b.vertices[next_b], {}},
            {{{ua[i], 0}, {ub[j], 1}, {ub[j + 1U], 1}, {}}}, normal, 3U};
    };
    struct Cell {
        double cost = std::numeric_limits<double>::infinity();
        unsigned previous_step = 0U;
    };
    std::vector<Cell> cells((n + 1U) * (m + 1U));
    const auto cell = [&](std::size_t i, std::size_t j) -> Cell& { return cells[i * (m + 1U) + j]; };
    const auto rail_length2 = [&](std::size_t i, std::size_t j) {
        return (a.points[at_a(i)] - b.points[at_b(j)]).length_squared();
    };
    if (rail_length2(0, 0) <= kEpsilon * kEpsilon) return std::nullopt;
    cell(0, 0).cost = 0.0;
    for (std::size_t i = 0U; i <= n; ++i) {
        for (std::size_t j = 0U; j <= m; ++j) {
            if (!std::isfinite(cell(i, j).cost)) continue;
            for (const auto step : {step_both, step_a, step_b}) {
                const auto next_i = i + ((step & step_a) != 0U);
                const auto next_j = j + ((step & step_b) != 0U);
                if (next_i > n || next_j > m || (next_i == n && next_j == 0U) || (next_i == 0U && next_j == m)) {
                    continue;
                }
                const auto rail = rail_length2(next_i, next_j);
                if (rail <= kEpsilon * kEpsilon || !panel_for(i, j, step)) continue;
                const auto cost = cell(i, j).cost + rail + 0.05 * std::abs(ua[next_i] - ub[next_j]) +
                    (step == step_both ? 0.0 : 0.02);
                auto& next = cell(next_i, next_j);
                if (cost < next.cost) next = {cost, step};
            }
        }
    }
    if (!std::isfinite(cell(n, m).cost)) return std::nullopt;
    Belt result;
    result.closure = edge_key(a.vertices.front(), b.vertices[offset]);
    std::set<EdgeKey> used;
    // Every connector may occur once, except for the deliberate closure at
    // the endpoint which is omitted from this walk.
    auto i = n, j = m;
    while (i != 0U || j != 0U) {
        const auto step = cell(i, j).previous_step;
        if (step == 0U) return std::nullopt;
        i -= (step & step_a) != 0U;
        j -= (step & step_b) != 0U;
        const auto connector = edge_key(a.vertices[at_a(i)], b.vertices[at_b(j)]);
        if (!used.insert(connector).second) return std::nullopt;
        const auto panel = panel_for(i, j, step);
        if (!panel) return std::nullopt;
        result.panels.push_back(*panel);
    }
    std::reverse(result.panels.begin(), result.panels.end());
    return result;
}

bool normals(const attributes::AttributeLayerDescriptor& layer) {
    return layer.id == "cartographer.normal0" && layer.domain == Domain::corner && layer.type == Type::vec3;
}

bool material(const attributes::AttributeLayerDescriptor& layer) {
    return (layer.id == kRegion || layer.id == kConditionRegion) && layer.domain == Domain::face && layer.type == Type::uint32;
}

struct SurfaceTriangle {
    FaceId face{};
    std::array<VertexId, 3U> vertices{};
    std::array<Vec3d, 3U> points{};
    core::Bounds3d bounds{};
};

bool overlaps(const core::Bounds3d& a, const core::Bounds3d& b, double tolerance) {
    return a.minimum.x <= b.maximum.x + tolerance && b.minimum.x <= a.maximum.x + tolerance &&
        a.minimum.y <= b.maximum.y + tolerance && b.minimum.y <= a.maximum.y + tolerance &&
        a.minimum.z <= b.maximum.z + tolerance && b.minimum.z <= a.maximum.z + tolerance;
}

struct SharedContacts {
    std::array<Vec3d, 3U> points;
    std::size_t count = 0U;

    bool admits(Vec3d point) const {
        // Allow round-off at a true topological joint, including the sliver
        // introduced by tolerant clipping of nearly parallel boundaries.
        constexpr double radius2 = (32.0 * kEpsilon) * (32.0 * kEpsilon);
        if (count == 1U) return (point - points[0]).length_squared() <= radius2;
        if (count != 2U) return false;
        const auto along = points[1] - points[0];
        const auto delta = point - points[0];
        const auto length2 = along.length_squared();
        if (length2 <= radius2) return delta.length_squared() <= radius2;
        const auto t = std::clamp(dot(delta, along) / length2, 0.0, 1.0);
        return (delta - along * t).length_squared() <= radius2;
    }
};

// Clip a coplanar segment against the receiver's three half-spaces.
// Every point of the surviving interval is admitted if both endpoints
// belong to the same convex topological contact.
bool coplanar_contact(Vec3d start, Vec3d end, const SurfaceTriangle& receiver, Vec3d normal,
                       const SharedContacts& shared) {
    double first = 0.0, last = 1.0;
    for (std::size_t i = 0U; i < 3U; ++i) {
        const auto origin = receiver.points[i];
        const auto side = (receiver.points[(i + 1U) % 3U] - origin).normalized();
        if (!side.finite()) return true;
        const auto distance = [&](Vec3d point) { return dot(cross(side, point - origin), normal) + kEpsilon; };
        const auto a = distance(start);
        const auto b = distance(end);
        if (a < 0.0 && b < 0.0) return false;
        if (a >= 0.0 && b >= 0.0) continue;
        const auto t = a / (a - b);
        if (a < 0.0) first = std::max(first, t);
        else last = std::min(last, t);
        if (first > last) return false;
    }
    const auto delta = end - start;
    return !shared.admits(start + delta * first) || !shared.admits(start + delta * last);
}

bool enters_triangle(Vec3d start, Vec3d end, const SurfaceTriangle& receiver, Vec3d normal,
                     const SharedContacts& shared) {
    const auto a = dot(normal, start - receiver.points[0]);
    const auto b = dot(normal, end - receiver.points[0]);
    if ((a > kEpsilon && b > kEpsilon) || (a < -kEpsilon && b < -kEpsilon)) return false;
    if (std::abs(a) <= kEpsilon && std::abs(b) <= kEpsilon) {
        return coplanar_contact(start, end, receiver, normal, shared);
    }
    const auto t = std::clamp(a / (a - b), 0.0, 1.0);
    const auto point = start + (end - start) * t;
    for (std::size_t i = 0U; i < 3U; ++i) {
        const auto origin = receiver.points[i];
        const auto side = (receiver.points[(i + 1U) % 3U] - origin).normalized();
        if (!side.finite()) return true;
        if (dot(cross(side, point - origin), normal) < -kEpsilon) return false;
    }
    return !shared.admits(point);
}

bool improper_contact(const SurfaceTriangle& a, const SurfaceTriangle& b, bool share_topology) {
    const auto normal = [](const SurfaceTriangle& tri) {
        return cross(tri.points[1] - tri.points[0], tri.points[2] - tri.points[0]).normalized(kEpsilon * kEpsilon);
    };
    const auto an = normal(a), bn = normal(b);
    if (!an.finite() || !bn.finite()) return true;
    SharedContacts shared{};
    for (std::size_t i = 0U; share_topology && i < 3U; ++i) {
        if (std::find(b.vertices.begin(), b.vertices.end(), a.vertices[i]) != b.vertices.end()) {
            shared.points[shared.count++] = a.points[i];
        }
    }
    if (shared.count == 3U) return true;
    // Intersections of two closed triangles contain an incident edge
    // witness in at least one direction. The coplanar branch also catches
    // containment by clipping the contained triangle's edges.
    for (std::size_t i = 0U; i < 3U; ++i) {
        const auto j = (i + 1U) % 3U;
        if (enters_triangle(a.points[i], a.points[j], b, bn, shared) ||
            enters_triangle(b.points[i], b.points[j], a, an, shared)) return true;
    }
    return false;
}

struct ContactBudget {
    std::size_t broad = 16'000'000U;
    std::size_t narrow = 1'048'576U;
};

core::Result<void> validate_bridge_contacts(const CompiledMesh& mesh, std::uint64_t first_face,
    const core::Bounds3d& bridge_bounds, double scale, ContactBudget& budget,
    std::span<const BoundaryBridgeObstacleTriangle> obstacles) {
    using Check = core::Result<void>;
    const auto refusal = [](std::string reason) {
        return Check::failure({core::ErrorCode::unsupported, std::move(reason)});
    };
    std::vector<SurfaceTriangle> existing, added;
    for (std::size_t i = 0U; i < mesh.triangle_faces.size(); ++i) {
        SurfaceTriangle triangle{.face = mesh.triangle_faces[i]};
        for (std::size_t corner = 0U; corner < 3U; ++corner) {
            const auto index = mesh.indices[i * 3U + corner];
            triangle.vertices[corner] = mesh.vertex_ids[index];
            triangle.points[corner] = mesh.positions[index];
            triangle.bounds.include(triangle.points[corner]);
        }
        const bool is_bridge = triangle.face.value >= first_face;
        if (!is_bridge && !overlaps(triangle.bounds, bridge_bounds, kEpsilon * scale)) continue;
        triangle.bounds = {};
        for (auto& point : triangle.points) {
            point = (point - bridge_bounds.minimum) * (1.0 / scale);
            if (!point.finite()) return refusal("bridge collision check exceeds local coordinate range");
            triangle.bounds.include(point);
        }
        (is_bridge ? added : existing).push_back(triangle);
    }
    std::sort(existing.begin(), existing.end(), [](const auto& a, const auto& b) { return a.bounds.minimum.x < b.bounds.minimum.x; });
    struct SceneTriangle {
        SurfaceTriangle triangle;
        std::uint64_t object{};
    };
    std::vector<SceneTriangle> external;
    for (const auto& obstacle : obstacles) {
        SurfaceTriangle triangle{.face = obstacle.face};
        for (auto point : obstacle.points) triangle.bounds.include(point);
        if (!overlaps(triangle.bounds, bridge_bounds, kEpsilon * scale)) continue;
        triangle.bounds = {};
        for (std::size_t i = 0U; i < obstacle.points.size(); ++i) {
            triangle.points[i] = (obstacle.points[i] - bridge_bounds.minimum) * (1.0 / scale);
            if (!triangle.points[i].finite()) return refusal("bridge obstacle exceeds local coordinate range");
            triangle.bounds.include(triangle.points[i]);
        }
        external.push_back({triangle, obstacle.object});
    }
    std::stable_sort(external.begin(), external.end(), [](const auto& a, const auto& b) {
        return a.triangle.bounds.minimum.x < b.triangle.bounds.minimum.x;
    });
    for (std::size_t i = 0U; i < added.size(); ++i) {
        const auto check = [&](const SurfaceTriangle& other, std::uint64_t object = 0U) -> Check {
            if (budget.broad == 0U) return refusal("bridge collision check exceeded its broad-phase budget");
            --budget.broad;
            if ((object == 0U && other.face == added[i].face) || !overlaps(added[i].bounds, other.bounds, kEpsilon)) {
                return Check::success();
            }
            if (budget.narrow == 0U) return refusal("bridge collision check exceeded its triangle-pair budget");
            --budget.narrow;
            if (improper_contact(added[i], other, object == 0U)) {
                if (object != 0U)
                    return Check::failure({core::ErrorCode::validation_failed,
                        "bridge face " + std::to_string(added[i].face.value) + " contacts scene object " +
                        std::to_string(object) + " at face " + std::to_string(other.face.value)});
                return Check::failure({core::ErrorCode::validation_failed,
                    "bridge face " + std::to_string(added[i].face.value) +
                    " intersects or touches face " + std::to_string(other.face.value) + " beyond their shared topology"});
            }
            return Check::success();
        };
        for (const auto& other : existing) {
            if (other.bounds.minimum.x > added[i].bounds.maximum.x + kEpsilon) break;
            if (auto result = check(other); !result) return result;
        }
        for (std::size_t j = 0U; j < i; ++j) {
            if (auto result = check(added[j]); !result) return result;
        }
        for (const auto& other : external) {
            if (other.triangle.bounds.minimum.x > added[i].bounds.maximum.x + kEpsilon) break;
            if (auto result = check(other.triangle, other.object); !result) return result;
        }
    }
    return Check::success();
}

core::Result<void> attach_payload(EditableMesh& result, const EditableMesh& source,
    const TopologySnapshot& before, const TopologySnapshot& after, const Belt& belt,
    std::uint64_t first_face, const BoundaryBridgeOptions& options) {
    using Transfer = core::Result<void>;
    const auto& uv_sets = source.uv_sets().descriptors();
    if (source.attributes().find(kRegion) && source.attributes().find(kConditionRegion)) {
        return Transfer::failure({core::ErrorCode::validation_failed, "bridge source has ambiguous face material layers"});
    }
    std::map<EdgeKey, std::size_t> old_edges;
    std::map<std::pair<FaceId, VertexId>, std::size_t> old_corners;
    for (std::size_t i = 0; i < before.edges.size(); ++i) {
        const auto& edge = before.edges[i];
        old_edges.emplace(edge_key(edge.first, edge.second), i);
    }
    for (std::size_t i = 0; i < before.corners.size(); ++i) {
        old_corners.emplace(std::pair{before.corners[i].face, before.corners[i].vertex}, i);
    }
    std::set<EdgeKey> rims;
    for (const auto& panel : belt.panels) {
        for (std::size_t i = 0U; i < panel.count; ++i) {
            const auto key = edge_key(panel.vertices[i], panel.vertices[(i + 1U) % panel.count]);
            const auto old = old_edges.find(key);
            if (old != old_edges.end() && !before.edges[old->second].second_half_edge) rims.insert(key);
        }
    }
    std::set<std::string> seam_layers;
    for (const auto& [id, descriptor] : uv_sets) {
        seam_layers.insert(attributes::uv_seam_attribute_id(id));
    }
    attributes::AttributeSet payload;
    const auto add = [&](attributes::AttributeLayer output) -> Transfer {
        if (auto count = payload.set_domain_count(output.descriptor.domain, output.values.size()); !count) return count;
        return payload.add_layer(std::move(output));
    };
    const auto transfer_edges = [&](attributes::AttributeLayer& output, const attributes::AttributeLayer* input) {
        for (const auto& edge : after.edges) {
            const auto key = edge_key(edge.first, edge.second);
            const auto old = old_edges.find(key);
            const bool inherited = input && old != old_edges.end() && std::get<bool>(input->values[old->second]);
            const bool bridge_mark = output.descriptor.id == kEdgeSharpLayerId
                ? options.crease_rims && rims.contains(key) : rims.contains(key) || key == belt.closure;
            output.values.emplace_back(inherited || bridge_mark);
        }
    };
    bool has_regions = false;
    for (const auto& [name, layer] : source.attributes().layers()) {
        attributes::AttributeLayer output{layer.descriptor, {}};
        const auto domain = layer.descriptor.domain;
        const auto type = layer.descriptor.type;
        const bool uv = domain == Domain::corner && type == Type::vec2 &&
            std::any_of(uv_sets.begin(), uv_sets.end(), [&](const auto& item) { return item.second.layer_id == name; });
        if ((domain == Domain::vertex || domain == Domain::object) && type != Type::object_id && type != Type::vertex_id) {
            output.values = layer.values;
        } else if (material(layer.descriptor)) {
            has_regions = true;
            output.values = layer.values;
            output.values.insert(output.values.end(), belt.panels.size(), options.material_region);
        } else if (domain == Domain::edge && type == Type::boolean &&
                   (name == kEdgeSharpLayerId || seam_layers.contains(name))) {
            transfer_edges(output, &layer);
        } else if (uv || normals(layer.descriptor)) {
            for (const auto& corner : after.corners) {
                if (corner.face.value < first_face) {
                    output.values.push_back(layer.values[old_corners.at({corner.face, corner.vertex})]);
                    continue;
                }
                const auto at = static_cast<std::size_t>(corner.face.value - first_face);
                const auto& panel = belt.panels[at];
                if (uv) {
                    const auto index = std::find(panel.vertices.begin(), panel.vertices.end(), corner.vertex) - panel.vertices.begin();
                    output.values.emplace_back(panel.uv[static_cast<std::size_t>(index)]);
                } else {
                    output.values.emplace_back(panel.normal);
                }
            }
        } else {
            return Transfer::failure({core::ErrorCode::unsupported, "bridge has no transfer rule for " + name});
        }
        if (auto added = add(std::move(output)); !added) return added;
    }
    if (options.crease_rims) seam_layers.insert(std::string(kEdgeSharpLayerId));
    for (const auto& name : seam_layers) {
        if (source.attributes().find(name)) continue;
        attributes::AttributeLayer layer{{name, Domain::edge, Type::boolean}, {}};
        transfer_edges(layer, nullptr);
        if (auto added = add(std::move(layer)); !added) return added;
    }
    if (!has_regions && options.material_region != 0U) {
        attributes::AttributeLayer layer{{std::string(kRegion), Domain::face, Type::uint32}, {}};
        layer.values.assign(source.face_count(), std::uint32_t{0U});
        layer.values.insert(layer.values.end(), belt.panels.size(), options.material_region);
        if (auto added = add(std::move(layer)); !added) return added;
    }
    if (payload.layers().empty()) return Transfer::success();
    return result.set_attribute_payload(std::move(payload), source.uv_sets());
}

core::Result<void> validate_surface_contacts(
    std::span<const SurfaceContactTriangle> first, std::span<const SurfaceContactTriangle> second,
    bool self, std::stop_token stop_token) {
    using Check = core::Result<void>;
    const auto cancelled = [] {
        return Check::failure({core::ErrorCode::invalid_state, "surface contact check cancelled"});
    };
    if (first.empty() || (!self && second.empty()))
        return Check::failure({core::ErrorCode::validation_failed, "surface contact input is empty"});
    const std::array inputs{first, second};
    core::Bounds3d bounds;
    for (const auto input : inputs) {
        for (const auto& triangle : input) {
            if (stop_token.stop_requested()) return cancelled();
            for (const auto point : triangle.points) {
                if (!point.finite())
                    return Check::failure({core::ErrorCode::validation_failed, "surface contact triangle is non-finite"});
                bounds.include(point);
            }
        }
    }
    const auto extent = bounds.maximum - bounds.minimum;
    const auto scale = std::max({extent.x, extent.y, extent.z});
    if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(1.0 / scale))
        return Check::failure({core::ErrorCode::validation_failed, "surface contact bounds are empty or invalid"});
    struct SweepTriangle {
        SurfaceTriangle geometry;
        std::size_t surface;
    };
    std::vector<SweepTriangle> triangles;
    triangles.reserve(first.size() + second.size());
    for (std::size_t surface = 0U; surface < inputs.size(); ++surface) {
        for (const auto& source : inputs[surface]) {
            if (stop_token.stop_requested()) return cancelled();
            SurfaceTriangle triangle{.face = source.face, .vertices = source.vertices};
            for (std::size_t i = 0U; i < source.points.size(); ++i) {
                triangle.points[i] = (source.points[i] - bounds.minimum) * (1.0 / scale);
                triangle.bounds.include(triangle.points[i]);
            }
            const auto normal = cross(triangle.points[1U] - triangle.points[0U],
                                      triangle.points[2U] - triangle.points[0U]);
            if (!triangle.bounds.valid() || !normal.normalized(kEpsilon * kEpsilon).finite())
                return Check::failure({core::ErrorCode::validation_failed,
                    "surface face " + std::to_string(triangle.face.value) + " has a collapsed triangle"});
            triangles.push_back({triangle, surface});
        }
    }
    const auto axis = extent.x == scale ? &Vec3d::x : extent.y == scale ? &Vec3d::y : &Vec3d::z;
    std::stable_sort(triangles.begin(), triangles.end(), [axis](const auto& a, const auto& b) {
        return a.geometry.bounds.minimum.*axis < b.geometry.bounds.minimum.*axis;
    });
    // Expire intervals in order of their end. For distinct surfaces only the
    // opposite set participates in pair checks, even for dense source meshes.
    std::array<std::multimap<double, const SurfaceTriangle*>, 2U> active;
    ContactBudget budget;
    for (const auto& next : triangles) {
        if (stop_token.stop_requested()) return cancelled();
        const auto& a = next.geometry;
        const double start = a.bounds.minimum.*axis - kEpsilon;
        for (auto& intervals : active) intervals.erase(intervals.begin(), intervals.lower_bound(start));
        const auto& candidates = active[self ? next.surface : 1U - next.surface];
        for (const auto& entry : candidates) {
            const auto& b = *entry.second;
            if ((budget.broad & 1023U) == 0U && stop_token.stop_requested()) return cancelled();
            if (budget.broad == 0U)
                return Check::failure({core::ErrorCode::unsupported, "surface contact broad-phase budget exhausted"});
            --budget.broad;
            if (!overlaps(a.bounds, b.bounds, kEpsilon)) continue;
            if (budget.narrow == 0U)
                return Check::failure({core::ErrorCode::unsupported, "surface contact triangle-pair budget exhausted"});
            --budget.narrow;
            if (improper_contact(a, b, self)) {
                if (!self) {
                    const auto first_face = next.surface == 0U ? a.face : b.face;
                    const auto second_face = next.surface == 0U ? b.face : a.face;
                    return Check::failure({core::ErrorCode::validation_failed,
                        "first surface face " + std::to_string(first_face.value) +
                        " intersects or touches second surface face " + std::to_string(second_face.value)});
                }
                return Check::failure({core::ErrorCode::validation_failed,
                    "surface face " + std::to_string(a.face.value) + " intersects or touches face " +
                    std::to_string(b.face.value) + " beyond their shared topology"});
            }
        }
        active[next.surface].emplace(a.bounds.maximum.*axis, &a);
    }
    return Check::success();
}

} // namespace

core::Result<void> validate_surface_self_contacts(
    std::span<const SurfaceContactTriangle> input, std::stop_token stop_token) {
    // Stable IDs grant contact exemptions, so verify the identity-to-position
    // binding before the broad phase (including pairs whose bounds never meet).
    std::map<VertexId, Vec3d> positions;
    for (const auto& triangle : input) {
        if (stop_token.stop_requested()) {
            return core::Result<void>::failure({core::ErrorCode::invalid_state, "surface contact check cancelled"});
        }
        for (std::size_t i = 0U; i < triangle.vertices.size(); ++i) {
            const auto point = triangle.points[i];
            if (!point.finite()) {
                return core::Result<void>::failure({core::ErrorCode::validation_failed, "surface contact triangle is non-finite"});
            }
            const auto [entry, inserted] = positions.try_emplace(triangle.vertices[i], point);
            if (!inserted && (entry->second.x != point.x || entry->second.y != point.y || entry->second.z != point.z)) {
                return core::Result<void>::failure({core::ErrorCode::validation_failed,
                    "surface vertex " + std::to_string(triangle.vertices[i].value) + " has inconsistent positions"});
            }
        }
    }
    return validate_surface_contacts(input, {}, true, stop_token);
}

core::Result<void> validate_surface_clearance(
    std::span<const SurfaceContactTriangle> first, std::span<const SurfaceContactTriangle> second,
    std::stop_token stop_token) {
    return validate_surface_contacts(first, second, false, stop_token);
}

core::Result<void> validate_surface_enclosure(
    std::span<const SurfaceContactTriangle> boundary, std::span<const SurfaceContactTriangle> subject,
    std::stop_token stop_token) {
    using Check = core::Result<void>;
    if (auto clearance = validate_surface_clearance(boundary, subject, stop_token); !clearance) return clearance;
    const auto cancelled = [] {
        return Check::failure({core::ErrorCode::invalid_state, "surface enclosure check cancelled"});
    };

    // With clearance established, a connected subject component cannot
    // change sides of the boundary. Measure one witness from each component.
    std::vector<std::size_t> parents(subject.size());
    std::iota(parents.begin(), parents.end(), std::size_t{0U});
    std::vector<unsigned char> ranks(subject.size());
    const auto root = [&](std::size_t index) {
        while (parents[index] != index) {
            parents[index] = parents[parents[index]];
            index = parents[index];
        }
        return index;
    };
    std::map<VertexId, std::size_t> incident;
    for (std::size_t i = 0U; i < subject.size(); ++i) {
        if (stop_token.stop_requested()) return cancelled();
        for (const VertexId vertex : subject[i].vertices) {
            const auto [found, inserted] = incident.try_emplace(vertex, i);
            if (inserted) continue;
            auto left = root(i);
            auto right = root(found->second);
            if (left == right) continue;
            if (ranks[left] < ranks[right]) std::swap(left, right);
            parents[right] = left;
            if (ranks[left] == ranks[right]) ++ranks[left];
        }
    }

    std::vector<bool> enclosed(subject.size());
    std::size_t remaining = ContactBudget{}.broad;
    for (std::size_t i = 0U; i < subject.size(); ++i) {
        if (stop_token.stop_requested()) return cancelled();
        const auto component = root(i);
        if (enclosed[component]) continue;
        if (boundary.size() > remaining) {
            return Check::failure({core::ErrorCode::unsupported, "surface enclosure pair budget exhausted"});
        }
        remaining -= boundary.size();
        const auto witness = subject[i].points[0U];
        double angle = 0.0;
        double compensation = 0.0;
        for (std::size_t j = 0U; j < boundary.size(); ++j) {
            if ((j & 1023U) == 0U && stop_token.stop_requested()) return cancelled();
            std::array<Vec3d, 3U> directions;
            for (std::size_t k = 0U; k < directions.size(); ++k) {
                const auto direction = boundary[j].points[k] - witness;
                const double length = std::hypot(direction.x, direction.y, direction.z);
                if (length <= 0.0 || !std::isfinite(length)) {
                    return Check::failure({core::ErrorCode::validation_failed, "surface enclosure witness is ambiguous"});
                }
                directions[k] = {direction.x / length, direction.y / length, direction.z / length};
            }
            const auto& [a, b, c] = directions;
            const double face_angle = 2.0 * std::atan2(dot(a, cross(b, c)),
                1.0 + dot(a, b) + dot(b, c) + dot(c, a));
            const double corrected = face_angle - compensation;
            const double total = angle + corrected;
            compensation = (total - angle) - corrected;
            angle = total;
        }
        const double winding = angle / (4.0 * std::numbers::pi);
        const double turns = std::round(winding);
        if (!std::isfinite(winding) || std::abs(winding - turns) > 1.0e-5) {
            return Check::failure({core::ErrorCode::validation_failed, "surface enclosure winding is ambiguous"});
        }
        if (std::fmod(std::abs(turns), 2.0) == 0.0) {
            return Check::failure({core::ErrorCode::validation_failed,
                "component at face " + std::to_string(subject[i].face.value) + " is outside the closed surface"});
        }
        enclosed[component] = true;
    }
    return Check::success();
}

core::Result<EditableMesh> bridge_boundary_loops(
    const EditableMesh& source, EdgeId first, EdgeId second, const BoundaryBridgeOptions& options) {
    return bridge_boundary_loops(source, first, second, options, {});
}

core::Result<EditableMesh> bridge_boundary_loops(
    const EditableMesh& source, EdgeId first, EdgeId second, const BoundaryBridgeOptions& options,
    std::span<const BoundaryBridgeObstacleTriangle> obstacles) {
    return bridge_boundary_loops(source, first, second, options, obstacles, nullptr);
}

core::Result<EditableMesh> bridge_boundary_loops(
    const EditableMesh& source, EdgeId first, EdgeId second, const BoundaryBridgeOptions& options,
    std::span<const BoundaryBridgeObstacleTriangle> obstacles, BoundaryBridgeRealization* realization) {
    if (obstacles.size() > BoundaryBridgeObstacleTriangle::max_triangles ||
        std::any_of(obstacles.begin(), obstacles.end(), [](const auto& triangle) {
            return triangle.object == 0U || !triangle.face ||
                std::any_of(triangle.points.begin(), triangle.points.end(), [](auto point) { return !point.finite(); });
        })) return refuse("bridge obstacle triangles are invalid or exceed the scene geometry budget");
    if (!first || !second || first == second || source.face_count() > 16'384U ||
        source.vertex_count() > 16'384U || source.edge_count() > 49'152U) {
        return refuse("bridge requires two distinct boundary seeds on a mesh within the topology budget");
    }
    const auto topology = source.topology();
    if (!topology) return Result::failure(topology.error());
    std::optional<std::uint32_t> strip_tile;
    if (options.isolate_uv_strip && !source.uv_sets().descriptors().empty()) {
        const auto empty = find_bridge_strip_tile(source, topology.value());
        if (!empty) return Result::failure(empty.error());
        strip_tile = empty.value();
    }
    std::map<HalfEdgeId, const HalfEdgeRecord*> half_edges;
    for (const auto& edge : topology.value().half_edges) half_edges.emplace(edge.id, &edge);
    auto a = oriented_loop(source, half_edges, first);
    if (!a) return Result::failure(a.error());
    auto b = oriented_loop(source, half_edges, second);
    if (!b) return Result::failure(b.error());
    const auto count = a.value().vertices.size();
    const auto second_count = b.value().vertices.size();
    const bool unequal = second_count != count;
    if (unequal && !options.allow_unequal_loops) return refuse("enable mixed panels to bridge unequal loop counts");
    if (options.offset && *options.offset >= second_count) {
        return refuse("bridge alignment offset is outside the second loop");
    }
    const std::set<VertexId> used(a.value().vertices.begin(), a.value().vertices.end());
    if (std::any_of(b.value().vertices.begin(), b.value().vertices.end(), [&](auto vertex) { return used.contains(vertex); })) {
        return refuse("bridge requires disjoint boundaries");
    }
    core::Bounds3d bounds;
    for (const auto* loop : {&a.value(), &b.value()}) {
        for (const auto point : loop->points) bounds.include(point);
    }
    const auto extent = bounds.maximum - bounds.minimum;
    const auto scale = std::max({extent.x, extent.y, extent.z});
    if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(1.0 / scale)) return refuse("bridge bounds are invalid");
    for (auto* loop : {&a.value(), &b.value()}) {
        for (auto& point : loop->points) point = (point - bounds.minimum) * (1.0 / scale);
    }
    std::vector<std::pair<double, std::size_t>> ranked;
    const std::size_t begin = options.offset.value_or(0U);
    const std::size_t end = options.offset ? begin + 1U : second_count;
    for (std::size_t offset = begin; offset < end; ++offset) {
        double score = 0.0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto paired = partner(offset, i * second_count / count, second_count);
            score += (a.value().points[i] - b.value().points[paired]).length_squared();
        }
        ranked.emplace_back(score, offset);
    }
    std::sort(ranked.begin(), ranked.end());
    const auto source_faces = source.faces_sorted();
    const auto source_vertices = source.vertices_sorted();
    const auto last = source_faces.back().id.value;
    const auto panel_bound = unequal ? count + second_count : count;
    if (last >= std::numeric_limits<std::uint64_t>::max() - panel_bound) {
        return refuse("bridge requires available face identities");
    }
    const auto first_face = last + 1U;
    const auto boundaries = [](const TopologySnapshot& snapshot) {
        std::set<EdgeKey> result;
        for (const auto& edge : snapshot.edges) {
            if (!edge.second_half_edge) result.insert(edge_key(edge.first, edge.second));
        }
        return result;
    };
    auto expected_boundaries = boundaries(topology.value());
    for (const auto* loop : {&a.value(), &b.value()}) {
        for (std::size_t i = 0U; i < loop->vertices.size(); ++i) {
            const auto j = (i + 1U) % loop->vertices.size();
            if (expected_boundaries.erase(edge_key(loop->vertices[i], loop->vertices[j])) != 1U) {
                return refuse("bridge could not bind both source rims to boundary edges");
            }
        }
    }
    ContactBudget budget;
    constexpr std::size_t max_compiled_pairings = 4U;
    constexpr std::size_t max_unequal_offsets = 24U;
    std::size_t planned = 0U;
    std::size_t tried = 0U;
    std::optional<core::Diagnostic> last_rejection;
    for (const auto& candidate : ranked) {
        if (unequal && planned++ == max_unequal_offsets) {
            if (last_rejection) {
                return Result::failure(last_rejection->with_context("mixed bridge reached its offset search budget"));
            }
            return refuse("mixed bridge reached its offset search budget; choose an explicit offset");
        }
        auto belt = unequal ? make_unequal_belt(a.value(), b.value(), candidate.second)
                            : make_belt(a.value(), b.value(), candidate.second);
        if (!belt) continue;
        if (tried == max_compiled_pairings) {
            return Result::failure(last_rejection->with_context("automatic bridge tried four pairings; review an explicit offset"));
        }
        ++tried;
        auto faces = source_faces;
        for (std::size_t i = 0; i < belt->panels.size(); ++i) {
            const auto& panel = belt->panels[i];
            faces.push_back({FaceId{first_face + i},
                std::vector<VertexId>(panel.vertices.begin(), panel.vertices.begin() + static_cast<std::ptrdiff_t>(panel.count))});
        }
        EditableMesh result;
        if (auto inserted = result.insert_bulk(source_vertices, std::move(faces)); !inserted) {
            return Result::failure(inserted.error().with_context("boundary bridge"));
        }
        const auto after = result.topology();
        if (!after) return Result::failure(after.error());
        if (expected_boundaries != boundaries(after.value())) {
            return refuse("bridge did not stitch exactly the two selected boundaries");
        }
        const auto compiled = result.compile();
        if (!compiled) return Result::failure(compiled.error());
        if (auto contacts = validate_bridge_contacts(compiled.value(), first_face, bounds, scale, budget, obstacles); !contacts) {
            if (options.offset || contacts.error().code != core::ErrorCode::validation_failed) {
                return Result::failure(contacts.error());
            }
            last_rejection = contacts.error();
            continue;
        }
        std::optional<core::Vec2d> strip_uv_extent;
        if (!source.uv_sets().descriptors().empty()) {
            strip_uv_extent = core::Vec2d{1.0, 1.0};
            if (options.match_uv_strip_aspect) {
                strip_uv_extent = match_strip_aspect(a.value(), b.value(), *belt);
            }
            if (strip_uv_extent && strip_tile) {
                // Keep a fixed UV inset from every tile boundary. This is
                // geometry clearance independent of a texture resolution.
                constexpr double inset = 1.0 / 1024.0;
                constexpr double scale_to_tile = 1.0 - 2.0 * inset;
                const core::Vec2d origin{static_cast<double>(*strip_tile % 10U) + inset,
                    static_cast<double>(*strip_tile / 10U) + inset};
                for (auto& panel : belt->panels) {
                    for (std::size_t i = 0U; i < panel.count; ++i)
                        panel.uv[i] = origin + panel.uv[i] * scale_to_tile;
                }
                *strip_uv_extent = *strip_uv_extent * scale_to_tile;
            }
            if (!strip_uv_extent || ((options.match_uv_strip_aspect || strip_tile) && !valid_strip_uv(*belt))) {
                last_rejection = core::Diagnostic{core::ErrorCode::validation_failed,
                    "bridge UV strip placement would collapse a panel"};
                continue;
            }
        }
        if (auto transferred = attach_payload(result, source, topology.value(), after.value(), *belt, first_face, options); !transferred) {
            return Result::failure(transferred.error());
        }
        const auto attributed = result.compile();
        if (!attributed) return Result::failure(attributed.error());
        if (realization) {
            BoundaryBridgeRealization observed{count, second_count, candidate.second, {}, strip_uv_extent,
                strip_tile ? std::optional{1001U + *strip_tile} : std::nullopt, std::nullopt};
            observed.triangles.reserve(belt->panels.size() * 2U);
            // The compiler supplies the triangle order. The attributed mesh owns the corner UVs.
            std::map<std::pair<FaceId, VertexId>, core::Vec2d> strip_corners;
            const auto& sets = result.uv_sets();
            if (!sets.descriptors().empty()) {
                const auto* set = sets.active_for_render();
                if (!set) set = &sets.descriptors().begin()->second;
                const auto* layer = result.attributes().find(set->layer_id);
                const auto& corners = after.value().corners;
                if (!layer || layer->values.size() != corners.size())
                    return refuse("bridge review could not resolve the attributed UV corners");
                for (std::size_t i = 0U; i < corners.size(); ++i) {
                    const auto& corner = corners[i];
                    if (corner.face.value < first_face) continue;
                    const auto* uv = std::get_if<core::Vec2d>(&layer->values[i]);
                    if (!uv || !uv->finite()) return refuse("bridge review found an invalid generated UV corner");
                    strip_corners.emplace(std::pair{corner.face, corner.vertex}, *uv);
                }
                observed.strip_uv_preview = BoundaryBridgeRealization::StripUvPreview{set->id, {}};
                observed.strip_uv_preview->triangle_edges.reserve(belt->panels.size() * 6U);
            }
            const auto& mesh = attributed.value();
            for (std::size_t i = 0U; i < mesh.triangle_faces.size(); ++i) {
                const auto face = mesh.triangle_faces[i];
                if (face.value < first_face) continue;
                BoundaryBridgeRealization::PanelTriangle triangle{.face = face, .points = {}};
                std::array<core::Vec2d, 3U> uv_triangle{};
                for (std::size_t corner = 0U; corner < triangle.points.size(); ++corner) {
                    const auto index = mesh.indices[i * 3U + corner];
                    triangle.points[corner] = mesh.positions[index];
                    if (observed.strip_uv_preview) {
                        const auto uv = strip_corners.find({face, mesh.vertex_ids[index]});
                        if (uv == strip_corners.end()) return refuse("bridge review lost a generated triangle's UV corner");
                        uv_triangle[corner] = uv->second;
                    }
                }
                if (observed.strip_uv_preview) {
                    for (std::size_t corner = 0U; corner < uv_triangle.size(); ++corner) {
                        observed.strip_uv_preview->triangle_edges.push_back(
                            {uv_triangle[corner], uv_triangle[(corner + 1U) % uv_triangle.size()]});
                    }
                }
                observed.triangles.push_back(triangle);
            }
            *realization = std::move(observed);
        }
        return Result::success(std::move(result));
    }
    if (last_rejection) return Result::failure(*last_rejection);
    return refuse("bridge could not admit a nondegenerate pairing without crossed connectors");
}

} // namespace carto::geometry
