#include <carto/geometry/boolean.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace carto::geometry {
namespace {

using core::Vec3d;
using MeshResult = core::Result<EditableMesh>;
using Domain = attributes::AttributeDomain;
using Type = attributes::AttributeType;
constexpr double kTolerance = 1e-8;
constexpr std::size_t kInputTriangles = 2'048U;
constexpr std::size_t kOutputTriangles = 24'576U;
constexpr std::string_view kMaterialRegion = "cartographer.material_slot";
constexpr std::string_view kConditionRegion = "condition.material_region";

struct Refusal {
    core::ErrorCode code;
    std::string message;
};

struct WorkBudget {
    std::size_t remaining = 24'000'000U;
    std::size_t split_points_remaining = 360'000U;

    void spend(std::size_t cost) {
        if (cost > remaining) throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its work budget"};
        remaining -= cost;
    }

    void spend_split_points(std::size_t count) {
        if (count > split_points_remaining) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its split point budget"};
        }
        split_points_remaining -= count;
    }
};

struct Point {
    Vec3d position;
    Vec3d weight;
};

Point interpolate(const Point& a, const Point& b, double t) {
    return {a.position + (b.position - a.position) * t, a.weight + (b.weight - a.weight) * t};
}

struct Plane {
    Vec3d normal;
    double offset;

    void invert() {
        normal = normal * -1.0;
        offset = -offset;
    }
};

struct Polygon {
    std::vector<Point> loop;
    Plane plane;
    std::size_t origin;
    bool cut;

    void invert() {
        std::reverse(loop.begin(), loop.end());
        plane.invert();
    }
};

using Polygons = std::vector<Polygon>;

void append_distinct(std::vector<Point>& loop, const Point& point) {
    if (loop.empty() || (loop.back().position - point.position).length_squared() > kTolerance * kTolerance) {
        loop.push_back(point);
    }
}

void append_fragment(Polygons& dest, const Polygon& source, std::vector<Point> loop) {
    if (loop.size() > 1U && (loop.front().position - loop.back().position).length_squared() <= kTolerance * kTolerance) {
        loop.pop_back();
    }
    if (loop.size() >= 3U) dest.push_back({std::move(loop), source.plane, source.origin, source.cut});
}

void split(const Plane& plane, Polygon polygon, Polygons& coplanar_front, Polygons& coplanar_back,
           Polygons& front, Polygons& back, WorkBudget& work) {
    enum Side { on = 0, ahead = 1, behind = 2, spanning = ahead | behind };
    work.spend(polygon.loop.size());
    std::vector<double> distances;
    distances.reserve(polygon.loop.size());
    const auto side = [](double d) { return d > kTolerance ? ahead : d < -kTolerance ? behind : on; };
    int coverage = on;
    for (const auto& point : polygon.loop) {
        const auto distance = dot(plane.normal, point.position) - plane.offset;
        distances.push_back(distance);
        coverage |= side(distance);
    }
    switch (coverage) {
    case on:
        (dot(plane.normal, polygon.plane.normal) > 0.0 ? coplanar_front : coplanar_back).push_back(std::move(polygon));
        return;
    case ahead: front.push_back(std::move(polygon)); return;
    case behind: back.push_back(std::move(polygon)); return;
    default: break;
    }
    std::vector<Point> forward, backward;
    work.spend_split_points(polygon.loop.size() + 4U);
    for (std::size_t i = 0; i < polygon.loop.size(); ++i) {
        const auto j = (i + 1U) % polygon.loop.size();
        const auto first = side(distances[i]);
        if (first != behind) append_distinct(forward, polygon.loop[i]);
        if (first != ahead) append_distinct(backward, polygon.loop[i]);
        if ((first | side(distances[j])) == spanning) {
            const auto intersection = interpolate(polygon.loop[i], polygon.loop[j],
                distances[i] / (distances[i] - distances[j]));
            append_distinct(forward, intersection);
            append_distinct(backward, intersection);
        }
    }
    append_fragment(front, polygon, std::move(forward));
    append_fragment(back, polygon, std::move(backward));
}

void append(Polygons& destination, Polygons source) {
    if (source.size() > kOutputTriangles || destination.size() > kOutputTriangles - source.size()) {
        throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its fragment budget"};
    }
    destination.insert(destination.end(), std::make_move_iterator(source.begin()), std::make_move_iterator(source.end()));
}

