#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace carto::studio {

// Editing in the rendered viewport selects from the displayed image's own
// object and face buffers. A click is admitted only when the image on screen
// is the one the host would request now: the same project generation and
// revision, a displayed (key-matched) frame, a current canvas rectangle,
// complete per-pixel buffers and a camera that is not moving. Anything else
// refuses with a reason; nothing falls back to another projection.
enum class RenderedPickRefusal : std::uint8_t {
    none,
    not_displayed,
    stale_generation,
    stale_revision,
    canvas_not_current,
    buffers_incomplete,
    unsupported_selection_mode,
    camera_moving,
};

struct RenderedPickInputs {
    bool displayed = false;
    bool image_present = false;
    std::uint64_t image_generation = 0U;
    std::uint64_t snapshot_generation = 0U;
    std::uint64_t image_revision = 0U;
    std::uint64_t snapshot_revision = 0U;
    bool canvas_current = false;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::size_t object_count = 0U;
    std::size_t face_count = 0U;
    bool selection_mode_supported = false;
    bool camera_moving = false;
};

[[nodiscard]] constexpr RenderedPickRefusal rendered_pick_refusal(const RenderedPickInputs& in) noexcept {
    if (!in.displayed || !in.image_present) return RenderedPickRefusal::not_displayed;
    if (in.image_generation != in.snapshot_generation) return RenderedPickRefusal::stale_generation;
    if (in.image_revision != in.snapshot_revision) return RenderedPickRefusal::stale_revision;
    if (in.camera_moving) return RenderedPickRefusal::camera_moving;
    if (!in.canvas_current) return RenderedPickRefusal::canvas_not_current;
    const auto pixels = static_cast<std::uint64_t>(in.width) * in.height;
    if (in.width == 0U || in.height == 0U || in.object_count != pixels || in.face_count != pixels) {
        return RenderedPickRefusal::buffers_incomplete;
    }
    if (!in.selection_mode_supported) return RenderedPickRefusal::unsupported_selection_mode;
    return RenderedPickRefusal::none;
}

[[nodiscard]] constexpr std::string_view rendered_pick_refusal_message(RenderedPickRefusal refusal) noexcept {
    switch (refusal) {
    case RenderedPickRefusal::none: return {};
    case RenderedPickRefusal::not_displayed:
        return "Wait for the rendered frame of the current view before selecting.";
    case RenderedPickRefusal::stale_generation:
        return "The rendered frame belongs to a different project; wait for it to refresh.";
    case RenderedPickRefusal::stale_revision:
        return "The rendered frame predates the latest edit; wait for it to refresh.";
    case RenderedPickRefusal::canvas_not_current:
        return "The rendered viewport has not been laid out for the current frame.";
    case RenderedPickRefusal::buffers_incomplete:
        return "The rendered frame carries no complete selection buffers.";
    case RenderedPickRefusal::unsupported_selection_mode:
        return "Rendered selection supports object and face modes; turn preview off for other modes.";
    case RenderedPickRefusal::camera_moving:
        return "Finish moving the view before selecting in the rendered viewport.";
    }
    return "Rendered selection is unavailable.";
}

// Maps a screen point inside the canvas rectangle [origin, origin + extent)
// to a row-major pixel of a width x height image stretched over it. Points
// outside the rectangle, degenerate rectangles and non-finite input refuse
// instead of clamping to an edge pixel.
[[nodiscard]] inline std::optional<std::size_t> rendered_pick_pixel(
    double point_x, double point_y, double origin_x, double origin_y,
    double extent_x, double extent_y, std::uint32_t width, std::uint32_t height) noexcept {
    if (!std::isfinite(point_x) || !std::isfinite(point_y) || !std::isfinite(origin_x) ||
        !std::isfinite(origin_y) || !std::isfinite(extent_x) || !std::isfinite(extent_y) ||
        extent_x <= 0.0 || extent_y <= 0.0 || width == 0U || height == 0U) {
        return std::nullopt;
    }
    const double u = (point_x - origin_x) / extent_x;
    const double v = (point_y - origin_y) / extent_y;
    if (!(u >= 0.0 && u < 1.0 && v >= 0.0 && v < 1.0)) return std::nullopt;
    const auto x = static_cast<std::uint32_t>(std::floor(u * static_cast<double>(width)));
    const auto y = static_cast<std::uint32_t>(std::floor(v * static_cast<double>(height)));
    if (x >= width || y >= height) return std::nullopt;
    return static_cast<std::size_t>(y) * width + x;
}

} // namespace carto::studio
