#include <carto/production/render_mesh.hpp>

#include <carto/geometry/compiled_mesh.hpp>
#include <carto/project/project.hpp>
#include <carto/render/tangent.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <string_view>
#include <tuple>
#include <utility>

namespace carto::production {
namespace {

constexpr std::array<std::uint8_t, 12U> kMagic{
    'C', 'A', 'R', 'T', 'O', '_', 'R', 'M', 'E', 'S', 'H', 0U};
constexpr std::uint32_t kFlagUvs = 1U << 0U;
constexpr std::uint32_t kFlagTangents = 1U << 1U;
constexpr std::uint32_t kFlagMaterialSlots = 1U << 2U;
constexpr std::uint32_t kFlagUv1 = 1U << 3U;
constexpr std::uint32_t kFlagColor = 1U << 4U;
constexpr std::uint32_t kFlagAdditionalUvs = 1U << 5U;
constexpr std::uint32_t kKnownFlagsV1 = kFlagUvs | kFlagTangents | kFlagMaterialSlots;
constexpr std::uint32_t kKnownFlags =
    kKnownFlagsV1 | kFlagUv1 | kFlagColor;
constexpr std::uint32_t kKnownFlagsV4 = kKnownFlags | kFlagAdditionalUvs;
constexpr std::size_t kHeaderBytes = 80U;
constexpr std::size_t kBaseVertexBytes = 56U;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic not_found(std::string message) {
    return core::Diagnostic(core::ErrorCode::not_found, std::move(message));
}

bool safe_layer_id(std::string_view value) {
    return !value.empty() && value.size() <= 128U &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return byte >= 0x21U && byte <= 0x7eU;
        });
}

bool safe_project_identity(std::string_view value) {
    return !value.empty() && value.size() <= 128U &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == '.';
        });
}

std::optional<std::size_t> encoded_size(
    std::uint32_t vertex_count,
    std::uint32_t index_count,
    std::uint32_t submesh_count,
    std::uint32_t flags,
    std::uint32_t version,
    std::uint32_t additional_uv_set_count) {
    if (vertex_count == 0U || vertex_count > kMaxRenderMeshArtifactVertices ||
        index_count < 3U || index_count > kMaxRenderMeshArtifactIndices ||
        index_count % 3U != 0U || submesh_count == 0U ||
        submesh_count > kMaxRenderMeshArtifactSubmeshes) {
        return std::nullopt;
    }
    const std::uint32_t known_flags = version == 1U
        ? kKnownFlagsV1
        : (version == 2U || version == 3U)
            ? kKnownFlags
            : (version == 4U || version == 5U) ? kKnownFlagsV4 : 0U;
    const std::uint64_t uv_stream_count =
        ((flags & kFlagUvs) != 0U ? 1ULL : 0ULL) +
        ((flags & kFlagUv1) != 0U ? 1ULL : 0ULL) + additional_uv_set_count;
    if (known_flags == 0U || (flags & ~known_flags) != 0U ||
        ((flags & kFlagTangents) != 0U && (flags & kFlagUvs) == 0U) ||
        uv_stream_count > kMaxRenderMeshArtifactUvStreams ||
        (version < 4U && additional_uv_set_count != 0U) ||
        (version >= 4U &&
            (((flags & kFlagAdditionalUvs) != 0U) !=
                (additional_uv_set_count != 0U)))) {
        return std::nullopt;
    }

    std::uint64_t vertex_bytes = kBaseVertexBytes;
    if ((flags & kFlagUvs) != 0U) vertex_bytes += 16U;
    if ((flags & kFlagUv1) != 0U) vertex_bytes += 16U;
    vertex_bytes += static_cast<std::uint64_t>(additional_uv_set_count) * 16U;
    if ((flags & kFlagColor) != 0U) vertex_bytes += 32U;
    if ((flags & kFlagTangents) != 0U) vertex_bytes += 32U;
    const std::uint64_t submesh_bytes =
        8U + (((flags & kFlagMaterialSlots) != 0U) ? 4U : 0U);
    const std::uint64_t additional_uv_metadata_bytes = version >= 4U
        ? sizeof(std::uint32_t) +
            static_cast<std::uint64_t>(additional_uv_set_count) * sizeof(std::uint32_t) +
            (version >= 5U ? 2U * sizeof(std::uint64_t) : 0U)
        : 0U;
    const std::uint64_t total = static_cast<std::uint64_t>(kHeaderBytes) +
        additional_uv_metadata_bytes +
        static_cast<std::uint64_t>(vertex_count) * vertex_bytes +
        static_cast<std::uint64_t>(index_count) * sizeof(std::uint32_t) +
        static_cast<std::uint64_t>(index_count / 3U) * sizeof(std::uint64_t) +
        static_cast<std::uint64_t>(submesh_count) * submesh_bytes;
    if (total > kMaxRenderMeshArtifactBytes ||
        total > std::numeric_limits<std::size_t>::max()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(total);
}

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        output.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void append_u64(std::vector<std::uint8_t>& output, std::uint64_t value) {
    for (unsigned shift = 0U; shift < 64U; shift += 8U) {
        output.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void append_f64(std::vector<std::uint8_t>& output, double value) {
    append_u64(output, std::bit_cast<std::uint64_t>(value));
}

bool read_u32(std::span<const std::uint8_t> bytes, std::size_t& cursor, std::uint32_t& value) {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(value)) return false;
    value = 0U;
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        value |= static_cast<std::uint32_t>(bytes[cursor++]) << shift;
    }
    return true;
}

bool read_u64(std::span<const std::uint8_t> bytes, std::size_t& cursor, std::uint64_t& value) {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(value)) return false;
    value = 0U;
    for (unsigned shift = 0U; shift < 64U; shift += 8U) {
        value |= static_cast<std::uint64_t>(bytes[cursor++]) << shift;
    }
    return true;
}

bool read_f64(std::span<const std::uint8_t> bytes, std::size_t& cursor, double& value) {
    std::uint64_t encoded = 0U;
    if (!read_u64(bytes, cursor, encoded)) return false;
    value = std::bit_cast<double>(encoded);
    return true;
}

struct RenderVertexKey {
    std::uint64_t vertex_id = 0U;
    std::uint64_t normal_x = 0U;
    std::uint64_t normal_y = 0U;
    std::uint64_t normal_z = 0U;
    std::uint64_t uv0_u = 0U;
    std::uint64_t uv0_v = 0U;
    std::uint64_t uv1_u = 0U;
    std::uint64_t uv1_v = 0U;
    std::uint64_t color_r = 0U;
    std::uint64_t color_g = 0U;
    std::uint64_t color_b = 0U;
    std::uint64_t color_a = 0U;
    std::vector<std::uint64_t> additional_uv_bits;
    std::uint64_t tangent_x = 0U, tangent_y = 0U, tangent_z = 0U, tangent_w = 0U;

    [[nodiscard]] auto operator<=>(const RenderVertexKey&) const noexcept = default;
};

struct RenderTangentKey {
    std::uint64_t vertex_id = 0U;
    std::uint64_t normal_x = 0U;
    std::uint64_t normal_y = 0U;
    std::uint64_t normal_z = 0U;
    std::uint64_t uv0_u = 0U;
    std::uint64_t uv0_v = 0U;
    bool mirrored = false;

    [[nodiscard]] auto operator<=>(const RenderTangentKey&) const noexcept = default;
};

std::uint64_t canonical_f64_bits(double value) {
    return value == 0.0 ? 0U : std::bit_cast<std::uint64_t>(value);
}

bool same_vec3(core::Vec3d left, core::Vec3d right) {
    return left.x == right.x && left.y == right.y && left.z == right.z;
}

// Only the sign is needed. Scale the two determinant products by a common
// power of two before subtraction, rather than multiplying tiny authored UVs
// into zero. Scaling each product separately also handles anisotropic charts.
// Return no value when rounding prevents a sign certificate; upload must then
// refuse rather than equate an uncertain source chart with a collapsed one.
std::optional<int> uv_orientation(core::Vec2d a, core::Vec2d b, core::Vec2d c) {
    const auto first = b - a;
    const auto second = c - a;
    const auto sign = [](double value) { return (value > 0.0) - (value < 0.0); };
    const int first_sign = sign(first.x) * sign(second.y);
    const int second_sign = sign(first.y) * sign(second.x);
    if (first_sign != second_sign) return (first_sign > second_sign) ? 1 : -1;
    if (first_sign == 0) return 0;

    int ax_exponent = 0, by_exponent = 0, ay_exponent = 0, bx_exponent = 0;
    double ax = std::frexp(first.x, &ax_exponent);
    const double by = std::frexp(second.y, &by_exponent);
    double ay = std::frexp(first.y, &ay_exponent);
    const double bx = std::frexp(second.x, &bx_exponent);
    const int first_exponent = ax_exponent + by_exponent;
    const int second_exponent = ay_exponent + bx_exponent;
    const int common_exponent = std::max(first_exponent, second_exponent);
    ax = std::scalbn(ax, first_exponent - common_exponent);
    ay = std::scalbn(ay, second_exponent - common_exponent);
    const double second_product = ay * bx;
    // Compensate product rounding when the two normalized terms nearly cancel.
    const double determinant = std::fma(ax, by, -second_product) +
        std::fma(-ay, bx, second_product);
    const double magnitude = std::abs(ax * by) + std::abs(second_product);
    const double error_bound = 16.0 * std::numeric_limits<double>::epsilon() * magnitude;
    if (std::abs(determinant) > error_bound) return sign(determinant);

    // TwoDiff's residual detects information lost before the products were
    // scaled. A computed zero is proof of collinearity only when those edge
    // subtractions were exact as well. Other near-collinear cases fail closed.
    const auto difference_tail = [](double left, double right, double difference) {
        const double right_virtual = left - difference;
        const double left_virtual = difference + right_virtual;
        return (left - left_virtual) + (right_virtual - right);
    };
    if (determinant == 0.0 &&
        difference_tail(b.x, a.x, first.x) == 0.0 &&
        difference_tail(b.y, a.y, first.y) == 0.0 &&
        difference_tail(c.x, a.x, second.x) == 0.0 &&
        difference_tail(c.y, a.y, second.y) == 0.0) {
        return 0;
    }
    return std::nullopt;
}

