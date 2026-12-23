#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/character/definition.hpp>
#include <carto/core/result.hpp>
#include <carto/kinematic/graph.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace carto::character {

// Human and animal bodies are first-class authoring kinds. A body kind picks
// a body plan; a plan's anatomy template names every skeletal role the body
// has ("pelvis", "shin.hind.left", "wing.fore.right", "tail.3"), how roles
// parent, which side they sit on, which are required, the limb chains IK and
// gaits drive, and the contacts that meet the ground. Templates are pure data:
// generating a rig from one is deterministic, and checking an existing rig
// against one reads role tags, never guesses from names or shapes.
//
// Coordinates follow the default CoordinatePolicy: right-handed, +Y up, +Z
// forward, so the body's left side is +X and its symmetry plane is x = 0.

enum class BodyKind : std::uint8_t {
    human,
    animal,
};

enum class BodyPlan : std::uint8_t {
    biped_human,   // people
    quadruped,     // four-legged mammals and reptiles: horses, dogs, lizards
    avian,         // birds: two legs, two wings, a short tail
    serpentine,    // limbless long bodies: snakes, eels, worms
    piscine,       // fish: spine, tail and fins, no legs
};

[[nodiscard]] std::string_view body_kind_name(BodyKind kind) noexcept;
[[nodiscard]] std::string_view body_plan_name(BodyPlan plan) noexcept;
[[nodiscard]] BodyKind body_plan_kind(BodyPlan plan) noexcept;
[[nodiscard]] std::span<const BodyPlan> body_plans_of(BodyKind kind) noexcept;

enum class BodySide : std::uint8_t { center, left, right };

// Which proportion scale a role's offset follows.
enum class BodyRegion : std::uint8_t {
    core,      // root and pelvis
    torso,     // spine, chest, clavicles, scapulae
    neck,
    head,      // head, jaw, eyes, beak
    forelimb,  // arms, front legs
    hindlimb,  // legs, hind legs
    wing,
    tail,
    digit,     // fingers and toes
    fin,
};

[[nodiscard]] std::string_view body_region_name(BodyRegion region) noexcept;

// One named skeletal role. The offset is the rest translation from the
// parent role, in units of the template's reference size, before proportions.
struct AnatomyRole {
    std::string name;
    std::string parent;  // empty only for the root; may name "<chain>.end"
    core::Vec3d offset{};
    kinematic::JointKind joint = kinematic::JointKind::ball;
    BodyRegion region = BodyRegion::torso;
    BodySide side = BodySide::center;
    bool required = true;
};

// A run of identical segments (spine, neck, tail) whose count the author
// chooses within bounds. Segments are named "<name>.1" .. "<name>.N" and
// share the total offset equally; "<name>.end" resolves to the last one.
struct AnatomySegmentChain {
    std::string name;
    std::string parent;
    core::Vec3d total_offset{};
    std::uint32_t default_count = 1U;
    std::uint32_t min_count = 1U;
    std::uint32_t max_count = 1U;
    kinematic::JointKind joint = kinematic::JointKind::ball;
    BodyRegion region = BodyRegion::torso;
    bool required = true;
};

enum class LimbChainKind : std::uint8_t { arm, leg, wing, fin };

// An ordered limb chain from its base to its end effector. The gait and IK
// layers drive limbs by name; contact names the role that meets the ground
// (empty for limbs that never do).
struct AnatomyLimb {
    std::string name;  // "leg.left", "hind.right", "wing.left"
    LimbChainKind kind = LimbChainKind::leg;
    BodySide side = BodySide::center;
    std::vector<std::string> roles;
    std::string contact;
};

struct AnatomyTemplate {
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::size_t kMaxRoles = 512U;
    static constexpr std::size_t kMaxSegmentsPerChain = 64U;

    BodyPlan plan = BodyPlan::biped_human;
    // Default reference size in meters: standing height for people and
    // birds, shoulder height for quadrupeds, body length for snakes and fish.
    double reference_size_m = 1.0;
    std::vector<AnatomySegmentChain> segment_chains;
    // Roles in parent-before-child order; a role may follow the chain it
    // attaches to.
    std::vector<AnatomyRole> roles;
    std::vector<AnatomyLimb> limbs;

    [[nodiscard]] BodyKind kind() const noexcept { return body_plan_kind(plan); }
    [[nodiscard]] core::Result<void> validate() const;
};

