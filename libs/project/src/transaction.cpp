#include <carto/project/transaction.hpp>
#include <carto/project/accepted_autorig.hpp>
#include "accepted_autorig_internal.hpp"

#include <algorithm>
#include <exception>
#include <span>
#include <utility>

namespace carto::project {

namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic invalid_state(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_state, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

core::Diagnostic io_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::io_error, std::move(message));
}

bool safe_text(std::string_view value, std::size_t max_bytes) {
    return !value.empty() && value.size() <= max_bytes &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return byte >= 0x20U && byte != 0x7fU && byte != '\t' && byte != '\r' && byte != '\n';
        });
}

} // namespace

core::Result<ProjectTransaction> ProjectTransaction::begin(
    ProjectDocument& document,
    journal::Journal& journal,
    std::string actor) {
    if (auto result = validate_actor(actor); !result) {
        return core::Result<ProjectTransaction>::failure(result.error());
    }
    const auto journal_revision = journal.current_revision();
    if (!journal_revision) {
        return core::Result<ProjectTransaction>::failure(journal_revision.error());
    }
    if (journal_revision.value() != document.revision()) {
        return core::Result<ProjectTransaction>::failure(stale(
            "project document revision does not match the journal tail"));
    }
    try {
        return core::Result<ProjectTransaction>::success(
            ProjectTransaction(document, ProjectDocument(document), journal, std::move(actor)));
    } catch (const std::exception& exception) {
        return core::Result<ProjectTransaction>::failure(io_error(
            std::string("unable to stage project transaction: ") + exception.what()));
    } catch (...) {
        return core::Result<ProjectTransaction>::failure(
            io_error("unable to stage project transaction"));
    }
}

core::Result<void> ProjectTransaction::ensure_active() const {
    if (!active_) {
        return core::Result<void>::failure(invalid_state("project transaction is no longer active"));
    }
    return core::Result<void>::success();
}

core::Result<void> ProjectTransaction::validate_actor(std::string_view actor) {
    if (!safe_text(actor, 256U)) {
        return core::Result<void>::failure(invalid("transaction actor is invalid or too long"));
    }
    return core::Result<void>::success();
}

core::Result<void> ProjectTransaction::validate_operation(std::string_view operation) {
    if (!safe_text(operation, 128U)) {
        return core::Result<void>::failure(invalid("transaction operation is invalid or too long"));
    }
    return core::Result<void>::success();
}

std::string ProjectTransaction::journal_payload(
    std::string_view operation,
    std::string_view serialized_document) const {
    return std::string("CARTOGRAPHER_PROJECT_TRANSACTION_V1\n") +
        "actor=" + actor_ + "\n" +
        "operation=" + std::string(operation) + "\n" +
        std::string("document_bytes=") + std::to_string(serialized_document.size()) + "\n" +
        std::string(serialized_document);
}

core::Result<scene::ObjectId> ProjectTransaction::create_object(
    std::string name,
    core::Transform transform) {
    if (auto result = ensure_active(); !result) {
        return core::Result<scene::ObjectId>::failure(result.error());
    }
    return staged_.create_object(std::move(name), transform);
}

core::Result<void> ProjectTransaction::insert_object(scene::SceneObject object) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.insert_object(std::move(object));
}

core::Result<void> ProjectTransaction::remove_object(scene::ObjectId object) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.remove_object(object);
}

core::Result<std::uint64_t> ProjectTransaction::add_mesh(geometry::EditableMesh mesh) {
    if (auto result = ensure_active(); !result) {
        return core::Result<std::uint64_t>::failure(result.error());
    }
    return staged_.add_mesh(std::move(mesh));
}

core::Result<void> ProjectTransaction::insert_mesh(
    std::uint64_t mesh_asset,
    geometry::EditableMesh mesh) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.insert_mesh(mesh_asset, std::move(mesh));
}

core::Result<void> ProjectTransaction::replace_mesh(
    std::uint64_t mesh_asset,
    geometry::EditableMesh mesh,
    std::optional<geometry::TopologyEditReceipt> receipt) {
    if (auto result = ensure_active(); !result) return result;
    if (!receipt.has_value()) {
        return staged_.replace_mesh(mesh_asset, std::move(mesh));
    }
    const auto iterator = staged_.meshes().find(mesh_asset);
    if (iterator == staged_.meshes().end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "cannot replace a missing mesh asset"));
    }
    const auto replaced = staged_.replace_mesh_if_revision(
        mesh_asset, iterator->second.revision(), std::move(mesh), std::move(receipt));
    if (!replaced) {
        return core::Result<void>::failure(replaced.error());
    }
    return core::Result<void>::success();
}