RenderVertexKey render_vertex_key(const RenderMeshVertex& vertex) {
    RenderVertexKey result{
        vertex.source_vertex.value,
        canonical_f64_bits(vertex.normal.x),
        canonical_f64_bits(vertex.normal.y),
        canonical_f64_bits(vertex.normal.z),
        vertex.uv.has_value() ? canonical_f64_bits(vertex.uv->x) : 0U,
        vertex.uv.has_value() ? canonical_f64_bits(vertex.uv->y) : 0U,
        vertex.uv1.has_value() ? canonical_f64_bits(vertex.uv1->x) : 0U,
        vertex.uv1.has_value() ? canonical_f64_bits(vertex.uv1->y) : 0U,
        vertex.color.has_value() ? canonical_f64_bits(vertex.color->x) : 0U,
        vertex.color.has_value() ? canonical_f64_bits(vertex.color->y) : 0U,
        vertex.color.has_value() ? canonical_f64_bits(vertex.color->z) : 0U,
        vertex.color.has_value() ? canonical_f64_bits(vertex.color->w) : 0U,
        {},
        vertex.tangent.has_value() ? canonical_f64_bits(vertex.tangent->x) : 0U,
        vertex.tangent.has_value() ? canonical_f64_bits(vertex.tangent->y) : 0U,
        vertex.tangent.has_value() ? canonical_f64_bits(vertex.tangent->z) : 0U,
        vertex.tangent.has_value() ? canonical_f64_bits(vertex.tangent->w) : 0U,
    };
    result.additional_uv_bits.reserve(vertex.additional_uvs.size() * 2U);
    for (const auto uv : vertex.additional_uvs) {
        result.additional_uv_bits.push_back(canonical_f64_bits(uv.x));
        result.additional_uv_bits.push_back(canonical_f64_bits(uv.y));
    }
    return result;
}

RenderTangentKey render_tangent_key(
    geometry::VertexId vertex_id,
    core::Vec2d uv,
    core::Vec3d normal,
    bool mirrored) {
    return {
        vertex_id.value,
        canonical_f64_bits(normal.x),
        canonical_f64_bits(normal.y),
        canonical_f64_bits(normal.z),
        canonical_f64_bits(uv.x),
        canonical_f64_bits(uv.y),
        mirrored};
}

bool finite_array(std::span<const float> values) {
    return std::all_of(values.begin(), values.end(), [](float value) {
        return std::isfinite(value);
    });
}

std::optional<float> checked_float(double value) {
    constexpr double lowest = static_cast<double>(std::numeric_limits<float>::lowest());
    constexpr double highest = static_cast<double>(std::numeric_limits<float>::max());
    if (!std::isfinite(value) || value < lowest || value > highest) return std::nullopt;
    const float converted = static_cast<float>(value);
    if (!std::isfinite(converted)) return std::nullopt;
    return converted;
}

core::Result<RenderMeshBounds> calculate_bounds(
    const std::vector<RenderMeshVertex>& vertices,
    std::span<const std::uint32_t> indices) {
    if (vertices.empty() || indices.empty()) {
        return core::Result<RenderMeshBounds>::failure(validation(
            "render-mesh bounds require referenced vertices"));
    }
    RenderMeshBounds result;
    for (const std::uint32_t index : indices) {
        if (index >= vertices.size() || !vertices[index].position.finite()) {
            return core::Result<RenderMeshBounds>::failure(validation(
                "render-mesh bounds contain an invalid vertex reference"));
        }
        result.aabb.include(vertices[index].position);
    }
    if (!result.aabb.valid()) {
        return core::Result<RenderMeshBounds>::failure(validation(
            "render-mesh AABB is invalid"));
    }
    result.sphere_center = {
        (result.aabb.minimum.x + result.aabb.maximum.x) * 0.5,
        (result.aabb.minimum.y + result.aabb.maximum.y) * 0.5,
        (result.aabb.minimum.z + result.aabb.maximum.z) * 0.5,
    };
    double radius_squared = 0.0;
    for (const std::uint32_t index : indices) {
        const core::Vec3d offset = vertices[index].position - result.sphere_center;
        radius_squared = std::max(radius_squared, offset.length_squared());
    }
    if (!std::isfinite(radius_squared) || radius_squared < 0.0) {
        return core::Result<RenderMeshBounds>::failure(validation(
            "render-mesh bounding sphere is invalid"));
    }
    result.sphere_radius = std::sqrt(radius_squared);
    if (auto validation_result = result.validate(); !validation_result) {
        return core::Result<RenderMeshBounds>::failure(validation_result.error());
    }
    return core::Result<RenderMeshBounds>::success(result);
}

} // namespace

core::Result<void> validate_uv_triangle_projection(
    const std::array<core::Vec2d, 3U>& source,
    const std::array<core::Vec2d, 3U>& projected) {
    const auto finite_triangle = [](const auto& triangle) {
        return std::all_of(triangle.begin(), triangle.end(),
                   [](core::Vec2d uv) { return uv.finite(); }) &&
            (triangle[1U] - triangle[0U]).finite() &&
            (triangle[2U] - triangle[0U]).finite();
    };
    if (!finite_triangle(source) || !finite_triangle(projected)) {
        return core::Result<void>::failure(validation(
            "UV projection contains non-finite coordinates or edge differences"));
    }
    const auto source_orientation = uv_orientation(source[0U], source[1U], source[2U]);
    const auto projected_orientation = uv_orientation(projected[0U], projected[1U], projected[2U]);
    if (!source_orientation || !projected_orientation) {
        return core::Result<void>::failure(validation(
            "UV projection cannot certify authored UV orientation"));
    }
    if (*source_orientation != *projected_orientation) {
        return core::Result<void>::failure(validation(
            "UV projection collapses or changes authored UV orientation"));
    }
    return core::Result<void>::success();
}

core::Result<void> RenderMeshBounds::validate() const {
    if (!aabb.valid() || !sphere_center.finite() || !std::isfinite(sphere_radius) ||
        sphere_radius < 0.0 || sphere_center.x < aabb.minimum.x ||
        sphere_center.x > aabb.maximum.x || sphere_center.y < aabb.minimum.y ||
        sphere_center.y > aabb.maximum.y || sphere_center.z < aabb.minimum.z ||
        sphere_center.z > aabb.maximum.z) {
        return core::Result<void>::failure(validation(
            "render-mesh bounds are non-finite or internally inconsistent"));
    }
    return core::Result<void>::success();
}