// The back half-space of an outward oriented boundary points into the solid.
class SolidTree {
public:
    void build(Polygons polygons, WorkBudget& work, std::size_t depth = 0U) {
        if (polygons.empty()) return;
        if (depth == 192U || polygons.size() > kOutputTriangles) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its partition depth or size"};
        }
        if (!plane_) plane_ = polygons.front().plane;
        Polygons front, back, coplanar;
        for (auto& polygon : polygons) split(*plane_, std::move(polygon), coplanar, coplanar, front, back, work);
        append(polygons_, std::move(coplanar));
        if (!front.empty()) {
            if (!front_) front_ = std::make_unique<SolidTree>();
            front_->build(std::move(front), work, depth + 1U);
        }
        if (!back.empty()) {
            if (!back_) back_ = std::make_unique<SolidTree>();
            back_->build(std::move(back), work, depth + 1U);
        }
    }

    void invert() {
        for (auto& polygon : polygons_) polygon.invert();
        if (plane_) plane_->invert();
        if (front_) front_->invert();
        if (back_) back_->invert();
        front_.swap(back_);
    }

    void clip_to(const SolidTree& other, WorkBudget& work) {
        polygons_ = other.outside(std::move(polygons_), work);
        if (front_) front_->clip_to(other, work);
        if (back_) back_->clip_to(other, work);
    }

    void collect(Polygons& into) {
        append(into, std::move(polygons_));
        if (front_) front_->collect(into);
        if (back_) back_->collect(into);
    }

private:
    [[nodiscard]] Polygons outside(Polygons polygons, WorkBudget& work) const {
        if (!plane_ || polygons.empty()) return polygons;
        Polygons front, back;
        for (auto& polygon : polygons) split(*plane_, std::move(polygon), front, back, front, back, work);
        if (front_) front = front_->outside(std::move(front), work);
        if (back_) append(front, back_->outside(std::move(back), work));
        return front;
    }

    std::optional<Plane> plane_;
    Polygons polygons_;
    std::unique_ptr<SolidTree> front_;
    std::unique_ptr<SolidTree> back_;
};

// Traverse the closed one-ring permutation once. This also rejects shells
// touching only at a single indexed vertex.
bool closed_surface(const TopologySnapshot& topology, std::size_t vertex_count) {
    const auto& edges = topology.half_edges;
    std::map<HalfEdgeId, std::size_t> by_id;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& edge = edges[i];
        if (!edge.twin) return false;
        by_id.emplace(edge.id, i);
    }
    std::vector<bool> visited(edges.size());
    std::set<VertexId> rings;
    for (std::size_t start = 0; start < edges.size(); ++start) {
        if (visited[start]) continue;
        const auto vertex = edges[start].origin;
        if (!rings.insert(vertex).second) return false;
        auto current = start;
        do {
            const auto& edge = edges[current];
            if (visited[current] || edge.origin != vertex) return false;
            visited[current] = true;
            const auto twin = by_id.find(*edge.twin);
            if (twin == by_id.end()) return false;
            const auto next = by_id.find(edges[twin->second].next);
            if (next == by_id.end()) return false;
            current = next->second;
        } while (current != start);
    }
    return rings.size() == vertex_count;
}

using CornerKey = std::pair<FaceId, VertexId>;

struct Operand {
    CompiledMesh mesh;
    std::vector<std::size_t> face_index;
    std::map<CornerKey, std::size_t> corners;
    std::vector<EdgeRecord> edges;
};

Operand prepare(const EditableMesh& source) {
    std::size_t triangles = 0U;
    if (source.face_count() > kInputTriangles || source.vertex_count() > 3U * kInputTriangles) {
        throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its input topology budget"};
    }
    std::map<FaceId, std::size_t> face_index;
    for (const auto& face : source.faces_sorted()) {
        const auto count = face.vertices.size() - 2U;
        if (count > kInputTriangles - triangles) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its input triangle budget"};
        }
        face_index.emplace(face.id, face_index.size());
        triangles += count;
    }
    const auto topology = source.topology();
    if (!topology || triangles < 4U || !closed_surface(topology.value(), source.vertex_count())) {
        throw Refusal{core::ErrorCode::invalid_argument, "Boolean operands require closed manifold topology"};
    }
    auto mesh = source.compile();
    if (!mesh) throw Refusal{mesh.error().code, mesh.error().message};
    Operand result;
    result.mesh = std::move(mesh.value());
    for (const auto face : result.mesh.triangle_faces) result.face_index.push_back(face_index.at(face));
    const auto& corners = topology.value().corners;
    for (std::size_t i = 0; i < corners.size(); ++i) result.corners.emplace(CornerKey{corners[i].face, corners[i].vertex}, i);
    result.edges = topology.value().edges;
    return result;
}

