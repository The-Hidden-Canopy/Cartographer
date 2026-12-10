#pragma once

#include <carto/project/presentation_catalog.hpp>
#include <carto/render/material.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace carto::production {

// Bounded midpoint integration of a rectangular emitter. Intensity is
// interpreted as linear radiance for area lights and radiant intensity for
// point/spot lights; range applies the same finite smooth cutoff to each.
// This returns incident-light samples only; visibility is caller-owned.
struct AuthoringLocalLightSamples {
    std::array<render::PbrLight, 16> lights{};
    std::size_t count = 0;
};
struct AuthoringPreparedLocalLight {
    project::AuthoredLightKind kind = project::AuthoredLightKind::point;
    core::Vec3d origin{}, right{}, up{}, forward{}, radiance{};
    double range = 0, width = 0, height = 0, outer_cosine = 1, inner_cosine = 1, weight = 1;
    std::uint32_t samples_per_axis = 1;
};

[[nodiscard]] inline core::Result<AuthoringPreparedLocalLight> prepare_authoring_local_light(
    const project::AuthoredLight& source, const core::Transform& transform,
    std::uint32_t area_samples_per_axis = 4) {
    using Result = core::Result<AuthoringPreparedLocalLight>;
    if (auto valid = source.validate(); !valid) return Result::failure(valid.error());
    if (!transform.finite() || source.kind == project::AuthoredLightKind::directional)
        return Result::failure({core::ErrorCode::invalid_argument, "local light requires a finite transform"});
    if (area_samples_per_axis != 1 && area_samples_per_axis != 2 && area_samples_per_axis != 4)
        return Result::failure({core::ErrorCode::invalid_argument, "area light samples per axis must be 1, 2, or 4"});
    const bool area = source.kind == project::AuthoredLightKind::area;
    const auto right = transform.rotation.rotate({transform.scale.x, 0, 0});
    const auto up = transform.rotation.rotate({0, transform.scale.y, 0});
    const auto forward = area ? (core::cross(right, up) * -1.0).normalized()
                              : transform.rotation.rotate({0, 0, -1}).normalized();
    if (!forward.finite() || (area && (right.length() <= 1e-12 || up.length() <= 1e-12)))
        return Result::failure({core::ErrorCode::validation_failed, "local light orientation or area is degenerate"});
    const double area_weight = area ? source.area_width * source.area_height *
        right.length() * up.length() / double(area_samples_per_axis * area_samples_per_axis) : 1.0;
    const auto radiance = source.linear_color * source.intensity;
    if (!std::isfinite(area_weight) || !radiance.finite())
        return Result::failure({core::ErrorCode::validation_failed, "local light area exceeds finite bounds"});
    return Result::success({source.kind, transform.translation, right, up, forward, radiance,
        source.range, source.area_width, source.area_height, std::cos(source.outer_cone_radians),
        std::cos(source.inner_cone_radians), area_weight, area ? area_samples_per_axis : 1U});
}

[[nodiscard]] inline core::Result<AuthoringLocalLightSamples> sample_authoring_local_light(
    const AuthoringPreparedLocalLight& source, core::Vec3d position) {
    using Result = core::Result<AuthoringLocalLightSamples>;
    if (!position.finite()) return Result::failure({core::ErrorCode::invalid_argument, "local light sample position is nonfinite"});
    const bool area = source.kind == project::AuthoredLightKind::area;
    if ((source.kind != project::AuthoredLightKind::point && source.kind != project::AuthoredLightKind::spot && !area) ||
        (source.samples_per_axis != 1 && source.samples_per_axis != 2 && source.samples_per_axis != 4) ||
        (!area && source.samples_per_axis != 1) || !source.origin.finite() || !source.right.finite() ||
        !source.up.finite() || !source.forward.finite() || !source.radiance.finite() ||
        !std::isfinite(source.range) || source.range <= 0 || !std::isfinite(source.weight) || source.weight < 0 ||
        !std::isfinite(source.width) || !std::isfinite(source.height) ||
        !std::isfinite(source.inner_cosine) || !std::isfinite(source.outer_cosine))
        return Result::failure({core::ErrorCode::validation_failed, "prepared local light is malformed"});
    AuthoringLocalLightSamples result;
    const unsigned dimension = source.samples_per_axis;
    for (unsigned y = 0; y < dimension; ++y) for (unsigned x = 0; x < dimension; ++x) {
        const double u = area ? (double(x) + .5) / dimension - .5 : 0.0;
        const double v = area ? (double(y) + .5) / dimension - .5 : 0.0;
        const auto emitter = source.origin + source.right * (u * source.width) +
                             source.up * (v * source.height);
        const auto delta = emitter - position;
        const double distance = delta.length();
        if (!std::isfinite(distance)) return Result::failure({core::ErrorCode::validation_failed, "local light distance overflow"});
        if (distance <= 1e-6)
            return Result::failure({core::ErrorCode::validation_failed, "surface coincides with a local light sample"});
        if (distance >= source.range) continue;
        const auto direction = delta * (1.0 / distance);
        double angular = 1.0;
        if (area) angular = std::max(0.0, core::dot(source.forward, direction * -1.0));
        if (source.kind == project::AuthoredLightKind::spot) {
            const double cosine = core::dot(source.forward, direction * -1.0);
            const double outer = source.outer_cosine;
            const double inner = source.inner_cosine;
            angular = inner > outer ? std::clamp((cosine - outer) / (inner - outer), 0.0, 1.0)
                                    : (cosine >= inner ? 1.0 : 0.0);
            angular *= angular;
        }
        const double r = distance / source.range;
        const double cutoff = 1.0 - r * r * r * r;
        const double weight = angular * source.weight * cutoff * cutoff / (distance * distance);
        const auto radiance = source.radiance * weight;
        if (!radiance.finite()) return Result::failure({core::ErrorCode::validation_failed, "local light radiance overflow"});
        if (weight > 0) result.lights[result.count++] = {direction, radiance};
    }
    return Result::success(result);
}

// Match saved-scene capture: do not invent a switch/failure state or ignore
// active color-temperature intent. False means the source contributes no light.
[[nodiscard]] inline core::Result<bool> authoring_light_is_active(
    const project::AuthoredLight& light) {
    using Result = core::Result<bool>;
    if (light.normal_state != project::LightNormalState::steady ||
        light.failure_state == project::LightFailureState::intermittent) {
        return Result::failure({core::ErrorCode::unsupported,
            "Authoring viewport cannot choose a switchable or intermittent light state."});
    }
    if (light.failure_state == project::LightFailureState::dark) return Result::success(false);
    const auto radiance = light.linear_color * light.intensity;
    if (!radiance.finite()) return Result::failure({core::ErrorCode::validation_failed,
        "Authored light radiance exceeds finite viewport bounds."});
    if (radiance.x == 0.0 && radiance.y == 0.0 && radiance.z == 0.0)
        return Result::success(false);
    if (light.color_temperature_kelvin) return Result::failure({core::ErrorCode::unsupported,
        "Authoring viewport cannot lower authored color-temperature intent."});
    return Result::success(true);
}

} // namespace carto::production
