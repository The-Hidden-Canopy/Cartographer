#include <carto/weights/pose_preview.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace carto::weights {

core::Result<HingeSkinPreview> preview_hinge_skin(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const kinematic::JointLimitSet& limits,
    kinematic::JointId joint,
    double normalized_travel,
    std::span<const core::Vec3d> rest_positions) {
    using Result = core::Result<HingeSkinPreview>;
    const auto fail = [](const char* message) {
        return Result::failure(core::Diagnostic(core::ErrorCode::validation_failed, message));
    };
    if (rest_positions.empty() || rest_positions.size() > kinematic::SkinBinding::kMaxInfluencedVertices ||
        !std::all_of(rest_positions.begin(), rest_positions.end(), [](const auto& point) { return point.finite(); }))
        return fail("skin pose preview requires bounded finite source positions");
    if (auto valid = binding.validate(); !valid) return Result::failure(valid.error());
    const auto pose = kinematic::preview_hinge_pose(graph, limits, joint, normalized_travel);
    if (!pose) return Result::failure(pose.error());
    const auto graph_digest = graph.canonical_digest();
    if (!graph_digest || graph_digest.value() != binding.graph_digest)
        return fail("skin pose preview graph differs from the accepted binding");

    const auto& mesh_bind = binding.mesh_bind_transform;
    if (mesh_bind.scale.x == 0.0 || mesh_bind.scale.y == 0.0 || mesh_bind.scale.z == 0.0)
        return fail("skin pose preview requires an invertible mesh bind transform");

    std::multimap<kinematic::JointId, kinematic::JointId> children;
    for (const auto& [id, node] : graph.nodes()) {
        if (node.parent) children.emplace(*node.parent, id);
    }
    std::set<kinematic::JointId> moving;
    std::vector<kinematic::JointId> pending{joint};
    while (!pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        moving.insert(id);
        const auto [first, last] = children.equal_range(id);
        for (auto child = first; child != last; ++child) pending.push_back(child->second);
    }

    const auto& hinge = pose.value();
    if (!std::isfinite(hinge.angle_radians)) return fail("skin pose preview produced a non-finite hinge angle");
    const double sine = std::sin(hinge.angle_radians * 0.5);
    const core::Quaternion rotation{
        hinge.axis_in_root.x * sine, hinge.axis_in_root.y * sine, hinge.axis_in_root.z * sine,
        std::cos(hinge.angle_radians * 0.5)};
    const auto bind_rotation = mesh_bind.rotation.normalized();
    const core::Quaternion inverse_bind{-bind_rotation.x, -bind_rotation.y, -bind_rotation.z, bind_rotation.w};
    HingeSkinPreview result;
    result.positions.assign(rest_positions.begin(), rest_positions.end());
    result.angle_radians = hinge.angle_radians;
    for (const auto& [index, influences] : binding.influences) {
        if (index >= rest_positions.size()) return fail("skin pose preview references an absent vertex");
        double weight = 0.0;
        double total_weight = 0.0;
        for (const auto& influence : influences) {
            if (!graph.find(influence.joint)) return fail("skin pose preview references an absent joint");
            total_weight += influence.weight;
            if (moving.contains(influence.joint)) weight += influence.weight;
        }
        if (weight == 0.0 || hinge.angle_radians == 0.0) continue;
        const auto rest = rest_positions[index];
        const auto model = mesh_bind.translation +
            bind_rotation.rotate(core::componentwise_multiply(mesh_bind.scale, rest));
        const auto moved = hinge.pivot_in_root + rotation.rotate(model - hinge.pivot_in_root);
        const auto displacement = inverse_bind.rotate(moved - model);
        const core::Vec3d delta{displacement.x / mesh_bind.scale.x,
            displacement.y / mesh_bind.scale.y, displacement.z / mesh_bind.scale.z};
        const auto blended_delta = delta * (weight / total_weight);
        result.positions[index] = rest + blended_delta;
        const double length = std::hypot(blended_delta.x, blended_delta.y, blended_delta.z);
        if (!result.positions[index].finite() || !std::isfinite(length))
            return fail("skin pose preview produced a non-finite point");
        result.max_local_displacement = std::max(result.max_local_displacement, length);
    }
    return Result::success(std::move(result));
}

