#include <carto/editor/viewport_interaction.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace carto::editor {
namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

core::Diagnostic invalid_state(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_state, std::move(message));
}

bool valid_target(ViewportPickTarget target) noexcept {
    return target == ViewportPickTarget::nearest_visible ||
        target == ViewportPickTarget::object || target == ViewportPickTarget::component;
}

bool finite_depth_window(const ViewportPickSettings& settings) noexcept {
    if (settings.minimum_depth.has_value() &&
        (!std::isfinite(*settings.minimum_depth) || *settings.minimum_depth < 0.0)) {
        return false;
    }
    if (settings.maximum_depth.has_value() &&
        (!std::isfinite(*settings.maximum_depth) || *settings.maximum_depth < 0.0)) {
        return false;
    }
    return !settings.minimum_depth.has_value() || !settings.maximum_depth.has_value() ||
        *settings.minimum_depth <= *settings.maximum_depth;
}

bool has_component(const ViewportHit& hit) noexcept {
    return hit.vertex.has_value() || hit.edge.has_value() || hit.face.has_value();
}

bool in_depth_window(const ViewportHit& hit, const ViewportPickSettings& settings) noexcept {
    return (!settings.minimum_depth.has_value() || hit.depth >= *settings.minimum_depth) &&
        (!settings.maximum_depth.has_value() || hit.depth <= *settings.maximum_depth);
}

bool eligible(
    const ViewportHit& hit,
    core::Revision source_revision,
    const ViewportPickSettings& settings) noexcept {
    return hit.source_revision == source_revision &&
        (settings.include_backfaces || hit.front_facing) &&
        (settings.select_through || !hit.occluded) &&
        in_depth_window(hit, settings);
}

bool inside(const core::Vec2d point, const ViewportSelectionBox& box) noexcept {
    const double minimum_x = std::min(box.first.x, box.second.x);
    const double maximum_x = std::max(box.first.x, box.second.x);
    const double minimum_y = std::min(box.first.y, box.second.y);
    const double maximum_y = std::max(box.first.y, box.second.y);
    return point.x >= minimum_x && point.x <= maximum_x &&
        point.y >= minimum_y && point.y <= maximum_y;
}

bool segment_intersects_box(
    const core::Vec2d first,
    const core::Vec2d second,
    const ViewportSelectionBox& box) noexcept {
    if (inside(first, box) || inside(second, box)) return true;
    const double minimum_x = std::min(box.first.x, box.second.x);
    const double maximum_x = std::max(box.first.x, box.second.x);
    const double minimum_y = std::min(box.first.y, box.second.y);
    const double maximum_y = std::max(box.first.y, box.second.y);
    const double left = std::min(first.x, second.x);
    const double right = std::max(first.x, second.x);
    const double top = std::min(first.y, second.y);
    const double bottom = std::max(first.y, second.y);
    return right >= minimum_x && left <= maximum_x &&
        bottom >= minimum_y && top <= maximum_y;
}

bool sample_precedes(const ViewportHit& left, const ViewportHit& right) noexcept {
    return std::tie(
               left.depth,
               left.screen_position.y,
               left.screen_position.x,
               left.world_position.x,
               left.world_position.y,
               left.world_position.z,
               left.world_normal.x,
               left.world_normal.y,
               left.world_normal.z) <
        std::tie(
            right.depth,
            right.screen_position.y,
            right.screen_position.x,
            right.world_position.x,
            right.world_position.y,
            right.world_position.z,
            right.world_normal.x,
            right.world_normal.y,
            right.world_normal.z);
}

} // namespace

