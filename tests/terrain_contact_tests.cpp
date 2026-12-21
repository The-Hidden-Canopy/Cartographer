#include <carto/pose/fk.hpp>
#include <carto/pose/terrain_contact.hpp>

#include <carto/core/diagnostic.hpp>
#include <carto/core/math.hpp>
#include <carto/kinematic/graph.hpp>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace {

using carto::core::ErrorCode;
using carto::core::Transform;
using carto::core::Vec3d;
using carto::kinematic::JointId;
using carto::kinematic::JointKind;
using carto::kinematic::KinematicGraph;
using carto::kinematic::KinematicNode;
using namespace carto::pose;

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

constexpr JointId kPelvis{1U};
constexpr JointId kLeftHip{2U}, kLeftKnee{3U}, kLeftAnkle{4U};
constexpr JointId kRightHip{5U}, kRightKnee{6U}, kRightAnkle{7U};

void add(KinematicGraph& graph, JointId id, std::optional<JointId> parent, Vec3d offset,
    JointKind kind = JointKind::ball) {
    KinematicNode node;
    node.id = id;
    node.parent = parent;
    node.rest.translation = offset;
    node.kind = kind;
    require(static_cast<bool>(graph.insert_node(node)), "leg node inserts");
}

// Pelvis 1 m up, two legs with a slight forward knee bend so the bend plane
// is defined at rest. Ankles rest at y = 0.1.
KinematicGraph legs() {
    KinematicGraph graph;
    add(graph, kPelvis, std::nullopt, {0.0, 1.0, 0.0});
    add(graph, kLeftHip, kPelvis, {-0.1, 0.0, 0.0});
    add(graph, kLeftKnee, kLeftHip, {0.0, -0.45, 0.02}, JointKind::hinge);
    add(graph, kLeftAnkle, kLeftKnee, {0.0, -0.45, -0.02});
    add(graph, kRightHip, kPelvis, {0.1, 0.0, 0.0});
    add(graph, kRightKnee, kRightHip, {0.0, -0.45, 0.02}, JointKind::hinge);
    add(graph, kRightAnkle, kRightKnee, {0.0, -0.45, -0.02});
    return graph;
}

TerrainContactRequest request() {
    TerrainContactRequest r;
    r.pelvis = kPelvis;
    r.feet.push_back({"left", kLeftHip, kLeftKnee, kLeftAnkle, 0.1, 0.005, Vec3d{0.0, 0.0, 1.0}});
    r.feet.push_back({"right", kRightHip, kRightKnee, kRightAnkle, 0.1, 0.005, Vec3d{0.0, 0.0, 1.0}});
    return r;
}

// Uneven terrain: a 5 cm step under the left foot, ground 12 cm below the
// origin under the right foot.
class StepGround final : public GroundQuery {
public:
    carto::core::Result<std::optional<GroundHit>> sweep_sphere(
        Vec3d, Vec3d, double) const override {
        return carto::core::Result<std::optional<GroundHit>>::success(std::nullopt);
    }
};

// Scripted planner: returns a fixed plan so the checked solve can be driven
// with good and bad proposals. Left lands on the step (ankle 0.15), right on
// the low ground (ankle -0.02), which needs a 0.12 pelvis drop.
class ScriptedPlanner final : public TerrainContactProvider {
public:
    TerrainContactPlan next;
    int calls = 0;

    ScriptedPlanner() {
        next.pelvis_drop = 0.12;
        next.grounded.push_back({"left", {-0.1, 0.15, 0.0}, {0.0, 1.0, 0.0}});
        next.grounded.push_back({"right", {0.1, -0.02, 0.0}, {0.0, 1.0, 0.0}});
    }
    std::string_view provider_id() const noexcept override { return "test.scripted"; }
    carto::core::Result<TerrainContactPlan> plan(
        const TerrainContactRequest&,
        const std::map<JointId, Vec3d>&,
        const GroundQuery&) override {
        ++calls;
        return carto::core::Result<TerrainContactPlan>::success(next);
    }
};

