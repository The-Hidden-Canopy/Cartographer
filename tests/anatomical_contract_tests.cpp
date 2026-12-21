#include <carto/deform/anatomical.hpp>

#include <carto/core/diagnostic.hpp>
#include <carto/core/math.hpp>

#include <cstdlib>
#include <iostream>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using carto::core::ErrorCode;
using carto::core::Vec3d;
using carto::deform::AnatomicalDeformationProvider;
using carto::deform::AnatomicalFrame;
using carto::deform::AnatomicalPoseInput;
using carto::deform::AnatomicalRig;
using carto::kinematic::JointId;

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

template <typename Result>
void require_code(const Result& result, ErrorCode code, const char* message) {
    require(!result && result.error().code == code, message);
}

constexpr JointId kShoulder{1U};
constexpr JointId kElbow{2U};
constexpr JointId kChest{3U};

AnatomicalRig arm_rig() {
    AnatomicalRig rig;
    carto::deform::MuscleAttachment biceps;
    biceps.name = "biceps";
    biceps.origin_joint = kShoulder;
    biceps.insertion_joint = kElbow;
    biceps.insertion_offset_local = {0.0, 0.05, 0.0};
    biceps.rest_length = 0.30;
    biceps.min_length = 0.20;
    biceps.max_bulge = 0.02;
    rig.muscles.push_back(biceps);

    carto::deform::SoftTissueRegion pectoral;
    pectoral.name = "pectoral";
    pectoral.parent_joint = kChest;
    pectoral.max_displacement = 0.03;
    rig.soft_tissues.push_back(pectoral);

    carto::deform::JointCorrectiveRule elbow;
    elbow.name = "elbow_flex";
    elbow.joint = kElbow;
    elbow.morph_target = "elbow_flex_corrective";
    rig.correctives.push_back(elbow);
    return rig;
}

AnatomicalPoseInput arm_pose() {
    AnatomicalPoseInput pose;
    pose.world_pose[kShoulder] = carto::core::Transform::identity();
    pose.world_pose[kElbow] = {{0.0, -0.3, 0.0}, {}, {1.0, 1.0, 1.0}};
    pose.world_pose[kChest] = carto::core::Transform::identity();
    pose.local_rotation[kElbow] = carto::core::Quaternion::identity();
    return pose;
}

AnatomicalFrame good_frame() {
    AnatomicalFrame frame;
    frame.muscles.push_back({0.25, 0.5, 1.1, 0.01, 0.3, {0.0, -0.1, 0.0}, {0.0, -1.0, 0.0}});
    frame.soft_tissues.push_back({{0.0, 0.0, 0.0}, {0.0, -0.01, 0.0}});
    frame.correctives.push_back({0.5, 0.5});
    return frame;
}

// Scripted stand-in: returns whatever frame and offsets the test hands it, so
// the checked entry points can be exercised against good and bad providers.
class ScriptedProvider final : public AnatomicalDeformationProvider {
public:
    AnatomicalFrame frame = good_frame();
    Vec3d offset{};
    bool drop_vertex = false;
    int evaluations = 0;

    [[nodiscard]] std::string_view provider_id() const noexcept override { return "test.scripted"; }
    void reset() noexcept override { evaluations = 0; }
    carto::core::Result<AnatomicalFrame> evaluate(
        const AnatomicalRig&,
        const AnatomicalPoseInput&) override {
        ++evaluations;
        return carto::core::Result<AnatomicalFrame>::success(frame);
    }
    carto::core::Result<std::vector<Vec3d>> deform(
        const AnatomicalRig&,
        const AnatomicalFrame&,
        std::span<const Vec3d> positions,
        std::span<const Vec3d>) override {
        std::vector<Vec3d> out(positions.begin(), positions.end());
        for (auto& p : out) {
            p = p + offset;
        }
        if (drop_vertex && !out.empty()) {
            out.pop_back();
        }
        return carto::core::Result<std::vector<Vec3d>>::success(std::move(out));
    }
};

void records_validate() {
    require(static_cast<bool>(arm_rig().validate()), "arm rig validates");

    auto rig = arm_rig();
    rig.muscles.push_back(rig.muscles.front());
    require_code(rig.validate(), ErrorCode::invalid_argument, "duplicate muscle name rejected");

    rig = arm_rig();
    rig.muscles.front().min_length = rig.muscles.front().rest_length;
    require_code(rig.validate(), ErrorCode::invalid_argument, "min_length must be below rest");

    rig = arm_rig();
    rig.muscles.front().insertion_joint = JointId{};
    require_code(rig.validate(), ErrorCode::invalid_argument, "null joint rejected");

    rig = arm_rig();
    rig.soft_tissues.front().stiffness = 0.0;
    require_code(rig.validate(), ErrorCode::invalid_argument, "zero stiffness rejected");

    rig = arm_rig();
    rig.correctives.front().full_angle = rig.correctives.front().start_angle;
    require_code(rig.validate(), ErrorCode::invalid_argument, "empty corrective ramp rejected");
}

