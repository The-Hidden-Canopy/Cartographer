#include "authoring_justification.hpp"

#include <carto/application/application.hpp>
#include <carto/core/json.hpp>

#include <span>
#include <utility>

namespace carto::application {
namespace {
core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}
assets::Sha256Digest payload_digest(std::string_view text) {
    return assets::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}
} // namespace

core::Result<PluginGeometryReview> ApplicationSession::review_plugin_geometry(
    const plugin_protocol::GeometryCandidate& candidate,
    const plugin_protocol::Envelope& request, std::string object_name) const {
    using Result = core::Result<PluginGeometryReview>;
    if (speculative_copy_ || !plugin_geometry_review_identity_ || !project_path_ || !journal_ ||
        project_generation_ == 0U || document_.revision().exhausted())
        return Result::failure(invalid("plugin geometry review requires a saved, journaled owner session"));
    if (object_name.size() > 128U || !detail::justification_valid(object_name))
        return Result::failure(invalid("plugin geometry object name is blank, invalid, or too long"));
    if (candidate.project_generation() != project_generation_ ||
        candidate.source_revision() != document_.revision().value() ||
        candidate.request_id() != request.request_id || request.capability != "geometry.triangle_mesh.v1" ||
        request.method != "create_candidate" || candidate.request_digest() != payload_digest(request.payload_json))
        return Result::failure({core::ErrorCode::stale_data, "plugin geometry candidate or request is stale"});
    const auto request_object = core::json::parse_object(request.payload_json);
    if (!request_object) return Result::failure(request_object.error());
    const auto* source = core::json::find_member(request_object.value(), "source_namespace");
    if (!source) return Result::failure(invalid("plugin request lacks its project source namespace"));
    const auto source_namespace = core::json::decode_string(source->raw_value);
    if (!source_namespace || source_namespace.value() != document_.source_namespace())
        return Result::failure({core::ErrorCode::stale_data, "plugin geometry belongs to a different project namespace"});
    if (candidate.request_digest().is_zero() || candidate.result_digest().is_zero())
        return Result::failure(invalid("plugin geometry provenance digests are missing"));
    if (auto valid = candidate.mesh().validate(); !valid) return Result::failure(valid.error());
    const auto compiled = candidate.mesh().compile();
    if (!compiled || !compiled.value().valid())
        return Result::failure(compiled ? invalid("plugin geometry derived data is invalid") : compiled.error());
    PluginGeometryReview review;
    review.session_identity_ = plugin_geometry_review_identity_;
    review.project_generation_ = project_generation_;
    review.project_revision_ = document_.revision();
    review.source_namespace_ = document_.source_namespace();
    review.project_path_ = *project_path_;
    review.mesh_ = candidate.mesh();
    review.object_name_ = std::move(object_name);
    review.provider_id_ = candidate.provider_id();
    review.provider_version_ = candidate.provider_version();
    review.request_id_ = candidate.request_id();
    review.request_digest_ = candidate.request_digest();
    review.result_digest_ = candidate.result_digest();
    review.mesh_digest_ = project::canonical_mesh_snapshot_digest(review.mesh_);
    if (review.mesh_digest_.is_zero()) return Result::failure(invalid("plugin geometry snapshot digest is missing"));
    return Result::success(std::move(review));
}

core::Result<DispatchReceipt> HumanApplicationAccess::commit_plugin_geometry(
    ApplicationSession& session, PluginGeometryReview& review, std::string justification) {
    return session.commit_plugin_geometry(HumanActionAdmission{}, review, std::move(justification));
}

core::Result<DispatchReceipt> ApplicationSession::commit_plugin_geometry(
    HumanActionAdmission, PluginGeometryReview& review, std::string justification) {
    const auto originating_session = review.session_identity_.lock();
    if (speculative_copy_ || !review.active() || !originating_session || !plugin_geometry_review_identity_ ||
        originating_session != plugin_geometry_review_identity_ || active_source_ != OperationSource::human ||
        !project_path_ || !journal_)
        return failure(invalid("plugin geometry requires an active human review and durable journal"));
    if (!detail::justification_valid(justification))
        return failure(invalid("plugin geometry requires a valid operator justification"));
    if (review.project_generation_ != project_generation_ || review.project_revision_ != document_.revision() ||
        review.source_namespace_ != document_.source_namespace() || review.project_path_ != *project_path_ ||
        document_.revision().exhausted())
        return failure({core::ErrorCode::stale_data, "plugin geometry review belongs to an earlier project state"});
    if (project::canonical_mesh_snapshot_digest(review.mesh_) != review.mesh_digest_)
        return failure(invalid("reviewed plugin geometry no longer matches its digest"));
    if (auto valid = review.mesh_.validate(); !valid) return failure(valid.error());
    const auto compiled = review.mesh_.compile();
    if (!compiled || !compiled.value().valid())
        return failure(compiled ? invalid("reviewed plugin geometry derived data is invalid") : compiled.error());
    const auto version = std::to_string(review.provider_version_.major) + "." +
        std::to_string(review.provider_version_.minor) + "." + std::to_string(review.provider_version_.patch);
    const std::string action = "Accept Unverified Plugin Mesh provider=" + review.provider_id_ +
        " version=" + version + " request=" + review.request_id_ +
        " request_sha256=" + review.request_digest_.hex() + " result_sha256=" + review.result_digest_.hex() +
        " mesh_sha256=" + review.mesh_digest_.hex() + " justification=" + justification;
    editor::ProjectCommandAdmission admission;
    auto result = execute_command(std::make_unique<editor::CreateMeshObjectCommand>(
        admission, document_, review.object_name_, review.mesh_), action);
    if (result) {
        review.cancel();
        last_tool_action_.reset();
        last_tool_context_.reset();
        native_operation_trace_.clear();
        viewport_mesh_cache_.clear();
    }
    return result;
}

} // namespace carto::application
