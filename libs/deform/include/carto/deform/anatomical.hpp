#pragma once

#include <carto/core/math.hpp>
#include <carto/core/result.hpp>
#include <carto/kinematic/graph.hpp>

#include <cstddef>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::deform {

// Public contract for anatomical secondary deformation: muscle bulge and
// tendon tension, soft-tissue lag under inertia and gravity, and pose-driven
// joint corrective and wrinkle weights.
//
// Cartographer owns the authored records, the pose input and the validation of
// every provider result. The evaluator itself is an optional provider: this
// library ships no solver, and a host that has no provider reports the feature
// as unavailable instead of approximating it. All lengths are metres, angles
// radians and times seconds.

struct MuscleAttachment {
    static constexpr std::size_t kMaxNameBytes = 128U;

    std::string name;
    kinematic::JointId origin_joint;
    kinematic::JointId insertion_joint;
    core::Vec3d origin_offset_local{};
    core::Vec3d insertion_offset_local{};
    double rest_length = 0.25;
    double min_length = 0.16;
    double max_bulge = 0.025;
    double influence_radius = 0.10;
    double tendon_stiffness = 1.0;

    [[nodiscard]] core::Result<void> validate() const;
};

struct SoftTissueRegion {
    static constexpr std::size_t kMaxNameBytes = 128U;

    std::string name;
    kinematic::JointId parent_joint;
    core::Vec3d rest_offset_local{};
    double influence_radius = 0.12;
    double stiffness = 120.0;
    double damping = 14.0;
    double gravity_scale = 1.0;
    double max_displacement = 0.035;

    [[nodiscard]] core::Result<void> validate() const;
};

// A corrective rule reads the joint's local rotation angle and ramps a weight
// from start_angle to full_angle. The optional morph target name lets the
// host bind the weight to an authored corrective shape (deform::morph); an
// empty name means the weight drives wrinkle shading only.
struct JointCorrectiveRule {
    static constexpr std::size_t kMaxNameBytes = 128U;

    std::string name;
    kinematic::JointId joint;
    core::Vec3d rest_axis{0.0, 1.0, 0.0};
    double start_angle = 0.35;
    double full_angle = 1.75;
    double wrinkle_gain = 1.0;
    std::string morph_target;

    [[nodiscard]] core::Result<void> validate() const;
};

struct AnatomicalRig {
    static constexpr std::size_t kMaxMuscles = 512U;
    static constexpr std::size_t kMaxSoftTissues = 256U;
    static constexpr std::size_t kMaxCorrectives = 512U;

    std::vector<MuscleAttachment> muscles;
    std::vector<SoftTissueRegion> soft_tissues;
    std::vector<JointCorrectiveRule> correctives;

    // Names are unique within each record family; every referenced joint is
    // non-null. Joint existence is checked against the pose at evaluation.
    [[nodiscard]] core::Result<void> validate() const;
};

// One evaluation step. world_pose holds the posed model-space transform of
// every joint a muscle or soft-tissue region references; local_rotation holds
// the parent-relative rotation of every joint a corrective rule references.
struct AnatomicalPoseInput {
    static constexpr double kMaxDeltaSeconds = 0.5;

    std::map<kinematic::JointId, core::Transform> world_pose;
    std::map<kinematic::JointId, core::Quaternion> local_rotation;
    double delta_seconds = 1.0 / 60.0;
    core::Vec3d gravity{0.0, -9.81, 0.0};

    [[nodiscard]] core::Result<void> validate_for(const AnatomicalRig& rig) const;
};

struct MuscleResult {
    double length = 0.0;
    double contraction = 0.0;          // [0, 1]
    double volume_radius_scale = 1.0;  // > 0
    double bulge = 0.0;                // [0, max_bulge]
    double tendon_tension = 0.0;       // [0, 1]
    core::Vec3d belly_center{};
    core::Vec3d axis{0.0, 1.0, 0.0};   // unit
};

struct SoftTissueResult {
    core::Vec3d anchor{};
    core::Vec3d displacement{};        // |displacement| <= max_displacement
};

struct CorrectiveResult {
    double weight = 0.0;               // [0, 1]
    double wrinkle = 0.0;              // [0, 1]
};

struct AnatomicalFrame {
    std::vector<MuscleResult> muscles;
    std::vector<SoftTissueResult> soft_tissues;
    std::vector<CorrectiveResult> correctives;
};

// Optional evaluator. Implementations may keep per-rig state (soft tissue is a
// time integration); reset() discards it so a replay from the same inputs is
// repeatable. Cartographer never trusts a provider's numbers: use the checked
// entry points below, which validate the input and fail closed on any result
// that leaves the contract.
class AnatomicalDeformationProvider {
public:
    virtual ~AnatomicalDeformationProvider() = default;

    [[nodiscard]] virtual std::string_view provider_id() const noexcept = 0;
    virtual void reset() noexcept = 0;
    [[nodiscard]] virtual core::Result<AnatomicalFrame> evaluate(
        const AnatomicalRig& rig,
        const AnatomicalPoseInput& pose) = 0;
    // Displaces posed model-space positions along their normals (muscle bulge)
    // and by soft-tissue displacement. Returns one position per input.
    [[nodiscard]] virtual core::Result<std::vector<core::Vec3d>> deform(
        const AnatomicalRig& rig,
        const AnatomicalFrame& frame,
        std::span<const core::Vec3d> positions,
        std::span<const core::Vec3d> normals) = 0;
};

// Contract check on a provider frame: counts match the rig, every value is
// finite and inside its declared range, axes are unit length and soft-tissue
// displacement respects each region's limit.
[[nodiscard]] core::Result<void> validate_anatomical_frame(
    const AnatomicalRig& rig,
    const AnatomicalFrame& frame);

[[nodiscard]] core::Result<AnatomicalFrame> evaluate_anatomical(
    AnatomicalDeformationProvider& provider,
    const AnatomicalRig& rig,
    const AnatomicalPoseInput& pose);

// Validates the frame, the vertex spans and the provider's output: one finite
// position per input, each displaced by no more than the sum of the rig's
// bulge and soft-tissue limits.
[[nodiscard]] core::Result<std::vector<core::Vec3d>> deform_anatomical(
    AnatomicalDeformationProvider& provider,
    const AnatomicalRig& rig,
    const AnatomicalFrame& frame,
    std::span<const core::Vec3d> positions,
    std::span<const core::Vec3d> normals);

} // namespace carto::deform
