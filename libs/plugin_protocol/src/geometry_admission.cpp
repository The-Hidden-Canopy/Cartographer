#include <carto/plugin_protocol/geometry_admission.hpp>

#include <carto/core/json.hpp>

#include <charconv>
#include <cmath>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace carto::plugin_protocol {
namespace {
constexpr std::size_t kMaxVertices = 1024U;
constexpr std::size_t kMaxTriangles = 1024U;
constexpr double kMaxCoordinateMagnitude = 1.0e9;
constexpr double kMinDoubleArea = 1.0e-12;

core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}
std::string_view trim(std::string_view value) {
    const auto whitespace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!value.empty() && whitespace(value.front())) value.remove_prefix(1U);
    while (!value.empty() && whitespace(value.back())) value.remove_suffix(1U);
    return value;
}
template <typename T>
core::Result<std::vector<T>> parse_numeric_array(std::string_view text, std::size_t maximum) {
    using Result = core::Result<std::vector<T>>;
    text = trim(text);
    if (text.size() < 2U || text.front() != '[' || text.back() != ']')
        return Result::failure(invalid("geometry array is missing or malformed"));
    text.remove_prefix(1U);
    text.remove_suffix(1U);
    std::vector<T> values;
    while (!trim(text).empty()) {
        const auto comma = text.find(',');
        const auto token = trim(text.substr(0U, comma));
        T value{};
        if (token.empty() || values.size() >= maximum)
            return Result::failure(invalid("geometry numeric array exceeds its bound or contains an empty value"));
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size())
            return Result::failure(invalid("geometry array contains an invalid numeric value"));
        values.push_back(value);
        if (comma == std::string_view::npos) break;
        text.remove_prefix(comma + 1U);
        if (trim(text).empty()) return Result::failure(invalid("geometry array has a trailing separator"));
    }
    return Result::success(std::move(values));
}
assets::Sha256Digest digest(std::string_view value) {
    return assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(value.data()), value.size()));
}
} // namespace

core::Result<std::vector<std::uint8_t>> prepare_triangle_mesh_request(
    const PluginManifest& manifest, const Envelope& request,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision) {
    using Result = core::Result<std::vector<std::uint8_t>>;
    if (current_project_generation == 0U || request.capability != "geometry.triangle_mesh.v1" ||
        request.method != "create_candidate")
        return Result::failure(invalid("geometry candidate requires its explicit capability, method, and project generation"));
    if (auto admitted = Protocol::validate_admission(manifest, request); !admitted)
        return Result::failure(admitted.error());
    const auto request_object = core::json::parse_object(request.payload_json);
    if (!request_object) return Result::failure(request_object.error());
    const auto* request_generation = core::json::find_member(request_object.value(), "project_generation");
    const auto* request_revision = core::json::find_member(request_object.value(), "source_revision");
    if (!request_generation || !request_revision)
        return Result::failure(invalid("geometry request lacks its project generation or source revision"));
    const auto generation = core::json::parse_uint(request_generation->raw_value);
    const auto revision = core::json::parse_uint(request_revision->raw_value);
    if (!generation || !revision || generation.value() != current_project_generation ||
        revision.value() != current_source_revision)
        return Result::failure({core::ErrorCode::stale_data,
            "geometry request belongs to a different project generation or source revision"});
    return Protocol::encode(request);
}