core::Result<void> ProjectTransaction::remove_mesh(std::uint64_t mesh_asset) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.remove_mesh(mesh_asset);
}

core::Result<void> ProjectTransaction::attach_mesh(
    scene::ObjectId object,
    std::uint64_t mesh_asset) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.attach_mesh(object, mesh_asset);
}

core::Result<void> ProjectTransaction::set_evaluation_graph_digest(
    std::optional<assets::Sha256Digest> digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_evaluation_graph_digest(digest);
}

core::Result<StagedEvaluationGraphEdit> ProjectTransaction::stage_evaluation_graph_parameter_edits(
    assets::BlobStore& graph_blobs,
    std::string_view expected_source_namespace,
    core::Revision expected_project_revision,
    assets::Sha256Digest expected_graph_digest,
    std::span<const eval::GraphParameterEdit> edits) {
    using Result = core::Result<StagedEvaluationGraphEdit>;
    if (auto active = ensure_active(); !active) return Result::failure(active.error());
    if (expected_source_namespace.empty() || expected_graph_digest.is_zero() ||
        edits.empty() || edits.size() > eval::EvaluationGraph::kMaxParameterEdits) {
        return Result::failure(invalid("evaluation graph edit requires a project scope, digest and bounded batch"));
    }
    if (staged_.source_namespace() != expected_source_namespace ||
        document_.source_namespace() != expected_source_namespace ||
        staged_.revision() != expected_project_revision || document_.revision() != expected_project_revision ||
        expected_revision_ != expected_project_revision ||
        staged_.evaluation_graph_digest() != expected_graph_digest ||
        document_.evaluation_graph_digest() != expected_graph_digest) {
        return Result::failure(stale("evaluation graph edit requires the currently attached graph and project revision"));
    }

    const auto previous = graph_blobs.read(expected_graph_digest);
    if (!previous) return Result::failure(previous.error().with_context("attached evaluation graph"));
    if (previous.value().empty()) {
        return Result::failure(invalid("attached evaluation graph blob is empty"));
    }
    auto graph = eval::EvaluationGraph::deserialize(std::string_view{
        reinterpret_cast<const char*>(previous.value().data()), previous.value().size()});
    if (!graph) return Result::failure(graph.error());
    auto changed = graph.value().replace_node_parameters(expected_graph_digest.hex(), edits);
    if (!changed) return Result::failure(changed.error());
    if (changed.value().changed_nodes.empty()) {
        return Result::success({expected_graph_digest, expected_graph_digest, std::move(changed).value()});
    }
    if (staged_.revision().exhausted()) {
        return Result::failure(invalid_state("evaluation graph edit exhausted the project revision"));
    }
    const auto serialized = graph.value().serialize();
    if (!serialized) return Result::failure(serialized.error());
    const auto blob = graph_blobs.put(serialized.value(), std::string{eval::kEvaluationGraphMediaType});
    if (!blob) return Result::failure(blob.error().with_context("candidate evaluation graph"));
    if (auto bound = staged_.set_evaluation_graph_digest(blob.value().digest); !bound) {
        return Result::failure(bound.error());
    }
    return Result::success({expected_graph_digest, blob.value().digest, std::move(changed).value()});
}

core::Result<void> ProjectTransaction::set_scientific_model(
    scientific::ScientificModel model) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_scientific_model(std::move(model));
}

core::Result<void> ProjectTransaction::set_world_model(world::WorldModel model) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_world_model(std::move(model));
}

core::Result<void> ProjectTransaction::set_material_catalog(MaterialCatalog catalog) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_material_catalog(std::move(catalog));
}

core::Result<void> ProjectTransaction::set_presentation_catalog(
    PresentationCatalog catalog) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_presentation_catalog(std::move(catalog));
}

core::Result<void> ProjectTransaction::set_biological_authoring(
    biological::BiologicalAuthoringDocument source) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_biological_authoring(std::move(source));
}

core::Result<void> ProjectTransaction::erase_biological_authoring(
    std::string_view source_namespace,
    std::uint64_t asset_id,
    core::Revision expected_source_revision) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.erase_biological_authoring_if_revision(
        source_namespace, asset_id, expected_source_revision);
}

core::Result<void> ProjectTransaction::set_curve_path(geometry::CurvePath path) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_curve_path(std::move(path));
}

core::Result<void> ProjectTransaction::erase_curve_path(
    std::string identity,
    core::Revision expected_source_revision) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.erase_curve_path_if_revision(identity, expected_source_revision);
}