void pose_validates() {
    const auto rig = arm_rig();
    require(static_cast<bool>(arm_pose().validate_for(rig)), "arm pose validates");

    auto pose = arm_pose();
    pose.world_pose.erase(kElbow);
    require_code(pose.validate_for(rig), ErrorCode::not_found, "unposed muscle joint rejected");

    pose = arm_pose();
    pose.local_rotation.clear();
    require_code(pose.validate_for(rig), ErrorCode::not_found, "missing corrective rotation rejected");

    pose = arm_pose();
    pose.delta_seconds = 0.0;
    require_code(pose.validate_for(rig), ErrorCode::invalid_argument, "zero step rejected");

    pose = arm_pose();
    pose.delta_seconds = 0.75;
    require_code(pose.validate_for(rig), ErrorCode::invalid_argument, "long step rejected");
}

void provider_results_are_checked() {
    const auto rig = arm_rig();
    ScriptedProvider provider;
    require(static_cast<bool>(carto::deform::evaluate_anatomical(provider, rig, arm_pose())),
        "contract frame accepted");

    auto bad_pose = arm_pose();
    bad_pose.world_pose.clear();
    const int before = provider.evaluations;
    require(!carto::deform::evaluate_anatomical(provider, rig, bad_pose),
        "invalid pose refused");
    require(provider.evaluations == before, "provider not called on invalid pose");

    provider.frame = good_frame();
    provider.frame.muscles.front().contraction = 1.2;
    require_code(carto::deform::evaluate_anatomical(provider, rig, arm_pose()),
        ErrorCode::validation_failed, "contraction above one rejected");

    provider.frame = good_frame();
    provider.frame.muscles.front().bulge = 0.05;
    require_code(carto::deform::evaluate_anatomical(provider, rig, arm_pose()),
        ErrorCode::validation_failed, "bulge above max rejected");

    provider.frame = good_frame();
    provider.frame.muscles.front().axis = {0.0, -2.0, 0.0};
    require_code(carto::deform::evaluate_anatomical(provider, rig, arm_pose()),
        ErrorCode::validation_failed, "non-unit axis rejected");

    provider.frame = good_frame();
    provider.frame.soft_tissues.front().displacement = {0.0, -0.05, 0.0};
    require_code(carto::deform::evaluate_anatomical(provider, rig, arm_pose()),
        ErrorCode::validation_failed, "soft-tissue displacement above limit rejected");

    provider.frame = good_frame();
    provider.frame.correctives.clear();
    require_code(carto::deform::evaluate_anatomical(provider, rig, arm_pose()),
        ErrorCode::validation_failed, "frame count mismatch rejected");
}

void deformation_is_bounded() {
    const auto rig = arm_rig();
    const auto frame = good_frame();
    const std::vector<Vec3d> positions{{0.0, -0.1, 0.03}, {0.0, -0.2, 0.03}};
    const std::vector<Vec3d> normals{{0.0, 0.0, 1.0}, {0.0, 0.0, 1.0}};

    ScriptedProvider provider;
    provider.offset = {0.0, 0.0, 0.04}; // within 0.02 bulge + 0.03 tissue
    const auto ok = carto::deform::deform_anatomical(provider, rig, frame, positions, normals);
    require(ok && ok.value().size() == positions.size(), "bounded deformation accepted");

    provider.offset = {0.0, 0.0, 0.06};
    require_code(carto::deform::deform_anatomical(provider, rig, frame, positions, normals),
        ErrorCode::validation_failed, "vertex moved beyond rig limits rejected");

    provider.offset = {};
    provider.drop_vertex = true;
    require_code(carto::deform::deform_anatomical(provider, rig, frame, positions, normals),
        ErrorCode::validation_failed, "wrong vertex count rejected");

    provider.drop_vertex = false;
    const std::vector<Vec3d> one_normal{{0.0, 0.0, 1.0}};
    require_code(carto::deform::deform_anatomical(provider, rig, frame, positions, one_normal),
        ErrorCode::invalid_argument, "normal count mismatch rejected");
}

} // namespace

int main() {
    records_validate();
    pose_validates();
    provider_results_are_checked();
    deformation_is_bounded();
    std::cout << "anatomical contract tests passed\n";
    return EXIT_SUCCESS;
}