core::Result<GeometryCandidate> admit_triangle_mesh_candidate(
    const PluginManifest& manifest, const Envelope& request, const NeutralResult& result,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision) {
    using Result = core::Result<GeometryCandidate>;
    if (auto prepared = prepare_triangle_mesh_request(manifest, request, current_project_generation,
                                                       current_source_revision); !prepared)
        return Result::failure(prepared.error());
    if (auto valid = Protocol::validate_neutral_result(manifest, request, result, current_source_revision); !valid)
        return Result::failure(valid.error());
    const auto object = core::json::parse_object(result.payload_json);
    if (!object || object.value().size() != 4U)
        return Result::failure(invalid("geometry candidate must contain exactly its four schema fields"));
    const auto* schema = core::json::find_member(object.value(), "schema");
    const auto* coordinates = core::json::find_member(object.value(), "coordinate_system");
    const auto* positions = core::json::find_member(object.value(), "positions");
    const auto* indices = core::json::find_member(object.value(), "indices");
    if (!schema || !coordinates || !positions || !indices)
        return Result::failure(invalid("geometry candidate schema fields are missing"));
    const auto schema_name = core::json::decode_string(schema->raw_value);
    const auto coordinate_name = core::json::decode_string(coordinates->raw_value);
    if (!schema_name || !coordinate_name || schema_name.value() != "carto.mesh.triangles.v1" ||
        coordinate_name.value() != "meters-right-handed-y-up")
        return Result::failure(invalid("geometry candidate schema or coordinate system is unsupported"));
    auto positions_array = parse_numeric_array<double>(positions->raw_value, kMaxVertices * 3U);
    auto indices_array = parse_numeric_array<std::uint32_t>(indices->raw_value, kMaxTriangles * 3U);
    if (!positions_array) return Result::failure(positions_array.error());
    if (!indices_array) return Result::failure(indices_array.error());
    const auto& xyz = positions_array.value();
    const auto& index = indices_array.value();
    if (xyz.size() < 9U || xyz.size() % 3U != 0U || index.size() < 3U || index.size() % 3U != 0U)
        return Result::failure(invalid("geometry candidate must contain complete vertices and triangles"));
    std::vector<geometry::Vertex> vertices;
    vertices.reserve(xyz.size() / 3U);
    for (std::size_t i = 0U; i < xyz.size(); i += 3U) {
        const core::Vec3d position{xyz[i], xyz[i + 1U], xyz[i + 2U]};
        if (!position.finite() || std::abs(position.x) > kMaxCoordinateMagnitude ||
            std::abs(position.y) > kMaxCoordinateMagnitude || std::abs(position.z) > kMaxCoordinateMagnitude)
            return Result::failure(invalid("geometry candidate has non-finite or out-of-range coordinates"));
        vertices.push_back({geometry::VertexId{static_cast<std::uint64_t>(vertices.size()) + 1U}, position});
    }
    std::vector<geometry::Face> faces;
    faces.reserve(index.size() / 3U);
    for (std::size_t i = 0U; i < index.size(); i += 3U) {
        const auto a = index[i], b = index[i + 1U], c = index[i + 2U];
        if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size() || a == b || b == c || a == c)
            return Result::failure(invalid("geometry candidate triangle contains invalid vertex indices"));
        const auto area = core::cross(vertices[b].position - vertices[a].position,
                                      vertices[c].position - vertices[a].position).length();
        if (!std::isfinite(area) || area <= kMinDoubleArea)
            return Result::failure(invalid("geometry candidate contains a degenerate triangle"));
        faces.push_back({geometry::FaceId{static_cast<std::uint64_t>(faces.size()) + 1U},
                         {vertices[a].id, vertices[b].id, vertices[c].id}});
    }
    GeometryCandidate candidate{};
    if (auto inserted = candidate.mesh_.insert_bulk(std::move(vertices), std::move(faces)); !inserted)
        return Result::failure(inserted.error().with_context("plugin geometry topology"));
    const auto compiled = candidate.mesh_.compile();
    if (!compiled || !compiled.value().valid())
        return Result::failure(compiled ? invalid("plugin geometry derived data is invalid") : compiled.error());
    candidate.provider_id_ = manifest.plugin_id;
    candidate.provider_version_ = manifest.version;
    candidate.request_id_ = request.request_id;
    candidate.project_generation_ = current_project_generation;
    candidate.source_revision_ = current_source_revision;
    candidate.request_digest_ = digest(request.payload_json);
    candidate.result_digest_ = digest(result.payload_json);
    return Result::success(std::move(candidate));
}

} // namespace carto::plugin_protocol