// The built-in template for each plan. Values are anatomical averages; the
// author shapes a specific body through BodyProportions.
[[nodiscard]] const AnatomyTemplate& anatomy_template(BodyPlan plan);

// Shape of one body. Scale factors multiply the template's offsets per
// region; a zero size keeps the template's reference size.
struct BodyProportions {
    double size_m = 0.0;
    double torso = 1.0;
    double neck = 1.0;
    double head = 1.0;
    double forelimb = 1.0;
    double hindlimb = 1.0;
    double wing = 1.0;
    double tail = 1.0;
    double digit = 1.0;
    double fin = 1.0;
    // Segment counts; unset keeps the template default. A tail may be zero
    // where the plan allows it.
    std::optional<std::uint32_t> spine_segments;
    std::optional<std::uint32_t> neck_segments;
    std::optional<std::uint32_t> tail_segments;
    // Optional roles (fingers, toes, eyes, jaw) are generated when true.
    bool optional_roles = true;

    [[nodiscard]] core::Result<void> validate() const;
};

// Role tags on generated joints: KinematicNode::semantic_type is this prefix
// followed by the role name, so any rig can carry roles and be checked.
inline constexpr std::string_view kAnatomyRolePrefix = "anatomy.";

[[nodiscard]] std::string anatomy_role_tag(std::string_view role);
[[nodiscard]] std::optional<std::string_view> anatomy_role_of(
    const kinematic::KinematicNode& node) noexcept;

struct BodyLimbJoints {
    std::string name;
    LimbChainKind kind = LimbChainKind::leg;
    BodySide side = BodySide::center;
    std::vector<kinematic::JointId> joints;
    std::optional<kinematic::JointId> contact;
};

struct BodyRigReceipt {
    BodyPlan plan = BodyPlan::biped_human;
    double size_m = 0.0;
    std::size_t joint_count = 0U;
    std::size_t symmetry_pair_count = 0U;
    // Lowest ground-contact height after grounding: zero for bodies that
    // stand, absent for bodies without ground contacts.
    std::optional<double> ground_height;
    assets::Sha256Digest graph_digest;
};

struct BodyRig {
    kinematic::KinematicGraph graph;
    std::map<std::string, kinematic::JointId> roles;
    std::vector<SymmetryPair> symmetry;  // sorted by left joint
    std::vector<BodyLimbJoints> limbs;
    // RigDefinition semantic tags: one per region present, plus limb names.
    std::vector<std::string> semantic_tags;
    BodyRigReceipt receipt;
};

// Generates a rest skeleton from a template and proportions. Joint ids are
// issued in order from 1, so the same inputs always give the same graph and
// digest. Bodies with ground contacts are lifted or lowered so their lowest
// contact rests on y = 0. Refuses invalid proportions and out-of-range
// segment counts without producing a graph.
[[nodiscard]] core::Result<BodyRig> generate_body_rig(
    const AnatomyTemplate& anatomy,
    const BodyProportions& proportions = {});

enum class ConformanceIssue : std::uint8_t {
    missing_role,       // a required role has no tagged joint
    duplicate_role,     // two joints carry the same role tag
    unknown_role,       // a tag names no role of this plan
    wrong_parent,       // nearest tagged ancestor is not the expected parent
    wrong_side,         // a left/right role sits on the other side of x = 0
};

[[nodiscard]] std::string_view conformance_issue_name(ConformanceIssue issue) noexcept;

struct ConformanceFinding {
    ConformanceIssue issue = ConformanceIssue::missing_role;
    std::string role;
    std::optional<kinematic::JointId> joint;
    std::string detail;
};

struct ConformanceReport {
    BodyPlan plan = BodyPlan::biped_human;
    std::size_t tagged_joint_count = 0U;
    std::size_t matched_role_count = 0U;
    std::vector<ConformanceFinding> findings;
    [[nodiscard]] bool conforms() const noexcept { return findings.empty(); }
};

// Checks a rig's role tags against a plan. Untagged joints (twist, helper and
// prop joints) are allowed anywhere; a tagged role's nearest tagged ancestor
// must be its template parent. Segment chains match any count in range.
[[nodiscard]] core::Result<ConformanceReport> check_body_conformance(
    const kinematic::KinematicGraph& graph,
    const AnatomyTemplate& anatomy);

} // namespace carto::character