void request_validates() {
    require(static_cast<bool>(request().validate()), "two-leg request validates");
    auto r = request();
    r.feet[1].contact_id = "left";
    require_code(r.validate(), ErrorCode::invalid_argument, "duplicate contact id rejected");
    r = request();
    r.feet[0].mid = kLeftHip;
    require_code(r.validate(), ErrorCode::invalid_argument, "repeated chain joint rejected");
    r = request();
    r.probe_radius = 0.0;
    require_code(r.validate(), ErrorCode::invalid_argument, "zero probe radius rejected");
    r = request();
    r.feet[0].pole_vector = Vec3d{};
    require_code(r.validate(), ErrorCode::invalid_argument, "zero pole rejected");
}

void feet_land_on_uneven_terrain() {
    const auto graph = legs();
    ScriptedPlanner planner;
    StepGround ground;
    const auto solved = solve_terrain_contact(planner, graph, {}, request(), ground);
    if (!solved) {
        std::cerr << solved.error().message;
        for (const auto& c : solved.error().context) std::cerr << " | " << c;
        std::cerr << '\n';
    }
    require(static_cast<bool>(solved), "terrain contact solves");
    const auto& s = solved.value();
    require(std::abs(s.pelvis_drop - 0.12) < 1e-12, "pelvis drops to reach the low ground");
    require(s.feet.size() == 2U && s.feet[0].grounded && s.feet[1].grounded, "both feet grounded");

    const auto fk = evaluate_fk(graph, s.solved_locals);
    require(static_cast<bool>(fk), "solved pose evaluates");
    const auto& w = fk.value().world;
    require((w.at(kLeftAnkle).translation - Vec3d{-0.1, 0.15, 0.0}).length() < 0.005,
        "left foot lands on the step");
    require((w.at(kRightAnkle).translation - Vec3d{0.1, -0.02, 0.0}).length() < 0.005,
        "right foot lands on the low ground");
    require(std::abs(w.at(kPelvis).translation.y - 0.88) < 1e-12, "pelvis lowered by the drop");
    require(w.at(kLeftKnee).translation.z > 0.02, "left knee bends forward along the pole");
}

void plans_are_checked() {
    const auto graph = legs();
    StepGround ground;
    ScriptedPlanner planner;

    planner.next.pelvis_drop = 0.5;
    require_code(solve_terrain_contact(planner, graph, {}, request(), ground),
        ErrorCode::validation_failed, "drop above max rejected");

    planner = ScriptedPlanner{};
    planner.next.pelvis_drop = 0.2;
    require_code(solve_terrain_contact(planner, graph, {}, request(), ground),
        ErrorCode::validation_failed, "drop deeper than needed rejected");

    planner = ScriptedPlanner{};
    planner.next.grounded[0].target.x = 0.3;
    require_code(solve_terrain_contact(planner, graph, {}, request(), ground),
        ErrorCode::validation_failed, "target off the probe axis rejected");

    planner = ScriptedPlanner{};
    planner.next.grounded[1].normal = {0.0, -1.0, 0.0};
    require_code(solve_terrain_contact(planner, graph, {}, request(), ground),
        ErrorCode::validation_failed, "ceiling normal rejected");

    planner = ScriptedPlanner{};
    planner.next.grounded.push_back(planner.next.grounded.front());
    require_code(solve_terrain_contact(planner, graph, {}, request(), ground),
        ErrorCode::validation_failed, "repeated foot rejected");

    // Unreachable: right target far below with no drop to help.
    planner = ScriptedPlanner{};
    planner.next.pelvis_drop = 0.0;
    planner.next.grounded.pop_back();
    planner.next.grounded.push_back({"right", {0.1, -0.5, 0.0}, {0.0, 1.0, 0.0}});
    auto r = request();
    r.probe_down = 1.0;
    require(!solve_terrain_contact(planner, graph, {}, r, ground), "unreachable foot fails closed");

    planner = ScriptedPlanner{};
    planner.next = TerrainContactPlan{};
    const auto airborne = solve_terrain_contact(planner, graph, {}, request(), ground);
    require(airborne && airborne.value().solved_locals.empty() &&
            !airborne.value().feet[0].grounded,
        "no grounded feet keeps the base pose");

    auto missing = request();
    missing.pelvis = JointId{99U};
    const int before = planner.calls;
    require_code(solve_terrain_contact(planner, graph, {}, missing, ground),
        ErrorCode::not_found, "missing pelvis refused");
    require(planner.calls == before, "planner not called on a bad request");
}

} // namespace

int main() {
    request_validates();
    feet_land_on_uneven_terrain();
    plans_are_checked();
    std::cout << "terrain contact tests passed\n";
    return EXIT_SUCCESS;
}
