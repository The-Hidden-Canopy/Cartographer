#include "studio_rendered_pick.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace carto::studio;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

RenderedPickInputs current() {
    RenderedPickInputs in;
    in.displayed = true;
    in.image_present = true;
    in.image_generation = in.snapshot_generation = 3U;
    in.image_revision = in.snapshot_revision = 41U;
    in.canvas_current = true;
    in.width = 4U;
    in.height = 2U;
    in.object_count = in.face_count = 8U;
    in.selection_mode_supported = true;
    return in;
}

void current_frame_authorizes_selection() {
    check(rendered_pick_refusal(current()) == RenderedPickRefusal::none, "current frame refused");
    check(rendered_pick_refusal_message(RenderedPickRefusal::none).empty(), "no message when admitted");
}

void every_mismatch_refuses_with_its_own_reason() {
    auto in = current();
    in.displayed = false;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::not_displayed, "undisplayed frame admitted");
    in = current();
    in.image_present = false;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::not_displayed, "missing image admitted");
    in = current();
    ++in.snapshot_generation;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::stale_generation, "other project admitted");
    in = current();
    ++in.snapshot_revision;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::stale_revision, "pre-edit frame admitted");
    in = current();
    in.camera_moving = true;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::camera_moving, "moving camera admitted");
    in = current();
    in.canvas_current = false;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::canvas_not_current, "stale canvas admitted");
    in = current();
    in.face_count = 7U;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::buffers_incomplete, "short face buffer admitted");
    in = current();
    in.width = 0U;
    in.object_count = in.face_count = 0U;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::buffers_incomplete, "empty image admitted");
    in = current();
    in.selection_mode_supported = false;
    check(rendered_pick_refusal(in) == RenderedPickRefusal::unsupported_selection_mode, "vertex mode admitted");
    for (auto refusal : {RenderedPickRefusal::not_displayed, RenderedPickRefusal::stale_generation,
                         RenderedPickRefusal::stale_revision, RenderedPickRefusal::canvas_not_current,
                         RenderedPickRefusal::buffers_incomplete, RenderedPickRefusal::unsupported_selection_mode,
                         RenderedPickRefusal::camera_moving}) {
        check(!rendered_pick_refusal_message(refusal).empty(), "refusal without a message");
    }
}

void pixel_mapping_is_exact_and_refuses_outside() {
    // 4x2 image stretched over a 400x100 canvas at (10, 20).
    const auto at = [](double x, double y) { return rendered_pick_pixel(x, y, 10, 20, 400, 100, 4U, 2U); };
    check(at(10, 20) == 0U, "top-left pixel");
    check(at(109.999, 69.999) == 0U, "inside first pixel");
    check(at(110, 20) == 1U, "second column starts at its edge");
    check(at(409.999, 119.999) == 7U, "bottom-right pixel");
    check(at(10, 70) == 4U, "second row");
    check(!at(410, 50), "right edge is outside");
    check(!at(50, 120), "bottom edge is outside");
    check(!at(9.999, 50), "left of canvas refused, not clamped");
    check(!at(50, 19.999), "above canvas refused, not clamped");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check(!at(nan, 50), "NaN point refused");
    check(!rendered_pick_pixel(50, 50, 10, 20, 0, 100, 4U, 2U), "zero-width canvas refused");
    check(!rendered_pick_pixel(50, 50, 10, 20, 400, 100, 0U, 2U), "empty image refused");
}

} // namespace

int main() {
    try {
        current_frame_authorizes_selection();
        every_mismatch_refuses_with_its_own_reason();
        pixel_mapping_is_exact_and_refuses_outside();
    } catch (const std::exception& error) {
        std::cerr << "rendered pick test failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "rendered pick tests passed\n";
    return 0;
}
