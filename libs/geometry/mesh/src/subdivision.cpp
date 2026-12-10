#include <carto/geometry/subdivision.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace carto::geometry {
namespace {

using MeshResult = core::Result<EditableMesh>;
using Domain = attributes::AttributeDomain;
using Type = attributes::AttributeType;
using EdgeKey = std::pair<VertexId, VertexId>;

MeshResult refuse(core::ErrorCode code, std::string reason) {
    return MeshResult::failure(core::Diagnostic(code, std::move(reason)));
}

EdgeKey edge_key(VertexId first, VertexId second) {
    return {std::min(first, second), std::max(first, second)};
}

void add_scaled(core::Vec4d& result, core::Vec4d value, double weight) {
    result.x += value.x * weight; result.y += value.y * weight;
    result.z += value.z * weight; result.w += value.w * weight;
}

struct VertexNeighborhood {
    std::vector<std::size_t> edges;
    std::vector<std::size_t> faces;
};

struct SourceEdge {
    std::size_t first, second;
    std::vector<std::size_t> faces;
    bool crease;
};

struct QuadOrigin {
    std::size_t face, corner;
};

bool admitted_layer(const EditableMesh& source, const attributes::AttributeLayerDescriptor& layer) {
    const auto& sets = source.uv_sets().descriptors();
    if (layer.id == "cartographer.normal0") return layer.domain == Domain::corner && layer.type == Type::vec3;
    if (layer.id == kEdgeSharpLayerId) return layer.domain == Domain::edge && layer.type == Type::boolean;
    if (layer.domain == Domain::vertex && layer.type == Type::color4) return true;
    if (layer.domain == Domain::edge && layer.type == Type::boolean) {
        return std::any_of(sets.begin(), sets.end(), [&](const auto& item) {
            return attributes::uv_seam_attribute_id(item.first) == layer.id;
        });
    }
    if (layer.domain == Domain::corner) {
        if (layer.type == Type::color4) return true;
        return layer.type == Type::vec2 && std::any_of(sets.begin(), sets.end(), [&](const auto& item) {
                return item.second.layer_id == layer.id;
            });
    }
    const bool scoped_metadata = layer.type == Type::object_id || layer.type == Type::vertex_id ||
        layer.type == Type::vec2 || layer.type == Type::vec3 || layer.type == Type::vec4;
    return (layer.domain == Domain::face || layer.domain == Domain::object) && !scoped_metadata;
}

// Edges alone can be manifold while a vertex is shared by disconnected fans.
// Verify that every face incident to this point is connected through those edges.
bool connected_fan(const VertexNeighborhood& vertex, const std::vector<SourceEdge>& edges) {
    if (vertex.faces.empty()) return false;
    std::map<std::size_t, std::vector<std::size_t>> adjacent;
    std::size_t boundaries = 0U;
    for (const auto edge_index : vertex.edges) {
        const auto& edge = edges[edge_index];
        if (edge.faces.size() == 1U) {
            ++boundaries;
        } else if (edge.faces.size() == 2U) {
            adjacent[edge.faces[0]].push_back(edge.faces[1]);
            adjacent[edge.faces[1]].push_back(edge.faces[0]);
        } else {
            return false;
        }
    }
    if (boundaries != 0U && boundaries != 2U) return false;
    std::set<std::size_t> visited{vertex.faces.front()};
    std::vector<std::size_t> pending{vertex.faces.front()};
    for (std::size_t i = 0U; i < pending.size(); ++i) {
        if (const auto linked = adjacent.find(pending[i]); linked != adjacent.end()) {
            for (const auto face : linked->second) if (visited.insert(face).second) pending.push_back(face);
        }
    }
    return visited.size() == vertex.faces.size();
}

MeshResult subdivide_once(const EditableMesh& source, bool use_sharp_edges) {
    constexpr auto max_faces = SubdivisionOptions::max_faces;
    if (source.face_count() == 0U || source.face_count() > max_faces / 3U ||
        source.vertex_count() > max_faces || source.edge_count() > max_faces) {
        return refuse(core::ErrorCode::invalid_argument, "subdivision exceeds the surface topology budget");
    }
    for (const auto& [name, layer] : source.attributes().layers()) {
        if (!admitted_layer(source, layer.descriptor)) {
            return refuse(core::ErrorCode::unsupported, "subdivision has no transfer rule for attribute " + name);
        }
    }
    const auto faces = source.faces_sorted();
    std::size_t quads = 0U;
    for (const auto& face : faces) {
        if (face.vertices.size() < 3U || face.vertices.size() > max_faces - quads) {
            return refuse(core::ErrorCode::invalid_argument, "subdivision exceeds the child quad budget");
        }
        quads += face.vertices.size();
    }
    constexpr std::size_t max_attribute_values = 2'000'000U;
    std::size_t remaining_attributes = max_attribute_values;
    for (const auto& [name, layer] : source.attributes().layers()) {
        if (name == "cartographer.normal0") continue;
        auto count = layer.values.size();
        switch (layer.descriptor.domain) {
        case Domain::face: count = quads; break;
        case Domain::vertex: count = source.vertex_count() + source.edge_count() + source.face_count(); break;
        case Domain::corner: count = 4U * quads; break;
        case Domain::edge: count = 2U * source.edge_count() + quads; break;
        default: break;
        }
        if (count > remaining_attributes) {
            return refuse(core::ErrorCode::invalid_argument, "subdivision exceeds the transferred attribute budget");
        }
        remaining_attributes -= count;
    }
    const auto topology = source.topology();
    if (!topology) return MeshResult::failure(topology.error());
    const auto vertices = source.vertices_sorted();
    const auto& topology_edges = topology.value().edges;
    std::map<VertexId, std::size_t> vertex_index;
    for (std::size_t i = 0U; i < vertices.size(); ++i) vertex_index.emplace(vertices[i].id, i);
    std::vector<VertexNeighborhood> neighbors(vertices.size());
    std::map<EdgeKey, std::size_t> edge_index;
    std::vector<SourceEdge> edges;
    edges.reserve(topology_edges.size());
    const auto* sharp = source.attributes().find(kEdgeSharpLayerId);
    for (std::size_t i = 0U; i < topology_edges.size(); ++i) {
        const auto& edge = topology_edges[i];
        const auto first = vertex_index.at(edge.first), second = vertex_index.at(edge.second);
        edge_index.emplace(edge_key(edge.first, edge.second), i);
        const bool marked = sharp && use_sharp_edges && std::get<bool>(sharp->values[i]);
        edges.push_back({first, second, {}, marked});
        neighbors[first].edges.push_back(i);
        neighbors[second].edges.push_back(i);
    }
    std::vector<core::Vec3d> face_points;
    face_points.reserve(faces.size());
    for (std::size_t face = 0U; face < faces.size(); ++face) {
        const auto& boundary = faces[face].vertices;
        core::Vec3d center{};
        const auto weight = 1.0 / static_cast<double>(boundary.size());
        for (std::size_t i = 0U; i < boundary.size(); ++i) {
            const auto id = boundary[i], next = boundary[(i + 1U) % boundary.size()];
            const auto vertex = vertex_index.at(id);
            center = center + vertices[vertex].position * weight;
            neighbors[vertex].faces.push_back(face);
            edges[edge_index.at(edge_key(id, next))].faces.push_back(face);
        }
        face_points.push_back(center);
    }
    for (const auto& vertex : neighbors) {
        if (!connected_fan(vertex, edges)) return refuse(core::ErrorCode::unsupported, "subdivision requires manifold vertex fans");
    }
    for (auto& edge : edges) edge.crease = edge.crease || edge.faces.size() == 1U;

    const auto vertex_child = [](std::size_t index) { return VertexId{static_cast<std::uint64_t>(index + 1U)}; };
    const auto edge_child = [&](std::size_t index) { return vertex_child(vertices.size() + index); };
    const auto face_child = [&](std::size_t index) { return vertex_child(vertices.size() + edges.size() + index); };
    std::vector<Vertex> output_vertices;
    output_vertices.reserve(vertices.size() + edges.size() + faces.size());
    for (std::size_t i = 0U; i < vertices.size(); ++i) {
        const auto point = vertices[i].position;
        const auto& fan = neighbors[i];
        std::size_t creases = 0U;
        core::Vec3d crease_sum{}, edge_average{};
        const auto inverse_valence = 1.0 / static_cast<double>(fan.edges.size());
        for (const auto index : fan.edges) {
            const auto& edge = edges[index];
            const auto neighbor = vertices[edge.first == i ? edge.second : edge.first].position;
            edge_average = edge_average + (point * 0.5 + neighbor * 0.5) * inverse_valence;
            if (edge.crease) {
                ++creases;
                crease_sum = crease_sum + neighbor * 0.125;
            }
        }
        core::Vec3d moved = point;
        if (creases == 2U) {
            moved = point * 0.75 + crease_sum;
        } else if (creases < 2U) {
            core::Vec3d face_average{};
            const auto weight = 1.0 / static_cast<double>(fan.faces.size());
            for (const auto face : fan.faces) face_average = face_average + face_points[face] * weight;
            moved = point * (1.0 - 3.0 * inverse_valence) + face_average * inverse_valence +
                edge_average * (2.0 * inverse_valence);
        }
        output_vertices.push_back({vertex_child(i), moved});
    }
    std::map<EdgeKey, std::size_t> outgoing_edges;
    for (std::size_t i = 0U; i < edges.size(); ++i) {
        const auto& edge = edges[i];
        const auto first = vertices[edge.first].position, second = vertices[edge.second].position;
        const auto point = edge.crease ? first * 0.5 + second * 0.5 :
            first * 0.25 + second * 0.25 + face_points[edge.faces[0]] * 0.25 + face_points[edge.faces[1]] * 0.25;
        output_vertices.push_back({edge_child(i), point});
        outgoing_edges.emplace(edge_key(vertex_child(edge.first), edge_child(i)), i);
        outgoing_edges.emplace(edge_key(vertex_child(edge.second), edge_child(i)), i);
    }
    for (std::size_t i = 0U; i < faces.size(); ++i) output_vertices.push_back({face_child(i), face_points[i]});

    std::vector<QuadOrigin> origins;
    std::vector<Face> output_faces;
    origins.reserve(quads);
    output_faces.reserve(quads);
    for (std::size_t face = 0U; face < faces.size(); ++face) {
        const auto& loop = faces[face].vertices;
        for (std::size_t i = 0U; i < loop.size(); ++i) {
            const auto incoming = loop[(i + loop.size() - 1U) % loop.size()];
            const auto outgoing = loop[(i + 1U) % loop.size()];
            origins.push_back({face, i});
            output_faces.push_back({FaceId{static_cast<std::uint64_t>(origins.size())},
                {vertex_child(vertex_index.at(loop[i])), edge_child(edge_index.at(edge_key(loop[i], outgoing))),
                 face_child(face), edge_child(edge_index.at(edge_key(incoming, loop[i])))}});
        }
    }
    EditableMesh result;
    if (auto inserted = result.insert_bulk(std::move(output_vertices), std::move(output_faces)); !inserted) {
        return MeshResult::failure(inserted.error().with_context("subdivision quads"));
    }
    if (!source.has_attribute_payload()) return MeshResult::success(std::move(result));

    const auto new_topology = result.topology();
    if (!new_topology) return MeshResult::failure(new_topology.error());
    // Resolve stable corner identities once. Looking them up for every UV and
    // color layer makes the same topology work proportional to layer count.
    std::vector<std::vector<std::size_t>> source_corner_indices;
    std::vector<std::size_t> child_corner_slots;
    const bool has_face_varying = std::any_of(source.attributes().layers().begin(), source.attributes().layers().end(),
        [](const auto& entry) { return entry.first != "cartographer.normal0" && entry.second.descriptor.domain == Domain::corner; });
    if (has_face_varying) {
        std::map<std::pair<FaceId, VertexId>, std::size_t> source_corners;
        for (std::size_t i = 0U; i < topology.value().corners.size(); ++i) {
            const auto& corner = topology.value().corners[i];
            source_corners.emplace(std::pair{corner.face, corner.vertex}, i);
        }
        source_corner_indices.reserve(faces.size());
        for (const auto& face : faces) {
            auto& indices = source_corner_indices.emplace_back();
            indices.reserve(face.vertices.size());
            for (const auto vertex : face.vertices) indices.push_back(source_corners.at({face.id, vertex}));
        }
        child_corner_slots.reserve(new_topology.value().corners.size());
        for (const auto& corner : new_topology.value().corners) {
            const auto* face = result.find_face(corner.face);
            if (!face) return refuse(core::ErrorCode::invalid_state, "subdivision child corner has no face");
            const auto slot = std::find(face->vertices.begin(), face->vertices.end(), corner.vertex) - face->vertices.begin();
            if (slot < 0 || slot >= 4) return refuse(core::ErrorCode::invalid_state, "subdivision could not bind a child corner");
            child_corner_slots.push_back(static_cast<std::size_t>(slot));
        }
    }
    attributes::AttributeSet payload;
    for (const auto& [name, layer] : source.attributes().layers()) {
        if (name == "cartographer.normal0") continue;
        attributes::AttributeLayer output{layer.descriptor, {}};
        switch (layer.descriptor.domain) {
        case Domain::vertex: output.values.reserve(result.vertex_count()); break;
        case Domain::face: output.values.reserve(origins.size()); break;
        case Domain::edge: output.values.reserve(new_topology.value().edges.size()); break;
        case Domain::corner: output.values.reserve(new_topology.value().corners.size()); break;
        default: break;
        }
        switch (layer.descriptor.domain) {
        case Domain::object:
            output.values = layer.values;
            break;
        case Domain::face:
            for (const auto origin : origins) output.values.push_back(layer.values[origin.face]);
            break;
        case Domain::vertex: {
            const auto color = [&](std::size_t vertex) { return std::get<core::Vec4d>(layer.values[vertex]); };
            std::vector<core::Vec4d> face_colors(faces.size());
            for (std::size_t face = 0U; face < faces.size(); ++face) {
                const auto weight = 1.0 / static_cast<double>(faces[face].vertices.size());
                for (const auto vertex : faces[face].vertices)
                    add_scaled(face_colors[face], color(vertex_index.at(vertex)), weight);
            }
            for (std::size_t i = 0U; i < vertices.size(); ++i) {
                const auto point = color(i);
                const auto& fan = neighbors[i];
                std::size_t creases = 0U;
                core::Vec4d crease_sum{}, edge_average{};
                const auto inverse_valence = 1.0 / static_cast<double>(fan.edges.size());
                for (const auto index : fan.edges) {
                    const auto& edge = edges[index];
                    const auto neighbor = color(edge.first == i ? edge.second : edge.first);
                    add_scaled(edge_average, point, 0.5 * inverse_valence);
                    add_scaled(edge_average, neighbor, 0.5 * inverse_valence);
                    if (edge.crease) { ++creases; add_scaled(crease_sum, neighbor, 0.125); }
                }
                core::Vec4d moved{};
                if (creases == 2U) {
                    add_scaled(moved, point, 0.75); add_scaled(moved, crease_sum, 1.0);
                } else if (creases < 2U) {
                    core::Vec4d face_average{};
                    const auto weight = 1.0 / static_cast<double>(fan.faces.size());
                    for (const auto face : fan.faces) add_scaled(face_average, face_colors[face], weight);
                    add_scaled(moved, point, 1.0 - 3.0 * inverse_valence);
                    add_scaled(moved, face_average, inverse_valence);
                    add_scaled(moved, edge_average, 2.0 * inverse_valence);
                } else {
                    moved = point;
                }
                output.values.emplace_back(moved);
            }
            for (const auto& edge : edges) {
                core::Vec4d midpoint{};
                const auto weight = edge.crease ? 0.5 : 0.25;
                add_scaled(midpoint, color(edge.first), weight);
                add_scaled(midpoint, color(edge.second), weight);
                if (!edge.crease) {
                    add_scaled(midpoint, face_colors[edge.faces[0]], 0.25);
                    add_scaled(midpoint, face_colors[edge.faces[1]], 0.25);
                }
                output.values.emplace_back(midpoint);
            }
            for (const auto color_value : face_colors) output.values.emplace_back(color_value);
            break;
        }
        case Domain::edge:
            for (const auto& edge : new_topology.value().edges) {
                const auto origin = outgoing_edges.find(edge_key(edge.first, edge.second));
                output.values.emplace_back(origin != outgoing_edges.end() &&
                    std::get<bool>(layer.values[origin->second]));
            }
            break;
        case Domain::corner: {
            if (layer.descriptor.type == Type::color4) {
                const auto color = [&](std::size_t face, std::size_t corner) {
                    return std::get<core::Vec4d>(layer.values[source_corner_indices[face][corner]]);
                };
                std::vector<core::Vec4d> centers(faces.size());
                for (std::size_t face = 0U; face < faces.size(); ++face) {
                    const auto count = faces[face].vertices.size();
                    for (std::size_t i = 0U; i < count; ++i) {
                        add_scaled(centers[face], color(face, i), 1.0 / static_cast<double>(count));
                    }
                }
                for (std::size_t index = 0U; index < new_topology.value().corners.size(); ++index) {
                    const auto& corner = new_topology.value().corners[index];
                    const auto origin = origins[corner.face.value - 1U];
                    const auto count = faces[origin.face].vertices.size();
                    const auto value = color(origin.face, origin.corner);
                    const auto slot = child_corner_slots[index];
                    core::Vec4d interpolated{};
                    switch (slot) {
                    case 0: interpolated = value; break;
                    case 1:
                        add_scaled(interpolated, value, 0.5);
                        add_scaled(interpolated, color(origin.face, (origin.corner + 1U) % count), 0.5);
                        break;
                    case 2: interpolated = centers[origin.face]; break;
                    case 3:
                        add_scaled(interpolated, value, 0.5);
                        add_scaled(interpolated, color(origin.face, (origin.corner + count - 1U) % count), 0.5);
                        break;
                    default: return refuse(core::ErrorCode::invalid_state, "subdivision could not bind a child color corner");
                    }
                    output.values.emplace_back(interpolated);
                }
                break;
            }
            const auto uv = [&](std::size_t face, std::size_t corner) {
                return std::get<core::Vec2d>(layer.values[source_corner_indices[face][corner]]);
            };
            std::vector<core::Vec2d> centers(faces.size());
            for (std::size_t face = 0U; face < faces.size(); ++face) {
                const auto count = faces[face].vertices.size();
                for (std::size_t i = 0U; i < count; ++i) {
                    centers[face] = centers[face] + uv(face, i) * (1.0 / static_cast<double>(count));
                }
            }
            for (std::size_t index = 0U; index < new_topology.value().corners.size(); ++index) {
                const auto& corner = new_topology.value().corners[index];
                const auto origin = origins[corner.face.value - 1U];
                const auto count = faces[origin.face].vertices.size();
                const auto value = uv(origin.face, origin.corner);
                const auto slot = child_corner_slots[index];
                switch (slot) {
                case 0: output.values.emplace_back(value); break;
                case 1: output.values.emplace_back(value * 0.5 + uv(origin.face, (origin.corner + 1U) % count) * 0.5); break;
                case 2: output.values.emplace_back(centers[origin.face]); break;
                case 3: output.values.emplace_back(value * 0.5 + uv(origin.face, (origin.corner + count - 1U) % count) * 0.5); break;
                default: return refuse(core::ErrorCode::invalid_state, "subdivision could not bind a child UV corner");
                }
            }
            break;
        }
        default:
            return refuse(core::ErrorCode::unsupported, "subdivision found an unsupported attribute domain");
        }
        if (auto count = payload.set_domain_count(layer.descriptor.domain, output.values.size()); !count) {
            return MeshResult::failure(count.error());
        }
        if (auto added = payload.add_layer(std::move(output)); !added) return MeshResult::failure(added.error());
    }
    if (auto applied = result.set_attribute_payload(std::move(payload), source.uv_sets()); !applied) {
        return MeshResult::failure(applied.error());
    }
    return MeshResult::success(std::move(result));
}

} // namespace

core::Result<EditableMesh> subdivide_mesh(const EditableMesh& source, const SubdivisionOptions& options) {
    if (options.levels == 0U || options.levels > SubdivisionOptions::max_levels) {
        return refuse(core::ErrorCode::invalid_argument, "subdivision supports one to three levels");
    }
    auto result = subdivide_once(source, options.use_sharp_edges);
    for (std::uint32_t level = 1U; result && level < options.levels; ++level) {
        result = subdivide_once(result.value(), options.use_sharp_edges);
    }
    if (result) {
        if (auto compiled = result.value().compile(); !compiled) return MeshResult::failure(compiled.error());
    }
    return result;
}

} // namespace carto::geometry
