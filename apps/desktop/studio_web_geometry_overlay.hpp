#pragma once

#include <carto/editor/editor_camera.hpp>
#include <carto/editor/viewport_interaction.hpp>
#include <carto/web_geometry/overlay.hpp>
#include <carto/web_geometry/package.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace carto::studio {

[[nodiscard]] inline core::Result<web_geometry::RuntimeClusterPointerResult>
inspect_web_geometry_payload_pointer(const web_geometry::WebGeometryPackage& package,
    const web_geometry::ClusterOverlayPointerHit& candidate, const web_geometry::OverlayProjection& projection,
    web_geometry::OverlayViewport viewport, core::Vec2d pointer) {
    using Result = core::Result<web_geometry::RuntimeClusterPointerResult>;
    if (candidate.package_digest != package.digest.hex() || candidate.source_revision != package.source_revision) {
        return Result::failure({core::ErrorCode::stale_data, "Captured candidate is stale for this package."});
    }
    if (candidate.page == web_geometry::kUnassignedRuntimePage) {
        return Result::failure({core::ErrorCode::unsupported, "This candidate has no triangle payload."});
    }
    constexpr web_geometry::RuntimePageReadBudget budget{8U * 1024U * 1024U, 32'768U};
    const std::array page_ids{candidate.page};
    const auto pages = web_geometry::read_runtime_pages(package, package.digest, page_ids, budget);
    if (!pages) return Result::failure(pages.error());
    const auto& clusters = pages.value().front().payload.clusters;
    const auto cluster = std::find_if(clusters.begin(), clusters.end(), [&](const auto& decoded) {
        return decoded.cluster == candidate.cluster;
    });
    if (cluster == clusters.end()) {
        return Result::failure({core::ErrorCode::validation_failed, "The decoded page does not contain the captured cluster."});
    }
    return web_geometry::sample_runtime_cluster_pointer(*cluster, projection, viewport, pointer.x, pointer.y);
}

// Project mesh-local cluster bounds through the same navigation camera used
// by desktop markers. The finite depth interval is for conservative overlay
// clipping and pointer ordering only; it is not a rendered-depth receipt.
[[nodiscard]] inline core::Result<web_geometry::OverlayProjection>
web_geometry_projection(const editor::EditorCamera& camera,
    const core::Transform& model, const core::Bounds3d& bounds,
    web_geometry::OverlayViewport viewport, double aspect) {
    using Result = core::Result<web_geometry::OverlayProjection>;
    if (!camera.valid() || !model.finite() || !bounds.valid() || !viewport.validate() ||
        !std::isfinite(aspect) || aspect <= 0.0)
        return Result::failure({core::ErrorCode::invalid_argument,
            "Web geometry overlay requires a valid camera, transform, bounds and viewport"});
    const auto axes = camera.axes();
    const auto origin = model.translation - camera.position();
    const std::array<core::Vec3d, 3U> basis{
        model.rotation.rotate({model.scale.x, 0.0, 0.0}),
        model.rotation.rotate({0.0, model.scale.y, 0.0}),
        model.rotation.rotate({0.0, 0.0, model.scale.z})};
    const auto row = [&](core::Vec3d axis) {
        return std::array<double, 4U>{core::dot(axis, basis[0]), core::dot(axis, basis[1]),
                                     core::dot(axis, basis[2]), core::dot(axis, origin)};
    };
    auto x = row(axes.right);
    auto y = row(axes.up);
    auto depth = row(axes.forward);
    const bool perspective = camera.projection() == editor::EditorProjection::perspective;
    const double half_height = perspective ? std::tan(camera.vertical_fov() * 0.5)
                                          : camera.orthographic_height() * 0.5;
    if (!std::isfinite(half_height) || half_height <= 0.0 || !std::isfinite(aspect) || aspect <= 0.0)
        return Result::failure({core::ErrorCode::invalid_argument, "Web geometry camera projection is invalid"});
    for (double& value : x) value /= half_height * aspect;
    for (double& value : y) value /= half_height;
    std::array<double, 4U> z{};
    std::array<double, 4U> w{};
    if (perspective) {
        // Infinite-far depth preserves front-to-back order without claiming a
        // device depth range. Near matches the CPU viewport clipping policy.
        z = depth;
        z[3] -= std::max(1.0e-6, camera.distance() * 1.0e-3);
        w = depth;
    } else {
        double far_depth = 1.0;
        for (double bx : {bounds.minimum.x, bounds.maximum.x})
            for (double by : {bounds.minimum.y, bounds.maximum.y})
                for (double bz : {bounds.minimum.z, bounds.maximum.z})
                    far_depth = std::max(far_depth, depth[0] * bx + depth[1] * by + depth[2] * bz + depth[3]);
        far_depth += std::max(1.0, std::abs(far_depth) * 0.01);
        if (!std::isfinite(far_depth))
            return Result::failure({core::ErrorCode::unsupported, "Web geometry overlay depth exceeds its finite range"});
        for (std::size_t index = 0U; index < z.size(); ++index) z[index] = depth[index] / far_depth;
        w[3] = 1.0;
    }
    web_geometry::OverlayProjection projection{};
    for (std::size_t index = 0U; index < 4U; ++index) {
        projection.values[index] = x[index];
        projection.values[4U + index] = y[index];
        projection.values[8U + index] = z[index];
        projection.values[12U + index] = w[index];
    }
    if (auto valid = projection.validate(); !valid) return Result::failure(valid.error());
    return Result::success(std::move(projection));
}

// The work-surface camera maps world X/Z to screen X/up and looks in +Y.
// Fit only this object's transformed bounds for diagnostic depth ordering.
[[nodiscard]] inline core::Result<web_geometry::OverlayProjection>
web_geometry_projection(const editor::WorkSurfaceCamera& camera,
    const core::Transform& model, const core::Bounds3d& bounds,
    web_geometry::OverlayViewport viewport, double aspect) {
    using Result = core::Result<web_geometry::OverlayProjection>;
    if (!camera.valid() || !model.finite() || !bounds.valid() || !viewport.validate() ||
        !std::isfinite(aspect) || aspect <= 0.0)
        return Result::failure({core::ErrorCode::invalid_argument,
            "Web geometry overlay requires a valid plan camera, transform, bounds and viewport"});
    const std::array<core::Vec3d, 3U> basis{
        model.rotation.rotate({model.scale.x, 0.0, 0.0}),
        model.rotation.rotate({0.0, model.scale.y, 0.0}),
        model.rotation.rotate({0.0, 0.0, model.scale.z})};
    const auto row = [&](core::Vec3d axis, double offset) {
        return std::array<double, 4U>{core::dot(axis, basis[0]), core::dot(axis, basis[1]),
            core::dot(axis, basis[2]), core::dot(axis, model.translation) - offset};
    };
    auto x = row({1.0, 0.0, 0.0}, camera.target().x);
    auto y = row({0.0, 0.0, 1.0}, camera.target().y);
    auto z = row({0.0, 1.0, 0.0}, 0.0);
    double minimum = std::numeric_limits<double>::infinity();
    double maximum = -std::numeric_limits<double>::infinity();
    for (double bx : {bounds.minimum.x, bounds.maximum.x})
        for (double by : {bounds.minimum.y, bounds.maximum.y})
            for (double bz : {bounds.minimum.z, bounds.maximum.z}) {
                const double depth = z[0] * bx + z[1] * by + z[2] * bz + z[3];
                if (!std::isfinite(depth))
                    return Result::failure({core::ErrorCode::unsupported,
                        "Web geometry plan depth exceeds its finite range"});
                minimum = std::min(minimum, depth);
                maximum = std::max(maximum, depth);
            }
    const double span = maximum - minimum;
    const double padding = std::max(1.0, span * 0.01);
    const double near_depth = minimum - padding;
    const double depth_range = span + 2.0 * padding;
    const double half_height = camera.view_height() * 0.5;
    if (!std::isfinite(near_depth) || !std::isfinite(depth_range) || depth_range <= 0.0 ||
        !std::isfinite(half_height * aspect) || half_height * aspect <= 0.0)
        return Result::failure({core::ErrorCode::unsupported,
            "Web geometry plan projection exceeds its finite range"});
    for (double& value : x) value /= half_height * aspect;
    for (double& value : y) value /= half_height;
    z[3] -= near_depth;
    for (double& value : z) value /= depth_range;
    web_geometry::OverlayProjection projection{};
    for (std::size_t index = 0U; index < 4U; ++index) {
        projection.values[index] = x[index];
        projection.values[4U + index] = y[index];
        projection.values[8U + index] = z[index];
    }
    projection.values[15U] = 1.0;
    if (auto valid = projection.validate(); !valid) return Result::failure(valid.error());
    return Result::success(std::move(projection));
}

} // namespace carto::studio
