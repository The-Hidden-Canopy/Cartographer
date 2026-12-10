#pragma once

#include <carto/plugin_package/install.hpp>
#include <carto/plugin_protocol/geometry_admission.hpp>
#include <carto/plugin_protocol/process_runner.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::plugin_package {

// Read-only evidence for an exact installed package and request. This is not
// permission to extract or execute code, nor an OS sandbox guarantee.
class GeometryInvocationPlan final {
public:
    GeometryInvocationPlan(const GeometryInvocationPlan&) = default;
    GeometryInvocationPlan(GeometryInvocationPlan&&) = default;
    GeometryInvocationPlan& operator=(const GeometryInvocationPlan&) = default;
    GeometryInvocationPlan& operator=(GeometryInvocationPlan&&) = default;
    [[nodiscard]] const plugin_protocol::PluginManifest& manifest() const noexcept { return manifest_; }
    [[nodiscard]] const std::vector<std::uint8_t>& request_frame() const noexcept { return request_frame_; }
    [[nodiscard]] const std::string& platform() const noexcept { return platform_; }
    [[nodiscard]] const std::string& entrypoint() const noexcept { return entrypoint_; }
    [[nodiscard]] const assets::Sha256Digest& package_digest() const noexcept { return package_digest_; }
    [[nodiscard]] const assets::Sha256Digest& manifest_digest() const noexcept { return manifest_digest_; }
    [[nodiscard]] const assets::Sha256Digest& entrypoint_digest() const noexcept { return entrypoint_digest_; }
    [[nodiscard]] SignatureVerdict signature_verdict() const noexcept { return signature_verdict_; }
    [[nodiscard]] std::uint64_t project_generation() const noexcept { return project_generation_; }
    [[nodiscard]] std::uint64_t source_revision() const noexcept { return source_revision_; }

private:
    GeometryInvocationPlan() = default;
    friend core::Result<GeometryInvocationPlan> prepare_geometry_invocation(
        const PluginInstallStore&, const providers::Registry&, std::span<const std::uint8_t>,
        const KeyRing&, std::string_view, std::string_view, const plugin_protocol::Envelope&,
        std::uint64_t, std::uint64_t, bool);
    plugin_protocol::PluginManifest manifest_{};
    std::vector<std::uint8_t> request_frame_{};
    std::string platform_{};
    std::string entrypoint_{};
    assets::Sha256Digest package_digest_{};
    assets::Sha256Digest manifest_digest_{};
    assets::Sha256Digest entrypoint_digest_{};
    SignatureVerdict signature_verdict_{SignatureVerdict::invalid};
    std::uint64_t project_generation_{0U};
    std::uint64_t source_revision_{0U};
};

// Rechecks the caller-supplied archive against the actual installed receipt,
// current key ring and ready registry descriptor. Unsigned packages require
// explicit developer-mode policy; no other signature failure is accepted.
// Host must revalidate at execution and transaction time, authenticate the
// operator/scope, audit, protect files from replacement, and enforce isolation.
[[nodiscard]] core::Result<GeometryInvocationPlan> prepare_geometry_invocation(
    const PluginInstallStore& store, const providers::Registry& registry,
    std::span<const std::uint8_t> archive, const KeyRing& key_ring,
    std::string_view platform, std::string_view plugin_id,
    const plugin_protocol::Envelope& request,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision,
    bool allow_unsigned_developer);

// Rechecks the original plan against the installed package, current keys,
// provider state, request and project basis, then validates one process result
// into a detached candidate. This does not authenticate process output or
// authorize a project mutation; the host must bind and audit the invocation.
[[nodiscard]] core::Result<plugin_protocol::GeometryCandidate> admit_planned_geometry_result(
    const GeometryInvocationPlan& plan, const PluginInstallStore& store,
    const providers::Registry& registry, std::span<const std::uint8_t> archive,
    const KeyRing& key_ring, const plugin_protocol::Envelope& request,
    const plugin_protocol::ProcessOutput& output, std::uint64_t current_project_generation,
    std::uint64_t current_source_revision, bool allow_unsigned_developer);

} // namespace carto::plugin_package
