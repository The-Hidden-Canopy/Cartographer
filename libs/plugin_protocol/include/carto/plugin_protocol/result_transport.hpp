#pragma once

#include <carto/plugin_protocol/geometry_admission.hpp>
#include <carto/plugin_protocol/process_runner.hpp>

#include <optional>
#include <span>
#include <vector>

namespace carto::plugin_protocol {

// Encodes a single result frame with the canonical request digest. The
// provider still needs an authenticated host invocation and owner admission.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> encode_process_result(
    const PluginManifest& manifest, const Envelope& request, const NeutralResult& result,
    std::optional<std::uint64_t> expected_source_revision);

// Decode exactly one length-prefixed result frame. The request digest binds
// the exact canonical Protocol::encode(request) bytes; it is not a signature
// and cannot authenticate an executable or prove where this output came from.
[[nodiscard]] core::Result<NeutralResult> decode_process_result(
    const PluginManifest& manifest, const Envelope& request,
    std::span<const std::uint8_t> output,
    std::optional<std::uint64_t> expected_source_revision);

// Read-only projection of a successfully returned process output. The host
// must authenticate the invocation and recheck project generation/revision
// at the separately authorized transaction boundary.
[[nodiscard]] core::Result<GeometryCandidate> admit_process_triangle_mesh_candidate(
    const PluginManifest& manifest, const Envelope& request, const ProcessOutput& output,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision);

} // namespace carto::plugin_protocol