core::Result<void> RenderMeshArtifact::validate() const {
    if (source_revision.exhausted() || mesh_revision.exhausted() || source_digest.is_zero()) {
        return core::Result<void>::failure(validation(
            "render-mesh artifact requires valid source and mesh identity"));
    }
    if (vertices.empty() || vertices.size() > kMaxRenderMeshArtifactVertices ||
        indices.size() < 3U || indices.size() > kMaxRenderMeshArtifactIndices ||
        indices.size() % 3U != 0U || triangle_faces.size() != indices.size() / 3U ||
        submeshes.empty() || submeshes.size() > kMaxRenderMeshArtifactSubmeshes ||
        additional_uv_set_ids.size() > kMaxRenderMeshArtifactUvStreams) {
        return core::Result<void>::failure(validation(
            "render-mesh artifact exceeds its bounds or has inconsistent topology"));
    }
    if (!std::is_sorted(additional_uv_set_ids.begin(), additional_uv_set_ids.end()) ||
        std::any_of(additional_uv_set_ids.begin(), additional_uv_set_ids.end(),
            [](attributes::UvSetId id) {
                return id == 0U || id > std::numeric_limits<std::uint32_t>::max();
            }) ||
        std::adjacent_find(additional_uv_set_ids.begin(),
            additional_uv_set_ids.end()) != additional_uv_set_ids.end()) {
        return core::Result<void>::failure(validation(
            "additional render-mesh UV-set identities must be nonzero, unique, sorted, and fit 32 bits"));
    }

    const bool has_uvs = vertices.front().uv.has_value();
    const bool has_uv1 = vertices.front().uv1.has_value();
    if ((uv_set_id && (!has_uvs || *uv_set_id == 0U)) ||
        (uv1_set_id && (!has_uv1 || *uv1_set_id == 0U)) ||
        (uv_set_id && uv1_set_id && *uv_set_id == *uv1_set_id) ||
        (uv_set_id && std::binary_search(additional_uv_set_ids.begin(), additional_uv_set_ids.end(), *uv_set_id)) ||
        (uv1_set_id && std::binary_search(additional_uv_set_ids.begin(), additional_uv_set_ids.end(), *uv1_set_id)))
        return core::Result<void>::failure(validation("render-mesh UV stream identities are inconsistent"));
    const std::size_t stream_count =
        (has_uvs ? 1U : 0U) + (has_uv1 ? 1U : 0U) + additional_uv_set_ids.size();
    if (stream_count > kMaxRenderMeshArtifactUvStreams) {
        return core::Result<void>::failure(validation(
            "render-mesh artifact exceeds its authored UV-stream bound"));
    }
    const bool has_color = vertices.front().color.has_value();
    const bool has_tangents = vertices.front().tangent.has_value();
    if (has_tangents && !has_uvs) {
        return core::Result<void>::failure(validation(
            "render-mesh tangents require authored UV coordinates"));
    }
    std::map<geometry::VertexId, core::Vec3d> source_vertex_positions;
    for (const RenderMeshVertex& vertex : vertices) {
        const double normal_length = vertex.normal.length();
        if (!vertex.source_vertex || !vertex.position.finite() || !vertex.normal.finite() ||
            !std::isfinite(normal_length) || std::abs(normal_length - 1.0) > 1e-6 ||
            vertex.uv.has_value() != has_uvs || vertex.tangent.has_value() != has_tangents ||
            vertex.uv1.has_value() != has_uv1 || vertex.color.has_value() != has_color ||
            vertex.additional_uvs.size() != additional_uv_set_ids.size() ||
            (vertex.uv.has_value() && !vertex.uv->finite()) ||
            (vertex.uv1.has_value() && !vertex.uv1->finite()) ||
            std::any_of(vertex.additional_uvs.begin(), vertex.additional_uvs.end(),
                [](core::Vec2d uv) { return !uv.finite(); }) ||
            (vertex.color.has_value() &&
             (!vertex.color->finite() || vertex.color->x < 0.0 || vertex.color->x > 1.0 ||
              vertex.color->y < 0.0 || vertex.color->y > 1.0 ||
              vertex.color->z < 0.0 || vertex.color->z > 1.0 ||
              vertex.color->w < 0.0 || vertex.color->w > 1.0))) {
            return core::Result<void>::failure(validation(
                "render-mesh vertex is invalid or has inconsistent attributes"));
        }
        const auto [source_position, inserted] = source_vertex_positions.emplace(
            vertex.source_vertex, vertex.position);
        if (!inserted && !same_vec3(source_position->second, vertex.position)) {
            return core::Result<void>::failure(validation(
                "attribute-split render vertices disagree about their source vertex geometry"));
        }
        if (vertex.tangent.has_value()) {
            const core::Vec4d tangent = *vertex.tangent;
            const core::Vec3d tangent_direction{tangent.x, tangent.y, tangent.z};
            if (!tangent.finite() || (tangent.w != -1.0 && tangent.w != 1.0) ||
                std::abs(tangent_direction.length() - 1.0) > 1e-5 ||
                std::abs(core::dot(vertex.normal, tangent_direction)) > 1e-5) {
                return core::Result<void>::failure(validation(
                    "render-mesh tangent frame is not finite and orthonormal"));
            }
        }
    }
    std::map<RenderVertexKey, std::uint32_t> canonical_vertices;
    std::uint32_t next_canonical_vertex = 0U;
    for (std::size_t triangle = 0U; triangle < triangle_faces.size(); ++triangle) {
        if (!triangle_faces[triangle]) {
            return core::Result<void>::failure(validation(
                "render-mesh artifact has a zero source-face identity"));
        }
        const std::size_t offset = triangle * 3U;
        const std::uint32_t first = indices[offset];
        const std::uint32_t second = indices[offset + 1U];
        const std::uint32_t third = indices[offset + 2U];
        if (first >= vertices.size() || second >= vertices.size() || third >= vertices.size() ||
            first == second || first == third || second == third) {
            return core::Result<void>::failure(validation(
                "render-mesh artifact contains an invalid triangle index"));
        }
        const core::Vec3d edge_one = vertices[second].position - vertices[first].position;
        const core::Vec3d edge_two = vertices[third].position - vertices[first].position;
        const core::Vec3d area_vector = core::cross(edge_one, edge_two);
        const double area_squared = area_vector.length_squared();
        if (!area_vector.finite() || !std::isfinite(area_squared) || area_squared <= 4e-24) {
            return core::Result<void>::failure(validation(
                "render-mesh artifact contains a degenerate triangle"));
        }
        for (const std::uint32_t vertex_index : {first, second, third}) {
            const RenderVertexKey key = render_vertex_key(vertices[vertex_index]);
            const auto [canonical, inserted] = canonical_vertices.emplace(
                key, next_canonical_vertex);
            if (inserted) {
                if (vertex_index != next_canonical_vertex) {
                    return core::Result<void>::failure(validation(
                        "render-mesh vertices are not in deterministic first-use order"));
                }
                ++next_canonical_vertex;
            } else if (vertex_index != canonical->second) {
                return core::Result<void>::failure(validation(
                    "render-mesh artifact redundantly splits an identical source/UV vertex"));
            }
        }
    }
    if (canonical_vertices.size() != vertices.size()) {
        return core::Result<void>::failure(validation(
            "render-mesh artifact contains unreferenced vertices"));
    }

    const bool has_material_slots = submeshes.front().material_slot.has_value();
    std::uint64_t next_index = 0U;
    std::optional<std::uint32_t> previous_slot;
    for (const RenderMeshSubmesh& submesh : submeshes) {
        if (submesh.index_count == 0U || submesh.index_count % 3U != 0U ||
            submesh.first_index != next_index ||
            submesh.material_slot.has_value() != has_material_slots) {
            return core::Result<void>::failure(validation(
                "render-mesh submesh ranges must be contiguous, non-empty, and consistent"));
        }
        if (has_material_slots) {
            if (previous_slot.has_value() &&
                submesh.material_slot.value() <= previous_slot.value()) {
                return core::Result<void>::failure(validation(
                    "render-mesh material slots must be unique and sorted"));
            }
            previous_slot = submesh.material_slot;
        }
        next_index += submesh.index_count;
    }
    if (next_index != indices.size() || (!has_material_slots && submeshes.size() != 1U)) {
        return core::Result<void>::failure(validation(
            "render-mesh submeshes do not cover the complete index stream"));
    }

    const std::uint32_t flags = (has_uvs ? kFlagUvs : 0U) |
        (has_uv1 ? kFlagUv1 : 0U) |
        (has_color ? kFlagColor : 0U) |
        (has_tangents ? kFlagTangents : 0U) |
        (has_material_slots ? kFlagMaterialSlots : 0U) |
        (!additional_uv_set_ids.empty() ? kFlagAdditionalUvs : 0U);
    if (!encoded_size(
            static_cast<std::uint32_t>(vertices.size()),
            static_cast<std::uint32_t>(indices.size()),
            static_cast<std::uint32_t>(submeshes.size()), flags,
            kRenderMeshArtifactFormatVersion,
            static_cast<std::uint32_t>(additional_uv_set_ids.size()))) {
        return core::Result<void>::failure(validation(
            "render-mesh artifact exceeds the serialized byte budget"));
    }
    return core::Result<void>::success();
}

core::Result<RenderMeshBounds> RenderMeshArtifact::bounds() const {
    if (auto result = validate(); !result) {
        return core::Result<RenderMeshBounds>::failure(result.error());
    }
    return calculate_bounds(vertices, indices);
}

core::Result<std::vector<RenderMeshBounds>> RenderMeshArtifact::submesh_bounds() const {
    if (auto result = validate(); !result) {
        return core::Result<std::vector<RenderMeshBounds>>::failure(result.error());
    }
    std::vector<RenderMeshBounds> result;
    result.reserve(submeshes.size());
    const std::span<const std::uint32_t> all_indices{indices};
    for (const RenderMeshSubmesh& submesh : submeshes) {
        const auto bounds_result = calculate_bounds(
            vertices,
            all_indices.subspan(submesh.first_index, submesh.index_count));
        if (!bounds_result) {
            return core::Result<std::vector<RenderMeshBounds>>::failure(
                bounds_result.error());
        }
        result.push_back(bounds_result.value());
    }
    return core::Result<std::vector<RenderMeshBounds>>::success(std::move(result));
}

core::Result<std::vector<std::uint8_t>> RenderMeshArtifact::serialize() const {
    if (auto result = validate(); !result) {
        return core::Result<std::vector<std::uint8_t>>::failure(result.error());
    }
    const bool has_uvs = vertices.front().uv.has_value();
    const bool has_uv1 = vertices.front().uv1.has_value();
    const bool has_color = vertices.front().color.has_value();
    const bool has_tangents = vertices.front().tangent.has_value();
    const bool has_material_slots = submeshes.front().material_slot.has_value();
    const std::uint32_t flags = (has_uvs ? kFlagUvs : 0U) |
        (has_uv1 ? kFlagUv1 : 0U) |
        (has_color ? kFlagColor : 0U) |
        (has_tangents ? kFlagTangents : 0U) |
        (has_material_slots ? kFlagMaterialSlots : 0U) |
        (!additional_uv_set_ids.empty() ? kFlagAdditionalUvs : 0U);
    const auto size = encoded_size(
        static_cast<std::uint32_t>(vertices.size()),
        static_cast<std::uint32_t>(indices.size()),
        static_cast<std::uint32_t>(submeshes.size()), flags,
        kRenderMeshArtifactFormatVersion,
        static_cast<std::uint32_t>(additional_uv_set_ids.size()));
    if (!size.has_value()) {
        return core::Result<std::vector<std::uint8_t>>::failure(validation(
            "render-mesh artifact exceeds the serialized byte budget"));
    }

    std::vector<std::uint8_t> output;
    output.reserve(size.value());
    output.insert(output.end(), kMagic.begin(), kMagic.end());
    append_u32(output, kRenderMeshArtifactFormatVersion);
    append_u32(output, flags);
    append_u64(output, source_revision.value());
    append_u64(output, mesh_revision.value());
    output.insert(output.end(), source_digest.bytes.begin(), source_digest.bytes.end());
    append_u32(output, static_cast<std::uint32_t>(vertices.size()));
    append_u32(output, static_cast<std::uint32_t>(indices.size()));
    append_u32(output, static_cast<std::uint32_t>(submeshes.size()));
    append_u32(output, static_cast<std::uint32_t>(additional_uv_set_ids.size()));
    for (const auto uv_set : additional_uv_set_ids)
        append_u32(output, static_cast<std::uint32_t>(uv_set));
    append_u64(output, uv_set_id.value_or(0U));
    append_u64(output, uv1_set_id.value_or(0U));
    for (const RenderMeshVertex& vertex : vertices) {
        append_u64(output, vertex.source_vertex.value);
        append_f64(output, vertex.position.x);
        append_f64(output, vertex.position.y);
        append_f64(output, vertex.position.z);
        append_f64(output, vertex.normal.x);
        append_f64(output, vertex.normal.y);
        append_f64(output, vertex.normal.z);
        if (has_uvs) {
            append_f64(output, vertex.uv->x);
            append_f64(output, vertex.uv->y);
        }
        if (has_uv1) {
            append_f64(output, vertex.uv1->x);
            append_f64(output, vertex.uv1->y);
        }
        for (const auto uv : vertex.additional_uvs) {
            append_f64(output, uv.x);
            append_f64(output, uv.y);
        }
        if (has_color) {
            append_f64(output, vertex.color->x);
            append_f64(output, vertex.color->y);
            append_f64(output, vertex.color->z);
            append_f64(output, vertex.color->w);
        }
        if (has_tangents) {
            append_f64(output, vertex.tangent->x);
            append_f64(output, vertex.tangent->y);
            append_f64(output, vertex.tangent->z);
            append_f64(output, vertex.tangent->w);
        }
    }
    for (const std::uint32_t index : indices) append_u32(output, index);
    for (const geometry::FaceId face : triangle_faces) append_u64(output, face.value);
    for (const RenderMeshSubmesh& submesh : submeshes) {
        if (has_material_slots) append_u32(output, submesh.material_slot.value());
        append_u32(output, submesh.first_index);
        append_u32(output, submesh.index_count);
    }
    return core::Result<std::vector<std::uint8_t>>::success(std::move(output));
}

