#pragma once

#include <carto/core/math.hpp>
#include <carto/core/result.hpp>
#include <carto/kinematic/graph.hpp>

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace carto::pose {

// Public contract for terrain foot placement. A placement provider probes the
// ground under each foot and proposes where each grounded foot lands and how
// far the pelvis drops; Cartographer validates that proposal, then solves and
// verifies the legs with its own two-bone IK (terrain_contact.hpp). The
// planner is an optional provider: the public build ships none. Lengths are in
// scene units (metres under the canonical policy); +Y is up.

// One sphere sweep result. fraction in [0, 1] along the sweep delta; normal
// points out of the surface; penetration_depth is how far the swept sphere
// was found inside the surface at the reported fraction.
struct GroundHit {
    double fraction = 0.0;
    core::Vec3d normal{0.0, 1.0, 0.0};
    double penetration_depth = 0.0;
};

// Host-owned collision. Returns no hit when nothing is struck within delta;
// a failure means the query itself could not run.
class GroundQuery {
public:
    virtual ~GroundQuery() = default;
    [[nodiscard]] virtual core::Result<std::optional<GroundHit>> sweep_sphere(
        core::Vec3d origin,
        core::Vec3d delta,
        double radius) const = 0;
};

struct FootChain {
    static constexpr std::size_t kMaxContactIdBytes = 64U;

    std::string contact_id;
    kinematic::JointId root;
    kinematic::JointId mid;
    kinematic::JointId effector;
    // Height of the effector above the sole contact point.
    double sole_offset = 0.0;
    double max_residual = 0.02;
    // World-space bend direction for the knee; absent keeps the rest bend.
    std::optional<core::Vec3d> pole_vector;
};

struct TerrainContactRequest {
    static constexpr std::size_t kMaxFeet = 32U;

    kinematic::JointId pelvis;
    std::vector<FootChain> feet;
    double probe_up = 0.45;
    double probe_down = 0.85;
    double probe_radius = 0.06;
    double max_pelvis_drop = 0.35;

    [[nodiscard]] core::Result<void> validate() const;
};

struct FootPlacement {
    std::string contact_id;
    core::Vec3d target{};             // world-space effector target
    core::Vec3d normal{0.0, 1.0, 0.0}; // unit ground normal, y > 0
};

struct TerrainContactPlan {
    double pelvis_drop = 0.0;
    // Feet that found walkable ground; feet absent here stay airborne.
    std::vector<FootPlacement> grounded;
};

class TerrainContactProvider {
public:
    virtual ~TerrainContactProvider() = default;

    [[nodiscard]] virtual std::string_view provider_id() const noexcept = 0;
    // effector_world holds the base-pose world position of every foot effector.
    [[nodiscard]] virtual core::Result<TerrainContactPlan> plan(
        const TerrainContactRequest& request,
        const std::map<kinematic::JointId, core::Vec3d>& effector_world,
        const GroundQuery& ground) = 0;
};

// Contract check on a provider plan: every grounded contact names a foot of
// the request once; targets sit inside that foot's probe window; normals are
// unit and walkable; the pelvis drop is within [0, max_pelvis_drop] and no
// deeper than the lowest grounded target needs.
[[nodiscard]] core::Result<void> validate_terrain_contact_plan(
    const TerrainContactRequest& request,
    const std::map<kinematic::JointId, core::Vec3d>& effector_world,
    const TerrainContactPlan& plan);

} // namespace carto::pose
