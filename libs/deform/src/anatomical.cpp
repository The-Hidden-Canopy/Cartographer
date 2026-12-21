#include <carto/deform/anatomical.hpp>

#include <carto/core/diagnostic.hpp>

#include <cmath>
#include <set>
#include <string>
#include <utility>

namespace carto::deform {

namespace {

constexpr double kMinimumLength = 1.0e-4;
constexpr double kMaximumBulge = 0.5;
constexpr double kRangeTolerance = 1.0e-9;
constexpr double kUnitTolerance = 1.0e-6;
constexpr double kMaximumSpanVertices = 16.0 * 1024.0 * 1024.0;

core::Result<void> fail(core::ErrorCode code, std::string message) {
    return core::Result<void>::failure(core::Diagnostic(code, std::move(message)));
}

core::Result<void> invalid(std::string message) {
    return fail(core::ErrorCode::invalid_argument, std::move(message));
}

core::Result<void> rejected(std::string message) {
    return fail(core::ErrorCode::validation_failed, std::move(message));
}

bool positive(double value, double minimum = 0.0) noexcept {
    return std::isfinite(value) && value > minimum;
}

bool non_negative(double value) noexcept {
    return std::isfinite(value) && value >= 0.0;
}

bool in_unit_range(double value) noexcept {
    return std::isfinite(value) && value >= -kRangeTolerance && value <= 1.0 + kRangeTolerance;
}

bool valid_name(const std::string& name, std::size_t limit) noexcept {
    return !name.empty() && name.size() <= limit;
}

template <typename Record>
core::Result<void> validate_family(
    const std::vector<Record>& records,
    std::size_t limit,
    const char* family) {
    if (records.size() > limit) {
        return invalid(std::string("anatomical rig has too many ") + family);
    }
    std::set<std::string_view> names;
    for (const auto& record : records) {
        const auto valid = record.validate();
        if (!valid) {
            return valid;
        }
        if (!names.insert(record.name).second) {
            return invalid(std::string("anatomical rig repeats a ") + family + " name");
        }
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> MuscleAttachment::validate() const {
    if (!valid_name(name, kMaxNameBytes)) {
        return invalid("muscle name is empty or too long");
    }
    if (!origin_joint || !insertion_joint) {
        return invalid("muscle joints must be set");
    }
    if (!origin_offset_local.finite() || !insertion_offset_local.finite()) {
        return invalid("muscle offsets must be finite");
    }
    if (!positive(rest_length, kMinimumLength) || !positive(min_length, kMinimumLength) ||
        min_length >= rest_length) {
        return invalid("muscle lengths must be positive with min_length below rest_length");
    }
    if (!non_negative(max_bulge) || max_bulge > kMaximumBulge) {
        return invalid("muscle max_bulge must be within [0, 0.5] metres");
    }
    if (!positive(influence_radius, kMinimumLength)) {
        return invalid("muscle influence_radius must be positive");
    }
    if (!non_negative(tendon_stiffness)) {
        return invalid("muscle tendon_stiffness must be non-negative");
    }
    return core::Result<void>::success();
}

core::Result<void> SoftTissueRegion::validate() const {
    if (!valid_name(name, kMaxNameBytes)) {
        return invalid("soft-tissue name is empty or too long");
    }
    if (!parent_joint) {
        return invalid("soft-tissue parent joint must be set");
    }
    if (!rest_offset_local.finite()) {
        return invalid("soft-tissue rest offset must be finite");
    }
    if (!positive(influence_radius, kMinimumLength)) {
        return invalid("soft-tissue influence_radius must be positive");
    }
    if (!positive(stiffness) || !non_negative(damping) || !non_negative(gravity_scale) ||
        !non_negative(max_displacement)) {
        return invalid("soft-tissue dynamics must be finite, stiffness positive, others non-negative");
    }
    return core::Result<void>::success();
}

core::Result<void> JointCorrectiveRule::validate() const {
    if (!valid_name(name, kMaxNameBytes)) {
        return invalid("corrective name is empty or too long");
    }
    if (!joint) {
        return invalid("corrective joint must be set");
    }
    if (!rest_axis.finite() || rest_axis.length_squared() <= 1.0e-6) {
        return invalid("corrective rest axis must be finite and non-zero");
    }
    if (!non_negative(start_angle) || !std::isfinite(full_angle) || full_angle <= start_angle) {
        return invalid("corrective angles must satisfy 0 <= start_angle < full_angle");
    }
    if (!non_negative(wrinkle_gain)) {
        return invalid("corrective wrinkle_gain must be non-negative");
    }
    if (morph_target.size() > kMaxNameBytes) {
        return invalid("corrective morph target name is too long");
    }
    return core::Result<void>::success();
}

core::Result<void> AnatomicalRig::validate() const {
    if (auto valid = validate_family(muscles, kMaxMuscles, "muscle"); !valid) {
        return valid;
    }
    if (auto valid = validate_family(soft_tissues, kMaxSoftTissues, "soft-tissue region"); !valid) {
        return valid;
    }
    return validate_family(correctives, kMaxCorrectives, "corrective rule");
}

core::Result<void> AnatomicalPoseInput::validate_for(const AnatomicalRig& rig) const {
    if (!std::isfinite(delta_seconds) || delta_seconds <= 0.0 ||
        delta_seconds > kMaxDeltaSeconds) {
        return invalid("anatomical delta_seconds must be within (0, 0.5]");
    }
    if (!gravity.finite()) {
        return invalid("anatomical gravity must be finite");
    }
    const auto posed = [this](kinematic::JointId joint) -> core::Result<void> {
        const auto found = world_pose.find(joint);
        if (found == world_pose.end()) {
            return fail(core::ErrorCode::not_found, "anatomical joint is not posed");
        }
        if (!found->second.finite()) {
            return invalid("anatomical joint pose must be finite");
        }
        return core::Result<void>::success();
    };
    for (const auto& muscle : rig.muscles) {
        if (auto valid = posed(muscle.origin_joint); !valid) {
            return valid;
        }
        if (auto valid = posed(muscle.insertion_joint); !valid) {
            return valid;
        }
    }
    for (const auto& region : rig.soft_tissues) {
        if (auto valid = posed(region.parent_joint); !valid) {
            return valid;
        }
    }
    for (const auto& rule : rig.correctives) {
        const auto found = local_rotation.find(rule.joint);
        if (found == local_rotation.end()) {
            return fail(core::ErrorCode::not_found, "corrective joint has no local rotation");
        }
        if (!found->second.normalizable()) {
            return invalid("corrective local rotation must be normalizable");
        }
    }
    return core::Result<void>::success();
}

core::Result<void> validate_anatomical_frame(
    const AnatomicalRig& rig,
    const AnatomicalFrame& frame) {
    if (frame.muscles.size() != rig.muscles.size() ||
        frame.soft_tissues.size() != rig.soft_tissues.size() ||
        frame.correctives.size() != rig.correctives.size()) {
        return rejected("anatomical frame counts do not match the rig");
    }
    for (std::size_t index = 0U; index < frame.muscles.size(); ++index) {
        const auto& result = frame.muscles[index];
        const auto& muscle = rig.muscles[index];
        if (!std::isfinite(result.length) || result.length < 0.0 ||
            !in_unit_range(result.contraction) || !in_unit_range(result.tendon_tension) ||
            !positive(result.volume_radius_scale) || !std::isfinite(result.bulge) ||
            result.bulge < -kRangeTolerance ||
            result.bulge > muscle.max_bulge + kRangeTolerance ||
            !result.belly_center.finite() || !result.axis.finite() ||
            std::abs(result.axis.length() - 1.0) > kUnitTolerance) {
            return rejected("anatomical muscle result leaves the contract");
        }
    }
    for (std::size_t index = 0U; index < frame.soft_tissues.size(); ++index) {
        const auto& result = frame.soft_tissues[index];
        if (!result.anchor.finite() || !result.displacement.finite() ||
            result.displacement.length() >
                rig.soft_tissues[index].max_displacement * (1.0 + kUnitTolerance) +
                    kRangeTolerance) {
            return rejected("anatomical soft-tissue result leaves the contract");
        }
    }
    for (const auto& result : frame.correctives) {
        if (!in_unit_range(result.weight) || !in_unit_range(result.wrinkle)) {
            return rejected("anatomical corrective result leaves the contract");
        }
    }
    return core::Result<void>::success();
}

core::Result<AnatomicalFrame> evaluate_anatomical(
    AnatomicalDeformationProvider& provider,
    const AnatomicalRig& rig,
    const AnatomicalPoseInput& pose) {
    using Out = core::Result<AnatomicalFrame>;
    if (const auto valid = rig.validate(); !valid) {
        return Out::failure(valid.error());
    }
    if (const auto valid = pose.validate_for(rig); !valid) {
        return Out::failure(valid.error());
    }
    auto frame = provider.evaluate(rig, pose);
    if (!frame) {
        return frame;
    }
    if (const auto valid = validate_anatomical_frame(rig, frame.value()); !valid) {
        return Out::failure(valid.error());
    }
    return frame;
}

core::Result<std::vector<core::Vec3d>> deform_anatomical(
    AnatomicalDeformationProvider& provider,
    const AnatomicalRig& rig,
    const AnatomicalFrame& frame,
    std::span<const core::Vec3d> positions,
    std::span<const core::Vec3d> normals) {
    using Out = core::Result<std::vector<core::Vec3d>>;
    if (const auto valid = rig.validate(); !valid) {
        return Out::failure(valid.error());
    }
    if (const auto valid = validate_anatomical_frame(rig, frame); !valid) {
        return Out::failure(valid.error());
    }
    if (positions.size() != normals.size() ||
        static_cast<double>(positions.size()) > kMaximumSpanVertices) {
        return Out::failure(core::Diagnostic(
            core::ErrorCode::invalid_argument,
            "anatomical deformation needs one normal per position"));
    }
    for (std::size_t index = 0U; index < positions.size(); ++index) {
        if (!positions[index].finite() || !normals[index].finite()) {
            return Out::failure(core::Diagnostic(
                core::ErrorCode::invalid_argument,
                "anatomical deformation input must be finite"));
        }
    }
    double limit = 0.0;
    for (const auto& muscle : rig.muscles) {
        limit += muscle.max_bulge;
    }
    for (const auto& region : rig.soft_tissues) {
        limit += region.max_displacement;
    }
    limit = limit * (1.0 + kUnitTolerance) + kRangeTolerance;

    auto deformed = provider.deform(rig, frame, positions, normals);
    if (!deformed) {
        return deformed;
    }
    const auto& output = deformed.value();
    if (output.size() != positions.size()) {
        return Out::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "anatomical provider returned the wrong vertex count"));
    }
    for (std::size_t index = 0U; index < output.size(); ++index) {
        if (!output[index].finite() || (output[index] - positions[index]).length() > limit) {
            return Out::failure(core::Diagnostic(
                core::ErrorCode::validation_failed,
                "anatomical provider moved a vertex outside the rig's limits"));
        }
    }
    return deformed;
}

} // namespace carto::deform