core::Result<RenderMeshArtifact> RenderMeshArtifact::deserialize(
    std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kHeaderBytes || bytes.size() > kMaxRenderMeshArtifactBytes ||
        !std::equal(kMagic.begin(), kMagic.end(), bytes.begin())) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "render-mesh artifact header or size is invalid"));
    }

    std::size_t cursor = kMagic.size();
    std::uint32_t version = 0U;
    std::uint32_t flags = 0U;
    std::uint64_t source_revision = 0U;
    std::uint64_t mesh_revision = 0U;
    if (!read_u32(bytes, cursor, version) || !read_u32(bytes, cursor, flags) ||
        !read_u64(bytes, cursor, source_revision) ||
        !read_u64(bytes, cursor, mesh_revision)) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "render-mesh artifact header is truncated"));
    }
    const std::uint32_t known_flags = version == 1U
        ? kKnownFlagsV1
        : (version == 2U || version == 3U)
            ? kKnownFlags
            : (version == 4U || version == 5U) ? kKnownFlagsV4 : 0U;
    if (known_flags == 0U || (flags & ~known_flags) != 0U ||
        ((flags & kFlagTangents) != 0U && (flags & kFlagUvs) == 0U)) {
        return core::Result<RenderMeshArtifact>::failure(validation(
            "render-mesh artifact version or flags are unsupported"));
    }

    RenderMeshArtifact artifact;
    artifact.source_revision = core::Revision{source_revision};
    artifact.mesh_revision = core::Revision{mesh_revision};
    if (bytes.size() - cursor < artifact.source_digest.bytes.size()) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "render-mesh artifact source digest is truncated"));
    }
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
                artifact.source_digest.bytes.size(), artifact.source_digest.bytes.begin());
    cursor += artifact.source_digest.bytes.size();

    std::uint32_t vertex_count = 0U;
    std::uint32_t index_count = 0U;
    std::uint32_t submesh_count = 0U;
    if (!read_u32(bytes, cursor, vertex_count) || !read_u32(bytes, cursor, index_count) ||
        !read_u32(bytes, cursor, submesh_count)) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "render-mesh artifact counts are truncated"));
    }
    std::uint32_t additional_uv_set_count = 0U;
    if (version >= 4U) {
        if (!read_u32(bytes, cursor, additional_uv_set_count) ||
            static_cast<std::uint64_t>(additional_uv_set_count) +
                ((flags & kFlagUvs) != 0U ? 1ULL : 0ULL) +
                ((flags & kFlagUv1) != 0U ? 1ULL : 0ULL) >
                    kMaxRenderMeshArtifactUvStreams) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "render-mesh UV-set count is invalid, truncated, or over the stream bound"));
        }
        artifact.additional_uv_set_ids.reserve(additional_uv_set_count);
        for (std::uint32_t index = 0U; index < additional_uv_set_count; ++index) {
            std::uint32_t uv_set = 0U;
            if (!read_u32(bytes, cursor, uv_set)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh additional UV-set identities are truncated"));
            }
            artifact.additional_uv_set_ids.push_back(uv_set);
        }
        if (version >= 5U) {
            std::uint64_t uv0 = 0U, uv1 = 0U;
            if (!read_u64(bytes, cursor, uv0) || !read_u64(bytes, cursor, uv1))
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh primary UV identities are truncated"));
            if (uv0) artifact.uv_set_id = uv0;
            if (uv1) artifact.uv1_set_id = uv1;
        }
    }
    const auto expected = encoded_size(
        vertex_count, index_count, submesh_count, flags, version,
        additional_uv_set_count);
    if (!expected.has_value() || expected.value() != bytes.size()) {
        return core::Result<RenderMeshArtifact>::failure(validation(
            "render-mesh artifact counts disagree with its bounded payload"));
    }

    artifact.vertices.reserve(vertex_count);
    for (std::uint32_t index = 0U; index < vertex_count; ++index) {
        RenderMeshVertex vertex;
        std::uint64_t source_vertex = 0U;
        if (!read_u64(bytes, cursor, source_vertex) ||
            !read_f64(bytes, cursor, vertex.position.x) ||
            !read_f64(bytes, cursor, vertex.position.y) ||
            !read_f64(bytes, cursor, vertex.position.z) ||
            !read_f64(bytes, cursor, vertex.normal.x) ||
            !read_f64(bytes, cursor, vertex.normal.y) ||
            !read_f64(bytes, cursor, vertex.normal.z)) {
            return core::Result<RenderMeshArtifact>::failure(invalid(
                "render-mesh artifact vertex data is truncated"));
        }
        vertex.source_vertex = geometry::VertexId{source_vertex};
        if ((flags & kFlagUvs) != 0U) {
            core::Vec2d uv;
            if (!read_f64(bytes, cursor, uv.x) || !read_f64(bytes, cursor, uv.y)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh artifact UV data is truncated"));
            }
            vertex.uv = uv;
        }
        if ((flags & kFlagUv1) != 0U) {
            core::Vec2d uv1;
            if (!read_f64(bytes, cursor, uv1.x) || !read_f64(bytes, cursor, uv1.y)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh artifact UV1 data is truncated"));
            }
            vertex.uv1 = uv1;
        }
        vertex.additional_uvs.reserve(additional_uv_set_count);
        for (std::uint32_t uv_index = 0U;
             uv_index < additional_uv_set_count; ++uv_index) {
            core::Vec2d uv;
            if (!read_f64(bytes, cursor, uv.x) || !read_f64(bytes, cursor, uv.y)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh additional UV coordinate data is truncated"));
            }
            vertex.additional_uvs.push_back(uv);
        }
        if ((flags & kFlagColor) != 0U) {
            core::Vec4d color;
            if (!read_f64(bytes, cursor, color.x) || !read_f64(bytes, cursor, color.y) ||
                !read_f64(bytes, cursor, color.z) || !read_f64(bytes, cursor, color.w)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh artifact vertex-color data is truncated"));
            }
            vertex.color = color;
        }
        if ((flags & kFlagTangents) != 0U) {
            core::Vec4d tangent;
            if (!read_f64(bytes, cursor, tangent.x) || !read_f64(bytes, cursor, tangent.y) ||
                !read_f64(bytes, cursor, tangent.z) || !read_f64(bytes, cursor, tangent.w)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh artifact tangent data is truncated"));
            }
            vertex.tangent = tangent;
        }
        artifact.vertices.push_back(std::move(vertex));
    }

    artifact.indices.reserve(index_count);
    for (std::uint32_t index = 0U; index < index_count; ++index) {
        std::uint32_t value = 0U;
        if (!read_u32(bytes, cursor, value)) {
            return core::Result<RenderMeshArtifact>::failure(invalid(
                "render-mesh artifact index data is truncated"));
        }
        artifact.indices.push_back(value);
    }
    artifact.triangle_faces.reserve(index_count / 3U);
    for (std::uint32_t index = 0U; index < index_count / 3U; ++index) {
        std::uint64_t value = 0U;
        if (!read_u64(bytes, cursor, value)) {
            return core::Result<RenderMeshArtifact>::failure(invalid(
                "render-mesh artifact face identities are truncated"));
        }
        artifact.triangle_faces.push_back(geometry::FaceId{value});
    }
    artifact.submeshes.reserve(submesh_count);
    for (std::uint32_t index = 0U; index < submesh_count; ++index) {
        RenderMeshSubmesh submesh;
        if ((flags & kFlagMaterialSlots) != 0U) {
            std::uint32_t slot = 0U;
            if (!read_u32(bytes, cursor, slot)) {
                return core::Result<RenderMeshArtifact>::failure(invalid(
                    "render-mesh artifact material slots are truncated"));
            }
            submesh.material_slot = slot;
        }
        if (!read_u32(bytes, cursor, submesh.first_index) ||
            !read_u32(bytes, cursor, submesh.index_count)) {
            return core::Result<RenderMeshArtifact>::failure(invalid(
                "render-mesh artifact submesh ranges are truncated"));
        }
        artifact.submeshes.push_back(submesh);
    }
    if (cursor != bytes.size()) {
        return core::Result<RenderMeshArtifact>::failure(validation(
            "render-mesh artifact contains trailing data"));
    }
    if (version <= 2U) {
        std::map<geometry::VertexId, core::Vec3d> source_vertex_normals;
        for (const RenderMeshVertex& vertex : artifact.vertices) {
            const auto [source_normal, inserted] = source_vertex_normals.emplace(
                vertex.source_vertex, vertex.normal);
            if (!inserted && !same_vec3(source_normal->second, vertex.normal)) {
                return core::Result<RenderMeshArtifact>::failure(validation(
                    "legacy render-mesh artifacts cannot split source-vertex normals"));
            }
        }
    }
    if (auto result = artifact.validate(); !result) {
        return core::Result<RenderMeshArtifact>::failure(result.error());
    }
    return core::Result<RenderMeshArtifact>::success(std::move(artifact));
}

