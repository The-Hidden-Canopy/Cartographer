#include <carto/plugin_protocol/result_transport.hpp>

#include <carto/assets/blob_store.hpp>
#include <carto/core/json.hpp>

#include <cstring>
#include <string_view>
#include <utility>

namespace carto::plugin_protocol {
namespace {
constexpr std::string_view kResultProtocol = "carto.plugin.result.v1";
core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}
core::Result<std::string> text_field(const std::vector<core::json::Member>& object, std::string_view key) {
    const auto* member = core::json::find_member(object, key);
    if (!member) return core::Result<std::string>::failure(invalid("plugin result field is missing"));
    return core::json::decode_string(member->raw_value);
}
} // namespace

core::Result<std::vector<std::uint8_t>> encode_process_result(
    const PluginManifest& manifest, const Envelope& request, const NeutralResult& result,
    std::optional<std::uint64_t> expected_source_revision) {
    using Result = core::Result<std::vector<std::uint8_t>>;
    if (auto valid = Protocol::validate_neutral_result(manifest, request, result, expected_source_revision); !valid)
        return Result::failure(valid.error());
    const auto request_frame = Protocol::encode(request);
    if (!request_frame) return Result::failure(request_frame.error());
    // Request ID and capability are restricted to safe ASCII tokens by the
    // protocol; payload is a validated JSON object and remains byte-exact.
    const std::string json = "{\"protocol\":\"" + std::string(kResultProtocol) +
        "\",\"request_id\":\"" + result.request_id + "\",\"capability\":\"" + result.capability +
        "\",\"request_sha256\":\"" + assets::sha256(request_frame.value()).hex() +
        "\",\"source_revision\":" +
        (result.source_revision ? std::to_string(*result.source_revision) : std::string("null")) +
        ",\"payload\":" + result.payload_json + "}";
    if (json.size() > Protocol::kMaxFrameBytes - 4U ||
        json.size() + 4U > manifest.budget.max_output_bytes)
        return Result::failure(invalid("encoded plugin result exceeds its frame or output budget"));
    std::vector<std::uint8_t> frame(json.size() + 4U);
    const auto size = static_cast<std::uint32_t>(json.size());
    frame[0] = static_cast<std::uint8_t>(size);
    frame[1] = static_cast<std::uint8_t>(size >> 8U);
    frame[2] = static_cast<std::uint8_t>(size >> 16U);
    frame[3] = static_cast<std::uint8_t>(size >> 24U);
    std::memcpy(frame.data() + 4U, json.data(), json.size());
    return Result::success(std::move(frame));
}

core::Result<NeutralResult> decode_process_result(
    const PluginManifest& manifest, const Envelope& request, std::span<const std::uint8_t> output,
    std::optional<std::uint64_t> expected_source_revision) {
    using Result = core::Result<NeutralResult>;
    if (auto admitted = Protocol::validate_admission(manifest, request); !admitted)
        return Result::failure(admitted.error());
    const auto request_frame = Protocol::encode(request);
    if (!request_frame) return Result::failure(request_frame.error());
    if (output.size() < 4U || output.size() > Protocol::kMaxFrameBytes ||
        output.size() > manifest.budget.max_output_bytes)
        return Result::failure(invalid("plugin result frame is truncated or exceeds its output budget"));
    const std::uint32_t size = static_cast<std::uint32_t>(output[0]) |
        (static_cast<std::uint32_t>(output[1]) << 8U) |
        (static_cast<std::uint32_t>(output[2]) << 16U) |
        (static_cast<std::uint32_t>(output[3]) << 24U);
    if (size > Protocol::kMaxFrameBytes - 4U || output.size() != static_cast<std::size_t>(size) + 4U)
        return Result::failure(invalid("plugin result must contain exactly one complete frame"));
    const std::string_view json(reinterpret_cast<const char*>(output.data() + 4U), size);
    const auto object = core::json::parse_object(json);
    if (!object || object.value().size() != 6U)
        return Result::failure(invalid("plugin result has missing, duplicate, or unknown fields"));
    const auto protocol = text_field(object.value(), "protocol");
    const auto request_id = text_field(object.value(), "request_id");
    const auto capability = text_field(object.value(), "capability");
    const auto request_sha = text_field(object.value(), "request_sha256");
    const auto* source = core::json::find_member(object.value(), "source_revision");
    const auto* payload = core::json::find_member(object.value(), "payload");
    if (!protocol || !request_id || !capability || !request_sha || !source || !payload ||
        protocol.value() != kResultProtocol || request_sha.value() != assets::sha256(request_frame.value()).hex() ||
        !core::json::is_object(payload->raw_value))
        return Result::failure(invalid("plugin result protocol, request digest, or payload is invalid"));
    std::optional<std::uint64_t> source_revision;
    if (source->raw_value != "null") {
        const auto parsed = core::json::parse_uint(source->raw_value);
        if (!parsed) return Result::failure(invalid("plugin result source revision is invalid"));
        source_revision = parsed.value();
    }
    NeutralResult result{request_id.value(), capability.value(), std::string(payload->raw_value), source_revision};
    if (auto valid = Protocol::validate_neutral_result(manifest, request, result, expected_source_revision); !valid)
        return Result::failure(valid.error());
    return Result::success(std::move(result));
}

core::Result<GeometryCandidate> admit_process_triangle_mesh_candidate(
    const PluginManifest& manifest, const Envelope& request, const ProcessOutput& output,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision) {
    if (output.exit_code != 0U)
        return core::Result<GeometryCandidate>::failure(invalid("plugin process did not exit successfully"));
    const auto result = decode_process_result(manifest, request, output.bytes, current_source_revision);
    if (!result) return core::Result<GeometryCandidate>::failure(result.error());
    return admit_triangle_mesh_candidate(manifest, request, result.value(),
                                          current_project_generation, current_source_revision);
}

} // namespace carto::plugin_protocol