core::Result<void> ProjectTransaction::set_road_source(RoadSource road) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_road_source(std::move(road));
}

core::Result<void> ProjectTransaction::erase_road_source(
    std::string identity,
    core::Revision expected_source_revision) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.erase_road_source_if_revision(identity, expected_source_revision);
}

core::Result<void> ProjectTransaction::set_sweep_source(geometry::SweepSource source) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_sweep_source(std::move(source));
}

core::Result<void> ProjectTransaction::erase_sweep_source(
    std::string identity,
    core::Revision expected_source_revision) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.erase_sweep_source_if_revision(identity, expected_source_revision);
}

core::Result<void> ProjectTransaction::set_sign_text_source(
    geometry::SignTextSource source) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_sign_text_source(std::move(source));
}

core::Result<void> ProjectTransaction::erase_sign_text_source(
    std::string identity,
    core::Revision expected_source_revision) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.erase_sign_text_source_if_revision(identity, expected_source_revision);
}

core::Result<void> ProjectTransaction::set_spatial_field(
    spatial_field::ScalarField2D field) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_spatial_field(std::move(field));
}

core::Result<void> ProjectTransaction::erase_spatial_field(
    std::string identity,
    core::Revision expected_source_revision) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.erase_spatial_field_if_revision(identity, expected_source_revision);
}

core::Result<void> ProjectTransaction::set_semantic_sidecar(
    std::string serialized_sidecar,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_semantic_sidecar(std::move(serialized_sidecar), digest);
}

core::Result<void> ProjectTransaction::set_sculpt_stack(
    std::uint64_t mesh_asset,
    std::string serialized_stack,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_sculpt_stack(mesh_asset, std::move(serialized_stack), digest);
}

core::Result<void> ProjectTransaction::set_garment_asset(
    std::uint64_t mesh_asset,
    std::string serialized_asset,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_garment_asset(mesh_asset, std::move(serialized_asset), digest);
}

core::Result<void> ProjectTransaction::insert_rig_module_template(
    std::string serialized_template) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.insert_rig_module_template(std::move(serialized_template));
}

core::Result<core::Revision> ProjectTransaction::replace_rig_module_template_if_revision(
    std::string identity,
    core::Revision expected_revision,
    assets::Sha256Digest expected_digest,
    std::string serialized_template) {
    if (auto result = ensure_active(); !result) {
        return core::Result<core::Revision>::failure(result.error());
    }
    return staged_.replace_rig_module_template_if_revision(
        identity, expected_revision, expected_digest, std::move(serialized_template));
}

core::Result<core::Revision> ProjectTransaction::set_decal_placement(
    std::uint64_t placement_id,
    core::Revision expected_revision,
    std::string serialized_placement,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) {
        return core::Result<core::Revision>::failure(result.error());
    }
    return staged_.set_decal_placement(
        placement_id, expected_revision, std::move(serialized_placement), digest);
}

core::Result<void> ProjectTransaction::set_cloth_rest_pose_receipt(
    std::uint64_t mesh_asset,
    std::string serialized_receipt,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_cloth_rest_pose_receipt(
        mesh_asset, std::move(serialized_receipt), digest);
}

core::Result<core::Revision> ProjectTransaction::set_pose_library(
    std::string identity,
    core::Revision expected_revision,
    std::string serialized_library,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) {
        return core::Result<core::Revision>::failure(result.error());
    }
    return staged_.set_pose_library(
        std::move(identity), expected_revision, std::move(serialized_library), digest);
}

core::Result<core::Revision> ProjectTransaction::set_kinematic_graph(
    std::string identity,
    core::Revision expected_revision,
    std::string serialized_graph,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) {
        return core::Result<core::Revision>::failure(result.error());
    }
    return staged_.set_kinematic_graph(
        std::move(identity), expected_revision, std::move(serialized_graph), digest);
}