core::Result<void> PbrMeshUpload::validate() const {
    if (source_revision.exhausted() || mesh_revision.exhausted() || source_digest.is_zero()) {
        return core::Result<void>::failure(validation(
            "PBR upload requires valid source and mesh identity"));
    }
    if (vertices.empty() || vertices.size() > kMaxRenderMeshArtifactVertices ||
        indices.size() < 3U || indices.size() > kMaxRenderMeshArtifactIndices ||
        indices.size() % 3U != 0U || submeshes.empty() ||
        submeshes.size() > kMaxRenderMeshArtifactSubmeshes) {
        return core::Result<void>::failure(validation(
            "PBR upload exceeds its bounds or has inconsistent topology"));
    }
    for (const PbrUploadVertex& vertex : vertices) {
        if (!finite_array(vertex.position) || !finite_array(vertex.normal) ||
            !finite_array(vertex.uv0) || !finite_array(vertex.tangent) ||
            vertex.position[3U] != 1.0F ||
            (vertex.tangent[3U] != -1.0F && vertex.tangent[3U] != 1.0F)) {
            return core::Result<void>::failure(validation(
                "PBR upload contains invalid or non-finite vertex data"));
        }
        const core::Vec3d normal{
            vertex.normal[0U], vertex.normal[1U], vertex.normal[2U]};
        const core::Vec3d tangent{
            vertex.tangent[0U], vertex.tangent[1U], vertex.tangent[2U]};
        if (std::abs(normal.length() - 1.0) > 1e-4 ||
            std::abs(tangent.length() - 1.0) > 1e-4 ||
            std::abs(core::dot(normal, tangent)) > 1e-4) {
            return core::Result<void>::failure(validation(
                "PBR upload normal and tangent frame is not orthonormal"));
        }
    }
    for (std::size_t triangle = 0U; triangle < indices.size(); triangle += 3U) {
        const auto first = indices[triangle];
        const auto second = indices[triangle + 1U];
        const auto third = indices[triangle + 2U];
        if (first >= vertices.size() || second >= vertices.size() || third >= vertices.size()) {
            return core::Result<void>::failure(validation(
                "PBR upload contains an out-of-range index"));
        }
        const auto position = [&](std::uint32_t index) {
            const auto& value = vertices[index].position;
            return core::Vec3d{value[0U], value[1U], value[2U]};
        };
        // Evaluate the actual float32 coordinates in double precision. This
        // detects narrowing collapse without overflowing area arithmetic for
        // otherwise representable large triangles.
        const auto area = core::cross(position(second) - position(first),
            position(third) - position(first));
        const double area_squared = area.length_squared();
        if (first == second || first == third || second == third || !area.finite() ||
            !std::isfinite(area_squared) || area_squared <= 4e-24) {
            return core::Result<void>::failure(validation(
                "PBR float32 upload contains a collapsed or degenerate triangle"));
        }
    }

    const bool has_material_slots = submeshes.front().material_slot.has_value();
    std::uint64_t next_index = 0U;
    std::optional<std::uint32_t> previous_slot;
    for (const RenderMeshSubmesh& submesh : submeshes) {
        if (submesh.index_count == 0U || submesh.index_count % 3U != 0U ||
            submesh.first_index != next_index ||
            submesh.material_slot.has_value() != has_material_slots) {
            return core::Result<void>::failure(validation(
                "PBR upload submesh ranges are not contiguous and consistent"));
        }
        if (has_material_slots) {
            if (previous_slot.has_value() &&
                submesh.material_slot.value() <= previous_slot.value()) {
                return core::Result<void>::failure(validation(
                    "PBR upload material slots are not unique and sorted"));
            }
            previous_slot = submesh.material_slot;
        }
        next_index += submesh.index_count;
    }
    if (next_index != indices.size() || (!has_material_slots && submeshes.size() != 1U)) {
        return core::Result<void>::failure(validation(
            "PBR upload submeshes do not cover the complete index stream"));
    }
    return core::Result<void>::success();
}

std::uint64_t PbrMeshUpload::resident_bytes() const noexcept {
    return static_cast<std::uint64_t>(vertices.size()) * sizeof(PbrUploadVertex) +
        static_cast<std::uint64_t>(indices.size()) * sizeof(std::uint32_t);
}

static core::Result<PbrMeshUpload> pack_pbr_mesh_upload_with_texture_policy(
    const RenderMeshArtifact& artifact,
    bool allow_missing_uv_and_tangent) {
    if (auto result = artifact.validate(); !result) {
        return core::Result<PbrMeshUpload>::failure(result.error());
    }

    PbrMeshUpload upload;
    upload.source_revision = artifact.source_revision;
    upload.mesh_revision = artifact.mesh_revision;
    upload.source_digest = artifact.source_digest;
    upload.indices = artifact.indices;
    upload.submeshes = artifact.submeshes;
    upload.vertices.reserve(artifact.vertices.size());

    for (const RenderMeshVertex& source : artifact.vertices) {
        if ((!source.uv.has_value() || !source.tangent.has_value()) &&
            !allow_missing_uv_and_tangent) {
            return core::Result<PbrMeshUpload>::failure(validation(
                "native PBR texture sampling requires authored UV0 and a tangent frame"));
        }
        const core::Vec2d uv = source.uv.value_or(core::Vec2d{});
        core::Vec4d tangent = source.tangent.value_or(core::Vec4d{});
        if (!source.tangent.has_value()) {
            const auto normal = source.normal.normalized();
            const core::Vec3d reference = std::abs(normal.z) < 0.9
                ? core::Vec3d{0.0, 0.0, 1.0}
                : core::Vec3d{0.0, 1.0, 0.0};
            const auto basis = core::cross(reference, normal).normalized();
            tangent = {basis.x, basis.y, basis.z, 1.0};
        }
        const std::array<double, 13U> values{
            source.position.x, source.position.y, source.position.z, 1.0,
            source.normal.x, source.normal.y, source.normal.z,
            uv.x, uv.y,
            tangent.x, tangent.y, tangent.z, tangent.w,
        };
        std::array<float, 13U> converted{};
        for (std::size_t index = 0U; index < values.size(); ++index) {
            const auto value = checked_float(values[index]);
            if (!value.has_value()) {
                return core::Result<PbrMeshUpload>::failure(validation(
                    "render vertex cannot be represented as finite float32 PBR input"));
            }
            converted[index] = value.value();
        }
        upload.vertices.push_back(PbrUploadVertex{
            {converted[0U], converted[1U], converted[2U], converted[3U]},
            {converted[4U], converted[5U], converted[6U]},
            {converted[7U], converted[8U]},
            {converted[9U], converted[10U], converted[11U], converted[12U]},
        });
    }

    if (auto result = upload.validate(); !result) {
        return core::Result<PbrMeshUpload>::failure(result.error());
    }
    for (std::size_t triangle = 0U; triangle < artifact.indices.size(); triangle += 3U) {
        const auto ia = artifact.indices[triangle];
        const auto ib = artifact.indices[triangle + 1U];
        const auto ic = artifact.indices[triangle + 2U];
        const auto& a = artifact.vertices[ia];
        const auto& b = artifact.vertices[ib];
        const auto& c = artifact.vertices[ic];
        const auto position = [&](std::uint32_t index) {
            const auto& value = upload.vertices[index].position;
            return core::Vec3d{value[0U], value[1U], value[2U]};
        };
        const auto source_area = core::cross(b.position - a.position, c.position - a.position);
        const auto packed_area = core::cross(position(ib) - position(ia), position(ic) - position(ia));
        if (core::dot(source_area, packed_area) <= 0.0) {
            return core::Result<PbrMeshUpload>::failure(validation(
                "float32 PBR conversion reverses a triangle orientation"));
        }
        if (a.uv) {
            const auto uv = [&](std::uint32_t index) {
                const auto& value = upload.vertices[index].uv0;
                return core::Vec2d{value[0U], value[1U]};
            };
            const auto projected = validate_uv_triangle_projection(
                {*a.uv, *b.uv, *c.uv}, {uv(ia), uv(ib), uv(ic)});
            if (!projected) {
                return core::Result<PbrMeshUpload>::failure(
                    projected.error().with_context("float32 PBR conversion"));
            }
        }
    }
    return core::Result<PbrMeshUpload>::success(std::move(upload));
}

core::Result<PbrMeshUpload> pack_pbr_mesh_upload(
    const RenderMeshArtifact& artifact) {
    return pack_pbr_mesh_upload_with_texture_policy(artifact, false);
}

core::Result<PbrMeshUpload> pack_pbr_mesh_upload(
    const RenderMeshArtifact& artifact,
    std::span<const render::GpuMaterialConstants> submesh_materials) {
    if (submesh_materials.empty() ||
        submesh_materials.size() != artifact.submeshes.size()) {
        return core::Result<PbrMeshUpload>::failure(validation(
            "texture-free PBR packing requires one material proof per submesh"));
    }
    bool has_texture_binding = false;
    for (const auto& material : submesh_materials) {
        if (auto valid = render::validate(material); !valid) {
            return core::Result<PbrMeshUpload>::failure(valid.error());
        }
        has_texture_binding = has_texture_binding || std::any_of(
            material.texture_asset_ids.begin(), material.texture_asset_ids.end(),
            [](std::uint32_t word) { return word != 0U; });
    }
    return pack_pbr_mesh_upload_with_texture_policy(
        artifact, !has_texture_binding);
}

