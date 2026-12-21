#include <carto/production_authoring/drape_problem.hpp>

#include <carto/core/diagnostic.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace carto::production_authoring {

namespace {

using core::Vec3d;

core::Result<void> invalid(std::string message) {
    return core::Result<void>::failure(
        core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message)));
}

bool positive(double value) noexcept { return std::isfinite(value) && value > 0.0; }
bool non_negative(double value) noexcept { return std::isfinite(value) && value >= 0.0; }

bool bounded(Vec3d v) noexcept {
    return v.finite() && std::abs(v.x) <= DrapeProblem::kMaxCoordinate &&
           std::abs(v.y) <= DrapeProblem::kMaxCoordinate &&
           std::abs(v.z) <= DrapeProblem::kMaxCoordinate;
}

double angle_between(Vec3d a, Vec3d b) noexcept {
    // atan2 form stays accurate near 0 and pi.
    return std::atan2(core::cross(a, b).length(), core::dot(a, b));
}

Vec3d triangle_normal(std::span<const Vec3d> p, const std::array<std::uint32_t, 3>& t) noexcept {
    return core::cross(p[t[1]] - p[t[0]], p[t[2]] - p[t[0]]);
}

using EdgeKey = std::pair<std::uint32_t, std::uint32_t>;

EdgeKey edge_key(std::uint32_t a, std::uint32_t b) noexcept {
    return a < b ? EdgeKey{a, b} : EdgeKey{b, a};
}

} // namespace

core::Result<void> DrapeFabric::validate() const {
    if (!positive(areal_density) || !positive(thickness) || !positive(stretch_stiffness) ||
        !positive(shear_stiffness) || !positive(bend_stiffness) || !non_negative(friction) ||
        !non_negative(damping)) {
        return invalid("drape fabric needs positive density, thickness and stiffness");
    }
    return core::Result<void>::success();
}

core::Result<void> DrapeCollider::validate() const {
    if (!bounded(a) || !std::isfinite(radius) || radius < 0.0 || !non_negative(friction)) {
        return invalid("drape collider is not finite");
    }
    switch (shape) {
    case DrapeColliderShape::sphere:
        if (!positive(radius)) return invalid("drape sphere needs a positive radius");
        break;
    case DrapeColliderShape::capsule:
        if (!positive(radius) || !bounded(b)) return invalid("drape capsule needs a radius and end");
        break;
    case DrapeColliderShape::plane:
        if (!normal.finite() || std::abs(normal.length() - 1.0) > 1.0e-6) {
            return invalid("drape plane needs a unit normal");
        }
        break;
    default:
        return invalid("drape collider shape is unknown");
    }
    return core::Result<void>::success();
}

double DrapeCollider::signed_distance(Vec3d p) const noexcept {
    switch (shape) {
    case DrapeColliderShape::sphere:
        return (p - a).length() - radius;
    case DrapeColliderShape::capsule: {
        const Vec3d axis = b - a;
        const double len2 = axis.length_squared();
        const double t = len2 > 0.0 ? std::clamp(core::dot(p - a, axis) / len2, 0.0, 1.0) : 0.0;
        return (p - (a + axis * t)).length() - radius;
    }
    case DrapeColliderShape::plane:
        return core::dot(p - a, normal);
    }
    return 0.0;
}

core::Result<void> DrapeProblem::validate() const {
    if (rest_positions.size() < 3U || rest_positions.size() > kMaxVertices ||
        triangles.empty() || triangles.size() > kMaxTriangles || pins.size() > kMaxPins ||
        colliders.size() > kMaxColliders) {
        return invalid("drape problem sizes are outside their limits");
    }
    for (const auto& p : rest_positions) {
        if (!bounded(p)) return invalid("drape rest position is not finite or bounded");
    }
    std::map<EdgeKey, int> edge_uses;
    for (const auto& t : triangles) {
        if (t[0] >= rest_positions.size() || t[1] >= rest_positions.size() ||
            t[2] >= rest_positions.size() || t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
            return invalid("drape triangle indexes are out of range or repeated");
        }
        if (triangle_normal(rest_positions, t).length() <= 1.0e-14) {
            return invalid("drape triangle is degenerate at rest");
        }
        for (int e = 0; e < 3; ++e) {
            if (++edge_uses[edge_key(t[e], t[(e + 1) % 3])] > 2) {
                return invalid("drape surface edge is shared by more than two triangles");
            }
        }
    }
    std::set<std::uint32_t> pinned;
    for (const auto& pin : pins) {
        if (pin.vertex >= rest_positions.size() || !pinned.insert(pin.vertex).second ||
            !bounded(pin.target)) {
            return invalid("drape pin vertex is out of range, repeated or not finite");
        }
    }
    for (const auto& collider : colliders) {
        if (auto result = collider.validate(); !result) return result;
    }
    if (auto result = fabric.validate(); !result) return result;
    if (!gravity.finite() || iterations == 0U || iterations > 1'000'000U ||
        !positive(time_step) || time_step > 1.0 || stable_seed == 0U) {
        return invalid("drape problem gravity, iterations, time step or seed is malformed");
    }
    return core::Result<void>::success();
}

core::Result<DrapeMeasurement> measure_drape(
    const DrapeProblem& problem,
    std::span<const Vec3d> positions) {
    using Out = core::Result<DrapeMeasurement>;
    if (auto result = problem.validate(); !result) return Out::failure(result.error());
    if (positions.size() != problem.rest_positions.size()) {
        return Out::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "drape positions do not match the rest surface"));
    }
    for (const auto& p : positions) {
        if (!bounded(p)) {
            return Out::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "drape position is not finite or bounded"));
        }
    }
    const std::span<const Vec3d> rest(problem.rest_positions);
    DrapeMeasurement m;
    std::map<EdgeKey, std::vector<std::size_t>> edge_triangles;
    for (std::size_t ti = 0; ti < problem.triangles.size(); ++ti) {
        const auto& t = problem.triangles[ti];
        for (int c = 0; c < 3; ++c) {
            const auto i = t[c], j = t[(c + 1) % 3], k = t[(c + 2) % 3];
            edge_triangles[edge_key(i, j)].push_back(ti);
            const double rest_angle = angle_between(rest[j] - rest[i], rest[k] - rest[i]);
            const double angle = angle_between(positions[j] - positions[i], positions[k] - positions[i]);
            m.maximum_shear = std::max(m.maximum_shear, std::abs(angle - rest_angle));
        }
    }
    for (const auto& [edge, tris] : edge_triangles) {
        const double rest_length = (rest[edge.second] - rest[edge.first]).length();
        const double length = (positions[edge.second] - positions[edge.first]).length();
        m.maximum_strain = std::max(m.maximum_strain, std::abs(length / rest_length - 1.0));
        if (tris.size() == 2U) {
            const auto& t0 = problem.triangles[tris[0]];
            const auto& t1 = problem.triangles[tris[1]];
            const double rest_fold = angle_between(triangle_normal(rest, t0), triangle_normal(rest, t1));
            const double fold = angle_between(
                triangle_normal(positions, t0), triangle_normal(positions, t1));
            m.maximum_bend = std::max(m.maximum_bend, std::abs(fold - rest_fold));
        }
    }
    for (const auto& pin : problem.pins) {
        m.maximum_pin_error =
            std::max(m.maximum_pin_error, (positions[pin.vertex] - pin.target).length());
    }
    for (const auto& collider : problem.colliders) {
        for (const auto& p : positions) {
            m.maximum_penetration = std::max(m.maximum_penetration, -collider.signed_distance(p));
        }
    }
    return Out::success(m);
}

} // namespace carto::production_authoring