Polygons polygons_from(const CompiledMesh& mesh, bool cut, bool flip, double& volume) {
    Polygons polygons;
    std::map<FaceId, Plane> source_faces;
    volume = 0.0;
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3U) {
        const auto a = mesh.positions[mesh.indices[i]];
        const auto b = mesh.positions[mesh.indices[i + (flip ? 2U : 1U)]];
        const auto c = mesh.positions[mesh.indices[i + (flip ? 1U : 2U)]];
        const auto normal = cross(b - a, c - a).normalized(kTolerance * kTolerance);
        if (!normal.finite()) throw Refusal{core::ErrorCode::invalid_argument, "mesh Boolean found a degenerate input triangle"};
        const auto [face, inserted] = source_faces.try_emplace(mesh.triangle_faces[i / 3U], Plane{normal, dot(normal, a)});
        if (!inserted) {
            const auto& plane = face->second;
            const auto on_face = [&](Vec3d point) { return std::abs(dot(plane.normal, point) - plane.offset) <= kTolerance; };
            if (dot(plane.normal, normal) <= 0.0 || !on_face(a) || !on_face(b) || !on_face(c)) {
                throw Refusal{core::ErrorCode::unsupported, "mesh Boolean requires consistently wound planar input faces"};
            }
        }
        polygons.push_back({{{a, {1, 0, 0}}, {b, {0, 1, 0}}, {c, {0, 0, 1}}},
            {normal, dot(normal, a)}, i / 3U, cut});
        volume += dot(a, cross(b, c)) / 6.0;
    }
    if (!std::isfinite(volume) || volume <= kTolerance * kTolerance) {
        throw Refusal{core::ErrorCode::invalid_argument, "Boolean operands require positive oriented volume"};
    }
    return polygons;
}

class PointWeld {
public:
    std::size_t insert(Vec3d point) {
        const auto grid = [](double value) { return static_cast<std::int64_t>(std::floor(value / kTolerance)); };
        const auto x = grid(point.x), y = grid(point.y), z = grid(point.z);
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            for (std::int64_t dy = -1; dy <= 1; ++dy) {
                for (std::int64_t dz = -1; dz <= 1; ++dz) {
                    const auto found = cells_.find({x + dx, y + dy, z + dz});
                    if (found == cells_.end()) continue;
                    for (const auto id : found->second) {
                        if ((points[id] - point).length_squared() <= kTolerance * kTolerance) return id;
                    }
                }
            }
        }
        if (points.size() >= kOutputTriangles) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its output point budget"};
        }
        cells_[{x, y, z}].push_back(points.size());
        points.push_back(point);
        return points.size() - 1U;
    }

    std::vector<Vec3d> points;

private:
    std::map<std::array<std::int64_t, 3>, std::vector<std::size_t>> cells_;
};

struct StitchPoint {
    std::size_t index;
    Vec3d weight;
};

struct OutputTriangle {
    std::array<StitchPoint, 3> corners;
    Vec3d normal;
    std::size_t origin;
    bool cut;
};