core::Result<RenderMeshArtifact> compile_render_mesh_artifact(
    const AuthoritativeSource& source,
    const geometry::EditableMesh& mesh,
    const RenderMeshCompileOptions& options) {
    if (auto result = source.validate(); !result) {
        return core::Result<RenderMeshArtifact>::failure(result.error());
    }
    if (mesh.revision().exhausted()) {
        return core::Result<RenderMeshArtifact>::failure(validation(
            "render-mesh source revision is exhausted"));
    }
    if (options.generate_tangents && !options.uv_set.has_value()) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "tangent generation requires an explicit UV-set identity"));
    }
    if (options.uv1_set.has_value() &&
        (!options.uv_set.has_value() || options.uv1_set == options.uv_set)) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "UV1 requires a distinct explicit UV0-set identity"));
    }
    if (options.additional_uv_sets.size() > kMaxRenderMeshArtifactUvStreams) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "additional UV sets exceed the render-mesh stream bound"));
    }
    auto additional_uv_set_ids = options.additional_uv_sets;
    std::sort(additional_uv_set_ids.begin(), additional_uv_set_ids.end());
    if (additional_uv_set_ids.size() > kMaxRenderMeshArtifactUvStreams ||
        additional_uv_set_ids.size() +
            (options.uv_set.has_value() ? 1U : 0U) +
            (options.uv1_set.has_value() ? 1U : 0U) >
                kMaxRenderMeshArtifactUvStreams ||
        std::adjacent_find(additional_uv_set_ids.begin(),
            additional_uv_set_ids.end()) != additional_uv_set_ids.end() ||
        std::any_of(additional_uv_set_ids.begin(), additional_uv_set_ids.end(),
            [&](attributes::UvSetId id) {
                return id == 0U || id > std::numeric_limits<std::uint32_t>::max() ||
                    (options.uv_set.has_value() && id == *options.uv_set) ||
                    (options.uv1_set.has_value() && id == *options.uv1_set);
            })) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "additional UV sets must be bounded, distinct, nonzero, and fit 32-bit artifact identities"));
    }
    if (options.material_slot_layer.has_value() &&
        !safe_layer_id(options.material_slot_layer.value())) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "material-slot layer identity is empty, unsafe, or too long"));
    }
    if (options.vertex_color_layer.has_value() &&
        !safe_layer_id(options.vertex_color_layer.value())) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "vertex-color layer identity is empty, unsafe, or too long"));
    }
    if (options.normal_layer.has_value() &&
        !safe_layer_id(options.normal_layer.value())) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "normal layer identity is empty, unsafe, or too long"));
    }

    const auto compiled_result = mesh.compile();
    if (!compiled_result) {
        return core::Result<RenderMeshArtifact>::failure(compiled_result.error());
    }
    const geometry::CompiledMesh& compiled = compiled_result.value();
    if (compiled.source_revision != mesh.revision() || !compiled.valid()) {
        return core::Result<RenderMeshArtifact>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "compiled mesh is not bound to the current editable-mesh revision"));
    }
    if (compiled.indices.size() < 3U ||
        compiled.indices.size() > kMaxRenderMeshArtifactIndices ||
        compiled.indices.size() % 3U != 0U) {
        return core::Result<RenderMeshArtifact>::failure(validation(
            "source mesh has no triangles or exceeds the render-mesh work bound"));
    }

    using CornerKey = std::pair<geometry::FaceId, geometry::VertexId>;
    using CornerUvs = std::map<CornerKey, core::Vec2d>;
    const auto load_uv_set = [&mesh](
        const std::optional<attributes::UvSetId> set_id,
        std::string_view stream_name) -> core::Result<CornerUvs> {
        CornerUvs result;
        if (!set_id.has_value()) {
            return core::Result<CornerUvs>::success(std::move(result));
        }
        if (set_id.value() == 0U) {
            return core::Result<CornerUvs>::failure(invalid(
                std::string(stream_name) + " UV-set identity must be non-zero"));
        }
        const auto* uv_set = mesh.uv_sets().find(set_id.value());
        if (uv_set == nullptr) {
            return core::Result<CornerUvs>::failure(not_found(
                std::string("requested ") + std::string(stream_name) +
                " UV set is not authored on this mesh"));
        }
        const auto* uv_layer = mesh.attributes().find(uv_set->layer_id);
        if (uv_layer == nullptr ||
            uv_layer->descriptor.domain != attributes::AttributeDomain::corner ||
            uv_layer->descriptor.type != attributes::AttributeType::vec2) {
            return core::Result<CornerUvs>::failure(validation(
                std::string("requested ") + std::string(stream_name) +
                " UV set is not backed by a corner-domain vec2 layer"));
        }
        const auto topology = mesh.topology();
        if (!topology) return core::Result<CornerUvs>::failure(topology.error());
        if (topology.value().corners.size() != uv_layer->values.size()) {
            return core::Result<CornerUvs>::failure(validation(
                std::string(stream_name) +
                " UV payload does not match stable source-corner ordering"));
        }
        for (std::size_t index = 0U; index < topology.value().corners.size(); ++index) {
            const auto* uv = std::get_if<core::Vec2d>(&uv_layer->values[index]);
            if (uv == nullptr || !uv->finite()) {
                return core::Result<CornerUvs>::failure(validation(
                    std::string(stream_name) +
                    " UV payload contains a wrong-typed or non-finite value"));
            }
            const auto& corner = topology.value().corners[index];
            if (!result.emplace(CornerKey{corner.face, corner.vertex}, *uv).second) {
                return core::Result<CornerUvs>::failure(validation(
                    "source topology contains duplicate face-corner identity"));
            }
        }
        return core::Result<CornerUvs>::success(std::move(result));
    };

    auto uv0_result = load_uv_set(options.uv_set, "UV0");
    if (!uv0_result) return core::Result<RenderMeshArtifact>::failure(uv0_result.error());
    CornerUvs uv_by_corner = std::move(uv0_result).value();
    auto uv1_result = load_uv_set(options.uv1_set, "UV1");
    if (!uv1_result) return core::Result<RenderMeshArtifact>::failure(uv1_result.error());
    CornerUvs uv1_by_corner = std::move(uv1_result).value();
    std::vector<CornerUvs> additional_uvs_by_corner;
    additional_uvs_by_corner.reserve(additional_uv_set_ids.size());
    for (const auto uv_set : additional_uv_set_ids) {
        auto loaded_uvs = load_uv_set(uv_set, "additional");
        if (!loaded_uvs)
            return core::Result<RenderMeshArtifact>::failure(loaded_uvs.error());
        additional_uvs_by_corner.push_back(std::move(loaded_uvs).value());
    }

    std::map<CornerKey, core::Vec3d> normal_by_corner;
    const std::string_view normal_layer_id = options.normal_layer.has_value()
        ? std::string_view{options.normal_layer.value()}
        : std::string_view{"cartographer.normal0"};
    const auto* normal_layer = mesh.attributes().find(normal_layer_id);
    if (options.normal_layer.has_value() && normal_layer == nullptr) {
        return core::Result<RenderMeshArtifact>::failure(not_found(
            "requested authored-normal layer is not present on this mesh"));
    }
    if (normal_layer != nullptr) {
        if (normal_layer->descriptor.domain != attributes::AttributeDomain::corner ||
            normal_layer->descriptor.type != attributes::AttributeType::vec3) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "authored-normal layer must be corner-domain vec3 data"));
        }
        const auto topology = mesh.topology();
        if (!topology) {
            return core::Result<RenderMeshArtifact>::failure(topology.error());
        }
        if (normal_layer->values.size() != topology.value().corners.size()) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "authored normals do not match stable source-corner ordering"));
        }
        for (std::size_t index = 0U; index < normal_layer->values.size(); ++index) {
            const auto* authored = std::get_if<core::Vec3d>(&normal_layer->values[index]);
            if (authored == nullptr || !authored->finite() ||
                !std::isfinite(authored->length_squared()) ||
                authored->length_squared() <= 1e-24) {
                return core::Result<RenderMeshArtifact>::failure(validation(
                    "authored normals must be finite, non-zero vec3 values"));
            }
            const auto& corner = topology.value().corners[index];
            if (!normal_by_corner.emplace(
                    CornerKey{corner.face, corner.vertex}, authored->normalized()).second) {
                return core::Result<RenderMeshArtifact>::failure(validation(
                    "source topology contains duplicate authored-normal corner identity"));
            }
        }
    } else {
        auto sharp_normals = mesh.derive_sharp_corner_normals();
        if (!sharp_normals) {
            return core::Result<RenderMeshArtifact>::failure(sharp_normals.error());
        }
        normal_by_corner = std::move(sharp_normals.value());
    }

    std::map<CornerKey, core::Vec4d> tangent_by_corner;
    if(options.generate_tangents&&options.uv_set) {
        const auto* layer=mesh.attributes().find("cartographer.tangent."+std::to_string(*options.uv_set));
        // Imported authored frames remain useful until their source UVs change.
        // Retaining both corner streams makes invalidation survive undo/reopen
        // and generic topology transfer without a disposable host-side flag.
        if(layer)if(const auto* original=mesh.attributes().find("cartographer.tangent_uv."+std::to_string(*options.uv_set))) {
            const auto topology=mesh.topology();if(!topology)return core::Result<RenderMeshArtifact>::failure(topology.error());
            if(original->descriptor.domain!=attributes::AttributeDomain::corner||original->descriptor.type!=attributes::AttributeType::vec2||original->values.size()!=topology.value().corners.size())return core::Result<RenderMeshArtifact>::failure(validation("authored tangent UV correspondence is malformed"));
            for(std::size_t i=0;i<original->values.size();++i){const auto* uv=std::get_if<core::Vec2d>(&original->values[i]);const auto& corner=topology.value().corners[i];const auto current=uv_by_corner.find(CornerKey{corner.face,corner.vertex});if(!uv||current==uv_by_corner.end())return core::Result<RenderMeshArtifact>::failure(validation("authored tangent UV correspondence is missing"));if(uv->x!=current->second.x||uv->y!=current->second.y){layer=nullptr;break;}}
        }
        if(layer) {
            const auto topology=mesh.topology();
            if(!topology)return core::Result<RenderMeshArtifact>::failure(topology.error());
            if(layer->descriptor.domain!=attributes::AttributeDomain::corner||layer->descriptor.type!=attributes::AttributeType::vec4||layer->values.size()!=topology.value().corners.size())return core::Result<RenderMeshArtifact>::failure(validation("authored tangent layer must match source corners as vec4"));
            for(std::size_t i=0;i<layer->values.size();++i) {
                const auto* t=std::get_if<core::Vec4d>(&layer->values[i]);
                if(!t||!t->finite()||std::abs(core::Vec3d{t->x,t->y,t->z}.length_squared()-1)>1e-5||std::abs(t->w)!=1)return core::Result<RenderMeshArtifact>::failure(validation("invalid authored tangent direction or handedness"));
                const auto& c=topology.value().corners[i];tangent_by_corner.emplace(CornerKey{c.face,c.vertex},*t);
            }
        }
    }
    std::map<CornerKey, core::Vec4d> color_by_corner;
    if (options.vertex_color_layer.has_value()) {
        const auto* layer = mesh.attributes().find(options.vertex_color_layer.value());
        if (layer == nullptr) {
            return core::Result<RenderMeshArtifact>::failure(not_found(
                "requested vertex-color layer is not authored on this mesh"));
        }
        if (layer->descriptor.type != attributes::AttributeType::color4 ||
            (layer->descriptor.domain != attributes::AttributeDomain::vertex &&
             layer->descriptor.domain != attributes::AttributeDomain::corner)) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "vertex-color layer must be vertex- or corner-domain color4 data"));
        }
        const auto valid_color = [](const core::Vec4d& color) {
            return color.finite() && color.x >= 0.0 && color.x <= 1.0 &&
                color.y >= 0.0 && color.y <= 1.0 &&
                color.z >= 0.0 && color.z <= 1.0 &&
                color.w >= 0.0 && color.w <= 1.0;
        };
        const auto topology = mesh.topology();
        if (!topology) return core::Result<RenderMeshArtifact>::failure(topology.error());
        if (layer->descriptor.domain == attributes::AttributeDomain::corner) {
            if (layer->values.size() != topology.value().corners.size()) {
                return core::Result<RenderMeshArtifact>::failure(validation(
                    "corner colors do not match stable source-corner ordering"));
            }
            for (std::size_t index = 0U; index < layer->values.size(); ++index) {
                const auto* color = std::get_if<core::Vec4d>(&layer->values[index]);
                if (color == nullptr || !valid_color(*color)) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "corner colors contain a wrong-typed or out-of-range value"));
                }
                const auto& corner = topology.value().corners[index];
                if (!color_by_corner.emplace(CornerKey{corner.face, corner.vertex}, *color).second) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "source topology contains duplicate face-corner identity"));
                }
            }
        } else {
            const auto vertices = mesh.vertices_sorted();
            if (layer->values.size() != vertices.size()) {
                return core::Result<RenderMeshArtifact>::failure(validation(
                    "vertex colors do not match stable source-vertex ordering"));
            }
            std::map<geometry::VertexId, core::Vec4d> color_by_vertex;
            for (std::size_t index = 0U; index < vertices.size(); ++index) {
                const auto* color = std::get_if<core::Vec4d>(&layer->values[index]);
                if (color == nullptr || !valid_color(*color)) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "vertex colors contain a wrong-typed or out-of-range value"));
                }
                color_by_vertex.emplace(vertices[index].id, *color);
            }
            for (const auto& corner : topology.value().corners) {
                const auto color = color_by_vertex.find(corner.vertex);
                if (color == color_by_vertex.end() ||
                    !color_by_corner.emplace(
                        CornerKey{corner.face, corner.vertex}, color->second).second) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "vertex colors cannot be mapped to stable source corners"));
                }
            }
        }
    }

    std::map<geometry::FaceId, std::uint32_t> material_slot_by_face;
    if (options.material_slot_layer.has_value()) {
        const auto* layer = mesh.attributes().find(options.material_slot_layer.value());
        if (layer == nullptr) {
            return core::Result<RenderMeshArtifact>::failure(not_found(
                "requested material-slot layer is not authored on this mesh"));
        }
        if (layer->descriptor.domain != attributes::AttributeDomain::face ||
            layer->descriptor.type != attributes::AttributeType::uint32) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "material-slot layer must be face-domain uint32 data"));
        }
        const auto faces = mesh.faces_sorted();
        if (faces.size() != layer->values.size()) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "material-slot values do not match stable source-face ordering"));
        }
        for (std::size_t index = 0U; index < faces.size(); ++index) {
            const auto* slot = std::get_if<std::uint32_t>(&layer->values[index]);
            if (slot == nullptr || !material_slot_by_face.emplace(faces[index].id, *slot).second) {
                return core::Result<RenderMeshArtifact>::failure(validation(
                    "material-slot payload contains a wrong-typed or duplicate face value"));
            }
        }
    }

    std::map<std::optional<std::uint32_t>, std::vector<std::size_t>> triangles_by_slot;
    for (std::size_t triangle = 0U; triangle < compiled.triangle_faces.size(); ++triangle) {
        const geometry::FaceId face = compiled.triangle_faces[triangle];
        if (!options.material_slot_layer.has_value()) {
            triangles_by_slot[std::nullopt].push_back(triangle);
            continue;
        }
        const auto slot = material_slot_by_face.find(face);
        if (slot == material_slot_by_face.end()) {
            return core::Result<RenderMeshArtifact>::failure(validation(
                "compiled triangle refers to a face missing its material slot"));
        }
        triangles_by_slot[slot->second].push_back(triangle);
    }
    if (triangles_by_slot.empty() || triangles_by_slot.size() > kMaxRenderMeshArtifactSubmeshes) {
        return core::Result<RenderMeshArtifact>::failure(validation(
            "source mesh exceeds the render-mesh submesh bound"));
    }

    // Derive frames before render-vertex deduplication so opposite UV
    // orientations can retain different tangents at otherwise identical corners.
    // UV1, color, and material splits must not change the UV0 smoothing domain.
    std::vector<core::Vec4d> generated_tangents;
    std::vector<std::uint32_t> generated_tangent_indices;
    if (options.generate_tangents && tangent_by_corner.empty()) {
        std::map<RenderTangentKey, std::uint32_t> tangent_vertex_indices;
        std::vector<render::TangentVertex> tangent_vertices;
        tangent_vertices.reserve(std::min(
            compiled.indices.size(), kMaxRenderMeshArtifactVertices));
        generated_tangent_indices.reserve(compiled.indices.size());
        for (std::size_t triangle = 0U;
             triangle < compiled.triangle_faces.size(); ++triangle) {
            const geometry::FaceId face = compiled.triangle_faces[triangle];
            std::array<core::Vec2d, 3U> triangle_uvs;
            for (std::size_t corner = 0U; corner < 3U; ++corner) {
                const auto source_vertex = compiled.vertex_ids[
                    compiled.indices[triangle * 3U + corner]];
                const auto uv = uv_by_corner.find(CornerKey{face, source_vertex});
                if (uv == uv_by_corner.end()) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "tangent source corner has no authored render UV"));
                }
                triangle_uvs[corner] = uv->second;
            }
            const auto determinant = render::tangent_uv_determinant(
                triangle_uvs[0], triangle_uvs[1], triangle_uvs[2]);
            if (!determinant) {
                return core::Result<RenderMeshArtifact>::failure(determinant.error());
            }
            const bool mirrored = determinant.value() < 0.0;
            for (std::size_t corner = 0U; corner < 3U; ++corner) {
                const std::uint32_t source_index = compiled.indices[triangle * 3U + corner];
                const geometry::VertexId source_vertex = compiled.vertex_ids[source_index];
                const auto uv = triangle_uvs[corner];
                const CornerKey corner_key{face, source_vertex};
                const auto corner_normal = normal_by_corner.find(corner_key);
                const core::Vec3d normal = corner_normal == normal_by_corner.end()
                    ? compiled.normals[source_index].normalized()
                    : corner_normal->second;
                const RenderTangentKey key = render_tangent_key(
                    source_vertex, uv, normal, mirrored);
                auto found = tangent_vertex_indices.find(key);
                if (found == tangent_vertex_indices.end()) {
                    if (tangent_vertices.size() >= kMaxRenderMeshArtifactVertices) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "UV seam expansion exceeds the tangent-vertex bound"));
                    }
                    const std::uint32_t tangent_index =
                        static_cast<std::uint32_t>(tangent_vertices.size());
                    tangent_vertices.push_back({
                        compiled.positions[source_index],
                        normal,
                        uv});
                    found = tangent_vertex_indices.emplace(key, tangent_index).first;
                }
                generated_tangent_indices.push_back(found->second);
            }
        }
        auto tangents = render::generate_tangents(tangent_vertices, generated_tangent_indices);
        if (!tangents) {
            return core::Result<RenderMeshArtifact>::failure(tangents.error());
        }
        generated_tangents = std::move(tangents.value());
    }

    RenderMeshArtifact artifact;
    artifact.source_revision = source.revision;
    artifact.mesh_revision = mesh.revision();
    artifact.source_digest = source.content_digest;
    artifact.additional_uv_set_ids = additional_uv_set_ids;
    artifact.uv_set_id = options.uv_set;
    artifact.uv1_set_id = options.uv1_set;
    artifact.indices.reserve(compiled.indices.size());
    artifact.triangle_faces.reserve(compiled.triangle_faces.size());
    std::map<RenderVertexKey, std::uint32_t> vertex_indices;

    for (const auto& [slot, triangles] : triangles_by_slot) {
        const std::uint32_t first_index = static_cast<std::uint32_t>(artifact.indices.size());
        for (const std::size_t triangle : triangles) {
            const geometry::FaceId face = compiled.triangle_faces[triangle];
            const std::size_t source_offset = triangle * 3U;
            for (std::size_t corner = 0U; corner < 3U; ++corner) {
                const std::uint32_t source_index = compiled.indices[source_offset + corner];
                const geometry::VertexId source_vertex = compiled.vertex_ids[source_index];
                const CornerKey corner_key{face, source_vertex};
                const auto uv_iterator = options.uv_set.has_value()
                    ? uv_by_corner.find(corner_key)
                    : uv_by_corner.end();
                if (options.uv_set.has_value() && uv_iterator == uv_by_corner.end()) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "compiled triangle corner has no authored render UV"));
                }
                const auto uv1_iterator = options.uv1_set.has_value()
                    ? uv1_by_corner.find(corner_key)
                    : uv1_by_corner.end();
                if (options.uv1_set.has_value() && uv1_iterator == uv1_by_corner.end()) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "compiled triangle corner has no authored UV1"));
                }
                const auto normal_iterator = normal_by_corner.find(corner_key);
                if (normal_layer != nullptr && normal_iterator == normal_by_corner.end()) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "compiled triangle corner has no authored normal"));
                }
                const auto color_iterator = options.vertex_color_layer.has_value()
                    ? color_by_corner.find(corner_key)
                    : color_by_corner.end();
                if (options.vertex_color_layer.has_value() &&
                    color_iterator == color_by_corner.end()) {
                    return core::Result<RenderMeshArtifact>::failure(validation(
                        "compiled triangle corner has no authored vertex color"));
                }
                const core::Vec2d uv = uv_iterator == uv_by_corner.end()
                    ? core::Vec2d{}
                    : uv_iterator->second;
                const core::Vec2d uv1 = uv1_iterator == uv1_by_corner.end()
                    ? core::Vec2d{}
                    : uv1_iterator->second;
                std::vector<core::Vec2d> additional_uv_values;
                std::vector<std::uint64_t> additional_uv_bits;
                additional_uv_values.reserve(additional_uvs_by_corner.size());
                additional_uv_bits.reserve(additional_uvs_by_corner.size() * 2U);
                for (const auto& uv_by_corner_for_set : additional_uvs_by_corner) {
                    const auto additional_uv = uv_by_corner_for_set.find(corner_key);
                    if (additional_uv == uv_by_corner_for_set.end()) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "compiled triangle corner has no value in an additional UV set"));
                    }
                    additional_uv_values.push_back(additional_uv->second);
                    additional_uv_bits.push_back(
                        canonical_f64_bits(additional_uv->second.x));
                    additional_uv_bits.push_back(
                        canonical_f64_bits(additional_uv->second.y));
                }
                const core::Vec3d normal = normal_iterator == normal_by_corner.end()
                    ? compiled.normals[source_index].normalized()
                    : normal_iterator->second;
                const core::Vec4d color = color_iterator == color_by_corner.end()
                    ? core::Vec4d{}
                    : color_iterator->second;
                const auto tangent_iterator = tangent_by_corner.find(corner_key);
                std::optional<core::Vec4d> tangent;
                if (tangent_iterator != tangent_by_corner.end()) {
                    tangent = tangent_iterator->second;
                    if (std::abs(core::dot(normal,
                            core::Vec3d{tangent->x, tangent->y, tangent->z})) > 1e-5) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "authored tangent is not orthogonal to the current normal; "
                            "regenerate the tangent layer after edits"));
                    }
                } else if (!generated_tangents.empty()) {
                    tangent = generated_tangents[
                        generated_tangent_indices[source_offset + corner]];
                }
                if (tangent && options.uv_set) {
                    const std::array<core::Vec2d, 3U> face_uvs{
                        uv_by_corner.at(CornerKey{face, compiled.vertex_ids[compiled.indices[source_offset]]}),
                        uv_by_corner.at(CornerKey{face, compiled.vertex_ids[compiled.indices[source_offset + 1U]]}),
                        uv_by_corner.at(CornerKey{face, compiled.vertex_ids[compiled.indices[source_offset + 2U]]})};
                    // An authored frame is kept as written, so its handedness
                    // needs only the sign of the UV determinant; the generator's
                    // minimum area applies only when a frame is rebuilt below.
                    // A zero-area UV triangle implies no handedness, so there is
                    // nothing for the authored sign to disagree with.
                    const double uv_determinant =
                        (face_uvs[1U].x - face_uvs[0U].x) * (face_uvs[2U].y - face_uvs[0U].y) -
                        (face_uvs[1U].y - face_uvs[0U].y) * (face_uvs[2U].x - face_uvs[0U].x);
                    if (!std::isfinite(uv_determinant)) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "tangent handedness cannot be read from a non-finite UV triangle"));
                    }
                    const auto a = compiled.positions[compiled.indices[source_offset]];
                    const auto b = compiled.positions[compiled.indices[source_offset + 1U]];
                    const auto c = compiled.positions[compiled.indices[source_offset + 2U]];
                    const auto edge_one = b - a;
                    const auto edge_two = c - a;
                    const double orientation = core::dot(normal, core::cross(edge_one, edge_two));
                    if (!std::isfinite(orientation) || orientation == 0.0) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "tangent handedness is ambiguous for the normal and triangle"));
                    }
                    const bool mirrored = (uv_determinant < 0.0) != (orientation < 0.0);
                    if (uv_determinant != 0.0 && (tangent->w < 0.0) != mirrored) {
                        if (generated_tangents.empty()) {
                            return core::Result<RenderMeshArtifact>::failure(validation(
                                "authored tangent handedness disagrees with its UV triangle; regenerate the layer"));
                        }
                        const auto determinant = render::tangent_uv_determinant(
                            face_uvs[0U], face_uvs[1U], face_uvs[2U]);
                        if (!determinant) {
                            return core::Result<RenderMeshArtifact>::failure(determinant.error());
                        }
                        const auto face_tangent =
                            (edge_one * (face_uvs[1U].y - face_uvs[0U].y) -
                             edge_two * (face_uvs[1U].x - face_uvs[0U].x)) *
                            (1.0 / determinant.value());
                        const auto projected = face_tangent - normal * core::dot(normal, face_tangent);
                        if (!projected.finite() || projected.length_squared() <= 1e-24) {
                            return core::Result<RenderMeshArtifact>::failure(validation(
                                "tangent handedness correction has a degenerate frame"));
                        }
                        const auto direction = projected.normalized();
                        tangent = core::Vec4d{direction.x, direction.y, direction.z, mirrored ? -1.0 : 1.0};
                        ++artifact.tangent_handedness_repairs;
                    }
                }
                const RenderVertexKey vertex_key{
                    source_vertex.value,
                    canonical_f64_bits(normal.x),
                    canonical_f64_bits(normal.y),
                    canonical_f64_bits(normal.z),
                    options.uv_set.has_value() ? canonical_f64_bits(uv.x) : 0U,
                    options.uv_set.has_value() ? canonical_f64_bits(uv.y) : 0U,
                    options.uv1_set.has_value() ? canonical_f64_bits(uv1.x) : 0U,
                    options.uv1_set.has_value() ? canonical_f64_bits(uv1.y) : 0U,
                    options.vertex_color_layer.has_value()
                        ? canonical_f64_bits(color.x) : 0U,
                    options.vertex_color_layer.has_value()
                        ? canonical_f64_bits(color.y) : 0U,
                    options.vertex_color_layer.has_value()
                        ? canonical_f64_bits(color.z) : 0U,
                    options.vertex_color_layer.has_value()
                        ? canonical_f64_bits(color.w) : 0U,
                    std::move(additional_uv_bits),
                    tangent?canonical_f64_bits(tangent->x):0U,
                    tangent?canonical_f64_bits(tangent->y):0U,
                    tangent?canonical_f64_bits(tangent->z):0U,
                    tangent?canonical_f64_bits(tangent->w):0U,
                };
                auto found = vertex_indices.find(vertex_key);
                if (found == vertex_indices.end()) {
                    if (artifact.vertices.size() >= kMaxRenderMeshArtifactVertices) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "UV seam expansion exceeds the render-mesh vertex bound"));
                    }
                    if (!normal.finite()) {
                        return core::Result<RenderMeshArtifact>::failure(validation(
                            "render-mesh source has a degenerate authored or derived normal"));
                    }
                    const auto output_index = static_cast<std::uint32_t>(artifact.vertices.size());
                    RenderMeshVertex vertex{
                        source_vertex,
                        compiled.positions[source_index],
                        normal,
                        options.uv_set.has_value()
                            ? std::optional<core::Vec2d>{uv}
                            : std::nullopt,
                        options.uv1_set.has_value()
                            ? std::optional<core::Vec2d>{uv1}
                            : std::nullopt,
                        options.vertex_color_layer.has_value()
                            ? std::optional<core::Vec4d>{color}
                            : std::nullopt,
                        tangent,
                        {},
                    };
                    vertex.additional_uvs = std::move(additional_uv_values);
                    artifact.vertices.push_back(std::move(vertex));
                    found = vertex_indices.emplace(vertex_key, output_index).first;
                }
                artifact.indices.push_back(found->second);
            }
            artifact.triangle_faces.push_back(face);
        }
        const std::uint32_t index_count = static_cast<std::uint32_t>(artifact.indices.size()) -
            first_index;
        artifact.submeshes.push_back({slot, first_index, index_count});
    }

    if (auto result = artifact.validate(); !result) {
        return core::Result<RenderMeshArtifact>::failure(result.error());
    }
    return core::Result<RenderMeshArtifact>::success(std::move(artifact));
}

