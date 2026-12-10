#include "ik_fk_workspace_policy.hpp"

#include <carto/application/application.hpp>
#include <carto/character/rig_record.hpp>
#include <carto/weights/auto_weight.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace carto::application {

core::Result<AutorigAdoptionReview> ApplicationSession::prepare_autorig_adoption(
    const AutorigProjectReview& review, const character::AutorigReviewAcceptance& acceptance,
    const AutorigAdoptionRequest& request) const {
    using Result = core::Result<AutorigAdoptionReview>;
    const auto refuse = [](core::ErrorCode code, std::string message) {
        return Result::failure({code, std::move(message)});
    };
    const auto mesh = autorig_review_mesh(review.basis);
    if (!mesh) return Result::failure(mesh.error());
    const auto current = accept_autorig_review(review, acceptance.reviewer_decision);
    if (!current || current.value().digest != acceptance.digest) {
        return refuse(core::ErrorCode::stale_data, "Record a review choice on the current candidate evidence.");
    }
    const auto alphanumeric = [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    const bool valid_identity = !request.identity.empty() && request.identity.size() <= 128U &&
        alphanumeric(static_cast<unsigned char>(request.identity.front())) &&
        std::all_of(request.identity.begin(), request.identity.end(), [&](unsigned char c) {
            return alphanumeric(c) || c == '.' || c == '_' || c == '-';
        });
    if (!valid_identity || !request.rig || !request.weight_layer ||
        !request.mesh_aligned_rest_axes || document_.accepted_autorigs().contains(request.identity)) {
        return refuse(core::ErrorCode::invalid_argument, "Provide a fresh rig identity, rig ID, weight layer ID and rest-axis choice.");
    }
    const auto* owner = document_.scene().find(review.basis.source);
    if (!owner) return refuse(core::ErrorCode::stale_data, "The reviewed mesh owner is missing.");
    if (auto admitted = validate_static_mesh_copy_operand(*owner, review.basis.source_mesh); !admitted) {
        return Result::failure(admitted.error());
    }
    for (const auto& [identity, stored] : document_.accepted_autorigs()) {
        static_cast<void>(identity);
        const auto existing = project::decode_accepted_autorig_bundle(stored.bytes);
        if (!existing) return Result::failure(existing.error());
        if (existing.value().rig.id == request.rig ||
            existing.value().effective_skin_binding().mesh_asset == review.basis.source_mesh ||
            existing.value().weights.output.layer.layer_id == request.weight_layer) {
            return refuse(core::ErrorCode::invalid_argument, "A requested rig, mesh or weight layer already has an accepted binding.");
        }
    }
    const auto& candidates = review.review.candidates();
    const auto selected = std::find_if(candidates.ranked_candidates.begin(), candidates.ranked_candidates.end(),
        [&](const auto& item) { return item.digest == acceptance.candidate_digest; });
    if (selected == candidates.ranked_candidates.end() || request.joints.size() != selected->joints.size()) {
        return refuse(core::ErrorCode::invalid_argument, "Author one durable joint for every reviewed preview joint.");
    }
    std::map<character::AutorigCandidateJointId, const AutorigJointAdoption*> settings;
    std::set<kinematic::JointId> durable;
    for (const auto& joint : request.joints) {
        if (!joint.preview || !joint.durable || !settings.emplace(joint.preview, &joint).second ||
            !durable.emplace(joint.durable).second || !std::isfinite(joint.angular_limit_degrees) ||
            (joint.ball && (joint.angular_limit_degrees <= 0.0 || joint.angular_limit_degrees > 180.0)) ||
            (!joint.ball && joint.angular_limit_degrees != 0.0)) {
            return refuse(core::ErrorCode::invalid_argument, "Joint IDs must be unique. Ball joints require a limit in (0, 180] degrees.");
        }
    }

    std::map<character::AutorigCandidateJointId, core::Vec3d> positions;
    std::vector<character::AutorigFinalNode> nodes;
    nodes.reserve(selected->joints.size());
    character::RigDefinition rig;
    rig.id = request.rig;
    kinematic::JointLimitSet limits;
    for (const auto& joint : selected->joints) {
        const auto authoring = settings.find(joint.id);
        if (authoring == settings.end()) return refuse(core::ErrorCode::invalid_argument, "A reviewed joint is missing its authored settings.");
        const auto& authored = *authoring->second;
        const auto parent = joint.parent ? positions.find(*joint.parent) : positions.end();
        if (joint.parent && parent == positions.end()) return refuse(core::ErrorCode::invalid_state, "A preview parent is unavailable.");
        core::Transform rest;
        rest.translation = parent == positions.end() ? joint.position : joint.position - parent->second;
        nodes.push_back({joint.id, authored.durable, rest, authored.ball ? kinematic::JointKind::ball : kinematic::JointKind::fixed,
                         kinematic::NodeClass::skinned, joint.semantic_role});
        positions.emplace(joint.id, joint.position);
        if (!authored.ball) continue;
        const double radians = authored.angular_limit_degrees * std::numbers::pi / 180.0;
        const core::Vec3d lower{-radians, -radians, -radians}, upper{radians, radians, radians};
        if (auto added = limits.insert({authored.durable, true, lower, upper, false, {}, {}}); !added) {
            return Result::failure(added.error());
        }
        character::ControlDefinition control;
        control.id = {authored.durable.value};
        control.transform.translation = joint.position;
        control.affected_joints.push_back(authored.durable);
        control.allowed_axes = static_cast<std::uint8_t>(character::kAxisRotateX | character::kAxisRotateY | character::kAxisRotateZ);
        control.axis_minimum = {0.0, 0.0, 0.0, -radians, -radians, -radians};
        control.axis_maximum = {0.0, 0.0, 0.0, radians, radians, radians};
        if (auto added = rig.control_graph.insert(std::move(control)); !added) return Result::failure(added.error());
    }
    if (request.limbs.size() > pose::IkFkAuthoring::kMaxSetSize - (request.limb ? 1U : 0U))
        return refuse(core::ErrorCode::invalid_argument, "There are too many authored IK/FK limbs.");
    auto limbs = request.limbs;
    if (request.limb) limbs.insert(limbs.begin(), *request.limb);
    for (const auto& limb : limbs) {
        if (!limb.target || !limb.pole || !limb.mode || limb.target == limb.pole || limb.target == limb.mode ||
            limb.pole == limb.mode || !std::isfinite(limb.target_extent) || limb.target_extent <= 0.0 ||
            limb.target_extent > 1.0e4 || !std::isfinite(limb.max_position_jump) || limb.max_position_jump <= 0.0) {
            return refuse(core::ErrorCode::invalid_argument,
                "The limb needs distinct control IDs, a positive target extent and an explicit position tolerance.");
        }
        auto component = [&rig](character::ControlId id, std::uint8_t axes,
                                std::array<double, character::kAxisCount> lower,
                                std::array<double, character::kAxisCount> upper, const char* group) {
            character::ControlDefinition control;
            control.id = id;
            control.allowed_axes = axes;
            control.axis_minimum = lower;
            control.axis_maximum = upper;
            control.control_set = group;
            return rig.control_graph.insert(std::move(control));
        };
        constexpr auto xyz = static_cast<std::uint8_t>(character::kAxisTranslateX | character::kAxisTranslateY | character::kAxisTranslateZ);
        const double e = limb.target_extent;
        if (auto target = component(limb.target, xyz, {-e, -e, -e, 0.0, 0.0, 0.0},
                {e, e, e, 0.0, 0.0, 0.0}, "ik.target"); !target) return Result::failure(target.error());
        if (auto pole = component(limb.pole, xyz, {-1.0, -1.0, -1.0, 0.0, 0.0, 0.0},
                {1.0, 1.0, 1.0, 0.0, 0.0, 0.0}, "ik.pole"); !pole) return Result::failure(pole.error());
        if (auto mode = component(limb.mode, character::kAxisTranslateX, {},
                {1.0, 0.0, 0.0, 0.0, 0.0, 0.0}, "ik.mode"); !mode) return Result::failure(mode.error());
    }
    auto graph = character::prepare_accepted_autorig_graph(*mesh.value(), review.analysis, candidates, acceptance, nodes);
    if (!graph) return Result::failure(graph.error());
    const auto limit_digest = limits.canonical_digest();
    if (!limit_digest) return Result::failure(limit_digest.error());
    rig.kinematic_graph_digest = graph.value().graph_digest;
    rig.joint_limits = {limit_digest.value()};
    AutorigAdoptionReview proposal;
    std::vector<pose::IkFkAuthoring> configuration;
    if (!limbs.empty()) {
        const auto rig_digest = character::rig_definition_digest(rig);
        if (!rig_digest) return Result::failure(rig_digest.error());
        for (const auto& limb : limbs) {
            auto& config = configuration.emplace_back();
            config.rig = rig.id;
            config.rig_digest = rig_digest.value();
            config.graph_digest = graph.value().graph_digest;
            config.limits_digest = limit_digest.value();
            config.chain = limb.chain;
            config.fk_root = {limb.chain.root.value};
            config.fk_mid = {limb.chain.mid.value};
            config.fk_effector = {limb.chain.effector.value};
            config.ik_target = limb.target;
            config.ik_pole = limb.pole;
            config.mode_control = limb.mode;
            config.max_position_jump = limb.max_position_jump;
        }
        if (auto valid = pose::validate_ik_fk_authoring_set(configuration, rig, graph.value().graph, limits); !valid)
            return Result::failure(valid.error().with_context("configure native IK/FK limbs"));
        if (auto independent = detail::validate_independent_ik_fk_limbs(configuration, graph.value().graph); !independent)
            return Result::failure(independent.error());
        for (std::size_t index = 0U; index < configuration.size(); ++index) {
            const auto& config = configuration[index];
            auto& rest = proposal.limb_reviews_.emplace_back();
            rest.mode = config.mode_control;
            auto matched = pose::propose_ik_fk_switch(config, rig, graph.value().graph, limits, pose::IkFkMode::ik, {});
            if (!matched) {
                rest.diagnostic = matched.error().message;
                continue;
            }
            const auto target = matched.value().match.ik.target;
            if (std::max({std::abs(target.x), std::abs(target.y), std::abs(target.z)}) > limbs[index].target_extent)
                rest.diagnostic = "The rest IK target exceeds the authored control extent.";
            else if (!matched.value().match.ik.pole_vector)
                rest.diagnostic = "The rest limb has no bend plane for the pole track.";
            else rest.match = std::move(matched).value();
        }
    }
    const auto compiled = mesh.value()->compile();
    if (!compiled) return Result::failure(compiled.error());
    if (compiled.value().positions.size() > std::numeric_limits<std::uint32_t>::max()) {
        return refuse(core::ErrorCode::invalid_argument, "The compiled vertex identity space is exhausted.");
    }
    weights::AutoWeightRecipe recipe;
    recipe.output_layer_id = request.weight_layer;
    const auto generated = weights::generate_auto_weights(compiled.value(), graph.value().graph,
        acceptance.source.content_digest, acceptance.source.asset_id, recipe);
    if (!generated) return Result::failure(generated.error().with_context("prepare geodesic skin binding"));
    weights::WeightCorrespondence identity;
    for (std::size_t index = 0U; index < compiled.value().positions.size(); ++index) {
        const auto vertex = static_cast<std::uint32_t>(index);
        if (auto mapped = identity.map(vertex, {{vertex, 1.0}}); !mapped) return Result::failure(mapped.error());
    }
    const weights::WeightTransferOptions transfer{request.weight_layer, acceptance.source.content_digest,
        acceptance.source.asset_id, graph.value().graph_digest, recipe.max_influences_per_vertex};
    auto bytes = project::prepare_accepted_autorig_bundle(document_, review.analysis, candidates, acceptance, nodes,
        rig, limits, generated.value().binding, generated.value().layer, identity, {}, transfer);
    if (!bytes) return Result::failure(bytes.error());
    if (!configuration.empty()) {
        const auto prepared = project::decode_accepted_autorig_bundle(bytes.value());
        if (!prepared) return Result::failure(prepared.error());
        const auto chain_identity = [](const auto& config) {
            return std::tuple{config.chain.root.value, config.chain.mid.value, config.chain.effector.value};
        };
        std::sort(configuration.begin(), configuration.end(), [&](const auto& a, const auto& b) {
            return chain_identity(a) < chain_identity(b);
        });
        bytes = project::prepare_autorig_ik_fk_configuration(document_, prepared.value(), configuration);
        if (!bytes) return Result::failure(bytes.error());
    }
    const auto generator = generated.value().receipt.canonical_digest();
    if (!generator) return Result::failure(generator.error());
    proposal.session_ = autorig_adoption_identity_;
    proposal.basis_ = review.basis;
    proposal.identity_ = request.identity;
    proposal.bytes_ = std::move(bytes).value();
    const auto* data = reinterpret_cast<const std::uint8_t*>(proposal.bytes_.data());
    proposal.digest_ = assets::sha256(std::span{data, proposal.bytes_.size()});
    proposal.weight_receipt_ = generator.value();
    proposal.smoothing_residual_ = generated.value().receipt.final_residual;
    proposal.influenced_vertices_ = generated.value().receipt.influenced_vertex_count;
    return Result::success(std::move(proposal));
}

core::Result<DispatchReceipt> HumanApplicationAccess::adopt_reviewed_autorig(
    ApplicationSession& session, AutorigAdoptionReview& review) {
    return session.adopt_reviewed_autorig(HumanActionAdmission{}, review);
}

core::Result<DispatchReceipt> ApplicationSession::adopt_reviewed_autorig(
    HumanActionAdmission, AutorigAdoptionReview& review) {
    if (active_source_ != OperationSource::human || review.session_.lock() != autorig_adoption_identity_ ||
        review.bytes_.empty() || document_.accepted_autorigs().contains(review.identity_)) {
        return failure({core::ErrorCode::invalid_state, "Adoption requires a current human-reviewed new rig."});
    }
    if (const auto mesh = autorig_review_mesh(review.basis_); !mesh) return failure(mesh.error());
    project::ProjectDocument candidate = document_;
    if (auto staged = candidate.set_accepted_autorig(review.identity_, {}, review.bytes_, review.digest_); !staged) {
        return failure(staged.error());
    }
    editor::ProjectCommandAdmission admission;
    auto result = execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Adopt Reviewed AutoRig"),
        "Adopt Reviewed AutoRig: bundle=" + review.digest_.hex() + " generated_weights=" + review.weight_receipt_.hex());
    if (result) review.session_.reset();
    return result;
}

} // namespace carto::application
