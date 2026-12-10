#pragma once

#include <carto/pose/ik_fk_authoring.hpp>
#include <carto/workspace/store.hpp>

#include <set>
#include <span>

namespace carto::application::detail {

inline constexpr std::size_t kTracksPerIkFkLimb = 7U;

// Native FK/IK matching requires rest-pose ancestors. Independent limb
// subtrees can share a torso, and their local solves compose without order.
inline core::Result<void> validate_independent_ik_fk_limbs(
    std::span<const pose::IkFkAuthoring> limbs, const kinematic::KinematicGraph& graph) {
    const auto refuse = [](const char* message) {
        return core::Result<void>::failure({core::ErrorCode::validation_failed, message});
    };
    if (limbs.empty() || limbs.size() > workspace::CharacterSourceBundle::kMaxControlAxisTracks / kTracksPerIkFkLimb)
        return refuse("the workspace requires a bounded set of explicit IK/FK limbs");
    std::set<character::ControlId> owned_controls;
    std::set<kinematic::JointId> roots;
    for (const auto& limb : limbs) {
        if (!limb.ik_pole || !roots.insert(limb.chain.root).second)
            return refuse("each limb requires a distinct root and an explicit pole control");
        for (const auto id : {limb.ik_target, *limb.ik_pole, limb.mode_control}) {
            if (!owned_controls.insert(id).second)
                return refuse("IK/FK limbs cannot share target, pole or mode controls");
        }
    }
    for (const auto root : roots) {
        auto* node = graph.find(root);
        if (!node) return refuse("an IK/FK limb root is missing from the rig");
        while (node->parent) {
            if (roots.contains(*node->parent))
                return refuse("IK/FK limbs must own independent rig subtrees");
            node = graph.find(*node->parent);
            if (!node) return refuse("an IK/FK limb ancestor is missing from the rig");
        }
    }
    return core::Result<void>::success();
}

} // namespace carto::application::detail
