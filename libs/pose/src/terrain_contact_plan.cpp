#include <carto/pose/terrain_contact_plan.hpp>

#include <carto/core/diagnostic.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace carto::pose {

namespace {

constexpr double kTolerance = 1.0e-9;
constexpr double kUnitTolerance = 1.0e-6;

core::Result<void> invalid(std::string message) {
    return core::Result<void>::failure(
        core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message)));
}

core::Result<void> rejected(std::string message) {
    return core::Result<void>::failure(
        core::Diagnostic(core::ErrorCode::validation_failed, std::move(message)));
}

bool non_negative(double value) noexcept { return std::isfinite(value) && value >= 0.0; }

} // namespace

core::Result<void> TerrainContactRequest::validate() const {
    if (!pelvis) {
        return invalid("terrain contact needs a pelvis joint");
    }
    if (feet.empty() || feet.size() > kMaxFeet) {
        return invalid("terrain contact needs 1 to 32 feet");
    }
    if (!non_negative(probe_up) || !std::isfinite(probe_down) || probe_down <= 0.0 ||
        !std::isfinite(probe_radius) || probe_radius <= 0.0 || probe_radius > 0.5 ||
        !non_negative(max_pelvis_drop)) {
        return invalid("terrain contact probe bounds must be finite and positive");
    }
    std::set<std::string_view> ids;
    std::set<kinematic::JointId> effectors;
    for (const auto& foot : feet) {
        if (foot.contact_id.empty() || foot.contact_id.size() > FootChain::kMaxContactIdBytes) {
            return invalid("foot contact id is empty or too long");
        }
        if (!ids.insert(foot.contact_id).second) {
            return invalid("foot contact ids must be unique");
        }
        if (!foot.root || !foot.mid || !foot.effector || foot.root == foot.mid ||
            foot.mid == foot.effector || foot.root == foot.effector ||
            foot.root == pelvis || foot.mid == pelvis || foot.effector == pelvis) {
            return invalid("foot chain joints must be set, distinct and below the pelvis");
        }
        if (!effectors.insert(foot.effector).second) {
            return invalid("two feet share an effector");
        }
        if (!std::isfinite(foot.sole_offset) || !std::isfinite(foot.max_residual) ||
            foot.max_residual <= 0.0) {
            return invalid("foot sole offset and residual must be finite, residual positive");
        }
        if (foot.pole_vector && (!foot.pole_vector->finite() ||
                foot.pole_vector->length_squared() <= 1.0e-12)) {
            return invalid("foot pole vector must be finite and non-zero");
        }
    }
    return core::Result<void>::success();
}

core::Result<void> validate_terrain_contact_plan(
    const TerrainContactRequest& request,
    const std::map<kinematic::JointId, core::Vec3d>& effector_world,
    const TerrainContactPlan& plan) {
    if (!std::isfinite(plan.pelvis_drop) || plan.pelvis_drop < -kTolerance ||
        plan.pelvis_drop > request.max_pelvis_drop + kTolerance) {
        return rejected("terrain plan pelvis drop leaves [0, max_pelvis_drop]");
    }
    if (plan.grounded.size() > request.feet.size()) {
        return rejected("terrain plan grounds more feet than the request has");
    }
    std::set<std::string_view> seen;
    double needed_drop = 0.0;
    for (const auto& placement : plan.grounded) {
        const auto foot = std::find_if(request.feet.begin(), request.feet.end(),
            [&](const FootChain& chain) { return chain.contact_id == placement.contact_id; });
        if (foot == request.feet.end() || !seen.insert(placement.contact_id).second) {
            return rejected("terrain plan names an unknown or repeated foot");
        }
        const auto base = effector_world.find(foot->effector);
        if (base == effector_world.end() || !base->second.finite()) {
            return rejected("terrain plan foot has no base effector position");
        }
        if (!placement.target.finite() || !placement.normal.finite() ||
            std::abs(placement.normal.length() - 1.0) > kUnitTolerance ||
            placement.normal.y <= 0.0) {
            return rejected("terrain plan target or normal is not usable ground");
        }
        // The sweep runs straight down through a sphere of probe_radius, so a
        // contact point can sit at most one sphere (plus penetration) off axis.
        const core::Vec3d offset = placement.target - base->second;
        const double reach = 2.0 * request.probe_radius + kTolerance;
        const double sole = std::abs(foot->sole_offset);
        if (std::hypot(offset.x, offset.z) > reach ||
            offset.y > request.probe_up + reach + sole ||
            offset.y < -(request.probe_down + reach + sole)) {
            return rejected("terrain plan target is outside the foot's probe window");
        }
        needed_drop = std::max(needed_drop, -offset.y);
    }
    if (plan.pelvis_drop > needed_drop + kTolerance) {
        return rejected("terrain plan drops the pelvis further than any grounded foot needs");
    }
    if (plan.grounded.empty() && plan.pelvis_drop > kTolerance) {
        return rejected("terrain plan drops the pelvis with no grounded feet");
    }
    return core::Result<void>::success();
}

} // namespace carto::pose
