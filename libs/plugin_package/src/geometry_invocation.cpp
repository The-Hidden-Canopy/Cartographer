#include <carto/plugin_package/geometry_invocation.hpp>
#include <carto/plugin_protocol/result_transport.hpp>

#include <algorithm>
#include <utility>

namespace carto::plugin_package {
namespace {
core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}
} // namespace

core::Result<GeometryInvocationPlan> prepare_geometry_invocation(
    const PluginInstallStore& store, const providers::Registry& registry,
    std::span<const std::uint8_t> archive, const KeyRing& key_ring,
    std::string_view platform, std::string_view plugin_id, const plugin_protocol::Envelope& request,
    std::uint64_t current_project_generation, std::uint64_t current_source_revision,
    bool allow_unsigned_developer) {
    using Result = core::Result<GeometryInvocationPlan>;
    if (platform.empty() || platform.size() > 128U || plugin_id.empty() || plugin_id.size() > 128U)
        return Result::failure(invalid("plugin invocation identity or platform is invalid"));
    const auto entries = read_cartoplug(archive);
    if (!entries) return Result::failure(entries.error());
    const auto manifest_entry = std::find_if(entries.value().begin(), entries.value().end(),
        [](const PackageEntry& entry) { return entry.path == "manifest.json"; });
    if (manifest_entry == entries.value().end()) return Result::failure(invalid("plugin manifest is missing"));
    const auto package_manifest = parse_manifest(std::string_view(
        reinterpret_cast<const char*>(manifest_entry->bytes.data()), manifest_entry->bytes.size()));
    if (!package_manifest) return Result::failure(package_manifest.error());
    if (package_manifest.value().plugin_id != plugin_id ||
        package_manifest.value().trust_class != TrustClass::sandboxed_process)
        return Result::failure(invalid("plugin identity or process trust class is unsupported"));
    const auto verified = verify_package(archive, entries.value(), package_manifest.value(), key_ring);
    if (!verified) return Result::failure(verified.error());
    const auto verdict = verified.value().signature_verdict;
    if (verdict != SignatureVerdict::verified &&
        !(verdict == SignatureVerdict::unsigned_package && allow_unsigned_developer))
        return Result::failure(invalid("plugin signature is not admitted by the current key ring and policy"));
    const auto found_receipt = store.find_version(plugin_id, package_manifest.value().version);
    if (!found_receipt) return Result::failure(found_receipt.error());
    const auto& receipt = found_receipt.value();
    if (!receipt || receipt->package_digest != assets::sha256(archive) ||
        receipt->manifest_digest != verified.value().manifest_digest ||
        receipt->signature_verdict != verdict || receipt->publisher != package_manifest.value().publisher ||
        receipt->trust_class != package_manifest.value().trust_class ||
        receipt->capabilities != package_manifest.value().capabilities)
        return Result::failure(invalid("installed receipt does not match the exact verified package"));
    const auto protocol_manifest = to_plugin_manifest(package_manifest.value());
    if (!protocol_manifest) return Result::failure(protocol_manifest.error());
    const auto provider = registry.providers().find(std::string(plugin_id));
    if (provider == registry.providers().end() || provider->second.id != plugin_id ||
        provider->second.kind != providers::ProviderKind::geometry_import ||
        provider->second.version != protocol_manifest.value().version ||
        provider->second.trust != providers::TrustClass::sandboxed_process ||
        (provider->second.state != providers::ProviderState::ready &&
         provider->second.state != providers::ProviderState::loaded) ||
        std::find(provider->second.capabilities.begin(), provider->second.capabilities.end(), request.capability) ==
            provider->second.capabilities.end())
        return Result::failure(invalid("installed provider is not ready with the matching identity and capability"));
    const auto entrypoint = package_manifest.value().platforms.find(std::string(platform));
    if (entrypoint == package_manifest.value().platforms.end())
        return Result::failure(invalid("plugin has no entrypoint for the requested platform"));
    auto request_frame = plugin_protocol::prepare_triangle_mesh_request(protocol_manifest.value(), request,
        current_project_generation, current_source_revision);
    if (!request_frame) return Result::failure(request_frame.error());
    GeometryInvocationPlan plan{};
    plan.manifest_ = protocol_manifest.value();
    plan.request_frame_ = std::move(request_frame.value());
    plan.platform_ = platform;
    plan.entrypoint_ = entrypoint->second.entrypoint;
    plan.package_digest_ = receipt->package_digest;
    plan.manifest_digest_ = verified.value().manifest_digest;
    plan.entrypoint_digest_ = entrypoint->second.sha256;
    plan.signature_verdict_ = verdict;
    plan.project_generation_ = current_project_generation;
    plan.source_revision_ = current_source_revision;
    return Result::success(std::move(plan));
}

core::Result<plugin_protocol::GeometryCandidate> admit_planned_geometry_result(
    const GeometryInvocationPlan& plan, const PluginInstallStore& store,
    const providers::Registry& registry, std::span<const std::uint8_t> archive,
    const KeyRing& key_ring, const plugin_protocol::Envelope& request,
    const plugin_protocol::ProcessOutput& output, std::uint64_t current_project_generation,
    std::uint64_t current_source_revision, bool allow_unsigned_developer) {
    using Result = core::Result<plugin_protocol::GeometryCandidate>;
    const auto current = prepare_geometry_invocation(store, registry, archive, key_ring, plan.platform(),
        plan.manifest().plugin_id, request, current_project_generation, current_source_revision,
        allow_unsigned_developer);
    if (!current) return Result::failure(current.error());
    const auto& refreshed = current.value();
    if (plan.package_digest() != refreshed.package_digest() || plan.manifest_digest() != refreshed.manifest_digest() ||
        plan.entrypoint_digest() != refreshed.entrypoint_digest() || plan.entrypoint() != refreshed.entrypoint() ||
        plan.signature_verdict() != refreshed.signature_verdict() || plan.request_frame() != refreshed.request_frame() ||
        plan.project_generation() != current_project_generation || plan.source_revision() != current_source_revision)
        return Result::failure({core::ErrorCode::stale_data,
            "plugin invocation plan changed before result admission"});
    return plugin_protocol::admit_process_triangle_mesh_candidate(refreshed.manifest(), request, output,
                                                                   current_project_generation, current_source_revision);
}

} // namespace carto::plugin_package
