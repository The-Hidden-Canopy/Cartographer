#pragma once

#include <carto/production/bake_graph.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <span>
#include <utility>

namespace carto::production::detail {

inline constexpr std::size_t kMaxScalarProjectionRays = 1'000'000U;

struct ScalarProjectionTriangle {
    std::uint64_t face_id = 0U;
    std::uint32_t fan_index = 0U;
    std::array<core::Vec3d, 3U> positions{};
};

struct ScalarProjectionRay {
    geometry::FaceId target_face;
    std::uint32_t x = 0U;
    std::uint32_t y = 0U;
    core::Vec3d origin;
    core::Vec3d direction;
    double maximum_distance = 0.0;
    double minimum_distance = 0.0;
};

struct ScalarProjectionHit {
    std::uint64_t source_face_id = 0U;
    std::uint32_t source_fan_index = 0U;
    double distance = 0.0;
    bool hit = false;
    std::array<double, 3U> barycentric{};
};

using ScalarProjectionWorker = std::function<core::Result<std::vector<ScalarProjectionHit>>(
    std::span<const ScalarProjectionTriangle>, std::span<const ScalarProjectionRay>, BakeBackfacePolicy)>;

template <typename ReferenceHit, typename Triangle, typename CastReference>
[[nodiscard]] core::Result<std::vector<std::optional<ReferenceHit>>> verify_scalar_projection(
    const std::vector<Triangle>& source, std::span<const ScalarProjectionRay> rays,
    BakeBackfacePolicy backface_policy, const ScalarProjectionWorker& worker,
    CastReference cast_reference, std::stop_token stop_token) {
    using Output = core::Result<std::vector<std::optional<ReferenceHit>>>;
    const auto cancelled = [] {
        return Output::failure(core::Diagnostic(core::ErrorCode::invalid_state, "scalar projection cancelled"));
    };
    if (rays.empty()) return Output::success({});
    std::vector<ScalarProjectionTriangle> triangles;
    triangles.reserve(source.size());
    for (const auto& triangle : source) {
        if (stop_token.stop_requested()) return cancelled();
        triangles.push_back({triangle.face.value, triangle.fan_index, triangle.positions});
    }
    const auto outcomes = worker(triangles, rays, backface_policy);
    if (stop_token.stop_requested()) return cancelled();
    if (!outcomes) return Output::failure(outcomes.error());
    if (outcomes.value().size() != rays.size()) {
        return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
            "scalar projection worker returned the wrong number of outcomes"));
    }
    std::vector<std::optional<ReferenceHit>> verified;
    verified.reserve(rays.size());
    for (std::size_t index = 0U; index < rays.size(); ++index) {
        if (stop_token.stop_requested()) return cancelled();
        const auto& ray = rays[index];
        const auto& outcome = outcomes.value()[index];
        const auto canonical = cast_reference(ray, backface_policy);
        const auto* selected = canonical ? &source[canonical->triangle_index] : nullptr;
        constexpr double distance_tolerance = 1e-4;
        if (outcome.hit != canonical.has_value() ||
            (selected && (outcome.source_face_id != selected->face.value || outcome.source_fan_index != selected->fan_index ||
                !std::isfinite(outcome.distance) || outcome.distance < ray.minimum_distance ||
                outcome.distance > ray.maximum_distance ||
                std::abs(outcome.distance - canonical->distance) > distance_tolerance * std::max(1.0, canonical->distance)))) {
            return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                "scalar projection differs from the canonical CPU hit on face " +
                std::to_string(ray.target_face.value) + " at " + std::to_string(ray.x) + "," + std::to_string(ray.y)));
        }
        if (canonical) {
            for (std::size_t corner = 0U; corner < canonical->barycentric.size(); ++corner) {
                if (!std::isfinite(outcome.barycentric[corner]) ||
                    std::abs(outcome.barycentric[corner] - canonical->barycentric[corner]) > 1e-4) {
                    return Output::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                        "scalar projection barycentrics differ from the canonical CPU hit"));
                }
            }
        }
        verified.push_back(canonical);
    }
    return Output::success(std::move(verified));
}

// The backend selects each hit. Independently verify the selection and use
// the canonical double-precision distance for the sealed scalar artifact.
[[nodiscard]] HeightDisplacementExecutionReport compile_height_displacement_with_projection(
    const HeightDisplacementRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    const ScalarProjectionWorker& worker,
    std::stop_token stop_token = {});

[[nodiscard]] ThicknessExecutionReport compile_thickness_with_projection(
    const ThicknessRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    const ScalarProjectionWorker& worker,
    std::stop_token stop_token = {});

[[nodiscard]] CurvatureExecutionReport compile_curvature_with_projection(
    const CurvatureRecipe& recipe,
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& target,
    const ScalarProjectionWorker& worker,
    std::stop_token stop_token = {});

} // namespace carto::production::detail