core::Result<void> ViewportHit::validate() const {
    const int component_count = static_cast<int>(vertex.has_value()) +
        static_cast<int>(edge.has_value()) + static_cast<int>(face.has_value());
    if (!object || component_count > 1 || !screen_position.finite() ||
        !world_position.finite() || !world_normal.finite() ||
        !std::isfinite(depth) || depth < 0.0 ||
        world_normal.length_squared() <= 1.0e-18) {
        return core::Result<void>::failure(invalid("viewport hit identity or geometry is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> ViewportPickSettings::validate() const {
    if (!valid_target(target) || !finite_depth_window(*this)) {
        return core::Result<void>::failure(invalid("viewport pick settings are invalid"));
    }
    return core::Result<void>::success();
}

core::Result<std::optional<ViewportHit>> pick_viewport_hit(
    const std::vector<ViewportHit>& hits,
    core::Revision source_revision,
    const ViewportPickSettings& settings) {
    if (auto result = settings.validate(); !result) {
        return core::Result<std::optional<ViewportHit>>::failure(result.error());
    }
    std::optional<ViewportHit> best;
    for (const auto& hit : hits) {
        if (auto result = hit.validate(); !result) {
            return core::Result<std::optional<ViewportHit>>::failure(result.error());
        }
        if (!eligible(hit, source_revision, settings)) continue;
        if (settings.target == ViewportPickTarget::component && !has_component(hit)) continue;
        if (settings.target == ViewportPickTarget::object && has_component(hit)) continue;
        if (!best.has_value() || hit.depth < best->depth ||
            (hit.depth == best->depth && hit.object < best->object)) {
            best = hit;
        }
    }
    return core::Result<std::optional<ViewportHit>>::success(std::move(best));
}

core::Result<void> ViewportSelectionBox::validate() const {
    if (!first.finite() || !second.finite()) {
        return core::Result<void>::failure(invalid("viewport selection box coordinates are invalid"));
    }
    return core::Result<void>::success();
}

core::Result<core::Bounds3d> world_bounds_from_xz_drag(
    const core::Bounds3d& current_bounds,
    core::Vec2d start_world_xz,
    core::Vec2d end_world_xz) {
    if (!start_world_xz.finite() || !end_world_xz.finite() ||
        !std::isfinite(current_bounds.minimum.y) ||
        !std::isfinite(current_bounds.maximum.y) ||
        current_bounds.minimum.y > current_bounds.maximum.y ||
        std::abs(end_world_xz.x - start_world_xz.x) <= 1.0e-9 ||
        std::abs(end_world_xz.y - start_world_xz.y) <= 1.0e-9) {
        return core::Result<core::Bounds3d>::failure(invalid(
            "viewport world-bounds drag requires distinct finite X/Z corners and ordered Y limits"));
    }
    core::Bounds3d bounds;
    bounds.minimum = {
        std::min(start_world_xz.x, end_world_xz.x),
        current_bounds.minimum.y,
        std::min(start_world_xz.y, end_world_xz.y)};
    bounds.maximum = {
        std::max(start_world_xz.x, end_world_xz.x),
        current_bounds.maximum.y,
        std::max(start_world_xz.y, end_world_xz.y)};
    if (!bounds.valid()) {
        return core::Result<core::Bounds3d>::failure(invalid(
            "viewport world-bounds drag produced invalid spatial bounds"));
    }
    return core::Result<core::Bounds3d>::success(bounds);
}

core::Result<std::vector<ViewportHit>> select_viewport_box(
    const std::vector<ViewportHit>& hits,
    core::Revision source_revision,
    const ViewportSelectionBox& box,
    const ViewportPickSettings& settings) {
    if (auto result = settings.validate(); !result) {
        return core::Result<std::vector<ViewportHit>>::failure(result.error());
    }
    if (auto result = box.validate(); !result) {
        return core::Result<std::vector<ViewportHit>>::failure(result.error());
    }
    std::vector<ViewportHit> selected;
    std::map<scene::ObjectId, ViewportHit> objects;
    using ComponentKey = std::tuple<std::uint64_t, std::uint8_t, std::uint64_t>;
    std::map<ComponentKey, ViewportHit> components;
    for (const auto& hit : hits) {
        if (auto result = hit.validate(); !result) {
            return core::Result<std::vector<ViewportHit>>::failure(result.error());
        }
        if (!eligible(hit, source_revision, settings)) continue;
        if (settings.target == ViewportPickTarget::component && !has_component(hit)) continue;
        if (settings.target == ViewportPickTarget::object && has_component(hit)) continue;
        const bool matches = box.crossing
            ? segment_intersects_box(hit.screen_position, hit.screen_position, box)
            : inside(hit.screen_position, box);
        if (!matches) continue;

        if (settings.target == ViewportPickTarget::nearest_visible ||
            settings.target == ViewportPickTarget::object || !has_component(hit)) {
            const auto existing = objects.find(hit.object);
            if (existing == objects.end() || sample_precedes(hit, existing->second)) {
                objects.insert_or_assign(hit.object, hit);
            }
            continue;
        }
        const std::uint64_t component_key = hit.vertex.has_value()
            ? hit.vertex->value
            : hit.edge.has_value() ? hit.edge->value : hit.face->value;
        const std::uint8_t kind_key = hit.vertex.has_value()
            ? 1U : hit.edge.has_value() ? 2U : 3U;
        const ComponentKey key{hit.object.value, kind_key, component_key};
        const auto existing = components.find(key);
        if (existing == components.end() || sample_precedes(hit, existing->second)) {
            components.insert_or_assign(key, hit);
        }
    }

    selected.reserve(objects.size() + components.size());
    for (const auto& [object, hit] : objects) {
        (void)object;
        selected.push_back(hit);
    }
    for (const auto& [component, hit] : components) {
        (void)component;
        selected.push_back(hit);
    }
    std::sort(selected.begin(), selected.end(), [](const auto& left, const auto& right) {
        if (left.screen_position.y != right.screen_position.y) {
            return left.screen_position.y < right.screen_position.y;
        }
        if (left.screen_position.x != right.screen_position.x) {
            return left.screen_position.x < right.screen_position.x;
        }
        if (left.depth != right.depth) return left.depth < right.depth;
        if (left.object != right.object) return left.object < right.object;
        const auto component_key = [](const auto& hit) {
            const std::uint8_t kind = hit.vertex.has_value()
                ? 1U : hit.edge.has_value() ? 2U : hit.face.has_value() ? 3U : 0U;
            const std::uint64_t value = hit.vertex.has_value()
                ? hit.vertex->value
                : hit.edge.has_value() ? hit.edge->value
                : hit.face.has_value() ? hit.face->value : 0U;
            return std::tuple<std::uint8_t, std::uint64_t>{kind, value};
        };
        return component_key(left) < component_key(right);
    });
    return core::Result<std::vector<ViewportHit>>::success(std::move(selected));
}

core::Result<void> ViewportPointerSample::validate() const {
    if (!screen_position.finite()) {
        return core::Result<void>::failure(invalid("viewport pointer coordinates are invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> ViewportInteractionSnapshot::validate() const {
    if (!start.validate() || !current.validate() || start.source_revision != source_revision ||
        current.source_revision != source_revision) {
        return core::Result<void>::failure(invalid("viewport interaction snapshot is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> ViewportInteractionSession::begin(
    const ViewportPointerSample& sample) {
    if (auto result = sample.validate(); !result) return result;
    if (sample.source_revision != state_.source_revision && active()) {
        return core::Result<void>::failure(
            stale("viewport interaction cannot be replaced during an active capture"));
    }
    if (active()) {
        return core::Result<void>::failure(
            invalid_state("viewport interaction already has pointer capture"));
    }
    state_ = ViewportInteractionSnapshot{
        ViewportInteractionPhase::captured, sample.source_revision, sample, sample};
    return core::Result<void>::success();
}

core::Result<void> ViewportInteractionSession::require_revision(
    const ViewportPointerSample& sample) const {
    if (sample.source_revision != state_.source_revision) {
        return core::Result<void>::failure(
            stale("viewport interaction source revision changed during capture"));
    }
    return core::Result<void>::success();
}

core::Result<void> ViewportInteractionSession::require_active(
    const ViewportPointerSample& sample) const {
    if (auto result = sample.validate(); !result) return result;
    if (!active()) {
        return core::Result<void>::failure(
            invalid_state("viewport interaction has no active pointer capture"));
    }
    return require_revision(sample);
}

core::Result<void> ViewportInteractionSession::update(
    const ViewportPointerSample& sample) {
    if (auto result = require_active(sample); !result) return result;
    state_.current = sample;
    state_.phase = state_.current.screen_position.x == state_.start.screen_position.x &&
            state_.current.screen_position.y == state_.start.screen_position.y
        ? ViewportInteractionPhase::captured
        : ViewportInteractionPhase::dragging;
    return core::Result<void>::success();
}

core::Result<ViewportInteractionSnapshot> ViewportInteractionSession::complete(
    const ViewportPointerSample& sample) {
    if (auto result = require_active(sample); !result) {
        return core::Result<ViewportInteractionSnapshot>::failure(result.error());
    }
    state_.current = sample;
    state_.phase = ViewportInteractionPhase::completed;
    return core::Result<ViewportInteractionSnapshot>::success(state_);
}

core::Result<void> ViewportInteractionSession::cancel() {
    if (!active()) {
        return core::Result<void>::failure(
            invalid_state("viewport interaction has no active pointer capture"));
    }
    state_.phase = ViewportInteractionPhase::cancelled;
    return core::Result<void>::success();
}

std::optional<core::Vec3d> viewport_translation_direction(
    ViewportTranslateAxis axis, core::Quaternion rotation) noexcept {
    core::Vec3d basis;
    switch (axis) {
    case ViewportTranslateAxis::world_x: return core::Vec3d{1.0, 0.0, 0.0};
    case ViewportTranslateAxis::world_y: return core::Vec3d{0.0, 1.0, 0.0};
    case ViewportTranslateAxis::world_z: return core::Vec3d{0.0, 0.0, 1.0};
    case ViewportTranslateAxis::local_x: basis = {1.0, 0.0, 0.0}; break;
    case ViewportTranslateAxis::local_y: basis = {0.0, 1.0, 0.0}; break;
    case ViewportTranslateAxis::local_z: basis = {0.0, 0.0, 1.0}; break;
    default: return std::nullopt;
    }
    const auto direction = rotation.rotate(basis).normalized();
    return direction.finite() ? std::optional<core::Vec3d>{direction} : std::nullopt;
}

core::Result<void> ViewportTransformSession::begin(
    scene::ObjectId object,
    core::Transform source_transform,
    core::Revision source_revision,
    ViewportTranslateAxis axis,
    core::Vec2d pointer_start,
    double pixels_per_world_unit) {
    if (!std::isfinite(pixels_per_world_unit) || pixels_per_world_unit <= 0.0 ||
        (axis != ViewportTranslateAxis::world_x && axis != ViewportTranslateAxis::world_z)) {
        return core::Result<void>::failure(invalid(
            "viewport transform source, axis, or pointer scale is invalid"));
    }
    const core::Vec2d screen_axis = axis == ViewportTranslateAxis::world_x
        ? core::Vec2d{pixels_per_world_unit, 0.0}
        : core::Vec2d{0.0, -pixels_per_world_unit};
    return begin_projected(object, source_transform, source_revision, axis,
        pointer_start, screen_axis);
}

core::Result<void> ViewportTransformSession::begin_projected(
    scene::ObjectId object,
    core::Transform source_transform,
    core::Revision source_revision,
    ViewportTranslateAxis axis,
    core::Vec2d pointer_start,
    core::Vec2d screen_axis_per_world_unit) {
    if (state_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "viewport transform already owns a pointer capture"));
    }
    const double projected_scale = screen_axis_per_world_unit.length_squared();
    const auto direction = viewport_translation_direction(axis, source_transform.rotation);
    if (!object || !source_transform.finite() || !pointer_start.finite() ||
        !screen_axis_per_world_unit.finite() || !std::isfinite(projected_scale) ||
        projected_scale <= 1.0e-18 || !direction) {
        return core::Result<void>::failure(invalid(
            "viewport transform source, axis, or pointer scale is invalid"));
    }
    state_ = State{object, source_transform, source_revision, *direction,
        pointer_start, screen_axis_per_world_unit};
    return core::Result<void>::success();
}

core::Result<core::Transform> ViewportTransformSession::preview(
    core::Vec2d pointer,
    core::Revision current_revision) const {
    if (!state_.has_value()) {
        return core::Result<core::Transform>::failure(invalid_state(
            "viewport transform has no active pointer capture"));
    }
    if (current_revision != state_->source_revision) {
        return core::Result<core::Transform>::failure(stale(
            "viewport transform source revision changed during capture"));
    }
    if (!pointer.finite()) {
        return core::Result<core::Transform>::failure(invalid(
            "viewport transform pointer position is invalid"));
    }

    core::Transform result = state_->source_transform;
    const core::Vec2d pointer_delta = pointer - state_->pointer_start;
    const double axis_scale = state_->screen_axis_per_world_unit.length_squared();
    const double world_delta = core::dot(
        pointer_delta, state_->screen_axis_per_world_unit) / axis_scale;
    if (!std::isfinite(world_delta)) {
        return core::Result<core::Transform>::failure(invalid(
            "viewport transform preview produced a non-finite projected delta"));
    }
    result.translation = result.translation + state_->direction * world_delta;
    if (!result.finite()) {
        return core::Result<core::Transform>::failure(invalid(
            "viewport transform preview produced a non-finite transform"));
    }
    return core::Result<core::Transform>::success(result);
}

core::Result<core::Transform> ViewportTransformSession::complete(
    core::Vec2d pointer,
    core::Revision current_revision) {
    auto result = preview(pointer, current_revision);
    if (!result) return result;
    state_.reset();
    return result;
}

core::Result<void> ViewportTransformSession::cancel() {
    if (!state_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "viewport transform has no active pointer capture"));
    }
    state_.reset();
    return core::Result<void>::success();
}

namespace {

std::optional<core::Vec3d> numeric_local_axis(
    ViewportNumericAxisLock axis, const core::Transform& source) noexcept {
    switch (axis) {
    case ViewportNumericAxisLock::local_x:
        return viewport_translation_direction(ViewportTranslateAxis::local_x, source.rotation);
    case ViewportNumericAxisLock::local_y:
        return viewport_translation_direction(ViewportTranslateAxis::local_y, source.rotation);
    case ViewportNumericAxisLock::local_z:
        return viewport_translation_direction(ViewportTranslateAxis::local_z, source.rotation);
    default: return std::nullopt;
    }
}

bool numeric_axis_valid(ViewportNumericAxisLock axis, const core::Transform& source,
                        ViewportNumericOperation operation) noexcept {
    if (operation == ViewportNumericOperation::scale) {
        return axis == ViewportNumericAxisLock::uniform || numeric_local_axis(axis, source).has_value();
    }
    return (operation == ViewportNumericOperation::move || operation == ViewportNumericOperation::rotate) &&
        (axis == ViewportNumericAxisLock::world_x || axis == ViewportNumericAxisLock::world_y ||
         axis == ViewportNumericAxisLock::world_z || numeric_local_axis(axis, source).has_value());
}

} // namespace

core::Result<void> ViewportNumericTransformSession::begin(
    scene::ObjectId object, core::Transform source_transform,
    core::Revision source_revision, ViewportNumericAxisLock axis, ViewportNumericOperation operation) {
    if (state_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "numeric viewport transform already owns a modal session"));
    }
    if (!object || !source_transform.finite() || !numeric_axis_valid(axis, source_transform, operation)) {
        return core::Result<void>::failure(invalid(
            "numeric viewport transform source or axis lock is invalid"));
    }
    state_ = State{object, source_transform, source_revision, axis, operation};
    return core::Result<void>::success();
}

core::Result<core::Transform> ViewportNumericTransformSession::preview(
    std::string_view expression, core::Revision current_revision) const {
    if (!state_.has_value()) {
        return core::Result<core::Transform>::failure(invalid_state(
            "numeric viewport transform has no active modal session"));
    }
    if (current_revision != state_->source_revision) {
        return core::Result<core::Transform>::failure(stale(
            "numeric viewport transform source revision changed"));
    }
    if (state_->operation == ViewportNumericOperation::rotate) {
        auto degrees = resolve_numeric_value(expression, 0.0, NumericUnit::angle_degrees);
        if (!degrees) return core::Result<core::Transform>::failure(degrees.error());
        core::Transform result = state_->source_transform;
        const double half_angle = std::remainder(degrees.value(), 360.0) * (std::numbers::pi / 360.0);
        if (half_angle == 0.0) return core::Result<core::Transform>::success(result);
        const double sine = std::sin(half_angle);
        const double cosine = std::cos(half_angle);
        const auto axis = state_->axis;
        const core::Quaternion delta{
            axis == ViewportNumericAxisLock::local_x || axis == ViewportNumericAxisLock::world_x ? sine : 0.0,
            axis == ViewportNumericAxisLock::local_y || axis == ViewportNumericAxisLock::world_y ? sine : 0.0,
            axis == ViewportNumericAxisLock::local_z || axis == ViewportNumericAxisLock::world_z ? sine : 0.0,
            cosine};
        result.rotation = (axis >= ViewportNumericAxisLock::local_x
            ? result.rotation * delta : delta * result.rotation).normalized();
        if (!result.finite()) return core::Result<core::Transform>::failure(invalid("numeric rotation is non-finite"));
        return core::Result<core::Transform>::success(result);
    }
    if (state_->operation == ViewportNumericOperation::scale) {
        const auto factor = resolve_numeric_value(expression, 1.0, NumericUnit::scale_factor);
        if (!factor) return core::Result<core::Transform>::failure(factor.error());
        if (factor.value() <= 0.0) {
            return core::Result<core::Transform>::failure(invalid("numeric scale needs a positive factor"));
        }
        core::Transform result = state_->source_transform;
        const auto axis = state_->axis;
        if (axis == ViewportNumericAxisLock::uniform || axis == ViewportNumericAxisLock::local_x) result.scale.x *= factor.value();
        if (axis == ViewportNumericAxisLock::uniform || axis == ViewportNumericAxisLock::local_y) result.scale.y *= factor.value();
        if (axis == ViewportNumericAxisLock::uniform || axis == ViewportNumericAxisLock::local_z) result.scale.z *= factor.value();
        if (!result.finite() || std::min({std::abs(result.scale.x), std::abs(result.scale.y), std::abs(result.scale.z)}) < 1.0e-9) {
            return core::Result<core::Transform>::failure(invalid("numeric scale produced a degenerate transform"));
        }
        return core::Result<core::Transform>::success(result);
    }
    double base = 0.0;
    switch (state_->axis) {
    case ViewportNumericAxisLock::world_x:
        base = state_->source_transform.translation.x;
        break;
    case ViewportNumericAxisLock::world_y:
        base = state_->source_transform.translation.y;
        break;
    case ViewportNumericAxisLock::world_z:
        base = state_->source_transform.translation.z;
        break;
    case ViewportNumericAxisLock::local_x:
    case ViewportNumericAxisLock::local_y:
    case ViewportNumericAxisLock::local_z:
    case ViewportNumericAxisLock::uniform:
        break;
    }
    const auto resolved = resolve_numeric_value(expression, base);
    if (!resolved) return core::Result<core::Transform>::failure(resolved.error());
    core::Transform result = state_->source_transform;
    switch (state_->axis) {
    case ViewportNumericAxisLock::world_x:
        result.translation.x = resolved.value();
        break;
    case ViewportNumericAxisLock::world_y:
        result.translation.y = resolved.value();
        break;
    case ViewportNumericAxisLock::world_z:
        result.translation.z = resolved.value();
        break;
    case ViewportNumericAxisLock::local_x:
    case ViewportNumericAxisLock::local_y:
    case ViewportNumericAxisLock::local_z:
        if (const auto local = numeric_local_axis(state_->axis, state_->source_transform); local) {
            result.translation = result.translation + *local * resolved.value();
        } else {
            return core::Result<core::Transform>::failure(invalid("numeric local axis is unavailable"));
        }
        break;
    case ViewportNumericAxisLock::uniform:
        return core::Result<core::Transform>::failure(invalid("numeric move needs one axis"));
    }
    if (!result.finite()) {
        return core::Result<core::Transform>::failure(invalid(
            "numeric viewport transform preview is non-finite"));
    }
    return core::Result<core::Transform>::success(result);
}

std::optional<double> ViewportNumericTransformSession::axis_value(core::Vec3d world_position) const noexcept {
    if (!state_ || state_->operation != ViewportNumericOperation::move || !world_position.finite()) return std::nullopt;
    switch (state_->axis) {
    case ViewportNumericAxisLock::world_x: return world_position.x;
    case ViewportNumericAxisLock::world_y: return world_position.y;
    case ViewportNumericAxisLock::world_z: return world_position.z;
    case ViewportNumericAxisLock::local_x:
    case ViewportNumericAxisLock::local_y:
    case ViewportNumericAxisLock::local_z:
        if (const auto local = numeric_local_axis(state_->axis, state_->source_transform); local) {
            const double value = core::dot(world_position - state_->source_transform.translation, *local);
            if (std::isfinite(value)) return value;
        }
        break;
    case ViewportNumericAxisLock::uniform: break;
    }
    return std::nullopt;
}

core::Result<void> ViewportNumericTransformSession::set_axis(
    ViewportNumericAxisLock axis, core::Revision current_revision) {
    if (!state_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "numeric viewport transform has no active modal session"));
    }
    if (current_revision != state_->source_revision) {
        return core::Result<void>::failure(stale(
            "numeric viewport transform source revision changed"));
    }
    if (!numeric_axis_valid(axis, state_->source_transform, state_->operation)) {
        return core::Result<void>::failure(invalid(
            "numeric viewport transform axis lock is invalid"));
    }
    state_->axis = axis;
    return core::Result<void>::success();
}

core::Result<core::Transform> ViewportNumericTransformSession::confirm(
    std::string_view expression, core::Revision current_revision) {
    auto result = preview(expression, current_revision);
    if (!result) return result;
    state_.reset();
    return result;
}

core::Result<void> ViewportNumericTransformSession::cancel() {
    if (!state_.has_value()) {
        return core::Result<void>::failure(invalid_state(
            "numeric viewport transform has no active modal session"));
    }
    state_.reset();
    return core::Result<void>::success();
}

core::Result<core::Transform> viewport_local_transform_from_world(
    core::Transform parent_world,
    core::Transform world_transform) {
    if (!parent_world.finite() || !world_transform.finite()) {
        return core::Result<core::Transform>::failure(invalid(
            "viewport world-to-local transform source is invalid"));
    }
    constexpr double kMinimumScale = 1.0e-9;
    if (std::abs(parent_world.scale.x) < kMinimumScale ||
        std::abs(parent_world.scale.y) < kMinimumScale ||
        std::abs(parent_world.scale.z) < kMinimumScale) {
        return core::Result<core::Transform>::failure(invalid(
            "viewport cannot translate an object beneath a singular parent scale"));
    }

    const auto parent_rotation = parent_world.rotation.normalized();
    const core::Quaternion inverse_parent_rotation{
        -parent_rotation.x, -parent_rotation.y, -parent_rotation.z,
        parent_rotation.w};
    const auto local_translation_unscaled = inverse_parent_rotation.rotate(
        world_transform.translation - parent_world.translation);
    core::Transform local;
    local.translation = {
        local_translation_unscaled.x / parent_world.scale.x,
        local_translation_unscaled.y / parent_world.scale.y,
        local_translation_unscaled.z / parent_world.scale.z};
    local.rotation = (inverse_parent_rotation * world_transform.rotation.normalized()).normalized();
    local.scale = {
        world_transform.scale.x / parent_world.scale.x,
        world_transform.scale.y / parent_world.scale.y,
        world_transform.scale.z / parent_world.scale.z};
    if (!local.finite()) {
        return core::Result<core::Transform>::failure(invalid(
            "viewport world-to-local transform produced an invalid local pose"));
    }
    return core::Result<core::Transform>::success(local);
}

core::Result<ViewportTransformSnapResult> snap_viewport_transform_preview(
    core::Transform preview,
    ViewportTranslateAxis axis,
    const render::RenderScene& scene,
    core::Revision source_revision,
    bool grid_snap,
    bool geometry_snap,
    SnapSession& session,
    std::optional<scene::ObjectId> excluded_object,
    double perpendicular_tolerance,
    SnapHiddenAxis hidden_axis,
    std::span<const scene::ObjectId> excluded_hierarchy,
    std::optional<core::Vec3d> local_grid_origin) {
    const bool local = is_viewport_local_axis(axis);
    const auto direction = viewport_translation_direction(axis, preview.rotation);
    if (!preview.finite() || !direction ||
        (local && grid_snap && (!local_grid_origin || !local_grid_origin->finite())) ||
        (excluded_object.has_value() && !static_cast<bool>(*excluded_object)) ||
        !std::isfinite(perpendicular_tolerance) ||
        perpendicular_tolerance < 0.0 || perpendicular_tolerance > 0.5) {
        return core::Result<ViewportTransformSnapResult>::failure(invalid(
            "viewport transform snap source, axis, or alignment tolerance is invalid"));
    }

    ViewportTransformSnapResult result;
    result.transform = preview;
    if (grid_snap) {
        session.reset();
        SnapSettings settings;
        settings.enabled = true;
        settings.kind = SnapKind::increment;
        settings.increment = 0.25;
        const double value = local ? core::dot(preview.translation - *local_grid_origin, *direction)
            : axis == ViewportTranslateAxis::world_x ? preview.translation.x
            : axis == ViewportTranslateAxis::world_y ? preview.translation.y : preview.translation.z;
        const auto snapped = snap_scalar(value, settings);
        if (!snapped) {
            return core::Result<ViewportTransformSnapResult>::failure(snapped.error());
        }
        if (local) {
            result.transform.translation = *local_grid_origin + *direction * snapped.value();
        } else if (axis == ViewportTranslateAxis::world_x) {
            result.transform.translation.x = snapped.value();
        } else if (axis == ViewportTranslateAxis::world_y) {
            result.transform.translation.y = snapped.value();
        } else {
            result.transform.translation.z = snapped.value();
        }
        if (!result.transform.finite()) {
            return core::Result<ViewportTransformSnapResult>::failure(invalid("viewport grid snap produced an invalid transform"));
        }
        return core::Result<ViewportTransformSnapResult>::success(std::move(result));
    }

    if (!geometry_snap) {
        session.reset();
        return core::Result<ViewportTransformSnapResult>::success(std::move(result));
    }

    constexpr std::array<SnapKind, 3> kSnapKinds{
        SnapKind::vertex, SnapKind::edge_midpoint, SnapKind::face_center};
    SnapProfile profile;
    // Candidate distance follows the alignment rule: moving along the hidden
    // axis is measured in 3D.
    const auto moving_axis = axis == ViewportTranslateAxis::world_x
        ? SnapHiddenAxis::x : axis == ViewportTranslateAxis::world_y
            ? SnapHiddenAxis::y : SnapHiddenAxis::z;
    const auto query_hidden_axis =
        local || hidden_axis == moving_axis ? SnapHiddenAxis::none : hidden_axis;
    const double query_radius = local
        ? std::hypot(profile.break_radius, perpendicular_tolerance) : profile.break_radius;
    auto candidates = find_snap_candidates(scene, preview.translation, kSnapKinds,
        source_revision, query_radius, query_hidden_axis, excluded_object, excluded_hierarchy);
    if (!candidates) {
        return core::Result<ViewportTransformSnapResult>::failure(candidates.error());
    }
    const auto constraint = local ? SnapConstraintAxis::none : axis == ViewportTranslateAxis::world_x
        ? SnapConstraintAxis::world_x : axis == ViewportTranslateAxis::world_y
            ? SnapConstraintAxis::world_y : SnapConstraintAxis::world_z;
    const auto decision = acquire_snap(candidates.value(), preview.translation,
        source_revision, profile, session,
        {constraint, perpendicular_tolerance, hidden_axis, local ? direction : std::nullopt});
    if (!decision) {
        return core::Result<ViewportTransformSnapResult>::failure(decision.error());
    }
    result.candidate = decision.value().candidate;
    if (result.candidate.has_value()) {
        if (!result.candidate->object.has_value() ||
            !result.candidate->mesh_asset.has_value()) {
            session.reset();
            return core::Result<ViewportTransformSnapResult>::failure(invalid(
                "viewport geometry snap target has incomplete source identity"));
        }
        if (local) {
            const double along = core::dot(result.candidate->position - preview.translation, *direction);
            result.transform.translation = preview.translation + *direction * along;
        } else if (axis == ViewportTranslateAxis::world_x) {
            result.transform.translation.x = result.candidate->position.x;
        } else if (axis == ViewportTranslateAxis::world_y) {
            result.transform.translation.y = result.candidate->position.y;
        } else {
            result.transform.translation.z = result.candidate->position.z;
        }
        if (!result.transform.finite()) {
            session.reset();
            return core::Result<ViewportTransformSnapResult>::failure(invalid("viewport geometry snap produced an invalid transform"));
        }
    }
    return core::Result<ViewportTransformSnapResult>::success(std::move(result));
}

bool WorkSurfaceCamera::valid() const noexcept {
    return target_.finite() && std::isfinite(view_height_) &&
        view_height_ >= kMinViewHeight && view_height_ <= kMaxViewHeight;
}

bool WorkSurfaceCamera::frame(
    core::Vec2d centre,
    core::Vec2d world_extent,
    core::Vec2d viewport_extent,
    double padding) noexcept {
    if (!valid() || !centre.finite() || !world_extent.finite() ||
        !viewport_extent.finite() || world_extent.x <= 0.0 ||
        world_extent.y <= 0.0 || viewport_extent.x <= 0.0 ||
        viewport_extent.y <= 0.0 || viewport_extent.x > 1.0e7 ||
        viewport_extent.y > 1.0e7 || !std::isfinite(padding) ||
        padding < 1.0 || padding > 4.0) {
        return false;
    }
    const double aspect = viewport_extent.x / viewport_extent.y;
    const double required_height =
        std::max(world_extent.y, world_extent.x / aspect) * padding;
    if (!std::isfinite(required_height) || required_height > kMaxViewHeight) {
        return false;
    }
    target_ = centre;
    view_height_ = std::clamp(required_height, kMinViewHeight, kMaxViewHeight);
    return true;
}

bool WorkSurfaceCamera::pan_pixels(
    core::Vec2d delta_pixels, double viewport_height_pixels) noexcept {
    if (!valid() || !delta_pixels.finite() ||
        std::abs(delta_pixels.x) > 1.0e7 || std::abs(delta_pixels.y) > 1.0e7 ||
        !std::isfinite(viewport_height_pixels) || viewport_height_pixels <= 0.0 ||
        viewport_height_pixels > 1.0e7) {
        return false;
    }
    const double world_per_pixel = view_height_ / viewport_height_pixels;
    const core::Vec2d next{
        target_.x - delta_pixels.x * world_per_pixel,
        target_.y + delta_pixels.y * world_per_pixel};
    if (!next.finite()) return false;
    target_ = next;
    return true;
}

bool WorkSurfaceCamera::zoom_at(
    double steps,
    core::Vec2d pointer,
    core::Vec2d viewport_origin,
    core::Vec2d viewport_extent) noexcept {
    if (!valid() || !std::isfinite(steps) || std::abs(steps) > 1.0e4 ||
        !pointer.finite() || !viewport_origin.finite() ||
        !viewport_extent.finite() || viewport_extent.x <= 0.0 ||
        viewport_extent.y <= 0.0 || viewport_extent.x > 1.0e7 ||
        viewport_extent.y > 1.0e7 ||
        pointer.x < viewport_origin.x || pointer.y < viewport_origin.y ||
        pointer.x > viewport_origin.x + viewport_extent.x ||
        pointer.y > viewport_origin.y + viewport_extent.y) {
        return false;
    }
    auto anchor = screen_to_world(pointer, viewport_origin, viewport_extent);
    if (!anchor) return false;
    const double exponent = std::clamp(-steps * 0.1, -60.0, 60.0);
    const double next_height = view_height_ * std::exp(exponent);
    if (!std::isfinite(next_height) || next_height <= 0.0) return false;
    const double bounded_height = std::clamp(
        next_height, kMinViewHeight, kMaxViewHeight);
    const double next_world_per_pixel = bounded_height / viewport_extent.y;
    const double offset_x = pointer.x - (viewport_origin.x + viewport_extent.x * 0.5);
    const double offset_y = pointer.y - (viewport_origin.y + viewport_extent.y * 0.5);
    const core::Vec2d next_target{
        anchor.value().x - offset_x * next_world_per_pixel,
        anchor.value().y + offset_y * next_world_per_pixel};
    if (!next_target.finite()) return false;
    target_ = next_target;
    view_height_ = bounded_height;
    return true;
}

core::Result<core::Vec2d> WorkSurfaceCamera::world_to_screen(
    core::Vec2d world,
    core::Vec2d viewport_origin,
    core::Vec2d viewport_extent) const {
    if (!valid() || !world.finite() || !viewport_origin.finite() ||
        !viewport_extent.finite() || viewport_extent.x <= 0.0 ||
        viewport_extent.y <= 0.0 || viewport_extent.x > 1.0e7 ||
        viewport_extent.y > 1.0e7) {
        return core::Result<core::Vec2d>::failure(invalid(
            "work-surface projection input is invalid"));
    }
    const double world_per_pixel = view_height_ / viewport_extent.y;
    const core::Vec2d result{
        viewport_origin.x + viewport_extent.x * 0.5 +
            (world.x - target_.x) / world_per_pixel,
        viewport_origin.y + viewport_extent.y * 0.5 -
            (world.y - target_.y) / world_per_pixel};
    if (!result.finite() ||
        std::abs(result.x) > static_cast<double>(std::numeric_limits<float>::max()) ||
        std::abs(result.y) > static_cast<double>(std::numeric_limits<float>::max())) {
        return core::Result<core::Vec2d>::failure(invalid(
            "work-surface projection exceeds finite screen coordinates"));
    }
    return core::Result<core::Vec2d>::success(result);
}

core::Result<core::Vec2d> WorkSurfaceCamera::screen_to_world(
    core::Vec2d screen,
    core::Vec2d viewport_origin,
    core::Vec2d viewport_extent) const {
    if (!valid() || !screen.finite() || !viewport_origin.finite() ||
        !viewport_extent.finite() || viewport_extent.x <= 0.0 ||
        viewport_extent.y <= 0.0 || viewport_extent.x > 1.0e7 ||
        viewport_extent.y > 1.0e7) {
        return core::Result<core::Vec2d>::failure(invalid(
            "work-surface unprojection input is invalid"));
    }
    const double world_per_pixel = view_height_ / viewport_extent.y;
    const core::Vec2d result{
        target_.x + (screen.x - viewport_origin.x - viewport_extent.x * 0.5) *
            world_per_pixel,
        target_.y - (screen.y - viewport_origin.y - viewport_extent.y * 0.5) *
            world_per_pixel};
    if (!result.finite()) {
        return core::Result<core::Vec2d>::failure(invalid(
            "work-surface unprojection produced a non-finite point"));
    }
    return core::Result<core::Vec2d>::success(result);
}

} // namespace carto::editor
