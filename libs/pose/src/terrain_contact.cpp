#include <carto/pose/terrain_contact.hpp>

#include <carto/core/diagnostic.hpp>
#include <carto/pose/ik.hpp>

#include <algorithm>
#include <utility>

namespace carto::pose {

namespace {

using Out = core::Result<TerrainContactSolve>;

Out fail(core::ErrorCode code, std::string message) {
    return Out::failure(core::Diagnostic(code, std::move(message)));
}

} // namespace

core::Result<TerrainContactSolve> solve_terrain_contact(
    TerrainContactProvider& provider,
    const kinematic::KinematicGraph& graph,
    const LocalPose& base_locals,
    const TerrainContactRequest& request,
    const GroundQuery& ground) {
    if (const auto valid = request.validate(); !valid) {
        return Out::failure(valid.error());
    }
    if (graph.find(request.pelvis) == nullptr) {
        return fail(core::ErrorCode::not_found, "terrain contact pelvis is not in the graph");
    }
    for (const auto& foot : request.feet) {
        if (graph.find(foot.root) == nullptr || graph.find(foot.mid) == nullptr ||
            graph.find(foot.effector) == nullptr) {
            return fail(core::ErrorCode::not_found, "terrain contact foot joint is not in the graph");
        }
    }
    auto base = evaluate_fk(graph, base_locals);
    if (!base) {
        return Out::failure(base.error());
    }
    std::map<kinematic::JointId, core::Vec3d> effector_world;
    for (const auto& foot : request.feet) {
        effector_world.emplace(foot.effector, base.value().world.at(foot.effector).translation);
    }

    auto planned = provider.plan(request, effector_world, ground);
    if (!planned) {
        return Out::failure(planned.error());
    }
    const TerrainContactPlan& plan = planned.value();
    if (const auto valid = validate_terrain_contact_plan(request, effector_world, plan); !valid) {
        return Out::failure(valid.error());
    }

    TerrainContactSolve solve;
    solve.pelvis_drop = plan.grounded.empty() ? 0.0 : plan.pelvis_drop;
    solve.solved_locals = base_locals;
    for (const auto& foot : request.feet) {
        solve.feet.push_back({foot.contact_id, false, 0.0});
    }
    if (plan.grounded.empty()) {
        return Out::success(std::move(solve));
    }

    // Lower the pelvis along world -Y, expressed in its parent's frame.
    const auto& world = base.value().world;
    core::Transform lowered = world.at(request.pelvis);
    lowered.translation.y -= solve.pelvis_drop;
    const auto* pelvis_node = graph.find(request.pelvis);
    const core::Transform parent_world = pelvis_node->parent
        ? world.at(*pelvis_node->parent)
        : base.value().root_frame;
    auto pelvis_local = local_from_world(parent_world, lowered);
    if (!pelvis_local) {
        return Out::failure(pelvis_local.error());
    }
    solve.solved_locals[request.pelvis] = pelvis_local.value();

    for (const auto& foot : request.feet) {
        const auto placement = std::find_if(plan.grounded.begin(), plan.grounded.end(),
            [&](const FootPlacement& p) { return p.contact_id == foot.contact_id; });
        if (placement == plan.grounded.end()) {
            continue;
        }
        TwoBoneIkRequest ik;
        ik.root = foot.root;
        ik.mid = foot.mid;
        ik.effector = foot.effector;
        ik.target = placement->target;
        ik.pole_vector = foot.pole_vector;
        auto solved = solve_two_bone(graph, solve.solved_locals, nullptr, ik);
        if (!solved) {
            return Out::failure(solved.error().with_context("foot " + foot.contact_id));
        }
        for (const auto& [joint, local] : solved.value().solved_locals) {
            solve.solved_locals[joint] = local;
        }
    }

    auto final_pose = evaluate_fk(graph, solve.solved_locals);
    if (!final_pose) {
        return Out::failure(final_pose.error());
    }
    for (std::size_t index = 0U; index < request.feet.size(); ++index) {
        const auto& foot = request.feet[index];
        const auto placement = std::find_if(plan.grounded.begin(), plan.grounded.end(),
            [&](const FootPlacement& p) { return p.contact_id == foot.contact_id; });
        if (placement == plan.grounded.end()) {
            continue;
        }
        const double residual =
            (final_pose.value().world.at(foot.effector).translation - placement->target).length();
        if (residual > foot.max_residual) {
            return fail(core::ErrorCode::validation_failed,
                "terrain contact foot " + foot.contact_id + " misses its target");
        }
        solve.feet[index].grounded = true;
        solve.feet[index].residual = residual;
    }
    return Out::success(std::move(solve));
}

} // namespace carto::pose