core::Result<std::string> prepare_accepted_autorig_bundle(
    const ProjectDocument& document,
    const character::AutorigAnalysisRequest& request,
    const character::AutorigCandidateSet& candidates,
    const character::AutorigReviewAcceptance& acceptance,
    const std::vector<character::AutorigFinalNode>& nodes,
    const character::RigDefinition& rig,
    const kinematic::JointLimitSet& limits,
    const kinematic::SkinBinding& source_binding,
    const character::SkinWeightLayer& source_layer,
    const weights::WeightCorrespondence& correspondence,
    const weights::JointTransferMap& joint_map,
    const weights::WeightTransferOptions& options,
    const weights::WeightLocks* locks) {
    using Result = core::Result<std::string>;
    const auto mesh = document.meshes().find(acceptance.source.asset_id);
    if (mesh == document.meshes().end())
        return Result::failure(stale("accepted autorig source mesh is absent from the staged project"));
    if (options.output_mesh_asset != acceptance.source.asset_id ||
        options.output_mesh_digest != acceptance.source.content_digest)
        return Result::failure(invalid("transfer target is not the reviewed source mesh"));
    auto reviewed = character::make_accepted_autorig_graph_record(
        mesh->second, request, candidates, acceptance, nodes);
    if (!reviewed) return Result::failure(reviewed.error());
    auto compiled = mesh->second.compile();
    if (!compiled) return Result::failure(compiled.error());
    for (const auto& [target, samples] : correspondence.entries()) {
        (void)samples;
        if (target >= compiled.value().positions.size())
            return Result::failure(invalid("transfer target vertex is absent from the current compiled mesh"));
    }
    auto transfer = weights::transfer_weights(source_binding, source_layer, correspondence,
                                                joint_map, options, locks);
    if (!transfer) return Result::failure(transfer.error());
    weights::TransferredWeightRecord record{std::move(transfer.value())};
    return detail::make_accepted_autorig_bundle(reviewed.value(), rig, limits, record);
}

core::Result<core::Revision> ProjectTransaction::accept_autorig(
    std::string identity, std::string_view expected_source_namespace,
    core::Revision expected_project_revision,
    core::Revision expected_record_revision,
    const character::AutorigAnalysisRequest& request,
    const character::AutorigCandidateSet& candidates,
    const character::AutorigReviewAcceptance& acceptance,
    const std::vector<character::AutorigFinalNode>& nodes,
    const character::RigDefinition& rig,
    const kinematic::JointLimitSet& limits,
    const kinematic::SkinBinding& source_binding,
    const character::SkinWeightLayer& source_layer,
    const weights::WeightCorrespondence& correspondence,
    const weights::JointTransferMap& joint_map,
    const weights::WeightTransferOptions& options,
    const weights::WeightLocks* locks) {
    using Result = core::Result<core::Revision>;
    if (auto active = ensure_active(); !active) return Result::failure(active.error());
    if (expected_source_namespace.empty() || staged_.source_namespace() != expected_source_namespace ||
        document_.source_namespace() != expected_source_namespace ||
        expected_revision_ != expected_project_revision || staged_.revision() != expected_project_revision ||
        document_.revision() != expected_project_revision)
        return Result::failure(stale("autorig acceptance requires the caller's current project namespace and revision"));
    auto bundle = prepare_accepted_autorig_bundle(staged_, request, candidates, acceptance,
        nodes, rig, limits, source_binding, source_layer, correspondence, joint_map, options, locks);
    if (!bundle) return Result::failure(bundle.error());
    // Acceptance is not permission to discard separately authored control
    // configuration. Preserve an identical accepted rig as a no-op; any
    // changed rig requires an explicit configuration-clear/remap decision.
    const auto existing = staged_.accepted_autorigs().find(identity);
    if (existing != staged_.accepted_autorigs().end() &&
        existing->second.revision == expected_record_revision) {
        auto decoded = decode_accepted_autorig_bundle(existing->second.bytes);
        if (!decoded) return Result::failure(decoded.error());
        if (decoded.value().painted_binding)
            return Result::failure(core::Diagnostic(core::ErrorCode::invalid_state,
                "autorig replacement requires explicit review of authored skin weights"));
        if (!decoded.value().ik_fk.empty()) {
            auto without_configuration = prepare_historical_autorig_ik_fk_clear(decoded.value());
            if (!without_configuration) return Result::failure(without_configuration.error());
            if (without_configuration.value() != bundle.value())
                return Result::failure(core::Diagnostic(core::ErrorCode::invalid_state,
                    "replacing a configured autorig requires an explicit IK/FK clear or remap"));
            if (document_.source_namespace() != expected_source_namespace ||
                document_.revision() != expected_project_revision)
                return Result::failure(stale("autorig acceptance project changed before no-op"));
            return Result::success(existing->second.revision);
        }
    }
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(bundle.value().data());
    auto digest = assets::sha256(std::span<const std::uint8_t>(ptr, bundle.value().size()));
    if (document_.source_namespace() != expected_source_namespace ||
        document_.revision() != expected_project_revision)
        return Result::failure(stale("autorig acceptance project changed before staging"));
    return staged_.set_accepted_autorig(std::move(identity), expected_record_revision,
                                       std::move(bundle.value()), digest);
}