std::vector<OutputTriangle> stitch(const Polygons& polygons, PointWeld& weld, WorkBudget& work) {
    std::vector<std::vector<StitchPoint>> loops;
    for (const auto& polygon : polygons) {
        auto& loop = loops.emplace_back();
        for (const auto& point : polygon.loop) loop.push_back({weld.insert(point.position), point.weight});
    }
    const auto boundary_points = weld.points.size();
    std::vector<OutputTriangle> triangles;
    for (std::size_t p = 0; p < polygons.size(); ++p) {
        const auto& polygon = polygons[p];
        const auto& raw = loops[p];
        std::vector<StitchPoint> loop;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const auto a = raw[i];
            const auto b = raw[(i + 1U) % raw.size()];
            if (a.index == b.index) continue;
            loop.push_back(a);
            const auto origin = weld.points[a.index];
            const auto segment = weld.points[b.index] - origin;
            const auto length2 = segment.length_squared();
            std::vector<std::pair<double, std::size_t>> extra;
            work.spend(boundary_points);
            for (std::size_t candidate = 0; candidate < boundary_points; ++candidate) {
                if (candidate == a.index || candidate == b.index) continue;
                const auto delta = weld.points[candidate] - origin;
                const auto t = dot(delta, segment) / length2;
                if (t > 0.0 && t < 1.0 &&
                    (delta - segment * t).length_squared() <= kTolerance * kTolerance) extra.emplace_back(t, candidate);
            }
            std::sort(extra.begin(), extra.end());
            for (const auto& [t, index] : extra) loop.push_back({index, a.weight + (b.weight - a.weight) * t});
        }
        if (loop.size() < 3U) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean produced an unresolved narrow fragment"};
        }
        const auto add = [&](StitchPoint a, StitchPoint b, StitchPoint c) {
            if (triangles.size() == kOutputTriangles) {
                throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds its output triangle budget"};
            }
            const auto n = cross(weld.points[b.index] - weld.points[a.index], weld.points[c.index] - weld.points[a.index]);
            if (dot(n, polygon.plane.normal) <= kTolerance * kTolerance) {
                throw Refusal{core::ErrorCode::unsupported, "mesh Boolean produced a degenerate stitched surface"};
            }
            triangles.push_back({{a, b, c}, polygon.plane.normal, polygon.origin, polygon.cut});
        };
        if (loop.size() == 3U) {
            add(loop[0], loop[1], loop[2]);
        } else {
            Vec3d center{}, weight{};
            for (const auto point : raw) {
                center = center + weld.points[point.index];
                weight = weight + point.weight;
            }
            const auto reciprocal = 1.0 / static_cast<double>(raw.size());
            const StitchPoint middle{weld.insert(center * reciprocal), weight * reciprocal};
            for (std::size_t i = 0; i < loop.size(); ++i) add(middle, loop[i], loop[(i + 1U) % loop.size()]);
        }
    }
    return triangles;
}

bool derived_normals(const attributes::AttributeLayerDescriptor& descriptor) {
    return descriptor.id == "cartographer.normal0" && descriptor.domain == Domain::corner && descriptor.type == Type::vec3;
}

void admit_payload(const EditableMesh& source) {
    const auto& uv_sets = source.uv_sets().descriptors();
    if (source.attributes().find(kMaterialRegion) && source.attributes().find(kConditionRegion)) {
        throw Refusal{core::ErrorCode::validation_failed, "Boolean target has ambiguous material regions"};
    }
    for (const auto& [name, layer] : source.attributes().layers()) {
        const auto& descriptor = layer.descriptor;
        const bool face_region = (name == kMaterialRegion || name == kConditionRegion) &&
            descriptor.domain == Domain::face && descriptor.type == Type::uint32;
        const bool edge_flags = descriptor.domain == Domain::edge && descriptor.type == Type::boolean &&
            (name == kEdgeSharpLayerId || std::any_of(uv_sets.begin(), uv_sets.end(), [&](const auto& entry) {
                return name == attributes::uv_seam_attribute_id(entry.first);
            }));
        const bool uv = descriptor.domain == Domain::corner && descriptor.type == Type::vec2 &&
            std::any_of(uv_sets.begin(), uv_sets.end(), [&](const auto& entry) { return name == entry.second.layer_id; });
        if (!face_region && !edge_flags && !uv && !derived_normals(descriptor)) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean has no transfer rule for target attribute " + name};
        }
    }
}

core::Vec2d cut_uv(Vec3d position, Vec3d normal) {
    const auto x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
    if (x >= y && x >= z) return {position.y, position.z};
    if (y >= z) return {position.z, position.x};
    return {position.x, position.y};
}

