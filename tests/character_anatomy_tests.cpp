#include <carto/character/anatomy.hpp>
#include <carto/character/gait.hpp>
#include <carto/character/rig_symmetry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <string>

namespace {

using namespace carto;
using namespace carto::character;

int failures = 0;

void check(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

constexpr std::array<BodyPlan, 5U> kPlans{BodyPlan::biped_human, BodyPlan::quadruped, BodyPlan::avian,
                                          BodyPlan::serpentine, BodyPlan::piscine};

std::map<kinematic::JointId, core::Vec3d> world(const kinematic::KinematicGraph& graph) {
    std::map<kinematic::JointId, core::Transform> transforms;
    const std::function<core::Transform(kinematic::JointId)> resolve = [&](kinematic::JointId id) {
        if (const auto found = transforms.find(id); found != transforms.end()) return found->second;
        const auto* node = graph.find(id);
        const auto composed = node->parent ? resolve(*node->parent).combine(node->rest) : node->rest;
        transforms.emplace(id, composed);
        return composed;
    };
    std::map<kinematic::JointId, core::Vec3d> positions;
    for (const auto& [id, node] : graph.nodes()) positions.emplace(id, resolve(id).translation);
    return positions;
}

BodyRig generate(BodyPlan plan, const BodyProportions& proportions = {}) {
    auto rig = generate_body_rig(anatomy_template(plan), proportions);
    if (!rig) {
        std::cerr << "generate failed for " << body_plan_name(plan) << ": " << rig.error().message << '\n';
        std::exit(EXIT_FAILURE);
    }
    return std::move(rig).value();
}

bool has_finding(const ConformanceReport& report, ConformanceIssue issue, const std::string& role) {
    return std::any_of(report.findings.begin(), report.findings.end(),
                       [&](const ConformanceFinding& f) { return f.issue == issue && f.role == role; });
}

kinematic::KinematicGraph rebuilt(const kinematic::KinematicGraph& graph,
                                  const std::function<void(kinematic::KinematicNode&)>& edit) {
    kinematic::KinematicGraph result;
    for (auto [id, node] : graph.nodes()) {
        edit(node);
        if (!result.insert_node(node)) std::exit(EXIT_FAILURE);
    }
    return result;
}

void kinds_and_templates() {
    check(body_plans_of(BodyKind::human).size() == 1U &&
              body_plans_of(BodyKind::human).front() == BodyPlan::biped_human,
          "the human kind offers the human biped plan");
    check(body_plans_of(BodyKind::animal).size() == 4U, "the animal kind offers four plans");
    for (const auto plan : kPlans) {
        const auto& anatomy = anatomy_template(plan);
        check(static_cast<bool>(anatomy.validate()), std::string("template validates: ") + std::string(body_plan_name(plan)));
        check(anatomy.plan == plan && anatomy.kind() == body_plan_kind(plan), "template reports its plan and kind");
        const auto plans = body_plans_of(anatomy.kind());
        check(std::find(plans.begin(), plans.end(), plan) != plans.end(), "each plan is offered by its own kind");
    }
}

void generated_rigs_conform_ground_and_mirror() {
    for (const auto plan : kPlans) {
        const std::string name(body_plan_name(plan));
        const auto& anatomy = anatomy_template(plan);
        const auto rig = generate(plan);
        check(static_cast<bool>(rig.graph.validate()), name + ": generated graph is a valid tree");
        check(rig.receipt.joint_count == rig.graph.nodes().size() && rig.receipt.plan == plan,
              name + ": receipt counts every joint");
        check(rig.receipt.graph_digest == rig.graph.canonical_digest().value(), name + ": receipt binds the digest");
        check(generate(plan).receipt.graph_digest == rig.receipt.graph_digest, name + ": generation is deterministic");

        const auto report = check_body_conformance(rig.graph, anatomy);
        check(report && report.value().conforms(), name + ": a generated rig conforms to its own plan");
        if (report && !report.value().conforms())
            for (const auto& f : report.value().findings)
                std::cerr << "  " << conformance_issue_name(f.issue) << ' ' << f.role << ": " << f.detail << '\n';
        check(report && report.value().matched_role_count == rig.roles.size(), name + ": every joint carries a role");

        const auto symmetry = analyze_rig_symmetry(rig.graph, rig.symmetry, SymmetryAxis::x, {});
        check(symmetry && symmetry.value().pair_count == rig.symmetry.size() && symmetry.value().divergent.empty(),
              name + ": left and right mirror exactly");
        check(rig.receipt.symmetry_pair_count == rig.symmetry.size(), name + ": receipt counts the pairs");

        const auto positions = world(rig.graph);
        bool contacts = false;
        double lowest = 1e9;
        for (const auto& limb : rig.limbs) {
            if (!limb.contact) continue;
            contacts = true;
            lowest = std::min(lowest, positions.at(*limb.contact).y);
        }
        if (contacts) {
            check(rig.receipt.ground_height && std::abs(*rig.receipt.ground_height) < 1e-12 && std::abs(lowest) < 1e-9,
                  name + ": lowest contact rests on the ground");
            check(positions.at(rig.roles.at("head")).y > 0.0, name + ": head stands above the ground");
        } else {
            check(!rig.receipt.ground_height, name + ": a body without contacts reports no ground height");
        }
        for (const auto& [role, id] : rig.roles) {
            const double x = positions.at(id).x;
            if (role.ends_with(".left")) check(x > 0.0, name + ": left role on +x: " + role);
            if (role.ends_with(".right")) check(x < 0.0, name + ": right role on -x: " + role);
        }
    }
}

void human_proportions() {
    const auto& anatomy = anatomy_template(BodyPlan::biped_human);
    const auto base = generate(BodyPlan::biped_human);
    const auto base_head = world(base.graph).at(base.roles.at("head")).y;
    check(base_head > 1.3 && base_head < 1.65, "a default person's head joint sits at adult height");
    check(base.roles.contains("finger.index.3.left") && base.roles.contains("jaw"), "default people have fingers and jaws");
    check(std::any_of(base.limbs.begin(), base.limbs.end(), [](const BodyLimbJoints& l) {
              return l.name == "arm.left" && l.joints.size() == 4U && !l.contact;
          }), "arms are four-joint chains without ground contact");

    BodyProportions tall;
    tall.size_m = 3.5;
    const auto giant = generate(BodyPlan::biped_human, tall);
    check(std::abs(world(giant.graph).at(giant.roles.at("head")).y - 2.0 * base_head) < 1e-9,
          "doubling the size doubles head height");

    BodyProportions long_legs;
    long_legs.hindlimb = 1.4;
    const auto stilts = generate(BodyPlan::biped_human, long_legs);
    const auto stilt_positions = world(stilts.graph);
    check(stilt_positions.at(stilts.roles.at("head")).y > base_head, "longer legs lift the head");
    check(std::abs(stilt_positions.at(stilts.roles.at("toe.left")).y) < 1e-9, "longer legs stay grounded");

    BodyProportions spine;
    spine.spine_segments = 5U;
    const auto five = generate(BodyPlan::biped_human, spine);
    check(five.roles.contains("spine.5") && !five.roles.contains("spine.6") &&
              five.graph.find(five.roles.at("chest"))->parent == five.roles.at("spine.5"),
          "the chest hangs off the last of the chosen spine segments");
    check(check_body_conformance(five.graph, anatomy).value().conforms(), "any allowed segment count conforms");
    spine.spine_segments = 7U;
    check(!generate_body_rig(anatomy, spine), "a spine count above the plan's bound is refused");

    BodyProportions bare;
    bare.optional_roles = false;
    const auto plain = generate(BodyPlan::biped_human, bare);
    check(!plain.roles.contains("finger.thumb.1.left") && !plain.roles.contains("eye.left") &&
              plain.roles.contains("hand.left"),
          "optional roles can be left out while required ones stay");
    check(check_body_conformance(plain.graph, anatomy).value().conforms(), "a rig without optional roles conforms");

    BodyProportions broken;
    broken.torso = 0.0;
    check(!generate_body_rig(anatomy, broken), "a zero torso scale is refused");
    broken = {};
    broken.size_m = -1.0;
    check(!generate_body_rig(anatomy, broken), "a negative size is refused");
}

void animal_bodies() {
    const auto horse = generate(BodyPlan::quadruped);
    std::size_t contacts = 0U;
    for (const auto& limb : horse.limbs) contacts += limb.contact ? 1U : 0U;
    check(horse.limbs.size() == 4U && contacts == 4U, "a quadruped has four grounded legs");
    check(horse.roles.contains("tail.6"), "a quadruped has a default tail");

    BodyProportions manx;
    manx.tail_segments = 0U;
    const auto tailless = generate(BodyPlan::quadruped, manx);
    check(!tailless.roles.contains("tail.1"), "a tail can be left off where the plan allows");
    check(check_body_conformance(tailless.graph, anatomy_template(BodyPlan::quadruped)).value().conforms(),
          "a tailless quadruped conforms");

    BodyProportions snake;
    snake.tail_segments = 0U;
    check(!generate_body_rig(anatomy_template(BodyPlan::serpentine), snake), "a snake's tail cannot drop below one segment");

    const auto bird = generate(BodyPlan::avian);
    check(std::count_if(bird.limbs.begin(), bird.limbs.end(),
                        [](const BodyLimbJoints& l) { return l.kind == LimbChainKind::wing; }) == 2,
          "a bird has two wings");
    const auto fish = generate(BodyPlan::piscine);
    check(fish.roles.contains("fin.caudal") && fish.roles.contains("fin.pectoral.right"), "a fish has its fins");
    check(fish.graph.find(fish.roles.at("fin.caudal"))->parent == fish.roles.at("tail.6"),
          "the caudal fin hangs off the tail tip");
}

void conformance_findings() {
    const auto& anatomy = anatomy_template(BodyPlan::biped_human);
    const auto rig = generate(BodyPlan::biped_human);
    const auto thigh = rig.roles.at("thigh.left");

    const auto untagged = rebuilt(rig.graph, [&](kinematic::KinematicNode& node) {
        if (node.id == thigh) node.semantic_type.clear();
    });
    auto report = check_body_conformance(untagged, anatomy).value();
    check(has_finding(report, ConformanceIssue::missing_role, "thigh.left"), "an untagged required role is missing");
    check(has_finding(report, ConformanceIssue::wrong_parent, "shin.left"),
          "a child of a missing role reports the parent it found");

    const auto duplicated = rebuilt(rig.graph, [&](kinematic::KinematicNode& node) {
        if (node.id == rig.roles.at("thigh.right")) node.semantic_type = anatomy_role_tag("thigh.left");
    });
    report = check_body_conformance(duplicated, anatomy).value();
    check(has_finding(report, ConformanceIssue::duplicate_role, "thigh.left") &&
              has_finding(report, ConformanceIssue::missing_role, "thigh.right"),
          "a repeated tag is reported and its rightful role goes missing");

    const auto foreign = rebuilt(rig.graph, [&](kinematic::KinematicNode& node) {
        if (node.id == rig.roles.at("jaw")) node.semantic_type = anatomy_role_tag("antenna.left");
    });
    check(has_finding(check_body_conformance(foreign, anatomy).value(), ConformanceIssue::unknown_role, "antenna.left"),
          "a role from no plan is reported");

    const auto swapped = rebuilt(rig.graph, [&](kinematic::KinematicNode& node) {
        if (node.id == rig.roles.at("eye.left")) node.semantic_type = anatomy_role_tag("eye.right");
        else if (node.id == rig.roles.at("eye.right")) node.semantic_type = anatomy_role_tag("eye.left");
    });
    report = check_body_conformance(swapped, anatomy).value();
    check(has_finding(report, ConformanceIssue::wrong_side, "eye.left") &&
              has_finding(report, ConformanceIssue::wrong_side, "eye.right"),
          "swapped side tags are caught by position");

    // A twist helper between the upper arm and forearm is allowed.
    kinematic::KinematicGraph twisted;
    const kinematic::JointId helper{10'000U};
    for (auto [id, node] : rig.graph.nodes()) {
        if (id == rig.roles.at("forearm.left")) node.parent = helper;
        if (!twisted.insert_node(node)) std::exit(EXIT_FAILURE);
    }
    kinematic::KinematicNode twist;
    twist.id = helper;
    twist.parent = rig.roles.at("upper_arm.left");
    twist.semantic_type = "twist.upper_arm.left";
    check(static_cast<bool>(twisted.insert_node(twist)), "insert twist helper");
    report = check_body_conformance(twisted, anatomy).value();
    check(report.conforms() && report.tagged_joint_count == rig.roles.size(), "untagged helper joints are allowed");

    check(!check_body_conformance(rig.graph, anatomy_template(BodyPlan::quadruped)).value().conforms(),
          "a person does not conform to the quadruped plan");
}

void gaits() {
    for (const auto plan : kPlans) {
        for (const auto& gait : builtin_gaits(plan))
            check(static_cast<bool>(gait.validate(anatomy_template(plan))),
                  std::string(body_plan_name(plan)) + " gait validates: " + gait.name);
        for (const auto& pattern : builtin_undulations(plan))
            check(static_cast<bool>(pattern.validate()), "undulation validates: " + pattern.name);
    }
    const auto& horse = anatomy_template(BodyPlan::quadruped);
    const auto stance_range = [&](const GaitPattern& gait, const AnatomyTemplate& anatomy) {
        std::size_t lowest = 99U, highest = 0U;
        for (int i = 0; i < 400; ++i) {
            const auto sample = evaluate_gait(gait, anatomy, i / 400.0).value();
            lowest = std::min(lowest, sample.stance_count);
            highest = std::max(highest, sample.stance_count);
        }
        return std::pair{lowest, highest};
    };
    check(stance_range(*find_gait(BodyPlan::quadruped, "walk"), horse) == std::pair<std::size_t, std::size_t>{3U, 3U},
          "a lateral-sequence walk always keeps three feet down");
    check(stance_range(*find_gait(BodyPlan::quadruped, "gallop"), horse).first == 0U,
          "a gallop has a suspension phase");
    const auto& human = anatomy_template(BodyPlan::biped_human);
    check(stance_range(*find_gait(BodyPlan::biped_human, "walk"), human) == std::pair<std::size_t, std::size_t>{1U, 2U},
          "walking alternates single and double support, never flight");
    check(stance_range(*find_gait(BodyPlan::biped_human, "run"), human).first == 0U, "running has a flight phase");

    const auto& trot = *find_gait(BodyPlan::quadruped, "trot");
    bool diagonal = true;
    for (int i = 0; i < 400; ++i) {
        const auto sample = evaluate_gait(trot, horse, i / 400.0).value();
        std::map<std::string, bool> stance;
        for (const auto& limb : sample.limbs) stance[limb.limb] = limb.stance;
        diagonal = diagonal && stance["hind.left"] == stance["fore.right"] && stance["hind.right"] == stance["fore.left"] &&
            stance["hind.left"] != stance["hind.right"];
    }
    check(diagonal, "a trot moves diagonal pairs together");

    // Feet move continuously: planted ones stay on the ground and nothing jumps.
    const auto& walk = *find_gait(BodyPlan::quadruped, "walk");
    double largest_step = 0.0;
    bool planted = true;
    auto previous = evaluate_gait(walk, horse, 0.0).value();
    for (int i = 1; i <= 2'000; ++i) {
        const auto sample = evaluate_gait(walk, horse, i / 2'000.0).value();
        for (std::size_t l = 0U; l < sample.limbs.size(); ++l) {
            const auto& a = previous.limbs[l].foot_offset;
            const auto& b = sample.limbs[l].foot_offset;
            largest_step = std::max(largest_step, std::hypot(b.y - a.y, b.z - a.z));
            if (sample.limbs[l].stance) planted = planted && b.y == 0.0;
        }
        previous = sample;
    }
    check(planted, "planted feet stay on the ground");
    check(largest_step < 0.01, "feet never jump between samples");
    const auto start = evaluate_gait(walk, horse, 0.0).value();
    const auto end = evaluate_gait(walk, horse, 1.0).value();
    check(start.limbs.front().foot_offset.z == end.limbs.front().foot_offset.z && start.phase == end.phase,
          "a gait cycle closes on itself");

    const auto foal = gait_frequency_hz(0.8, 1.0, 0.25);
    check(foal && std::abs(foal.value() - 1.6) < 1e-12, "a body a quarter the size strides twice as often");
    check(!gait_frequency_hz(0.8, 1.0, 0.0), "a zero size has no gait frequency");

    auto bad = walk;
    bad.limbs.pop_back();
    check(!bad.validate(horse), "a gait that leaves a leg undriven is refused");
    bad = walk;
    bad.duty_factor = 1.0;
    check(!bad.validate(horse), "a duty factor of one is refused");
    check(!walk.validate(human), "a quadruped gait does not drive a person");
    check(builtin_gaits(BodyPlan::serpentine).empty() && builtin_undulations(BodyPlan::quadruped).empty(),
          "limbless bodies undulate and legged bodies walk");

    const auto& cruise = *find_undulation(BodyPlan::piscine, "cruise");
    double head_peak = 0.0, tail_peak = 0.0;
    for (int i = 0; i < 200; ++i) {
        const auto bends = evaluate_undulation(cruise, 12U, i / 200.0).value();
        head_peak = std::max(head_peak, std::abs(bends.front()));
        tail_peak = std::max(tail_peak, std::abs(bends.back()));
        for (const double bend : bends) check(std::abs(bend) <= cruise.tail_amplitude_rad + 1e-12, "bends stay in amplitude");
    }
    check(head_peak <= cruise.head_amplitude_rad + 1e-12 && tail_peak > 0.9 * cruise.tail_amplitude_rad,
          "a cruising fish swims with its tail, not its head");
    // The wave travels tailward: a crest near the head reaches the tail later.
    const auto& slither = *find_undulation(BodyPlan::serpentine, "slither");
    const auto now = evaluate_undulation(slither, 64U, 0.0).value();
    const auto later = evaluate_undulation(slither, 64U, 0.05).value();
    // Follow the zero crossing near a third of the body (waves = 1.5).
    const auto crossing = [](const std::vector<double>& b) {
        for (std::size_t i = 15U; i < 40U; ++i)
            if ((b[i - 1U] < 0.0) != (b[i] < 0.0)) return i;
        return std::size_t{0U};
    };
    check(crossing(now) != 0U && crossing(later) > crossing(now), "the body wave travels from head to tail");
    check(!evaluate_undulation(slither, 0U, 0.0), "an undulation needs segments");
}

} // namespace

int main() {
    kinds_and_templates();
    generated_rigs_conform_ground_and_mirror();
    human_proportions();
    animal_bodies();
    conformance_findings();
    gaits();
    if (failures != 0) {
        std::cerr << failures << " anatomy check(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "anatomy: human and animal body plans, rigs, conformance and gaits passed\n";
    return EXIT_SUCCESS;
}