core::Result<core::Revision> ProjectTransaction::configure_autorig_ik_fk(
    std::string identity, std::string_view expected_source_namespace,
    core::Revision expected_project_revision,
    core::Revision expected_record_revision,
    const std::vector<pose::IkFkAuthoring>& configurations) {
    using Result = core::Result<core::Revision>;
    if (auto active = ensure_active(); !active) return Result::failure(active.error());
    if (expected_source_namespace.empty() || staged_.source_namespace() != expected_source_namespace ||
        document_.source_namespace() != expected_source_namespace ||
        expected_revision_ != expected_project_revision || staged_.revision() != expected_project_revision ||
        document_.revision() != expected_project_revision)
        return Result::failure(stale("IK/FK configuration requires the caller's current project namespace and revision"));
    const auto current = staged_.accepted_autorigs().find(identity);
    if (current == staged_.accepted_autorigs().end() || current->second.revision != expected_record_revision)
        return Result::failure(stale("accepted autorig is absent or its revision changed"));
    auto decoded = decode_accepted_autorig_bundle(current->second.bytes);
    if (!decoded) return Result::failure(decoded.error());
    auto bytes = prepare_autorig_ik_fk_configuration(staged_, decoded.value(), configurations);
    if (!bytes) return Result::failure(bytes.error());
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(bytes.value().data());
    const auto digest = assets::sha256(std::span<const std::uint8_t>(ptr, bytes.value().size()));
    if (document_.source_namespace() != expected_source_namespace ||
        document_.revision() != expected_project_revision)
        return Result::failure(stale("IK/FK configuration project changed before staging"));
    return staged_.set_accepted_autorig(std::move(identity), expected_record_revision,
                                       std::move(bytes.value()), digest);
}

core::Result<void> ProjectTransaction::append_weight_edit_receipt(
    std::string serialized_receipt,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.append_weight_edit_receipt(std::move(serialized_receipt), digest);
}

core::Result<void> ProjectTransaction::append_curve_edit_receipt(
    std::string serialized_receipt,
    assets::Sha256Digest digest) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.append_curve_edit_receipt(std::move(serialized_receipt), digest);
}

core::Result<void> ProjectTransaction::apply_source_reimport_plan(
    const assets::SourceReimportPlan& plan) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.apply_source_reimport_plan(plan);
}

core::Result<void> ProjectTransaction::set_object_transform(
    scene::ObjectId object,
    core::Transform transform) {
    if (auto result = ensure_active(); !result) return result;
    return staged_.set_object_transform(object, transform);
}

core::Result<TransactionReceipt> ProjectTransaction::commit(std::string operation) {
    if (auto result = ensure_active(); !result) {
        return core::Result<TransactionReceipt>::failure(result.error());
    }
    if (auto result = validate_operation(operation); !result) {
        return core::Result<TransactionReceipt>::failure(result.error());
    }
    if (document_.revision() != expected_revision_) {
        return core::Result<TransactionReceipt>::failure(
            stale("project changed while the transaction was staged"));
    }
    if (staged_.revision() == expected_revision_) {
        return core::Result<TransactionReceipt>::failure(
            invalid_state("cannot commit an empty project transaction"));
    }
    if (auto result = staged_.validate(); !result) {
        return core::Result<TransactionReceipt>::failure(result.error());
    }
    const auto journal_revision = journal_.current_revision();
    if (!journal_revision) {
        return core::Result<TransactionReceipt>::failure(journal_revision.error());
    }
    if (journal_revision.value() != expected_revision_) {
        return core::Result<TransactionReceipt>::failure(
            stale("journal changed while the transaction was staged"));
    }

    const std::string serialized_document = staged_.serialize();
    const std::string payload = journal_payload(operation, serialized_document);
    const auto* payload_bytes = reinterpret_cast<const std::uint8_t*>(payload.data());
    const auto appended = journal_.append(journal::JournalAppend{
        expected_revision_,
        staged_.revision(),
        std::string(operation),
        std::span<const std::uint8_t>(payload_bytes, payload.size()),
        std::nullopt,
    });
    if (!appended) {
        return core::Result<TransactionReceipt>::failure(appended.error());
    }

    const assets::Sha256Digest document_digest = assets::sha256(
        std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(serialized_document.data()),
            serialized_document.size()));
    document_.swap(staged_);
    active_ = false;
    return core::Result<TransactionReceipt>::success(TransactionReceipt{
        expected_revision_, document_.revision(), actor_, std::move(operation), document_digest,
    });
}

core::Result<void> ProjectTransaction::rollback() noexcept {
    if (!active_) {
        return core::Result<void>::failure(invalid_state("project transaction is no longer active"));
    }
    active_ = false;
    return core::Result<void>::success();
}

} // namespace carto::project
