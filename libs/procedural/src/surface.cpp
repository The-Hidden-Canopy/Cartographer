#include <carto/procedural/surface.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <string>
#include <utility>

namespace carto::procedural {
namespace {

core::Result<SurfaceMapMeasurement> failed(std::string message) {
    return core::Result<SurfaceMapMeasurement>::failure(
        core::Diagnostic(core::ErrorCode::validation_failed, std::move(message)));
}

bool in_range(double value, double low, double high) {
    return std::isfinite(value) && value >= low && value <= high;
}

struct Steps {
    double seam = 0.0;
    double interior = 0.0;
};

// Mean absolute RGB step across the wrap seam and between neighbours, along
// one axis.
Steps steps(const SurfaceMapImage& image, bool horizontal) {
    const std::uint32_t w = image.width, h = image.height;
    const auto at = [&](std::uint32_t x, std::uint32_t y, int c) {
        return static_cast<double>(image.rgba[(static_cast<std::size_t>(y) * w + x) * 4U + static_cast<std::size_t>(c)]);
    };
    double seam = 0.0, interior = 0.0;
    std::size_t seam_count = 0U, interior_count = 0U;
    const std::uint32_t along = horizontal ? w : h, across = horizontal ? h : w;
    for (std::uint32_t j = 0; j < across; ++j) {
        for (std::uint32_t i = 0; i < along; ++i) {
            const std::uint32_t next = (i + 1U) % along;
            for (int c = 0; c < 3; ++c) {
                const double a = horizontal ? at(i, j, c) : at(j, i, c);
                const double b = horizontal ? at(next, j, c) : at(j, next, c);
                if (next == 0U) {
                    seam += std::abs(a - b);
                    ++seam_count;
                } else {
                    interior += std::abs(a - b);
                    ++interior_count;
                }
            }
        }
    }
    return {seam / static_cast<double>(seam_count), interior / static_cast<double>(interior_count)};
}

} // namespace

core::Result<SurfaceMapMeasurement> measure_surface_maps(
    const GeneratedSurfaceMaps& maps,
    const SurfaceMapLimits& limits) {
    if (limits.min_extent < 2U || limits.max_extent < limits.min_extent || limits.max_extent > 16384U ||
        !in_range(limits.max_normal_length_error, 0.0, 1.0) || !in_range(limits.max_seam_ratio, 1.0, 100.0) ||
        !in_range(limits.seam_slack, 0.0, 255.0)) {
        return failed("surface map limits are invalid");
    }
    if (!in_range(maps.roughness, 0.0, 1.0) || !in_range(maps.metallic, 0.0, 1.0) ||
        !in_range(maps.transmission, 0.0, 1.0) || !in_range(maps.clearcoat, 0.0, 1.0) ||
        !in_range(maps.anisotropy, 0.0, 1.0) || !in_range(maps.anisotropy_rotation, -7.0, 7.0) ||
        !in_range(maps.ior, 1.0, 3.0) || !(std::isfinite(maps.tile_length) && maps.tile_length > 0.0 && maps.tile_length <= 1.0e5)) {
        return failed("surface material factor is outside its physical range");
    }
    const SurfaceMapImage* images[] = {&maps.base_color, &maps.normal, &maps.occlusion_roughness_metallic};
    const char* names[] = {"base colour", "normal", "occlusion/roughness/metallic"};
    const std::uint32_t w = maps.base_color.width, h = maps.base_color.height;
    if (w < limits.min_extent || h < limits.min_extent || w > limits.max_extent || h > limits.max_extent ||
        !std::has_single_bit(w) || !std::has_single_bit(h)) {
        return failed("surface map extent must be a power of two within the limits");
    }
    for (int m = 0; m < 3; ++m) {
        const auto& image = *images[m];
        if (image.width != w || image.height != h) {
            return failed(std::string(names[m]) + " map extent differs from the base colour map");
        }
        if (image.rgba.size() != static_cast<std::size_t>(w) * h * 4U) {
            return failed(std::string(names[m]) + " map pixel count does not match its extent");
        }
        if (m == 0 && maps.coverage != SurfaceCoverage::opaque) continue;
        for (std::size_t i = 3; i < image.rgba.size(); i += 4U) {
            if (image.rgba[i] != 255U) return failed(std::string(names[m]) + " map is not opaque");
        }
    }

    SurfaceMapMeasurement measurement;
    measurement.width = w;
    measurement.height = h;
    const double pixels = static_cast<double>(w) * h;
    for (std::size_t i = 0; i < maps.normal.rgba.size(); i += 4U) {
        const double x = maps.normal.rgba[i] / 127.5 - 1.0;
        const double y = maps.normal.rgba[i + 1U] / 127.5 - 1.0;
        const double z = maps.normal.rgba[i + 2U] / 127.5 - 1.0;
        measurement.max_normal_length_error =
            std::max(measurement.max_normal_length_error, std::abs(std::sqrt(x * x + y * y + z * z) - 1.0));
        measurement.min_normal_z = std::min(measurement.min_normal_z, z);
        for (int c = 0; c < 3; ++c) {
            measurement.mean_base_color[static_cast<std::size_t>(c)] +=
                maps.base_color.rgba[i + static_cast<std::size_t>(c)] / (255.0 * pixels);
        }
        measurement.mean_roughness += maps.roughness * maps.occlusion_roughness_metallic.rgba[i + 1U] / (255.0 * pixels);
        measurement.mean_metallic += maps.metallic * maps.occlusion_roughness_metallic.rgba[i + 2U] / (255.0 * pixels);
    }
    if (measurement.max_normal_length_error > limits.max_normal_length_error) {
        return failed("normal map holds vectors that are not unit length");
    }
    if (!(measurement.min_normal_z > 0.0)) return failed("normal map holds normals facing into the surface");

    double worst_excess = -1.0e300;
    for (int m = 0; m < 3; ++m) {
        for (const bool horizontal : {true, false}) {
            if (!(horizontal ? maps.wraps_u : maps.wraps_v)) continue;
            const auto s = steps(*images[m], horizontal);
            const double excess = s.seam - (limits.max_seam_ratio * s.interior + limits.seam_slack);
            if (excess > worst_excess) {
                worst_excess = excess;
                measurement.worst_seam_step = s.seam;
                measurement.interior_step_at_worst_seam = s.interior;
            }
            if (excess > 0.0) {
                return failed(std::string(names[m]) + " map does not tile " +
                              (horizontal ? "left to right" : "top to bottom"));
            }
        }
    }
    return core::Result<SurfaceMapMeasurement>::success(measurement);
}

} // namespace carto::procedural
