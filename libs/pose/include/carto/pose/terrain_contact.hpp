#pragma once

#include <carto/pose/fk.hpp>
#include <carto/pose/terrain_contact_plan.hpp>

#include <string>
#include <vector>

namespace carto::pose {

struct FootSolve {
    std::string contact_id;
    bool grounded = false;
    double residual = 0.0;
};

struct TerrainContactSolve {
    double pelvis_drop = 0.0;
    LocalPose solved_locals;
    std::vector<FootSolve> feet; // request order
};

// Plans with the provider, validates the plan, lowers the pelvis, solves each
// grounded leg with analytic two-bone IK and verifies every grounded effector
// by FK against its target and max_residual. Fails closed on any step; a plan
// with no grounded feet returns the base pose unchanged.
[[nodiscard]] core::Result<TerrainContactSolve> solve_terrain_contact(
    TerrainContactProvider& provider,
    const kinematic::KinematicGraph& graph,
    const LocalPose& base_locals,
    const TerrainContactRequest& request,
    const GroundQuery& ground);

} // namespace carto::pose
