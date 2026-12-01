#pragma once

#include <carto/kinematic/pose_preview.hpp>
#include <carto/kinematic/skin.hpp>
#include <carto/pose/fk.hpp>

#include <map>
#include <span>
#include <vector>

namespace carto::weights {

struct HingeSkinPreview {
    std::vector<core::Vec3d> positions;
    double angle_radians = 0.0;
    double max_local_displacement = 0.0;
};

// Evaluate one authored hinge and its descendants using the exact accepted
// binding. The caller supplies independently verified rest positions in
// canonical vertex order. Output stays in that mesh-local frame. Joints
// outside the hinge subtree stay at their authored rest transforms.
[[nodiscard]] core::Result<HingeSkinPreview> preview_hinge_skin(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const kinematic::JointLimitSet& limits,
    kinematic::JointId joint,
    double normalized_travel,
    std::span<const core::Vec3d> rest_positions);

struct SkinPosePreview {
    std::vector<core::Vec3d> positions;
    double max_local_displacement = 0.0;
};

// Blend the accepted binding against the controlled joint frames. Source and
// result use the same mesh-local frame and canonical vertex order.
[[nodiscard]] core::Result<SkinPosePreview> preview_chain_skin(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const kinematic::JointLimitSet& limits,
    const std::map<kinematic::JointId, double>& normalized_travel,
    std::span<const core::Vec3d> rest_positions);

// Deform against a complete evaluated pose in the accepted graph's bind frame.
[[nodiscard]] core::Result<SkinPosePreview> preview_skin_pose(
    const kinematic::SkinBinding& binding,
    const kinematic::KinematicGraph& graph,
    const pose::FkPose& pose,
    std::span<const core::Vec3d> rest_positions);

} // namespace carto::weights