namespace {

bool invertible_scale(core::Vec3d scale) noexcept {
    return scale.x != 0.0 && scale.y != 0.0 && scale.z != 0.0;
}

core::Vec3d divide_components(core::Vec3d value, core::Vec3d scale) noexcept {
    return {value.x / scale.x, value.y / scale.y, value.z / scale.z};
}

core::Quaternion inverse_rotation(core::Quaternion rotation) noexcept {
    return {-rotation.x, -rotation.y, -rotation.z, rotation.w};
}

core::Vec3d transform_point(const core::Transform& frame, core::Vec3d point) noexcept {
    return frame.translation + frame.rotation.rotate(core::componentwise_multiply(frame.scale, point));
}

auto frame_components(const core::Transform& frame) noexcept {
    return std::tie(frame.translation.x, frame.translation.y, frame.translation.z,
        frame.rotation.x, frame.rotation.y, frame.rotation.z, frame.rotation.w,
        frame.scale.x, frame.scale.y, frame.scale.z);
}

core::Result<SkinPosePreview> blend_skin_pose(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const std::map<kinematic::JointId, core::Transform>& rest_frames,
    const std::map<kinematic::JointId, core::Transform>& posed_frames,
    std::span<const core::Vec3d> rest_positions) {
    using Result = core::Result<SkinPosePreview>;
    const auto fail = [](const char* message) {
        return Result::failure(core::Diagnostic(core::ErrorCode::validation_failed, message));
    };
    if (rest_positions.empty() || rest_positions.size() > kinematic::SkinBinding::kMaxInfluencedVertices ||
        !std::all_of(rest_positions.begin(), rest_positions.end(), [](const auto& point) { return point.finite(); }))
        return fail("skin pose preview requires bounded finite source positions");
    if (auto valid = binding.validate(); !valid) return Result::failure(valid.error());
    const auto graph_digest = graph.canonical_digest();
    if (!graph_digest || graph_digest.value() != binding.graph_digest)
        return fail("skin pose preview graph differs from the accepted binding");
    const auto& mesh_bind = binding.mesh_bind_transform;
    if (!invertible_scale(mesh_bind.scale)) return fail("skin pose preview requires an invertible mesh bind transform");

    if (posed_frames.size() != rest_frames.size())
        return fail("skin pose preview requires a frame for every joint in the graph");

    struct JointFrames {
        const core::Transform& rest;
        const core::Transform& posed;
        core::Quaternion inverse_rest;
        bool moved;
    };
    std::map<kinematic::JointId, JointFrames> joints;
    for (const auto& [id, rest] : rest_frames) {
        if (!invertible_scale(rest.scale)) return fail("skin pose preview requires invertible rest joint frames");
        const auto posed = posed_frames.find(id);
        if (posed == posed_frames.end() || !posed->second.finite() || !invertible_scale(posed->second.scale))
            return fail("skin pose preview is missing a valid evaluated joint frame");
        joints.emplace(id, JointFrames{rest, posed->second, inverse_rotation(rest.rotation),
            frame_components(rest) != frame_components(posed->second)});
    }

    const auto inverse_bind = inverse_rotation(mesh_bind.rotation);
    SkinPosePreview result;
    result.positions.assign(rest_positions.begin(), rest_positions.end());
    for (const auto& [index, influences] : binding.influences) {
        if (index >= rest_positions.size()) return fail("skin pose preview references an absent vertex");
        const auto rest = rest_positions[index];
        const auto model = transform_point(mesh_bind, rest);
        if (!model.finite()) return fail("skin pose preview produced a non-finite bind point");
        core::Vec3d model_displacement{};
        double total_weight = 0.0;
        for (const auto& influence : influences) {
            const auto joint = joints.find(influence.joint);
            if (joint == joints.end()) return fail("skin pose preview references an absent joint");
            const auto& frames = joint->second;
            total_weight += influence.weight;
            if (!frames.moved) continue;
            const auto joint_point = divide_components(frames.inverse_rest.rotate(model - frames.rest.translation),
                frames.rest.scale);
            const auto moved = transform_point(frames.posed, joint_point);
            model_displacement = model_displacement + (moved - model) * influence.weight;
        }
        const auto delta = divide_components(inverse_bind.rotate(model_displacement * (1.0 / total_weight)), mesh_bind.scale);
        result.positions[index] = rest + delta;
        const double length = delta.length();
        if (!result.positions[index].finite() || !std::isfinite(length))
            return fail("skin pose preview produced a non-finite point");
        result.max_local_displacement = std::max(result.max_local_displacement, length);
    }
    return Result::success(std::move(result));
}

} // namespace

core::Result<SkinPosePreview> preview_skin_pose(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const pose::FkPose& posed,
    std::span<const core::Vec3d> rest_positions) {
    using Result = core::Result<SkinPosePreview>;
    const auto rest = pose::evaluate_fk(graph);
    if (!rest) return Result::failure(rest.error());
    if (frame_components(rest.value().root_frame) != frame_components(posed.root_frame))
        return Result::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "evaluated skin pose requires the graph's canonical bind frame"));
    return blend_skin_pose(binding, graph, rest.value().world, posed.world, rest_positions);
}

core::Result<SkinPosePreview> preview_chain_skin(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const kinematic::JointLimitSet& limits,
    const std::map<kinematic::JointId, double>& normalized_travel,
    std::span<const core::Vec3d> rest_positions) {
    constexpr auto rest_mode = kinematic::UncontrolledJointPose::rest;
    const auto rest = kinematic::preview_chain_poses(graph, limits, {}, rest_mode);
    if (!rest) return core::Result<SkinPosePreview>::failure(rest.error());
    const auto posed = kinematic::preview_chain_poses(graph, limits, normalized_travel, rest_mode);
    if (!posed) return core::Result<SkinPosePreview>::failure(posed.error());
    return blend_skin_pose(binding, graph, rest.value(), posed.value(), rest_positions);
}

} // namespace carto::weights