core::Result<void> transfer_payload(EditableMesh& result, const EditableMesh& target, const Operand& operand,
    const TopologySnapshot& topology, const std::vector<OutputTriangle>& triangles, const PointWeld& weld,
    const MeshSubtractOptions& options, WorkBudget& work) {
    const auto cut_region = options.cut_material_region;
    attributes::AttributeSet payload;
    auto add_layer = [&](attributes::AttributeLayer layer) {
        if (auto count = payload.set_domain_count(layer.descriptor.domain, layer.values.size()); !count) return count;
        return payload.add_layer(std::move(layer));
    };
    std::map<HalfEdgeId, FaceId> half_faces;
    for (const auto& side : topology.half_edges) half_faces.emplace(side.id, side.face);
    std::vector<attributes::AttributeValue> cut_creases;
    for (const auto& edge : topology.edges) {
        const auto& a = triangles[half_faces.at(edge.first_half_edge).value - 1U];
        const auto& b = triangles[half_faces.at(*edge.second_half_edge).value - 1U];
        constexpr double cos_30_degrees = 0.8660254037844386;
        const double alignment = dot(a.normal, b.normal);
        const bool sharp_rim = a.cut != b.cut && alignment < 1.0 - kTolerance;
        const bool sharp_cutter_corner = a.cut && b.cut && alignment < cos_30_degrees;
        cut_creases.emplace_back(sharp_rim || sharp_cutter_corner);
    }
    bool transferred_region = false;
    bool transferred_sharpness = false;
    for (const auto& [name, layer] : target.attributes().layers()) {
        if (derived_normals(layer.descriptor)) continue;
        attributes::AttributeLayer output{layer.descriptor, {}};
        if (layer.descriptor.domain == Domain::face) {
            transferred_region = true;
            for (const auto& tri : triangles) {
                output.values.push_back(tri.cut ? attributes::AttributeValue{cut_region}
                                               : layer.values[operand.face_index[tri.origin]]);
            }
        } else if (layer.descriptor.domain == Domain::edge) {
            const bool sharp = name == kEdgeSharpLayerId;
            transferred_sharpness |= sharp;
            std::map<VertexId, Vec3d> positions;
            for (std::size_t i = 0; i < operand.mesh.positions.size(); ++i) {
                positions.emplace(operand.mesh.vertex_ids[i], operand.mesh.positions[i]);
            }
            std::vector<std::pair<Vec3d, Vec3d>> marked;
            for (std::size_t i = 0; i < operand.edges.size(); ++i) {
                const auto& edge = operand.edges[i];
                if (std::get<bool>(layer.values[i])) marked.emplace_back(positions.at(edge.first), positions.at(edge.second));
            }
            for (const auto& edge : topology.edges) {
                const auto first = weld.points[edge.first.value - 1U];
                const auto second = weld.points[edge.second.value - 1U];
                work.spend(marked.size());
                const bool inherited = std::any_of(marked.begin(), marked.end(), [&](const auto& segment) {
                    const auto v = segment.second - segment.first;
                    const auto distance_to_segment = [&](Vec3d p) {
                        const auto d = p - segment.first;
                        const auto t = std::clamp(dot(d, v) / v.length_squared(), 0.0, 1.0);
                        return (d - v * t).length_squared();
                    };
                    return distance_to_segment(first) <= kTolerance * kTolerance &&
                           distance_to_segment(second) <= kTolerance * kTolerance;
                });
                const bool cut_crease = sharp && std::get<bool>(cut_creases[output.values.size()]);
                output.values.emplace_back(inherited || cut_crease);
            }
        } else {
            for (const auto& corner : topology.corners) {
                const auto& tri = triangles[corner.face.value - 1U];
                if (tri.cut) {
                    const auto position = result.find_vertex(corner.vertex)->position;
                    const auto uv = options.project_cut_uv ? options.project_cut_uv(position, tri.normal)
                                                           : cut_uv(position, tri.normal);
                    if (!uv.finite()) {
                        return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                            "cut UV projection produced a non-finite coordinate"));
                    }
                    output.values.emplace_back(uv);
                    continue;
                }
                const auto point = std::find_if(tri.corners.begin(), tri.corners.end(),
                    [&](const StitchPoint& item) { return item.index + 1U == corner.vertex.value; });
                const auto uv = [&](std::size_t index) {
                    const auto vertex_id = operand.mesh.vertex_ids[operand.mesh.indices[tri.origin * 3U + index]];
                    const auto source_corner = operand.corners.at({operand.mesh.triangle_faces[tri.origin], vertex_id});
                    return std::get<core::Vec2d>(layer.values[source_corner]);
                };
                output.values.emplace_back(uv(0) * point->weight.x + uv(1) * point->weight.y + uv(2) * point->weight.z);
            }
        }
        if (auto added = add_layer(std::move(output)); !added) return added;
    }
    if (!transferred_region && cut_region != 0U) {
        attributes::AttributeLayer regions{{std::string(kMaterialRegion), Domain::face, Type::uint32}, {}};
        for (const auto& tri : triangles) regions.values.emplace_back(tri.cut ? cut_region : 0U);
        if (auto added = add_layer(std::move(regions)); !added) return added;
    }
    if (!transferred_sharpness && std::any_of(cut_creases.begin(), cut_creases.end(),
            [](const auto& crease) { return std::get<bool>(crease); })) {
        if (auto added = add_layer({{std::string(kEdgeSharpLayerId), Domain::edge, Type::boolean},
                std::move(cut_creases)}); !added) return added;
    }
    if (payload.layers().empty()) return core::Result<void>::success();
    return result.set_attribute_payload(std::move(payload), target.uv_sets());
}

} // namespace