core::Result<AuthoritativeSource> project_render_source(
    std::string_view project_identity,
    const project::ProjectDocument& document) {
    if (!safe_project_identity(project_identity)) {
        return core::Result<AuthoritativeSource>::failure(invalid(
            "project identity must be a bounded non-path identifier"));
    }
    if (auto result = document.validate(); !result) {
        return core::Result<AuthoritativeSource>::failure(result.error());
    }
    const std::string canonical_document = document.serialize();
    constexpr std::size_t max_project_bytes = 128U * 1024U * 1024U;
    if (canonical_document.empty() || canonical_document.size() > max_project_bytes) {
        return core::Result<AuthoritativeSource>::failure(validation(
            "canonical project source exceeds the render-mesh source-digest bound"));
    }
    const auto source_digest = assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(canonical_document.data()),
        canonical_document.size()});
    return core::Result<AuthoritativeSource>::success(AuthoritativeSource{
        "project/" + std::string(project_identity),
        document.revision(),
        source_digest,
    });
}

core::Result<RenderMeshArtifact> compile_render_mesh_artifact(
    std::string_view project_identity,
    const project::ProjectDocument& document,
    std::uint64_t mesh_asset_id,
    const RenderMeshCompileOptions& options) {
    if (mesh_asset_id == 0U) {
        return core::Result<RenderMeshArtifact>::failure(invalid(
            "render-mesh compilation requires a non-zero project mesh asset ID"));
    }
    const auto source = project_render_source(project_identity, document);
    if (!source) return core::Result<RenderMeshArtifact>::failure(source.error());
    const auto mesh = document.meshes().find(mesh_asset_id);
    if (mesh == document.meshes().end()) {
        return core::Result<RenderMeshArtifact>::failure(not_found(
            "requested render-mesh asset is not present in the project document"));
    }
    return compile_render_mesh_artifact(source.value(), mesh->second, options);
}

} // namespace carto::production
