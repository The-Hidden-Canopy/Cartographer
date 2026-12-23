#include <carto/geometry/solidify.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace carto::geometry {

using core::Diagnostic;
using core::ErrorCode;

core::Result<EditableMesh> solidify_mesh(const EditableMesh& source, const SolidifyOptions& options) {
    using Result = core::Result<EditableMesh>;
    const auto refuse = [](ErrorCode code, std::string message) {
        return Result::failure(Diagnostic(code, std::move(message)));
    };
    if (!std::isfinite(options.thickness) || options.thickness <= 0.0) {
        return refuse(ErrorCode::invalid_argument, "solidify thickness must be finite and positive");
    }
    if (!std::isfinite(options.offset) || options.offset < -1.0 || options.offset > 1.0) {
        return refuse(ErrorCode::invalid_argument, "solidify offset must lie in [-1, 1]");
    }
    if (source.face_count() == 0U || source.vertex_count() == 0U) {
        return refuse(ErrorCode::invalid_argument, "solidify requires an authored surface mesh");
    }
    if (source.has_attribute_payload()) {
        return refuse(ErrorCode::unsupported, "solidify does not transfer attribute payloads");
    }
    if (auto valid = source.validate(); !valid) return Result::failure(valid.error());

    const auto vertices = source.vertices_sorted();
    const auto faces = source.faces_sorted();

    std::map<VertexId, std::size_t> slot;
    std::uint64_t max_vertex = 0U;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        slot.emplace(vertices[i].id, i);
        if (vertices[i].id.value > max_vertex) max_vertex = vertices[i].id.value;
    }
    std::uint64_t max_face = 0U;
    for (const auto& face : faces) {
        if (face.id.value > max_face) max_face = face.id.value;
    }

    // Area-weighted normals (Newell) accumulated onto each vertex, and edge
    // use counts: one use is a boundary edge, more than two is non-manifold.
    std::vector<core::Vec3d> normals(vertices.size(), core::Vec3d{0.0, 0.0, 0.0});
    std::map<std::pair<VertexId, VertexId>, std::size_t> edge_uses;
    for (const auto& face : faces) {
        core::Vec3d newell{0.0, 0.0, 0.0};
        const std::size_t count = face.vertices.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto& a = vertices[slot.at(face.vertices[i])].position;
            const auto& b = vertices[slot.at(face.vertices[(i + 1U) % count])].position;
            newell.x += (a.y - b.y) * (a.z + b.z);
            newell.y += (a.z - b.z) * (a.x + b.x);
            newell.z += (a.x - b.x) * (a.y + b.y);
            auto key = face.vertices[i] < face.vertices[(i + 1U) % count]
                ? std::pair{face.vertices[i], face.vertices[(i + 1U) % count]}
                : std::pair{face.vertices[(i + 1U) % count], face.vertices[i]};
            if (++edge_uses[key] > 2U) {
                return refuse(ErrorCode::validation_failed, "solidify requires a manifold surface");
            }
        }
        for (const auto id : face.vertices) {
            auto& sum = normals[slot.at(id)];
            sum = sum + newell;
        }
    }

    std::size_t boundary_edges = 0U;
    for (const auto& [key, uses] : edge_uses) {
        if (uses == 1U) ++boundary_edges;
    }
    const std::size_t result_faces = 2U * faces.size() + boundary_edges;
    if (result_faces > SolidifyOptions::max_faces) {
        return refuse(ErrorCode::invalid_argument, "solidify result exceeds the face budget");
    }
    constexpr auto id_limit = std::numeric_limits<std::uint64_t>::max();
    if (max_vertex > id_limit / 2U || max_face > (id_limit - boundary_edges) / 2U) {
        return refuse(ErrorCode::invalid_argument, "solidify identifiers would overflow");
    }

    const double outer_distance = options.thickness * (1.0 + options.offset) * 0.5;
    const double inner_distance = -options.thickness * (1.0 - options.offset) * 0.5;
    const auto inner_id = [max_vertex](VertexId id) { return VertexId{max_vertex + id.value}; };

    std::vector<Vertex> out_vertices;
    out_vertices.reserve(2U * vertices.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto normal = normals[i];
        const double magnitude = normal.length();
        if (!std::isfinite(magnitude) || magnitude <= 1e-12) {
            return refuse(ErrorCode::validation_failed, "solidify requires a defined normal at every vertex");
        }
        const auto unit = normal * (1.0 / magnitude);
        const auto outer = vertices[i].position + unit * outer_distance;
        const auto inner = vertices[i].position + unit * inner_distance;
        if (!outer.finite() || !inner.finite()) {
            return refuse(ErrorCode::invalid_argument, "solidify coordinate overflowed");
        }
        out_vertices.push_back(Vertex{vertices[i].id, outer});
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto unit = normals[i] * (1.0 / normals[i].length());
        out_vertices.push_back(Vertex{inner_id(vertices[i].id), vertices[i].position + unit * inner_distance});
    }

    std::vector<Face> out_faces;
    out_faces.reserve(result_faces);
    for (const auto& face : faces) out_faces.push_back(face);
    for (const auto& face : faces) {
        Face inner{FaceId{max_face + face.id.value}, {}};
        inner.vertices.reserve(face.vertices.size());
        for (auto it = face.vertices.rbegin(); it != face.vertices.rend(); ++it) {
            inner.vertices.push_back(inner_id(*it));
        }
        out_faces.push_back(std::move(inner));
    }
    // A boundary half-edge o->d of the outer shell is closed by the quad
    // d, o, o', d', which runs opposite both shells' edges.
    std::uint64_t rim = 2U * max_face;
    for (const auto& face : faces) {
        const std::size_t count = face.vertices.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto o = face.vertices[i];
            const auto d = face.vertices[(i + 1U) % count];
            const auto key = o < d ? std::pair{o, d} : std::pair{d, o};
            if (edge_uses.at(key) != 1U) continue;
            out_faces.push_back(Face{FaceId{++rim}, {d, o, inner_id(o), inner_id(d)}});
        }
    }

    EditableMesh result;
    if (auto built = result.insert_bulk(std::move(out_vertices), std::move(out_faces)); !built) {
        return Result::failure(built.error().with_context("solidified geometry"));
    }
    return Result::success(std::move(result));
}

} // namespace carto::geometry