core::Result<EditableMesh> boolean_mesh(const EditableMesh& target, const EditableMesh& cutter,
    MeshBooleanOperation operation, const MeshSubtractOptions& options, std::vector<FaceId>* first_operand_faces) {
    try {
        if (operation != MeshBooleanOperation::subtract && operation != MeshBooleanOperation::unite &&
            operation != MeshBooleanOperation::intersect) {
            throw Refusal{core::ErrorCode::invalid_argument, "unknown mesh Boolean operation"};
        }
        const auto usable = [](const core::Transform& pose) {
            return pose.finite() && pose.scale.x != 0.0 && pose.scale.y != 0.0 && pose.scale.z != 0.0;
        };
        if (!usable(options.target_world) || !usable(options.cutter_world)) {
            throw Refusal{core::ErrorCode::invalid_argument, "mesh Boolean requires invertible operand transforms"};
        }
        admit_payload(target);
        auto a = prepare(target);
        auto b = prepare(cutter);
        const auto& target_pose = options.target_world;
        const auto& cutter_pose = options.cutter_world;
        const auto q = target_pose.rotation.normalized();
        const core::Quaternion inverse{-q.x, -q.y, -q.z, q.w};
        auto bounds = a.mesh.bounds;
        for (auto& point : b.mesh.positions) {
            const auto placed = inverse.rotate(cutter_pose.translation - target_pose.translation +
                cutter_pose.rotation.rotate(core::componentwise_multiply(cutter_pose.scale, point)));
            point = {placed.x / target_pose.scale.x, placed.y / target_pose.scale.y, placed.z / target_pose.scale.z};
            if (!point.finite()) throw Refusal{core::ErrorCode::invalid_argument, "mesh Boolean transform exceeds coordinate range"};
            bounds.include(point);
        }
        const auto extent = bounds.maximum - bounds.minimum;
        const double scale = std::max({extent.x, extent.y, extent.z});
        if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(1.0 / scale)) {
            throw Refusal{core::ErrorCode::invalid_argument, "mesh Boolean has invalid combined bounds"};
        }
        const auto center = bounds.minimum + extent * 0.5;
        for (auto* operand : {&a, &b}) {
            for (auto& point : operand->mesh.positions) point = (point - center) * (1.0 / scale);
        }
        const auto reflected = [](Vec3d s) { return ((s.x < 0) != (s.y < 0)) != (s.z < 0); };
        WorkBudget work;
        SolidTree target_tree, cutter_tree;
        double target_volume, cutter_volume;
        target_tree.build(polygons_from(a.mesh, false, false, target_volume), work);
        cutter_tree.build(polygons_from(b.mesh, true, reflected(target_pose.scale) != reflected(cutter_pose.scale),
            cutter_volume), work);

        switch (operation) {
        case MeshBooleanOperation::subtract:
            target_tree.invert();
            target_tree.clip_to(cutter_tree, work);
            cutter_tree.clip_to(target_tree, work);
            cutter_tree.invert();
            cutter_tree.clip_to(target_tree, work);
            cutter_tree.invert();
            break;
        case MeshBooleanOperation::unite:
            target_tree.clip_to(cutter_tree, work);
            cutter_tree.clip_to(target_tree, work);
            cutter_tree.invert();
            cutter_tree.clip_to(target_tree, work);
            cutter_tree.invert();
            break;
        case MeshBooleanOperation::intersect:
            target_tree.invert();
            cutter_tree.clip_to(target_tree, work);
            cutter_tree.invert();
            target_tree.clip_to(cutter_tree, work);
            cutter_tree.clip_to(target_tree, work);
            break;
        }
        Polygons fragments;
        cutter_tree.collect(fragments);
        target_tree.build(std::move(fragments), work);
        if (operation != MeshBooleanOperation::unite) target_tree.invert();
        fragments.clear();
        target_tree.collect(fragments);

        PointWeld weld;
        const auto triangles = stitch(fragments, weld, work);
        double result_volume = 0.0;
        for (const auto& tri : triangles) {
            result_volume += dot(weld.points[tri.corners[0].index],
                cross(weld.points[tri.corners[1].index], weld.points[tri.corners[2].index])) / 6.0;
        }
        const double volume_tolerance = kTolerance * target_volume;
        const double combined_tolerance = kTolerance * (target_volume + cutter_volume);
        const bool admissible_volume = std::isfinite(result_volume) && [&] {
            switch (operation) {
            case MeshBooleanOperation::subtract:
                return result_volume > volume_tolerance && result_volume < target_volume - volume_tolerance &&
                    target_volume - result_volume <= cutter_volume + volume_tolerance;
            case MeshBooleanOperation::unite:
                return result_volume > target_volume + volume_tolerance && result_volume >= cutter_volume - combined_tolerance &&
                    result_volume <= target_volume + cutter_volume + combined_tolerance;
            case MeshBooleanOperation::intersect:
                return result_volume > volume_tolerance && result_volume < target_volume - volume_tolerance &&
                    result_volume <= cutter_volume + kTolerance * cutter_volume;
            }
            return false;
        }();
        if (!admissible_volume) {
            throw Refusal{core::ErrorCode::invalid_argument, "mesh Boolean requires a measurable, changed closed result"};
        }

        std::vector<Vertex> vertices;
        for (const auto point : weld.points) {
            const auto position = center + point * scale;
            const auto round_trip = (position - center) * (1.0 / scale);
            if (!position.finite() || (round_trip - point).length_squared() > kTolerance * kTolerance) {
                throw Refusal{core::ErrorCode::unsupported, "mesh Boolean exceeds target-local coordinate precision"};
            }
            vertices.push_back({VertexId{vertices.size() + 1U}, position});
        }
        std::vector<Face> faces;
        for (const auto& tri : triangles) {
            const auto& v = tri.corners;
            faces.push_back({FaceId{faces.size() + 1U},
                {VertexId{v[0].index + 1U}, VertexId{v[1].index + 1U}, VertexId{v[2].index + 1U}}});
        }
        EditableMesh result;
        if (auto inserted = result.insert_bulk(std::move(vertices), std::move(faces)); !inserted) {
            return MeshResult::failure(inserted.error().with_context("Boolean output mesh"));
        }
        auto topology = result.topology();
        if (!topology) return MeshResult::failure(topology.error());
        if (!closed_surface(topology.value(), result.vertex_count())) {
            throw Refusal{core::ErrorCode::unsupported, "mesh Boolean could not stitch a closed manifold surface"};
        }
        if (auto transferred = transfer_payload(result, target, a, topology.value(), triangles, weld, options, work);
            !transferred) return MeshResult::failure(transferred.error());
        if (first_operand_faces) {
            std::vector<FaceId> sources;
            sources.reserve(triangles.size());
            for (const auto& tri : triangles)
                sources.push_back(tri.cut ? FaceId{} : a.mesh.triangle_faces[tri.origin]);
            *first_operand_faces = std::move(sources);
        }
        return MeshResult::success(std::move(result));
    } catch (const Refusal& refusal) {
        return MeshResult::failure(core::Diagnostic(refusal.code, refusal.message));
    }
}

core::Result<EditableMesh> subtract_mesh(
    const EditableMesh& target, const EditableMesh& cutter, const MeshSubtractOptions& options) {
    return boolean_mesh(target, cutter, MeshBooleanOperation::subtract, options);
}

} // namespace carto::geometry
