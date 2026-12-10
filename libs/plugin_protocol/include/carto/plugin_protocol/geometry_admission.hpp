#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/plugin_protocol/protocol.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace carto::plugin_protocol {

// A detached read-only mesh candidate, not a project transaction, capability
// grant, or proof that the provider was isolated or authenticated.
class GeometryCandidate final {
public:
    GeometryCandidate(const GeometryCandidate&) = default;
    GeometryCandidate(GeometryCandidate&&) = default;
    GeometryCandidate& operator=(const GeometryCandidate&) = default;
    GeometryCandidate& operator=(GeometryCandidate&&) = default;
    [[nodiscard]] const geometry::EditableMesh& mesh() const noexcept { return mesh_; }
    [[nodiscard]] const std::string& provider_id() const noexcept { return provider_id_; }
    [[nodiscard]] providers::Version provider_version() const noexcept { return provider_version_; }
    [[nodiscard]] const std::string& request_id() const noexcept { return request_id_; }
    [[nodiscard]] std::uint64_t project_generation() const noexcept { return project_generation_; }
    [[nodiscard]] std::uint64_t source_revision() const noexcept { return source_revision_; }
    [[nodiscard]] const assets::Sha256Digest& request_digest() const noexcept { return request_digest_; }
    [[nodiscard]] const assets::Sha256Digest& result_digest() const noexcept { return result_digest_; }

private:
    GeometryCandidate() = default;
    friend core::Result<GeometryCandidate> admit_triangle_mesh_candidate(
        const PluginManifest&, const Envelope&, const NeutralResult&, std::uint64_t, std::uint64_t);
    geometry::EditableMesh mesh_{};
    std::string provider_id_{};
    providers::Version provider_version_{};
    std::string request_id_{};
    std::uint64_t project_generation_{0U};
    std::uint64_t source_revision_{0U};
    assets::Sha256Digest request_digest_{};
    assets::Sha256Digest result_digest_{};
};

// Validate the explicit host basis and create the exact bounded request frame
// before launching a provider. This does not authorize or launch a process.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> prepare_triangle_mesh_request(
    const PluginManifest& manifest, const Envelope& request,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision);

// Expects capability geometry.triangle_mesh.v1, method create_candidate, and
// a schema-bound flat triangle payload. The request payload must include the
// host's project_generation and source_revision as unsigned integers. The host
// must supply current values and recheck them at a later transaction boundary.
[[nodiscard]] core::Result<GeometryCandidate> admit_triangle_mesh_candidate(
    const PluginManifest& manifest, const Envelope& request, const NeutralResult& result,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision);

} // namespace carto::plugin_protocol
