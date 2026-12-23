#include <carto/character/anatomy.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <set>
#include <utility>

namespace carto::character {
namespace {

using kinematic::JointId;
using kinematic::JointKind;
using kinematic::KinematicGraph;
using kinematic::KinematicNode;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

bool safe_name(std::string_view value) {
    if (value.empty() || value.size() > KinematicGraph::kMaxSemanticBytes - kAnatomyRolePrefix.size())
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
        return (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || byte == '.' || byte == '_';
    });
}

bool finite(const core::Vec3d& value) { return value.finite(); }

std::string segment_name(std::string_view chain, std::uint32_t index) {
    return std::string(chain) + '.' + std::to_string(index);
}

// Splits "<chain>.<n>" into its chain and index when the chain is known.
std::optional<std::pair<const AnatomySegmentChain*, std::uint32_t>> segment_of(
    const AnatomyTemplate& anatomy, std::string_view role) {
    const auto dot = role.rfind('.');
    if (dot == std::string_view::npos || dot + 1U >= role.size()) return std::nullopt;
    const auto digits = role.substr(dot + 1U);
    if (!std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }) ||
        digits.size() > 3U || digits.front() == '0') return std::nullopt;
    const auto index = static_cast<std::uint32_t>(std::stoul(std::string(digits)));
    for (const auto& chain : anatomy.segment_chains) {
        if (chain.name == role.substr(0U, dot)) return std::pair{&chain, index};
    }
    return std::nullopt;
}

const AnatomySegmentChain* chain_end_of(const AnatomyTemplate& anatomy, std::string_view parent) {
    constexpr std::string_view suffix = ".end";
    if (parent.size() <= suffix.size() || !parent.ends_with(suffix)) return nullptr;
    const auto name = parent.substr(0U, parent.size() - suffix.size());
    for (const auto& chain : anatomy.segment_chains)
        if (chain.name == name) return &chain;
    return nullptr;
}

double region_scale(const BodyProportions& p, BodyRegion region) {
    switch (region) {
    case BodyRegion::core: return 1.0;
    case BodyRegion::torso: return p.torso;
    case BodyRegion::neck: return p.neck;
    case BodyRegion::head: return p.head;
    case BodyRegion::forelimb: return p.forelimb;
    case BodyRegion::hindlimb: return p.hindlimb;
    case BodyRegion::wing: return p.wing;
    case BodyRegion::tail: return p.tail;
    case BodyRegion::digit: return p.digit;
    case BodyRegion::fin: return p.fin;
    }
    return 1.0;
}

std::uint32_t chain_count(const AnatomySegmentChain& chain, const BodyProportions& p) {
    std::optional<std::uint32_t> requested;
    if (chain.name == "spine") requested = p.spine_segments;
    else if (chain.name == "neck") requested = p.neck_segments;
    else if (chain.name == "tail") requested = p.tail_segments;
    return requested.value_or(chain.default_count);
}

// World positions of every joint, composed from rest transforms.
std::map<JointId, core::Vec3d> world_positions(const KinematicGraph& graph) {
    std::map<JointId, core::Transform> world;
    const std::function<const core::Transform&(JointId)> resolve = [&](JointId id) -> const core::Transform& {
        if (const auto found = world.find(id); found != world.end()) return found->second;
        const KinematicNode* node = graph.find(id);
        const core::Transform local = node->rest;
        const core::Transform composed = node->parent ? resolve(*node->parent).combine(local) : local;
        return world.emplace(id, composed).first->second;
    };
    std::map<JointId, core::Vec3d> positions;
    for (const auto& [id, node] : graph.nodes()) positions.emplace(id, resolve(id).translation);
    return positions;
}

// ---------------------------------------------------------------------------
// Built-in templates. Offsets are in units of the reference size.

class Builder {
public:
    Builder(BodyPlan plan, double reference_size_m) {
        anatomy_.plan = plan;
        anatomy_.reference_size_m = reference_size_m;
    }

    Builder& center(std::string name, std::string parent, core::Vec3d offset, JointKind joint,
                    BodyRegion region, bool required = true) {
        anatomy_.roles.push_back({std::move(name), std::move(parent), offset, joint, region,
                                  BodySide::center, required});
        return *this;
    }

    // Adds "<base>.left" at offset and "<base>.right" mirrored across x = 0.
    // A sided parent names its base and gets the same side suffix.
    Builder& pair(const std::string& base, const std::string& parent, bool parent_sided,
                  core::Vec3d offset, JointKind joint, BodyRegion region, bool required = true) {
        for (const auto side : {BodySide::left, BodySide::right}) {
            const std::string suffix = side == BodySide::left ? ".left" : ".right";
            const core::Vec3d sided{side == BodySide::left ? offset.x : -offset.x, offset.y, offset.z};
            anatomy_.roles.push_back({base + suffix, parent_sided ? parent + suffix : parent, sided,
                                      joint, region, side, required});
        }
        return *this;
    }

    Builder& chain(std::string name, std::string parent, core::Vec3d total, std::uint32_t count,
                   std::uint32_t min_count, std::uint32_t max_count, JointKind joint,
                   BodyRegion region) {
        anatomy_.segment_chains.push_back({std::move(name), std::move(parent), total, count,
                                           min_count, max_count, joint, region, min_count > 0U});
        return *this;
    }

    Builder& limbs(const std::string& name, LimbChainKind kind, std::vector<std::string> bases,
                   const std::string& contact) {
        for (const auto side : {BodySide::left, BodySide::right}) {
            const std::string suffix = side == BodySide::left ? ".left" : ".right";
            AnatomyLimb limb{name + suffix, kind, side, {}, contact.empty() ? "" : contact + suffix};
            for (const auto& base : bases) limb.roles.push_back(base + suffix);
            anatomy_.limbs.push_back(std::move(limb));
        }
        return *this;
    }

    AnatomyTemplate build() { return std::move(anatomy_); }

private:
    AnatomyTemplate anatomy_;
};

constexpr auto fixed = JointKind::fixed;
constexpr auto hinge = JointKind::hinge;
constexpr auto ball = JointKind::ball;
constexpr bool kOptional = false;

AnatomyTemplate make_biped_human() {
    Builder b(BodyPlan::biped_human, 1.75);
    b.center("root", "", {0, 0, 0}, fixed, BodyRegion::core)
        .center("pelvis", "root", {0, 0.53, 0}, ball, BodyRegion::core)
        .chain("spine", "pelvis", {0, 0.17, 0}, 3U, 1U, 6U, ball, BodyRegion::torso)
        .center("chest", "spine.end", {0, 0.06, 0}, ball, BodyRegion::torso)
        .chain("neck", "chest", {0, 0.07, 0.01}, 2U, 1U, 4U, ball, BodyRegion::neck)
        .center("head", "neck.end", {0, 0.03, 0}, ball, BodyRegion::head)
        .center("jaw", "head", {0, -0.02, 0.03}, hinge, BodyRegion::head, kOptional)
        .pair("eye", "head", false, {0.032, 0.045, 0.07}, fixed, BodyRegion::head, kOptional)
        .pair("clavicle", "chest", false, {0.02, 0.07, 0}, ball, BodyRegion::torso)
        .pair("upper_arm", "clavicle", true, {0.17, -0.01, 0}, ball, BodyRegion::forelimb)
        .pair("forearm", "upper_arm", true, {0.186, 0, 0}, hinge, BodyRegion::forelimb)
        .pair("hand", "forearm", true, {0.146, 0, 0}, ball, BodyRegion::forelimb)
        .pair("finger.thumb.1", "hand", true, {0.02, -0.01, 0.03}, ball, BodyRegion::digit, kOptional)
        .pair("finger.thumb.2", "finger.thumb.1", true, {0.025, 0, 0.015}, hinge, BodyRegion::digit, kOptional)
        .pair("finger.thumb.3", "finger.thumb.2", true, {0.02, 0, 0.01}, hinge, BodyRegion::digit, kOptional);
    const std::array<std::pair<const char*, double>, 4U> fingers{{
        {"index", 0.02}, {"middle", 0.007}, {"ring", -0.006}, {"pinky", -0.018}}};
    for (const auto& [finger, z] : fingers) {
        const std::string base = std::string("finger.") + finger;
        b.pair(base + ".1", "hand", true, {0.05, 0, z}, ball, BodyRegion::digit, kOptional)
            .pair(base + ".2", base + ".1", true, {0.025, 0, 0}, hinge, BodyRegion::digit, kOptional)
            .pair(base + ".3", base + ".2", true, {0.018, 0, 0}, hinge, BodyRegion::digit, kOptional);
    }
    b.pair("thigh", "pelvis", false, {0.09, -0.02, 0}, ball, BodyRegion::hindlimb)
        .pair("shin", "thigh", true, {0, -0.245, 0}, hinge, BodyRegion::hindlimb)
        .pair("foot", "shin", true, {0, -0.246, 0}, ball, BodyRegion::hindlimb)
        .pair("toe", "foot", true, {0, -0.019, 0.11}, hinge, BodyRegion::hindlimb)
        .limbs("arm", LimbChainKind::arm, {"clavicle", "upper_arm", "forearm", "hand"}, "")
        .limbs("leg", LimbChainKind::leg, {"thigh", "shin", "foot", "toe"}, "toe");
    return b.build();
}

AnatomyTemplate make_quadruped() {
    Builder b(BodyPlan::quadruped, 1.0);
    b.center("root", "", {0, 0, 0}, fixed, BodyRegion::core)
        .center("pelvis", "root", {0, 0.95, -0.4}, ball, BodyRegion::core)
        .chain("spine", "pelvis", {0, 0.03, 0.8}, 4U, 2U, 12U, ball, BodyRegion::torso)
        .center("chest", "spine.end", {0, 0.02, 0.05}, ball, BodyRegion::torso)
        .chain("neck", "chest", {0, 0.25, 0.2}, 3U, 1U, 8U, ball, BodyRegion::neck)
        .center("head", "neck.end", {0, 0.02, 0.05}, ball, BodyRegion::head)
        .center("jaw", "head", {0, -0.06, 0.12}, hinge, BodyRegion::head, kOptional)
        .pair("eye", "head", false, {0.05, 0.04, 0.1}, fixed, BodyRegion::head, kOptional)
        .pair("ear", "head", false, {0.04, 0.08, 0}, ball, BodyRegion::head, kOptional)
        .chain("tail", "pelvis", {0, -0.15, -0.55}, 6U, 0U, 24U, ball, BodyRegion::tail)
        .pair("scapula", "chest", false, {0.12, -0.02, 0}, ball, BodyRegion::torso)
        .pair("upper_arm", "scapula", true, {0, -0.22, 0.04}, ball, BodyRegion::forelimb)
        .pair("forearm", "upper_arm", true, {0, -0.3, -0.04}, hinge, BodyRegion::forelimb)
        .pair("cannon.fore", "forearm", true, {0, -0.28, 0}, hinge, BodyRegion::forelimb)
        .pair("foot.fore", "cannon.fore", true, {0, -0.18, 0.02}, hinge, BodyRegion::forelimb)
        .pair("toe.fore", "foot.fore", true, {0, 0, 0.04}, hinge, BodyRegion::digit, kOptional)
        .pair("thigh", "pelvis", false, {0.1, -0.05, 0}, ball, BodyRegion::hindlimb)
        .pair("shin", "thigh", true, {0, -0.3, 0.08}, hinge, BodyRegion::hindlimb)
        .pair("cannon.hind", "shin", true, {0, -0.32, -0.12}, hinge, BodyRegion::hindlimb)
        .pair("foot.hind", "cannon.hind", true, {0, -0.28, 0.02}, hinge, BodyRegion::hindlimb)
        .pair("toe.hind", "foot.hind", true, {0, 0, 0.04}, hinge, BodyRegion::digit, kOptional)
        .limbs("fore", LimbChainKind::leg, {"scapula", "upper_arm", "forearm", "cannon.fore", "foot.fore"},
               "foot.fore")
        .limbs("hind", LimbChainKind::leg, {"thigh", "shin", "cannon.hind", "foot.hind"}, "foot.hind");
    return b.build();
}

AnatomyTemplate make_avian() {
    Builder b(BodyPlan::avian, 0.3);
    b.center("root", "", {0, 0, 0}, fixed, BodyRegion::core)
        .center("pelvis", "root", {0, 0.55, 0}, ball, BodyRegion::core)
        .chain("spine", "pelvis", {0, 0.12, 0.15}, 2U, 1U, 4U, ball, BodyRegion::torso)
        .center("chest", "spine.end", {0, 0, 0.04}, ball, BodyRegion::torso)
        .chain("neck", "chest", {0, 0.25, 0.08}, 6U, 2U, 16U, ball, BodyRegion::neck)
        .center("head", "neck.end", {0, 0.02, 0.02}, ball, BodyRegion::head)
        .center("beak", "head", {0, -0.01, 0.08}, hinge, BodyRegion::head, kOptional)
        .pair("eye", "head", false, {0.03, 0.01, 0.03}, fixed, BodyRegion::head, kOptional)
        .chain("tail", "pelvis", {0, 0.02, -0.18}, 2U, 1U, 4U, ball, BodyRegion::tail)
        .pair("wing.upper", "chest", false, {0.08, 0.04, 0}, ball, BodyRegion::wing)
        .pair("wing.fore", "wing.upper", true, {0.22, 0, 0}, hinge, BodyRegion::wing)
        .pair("wing.hand", "wing.fore", true, {0.2, 0, 0}, hinge, BodyRegion::wing)
        .pair("wing.tip", "wing.hand", true, {0.22, 0, 0}, fixed, BodyRegion::wing)
        .pair("thigh", "pelvis", false, {0.07, -0.05, 0}, ball, BodyRegion::hindlimb)
        .pair("shin", "thigh", true, {0, -0.22, 0.06}, hinge, BodyRegion::hindlimb)
        .pair("tarsus", "shin", true, {0, -0.22, -0.04}, hinge, BodyRegion::hindlimb)
        .pair("foot", "tarsus", true, {0, -0.06, 0.03}, ball, BodyRegion::hindlimb)
        .pair("toe", "foot", true, {0, 0, 0.06}, hinge, BodyRegion::digit, kOptional)
        .limbs("wing", LimbChainKind::wing, {"wing.upper", "wing.fore", "wing.hand", "wing.tip"}, "")
        .limbs("leg", LimbChainKind::leg, {"thigh", "shin", "tarsus", "foot"}, "foot");
    return b.build();
}

AnatomyTemplate make_serpentine() {
    Builder b(BodyPlan::serpentine, 1.5);
    b.center("root", "", {0, 0, 0}, fixed, BodyRegion::core)
        .center("pelvis", "root", {0, 0.02, -0.35}, ball, BodyRegion::core)
        .chain("spine", "pelvis", {0, 0, 0.8}, 24U, 4U, 64U, ball, BodyRegion::torso)
        .center("head", "spine.end", {0, 0, 0.03}, ball, BodyRegion::head)
        .center("jaw", "head", {0, -0.005, 0.03}, hinge, BodyRegion::head, kOptional)
        .pair("eye", "head", false, {0.012, 0.008, 0.02}, fixed, BodyRegion::head, kOptional)
        .chain("tail", "pelvis", {0, 0, -0.15}, 8U, 1U, 32U, ball, BodyRegion::tail);
    return b.build();
}

AnatomyTemplate make_piscine() {
    Builder b(BodyPlan::piscine, 0.5);
    b.center("root", "", {0, 0, 0}, fixed, BodyRegion::core)
        .center("pelvis", "root", {0, 0, -0.15}, ball, BodyRegion::core)
        .chain("spine", "pelvis", {0, 0, 0.3}, 6U, 2U, 24U, ball, BodyRegion::torso)
        .center("head", "spine.end", {0, 0, 0.08}, ball, BodyRegion::head)
        .center("jaw", "head", {0, -0.02, 0.08}, hinge, BodyRegion::head, kOptional)
        .pair("eye", "head", false, {0.03, 0.02, 0.05}, fixed, BodyRegion::head, kOptional)
        .chain("tail", "pelvis", {0, 0, -0.25}, 6U, 1U, 24U, ball, BodyRegion::tail)
        .center("fin.caudal", "tail.end", {0, 0, -0.06}, ball, BodyRegion::fin)
        .center("fin.dorsal", "spine.1", {0, 0.12, 0.05}, ball, BodyRegion::fin)
        .center("fin.anal", "pelvis", {0, -0.08, -0.05}, ball, BodyRegion::fin, kOptional)
        .pair("fin.pectoral", "spine.end", false, {0.05, -0.03, -0.02}, ball, BodyRegion::fin)
        .pair("fin.pelvic", "pelvis", false, {0.03, -0.06, 0.03}, ball, BodyRegion::fin, kOptional)
        .limbs("fin.pectoral", LimbChainKind::fin, {"fin.pectoral"}, "");
    return b.build();
}

} // namespace

// ---------------------------------------------------------------------------

std::string_view body_kind_name(BodyKind kind) noexcept {
    switch (kind) {
    case BodyKind::human: return "human";
    case BodyKind::animal: return "animal";
    }
    return "unknown";
}

std::string_view body_plan_name(BodyPlan plan) noexcept {
    switch (plan) {
    case BodyPlan::biped_human: return "biped_human";
    case BodyPlan::quadruped: return "quadruped";
    case BodyPlan::avian: return "avian";
    case BodyPlan::serpentine: return "serpentine";
    case BodyPlan::piscine: return "piscine";
    }
    return "unknown";
}

BodyKind body_plan_kind(BodyPlan plan) noexcept {
    return plan == BodyPlan::biped_human ? BodyKind::human : BodyKind::animal;
}

std::span<const BodyPlan> body_plans_of(BodyKind kind) noexcept {
    static constexpr std::array<BodyPlan, 1U> human{BodyPlan::biped_human};
    static constexpr std::array<BodyPlan, 4U> animal{
        BodyPlan::quadruped, BodyPlan::avian, BodyPlan::serpentine, BodyPlan::piscine};
    if (kind == BodyKind::human) return human;
    return animal;
}

std::string_view body_region_name(BodyRegion region) noexcept {
    switch (region) {
    case BodyRegion::core: return "core";
    case BodyRegion::torso: return "torso";
    case BodyRegion::neck: return "neck";
    case BodyRegion::head: return "head";
    case BodyRegion::forelimb: return "forelimb";
    case BodyRegion::hindlimb: return "hindlimb";
    case BodyRegion::wing: return "wing";
    case BodyRegion::tail: return "tail";
    case BodyRegion::digit: return "digit";
    case BodyRegion::fin: return "fin";
    }
    return "unknown";
}

std::string_view conformance_issue_name(ConformanceIssue issue) noexcept {
    switch (issue) {
    case ConformanceIssue::missing_role: return "missing_role";
    case ConformanceIssue::duplicate_role: return "duplicate_role";
    case ConformanceIssue::unknown_role: return "unknown_role";
    case ConformanceIssue::wrong_parent: return "wrong_parent";
    case ConformanceIssue::wrong_side: return "wrong_side";
    }
    return "unknown";
}

std::string anatomy_role_tag(std::string_view role) {
    return std::string(kAnatomyRolePrefix) + std::string(role);
}

std::optional<std::string_view> anatomy_role_of(const KinematicNode& node) noexcept {
    const std::string_view tag = node.semantic_type;
    if (!tag.starts_with(kAnatomyRolePrefix) || tag.size() == kAnatomyRolePrefix.size()) return std::nullopt;
    return tag.substr(kAnatomyRolePrefix.size());
}

core::Result<void> AnatomyTemplate::validate() const {
    using Result = core::Result<void>;
    if (!std::isfinite(reference_size_m) || reference_size_m <= 0.0)
        return Result::failure(invalid("anatomy reference size must be positive and finite"));
    std::size_t possible_roles = roles.size();
    std::set<std::string> names;
    for (const auto& chain : segment_chains) {
        if (!safe_name(chain.name) || !finite(chain.total_offset) || chain.max_count == 0U ||
            chain.max_count > kMaxSegmentsPerChain || chain.min_count > chain.max_count ||
            chain.default_count < chain.min_count || chain.default_count > chain.max_count ||
            chain.required != (chain.min_count > 0U)) {
            return Result::failure(invalid("anatomy segment chain '" + chain.name + "' is invalid"));
        }
        for (std::uint32_t k = 1U; k <= chain.max_count; ++k)
            if (!names.insert(segment_name(chain.name, k)).second)
                return Result::failure(invalid("anatomy role name repeats: " + segment_name(chain.name, k)));
        possible_roles += chain.max_count;
    }
    if (possible_roles > kMaxRoles) return Result::failure(invalid("anatomy template exceeds its role bound"));
    std::size_t roots = 0U;
    std::map<std::string, const AnatomyRole*> by_name;
    for (const auto& role : roles) {
        if (!safe_name(role.name) || !finite(role.offset))
            return Result::failure(invalid("anatomy role '" + role.name + "' is invalid"));
        if (!names.insert(role.name).second)
            return Result::failure(invalid("anatomy role name repeats: " + role.name));
        by_name.emplace(role.name, &role);
        if (role.parent.empty()) ++roots;
    }
    if (roots != 1U || roles.empty() || !roles.front().parent.empty())
        return Result::failure(invalid("anatomy template needs exactly one root, listed first"));
    // Every parent resolves; a required role or chain never hangs off an
    // optional role or a chain that may be absent.
    const auto parent_status = [&](std::string_view parent) -> std::optional<bool> {
        if (const auto found = by_name.find(std::string(parent)); found != by_name.end())
            return found->second->required;
        if (const auto* chain = chain_end_of(*this, parent)) return chain->min_count > 0U;
        if (const auto segment = segment_of(*this, parent))
            return segment->second >= 1U && segment->second <= segment->first->min_count;
        return std::nullopt;
    };
    for (const auto& role : roles) {
        if (role.parent.empty()) continue;
        const auto status = parent_status(role.parent);
        if (!status) return Result::failure(invalid("anatomy role '" + role.name + "' has no parent " + role.parent));
        if (role.required && !*status)
            return Result::failure(invalid("required anatomy role '" + role.name + "' hangs off an optional parent"));
    }
    for (const auto& chain : segment_chains) {
        const auto status = parent_status(chain.parent);
        if (!status || (chain.required && !*status))
            return Result::failure(invalid("anatomy segment chain '" + chain.name + "' has no required parent"));
    }
    for (const auto& role : roles) {
        if (role.side == BodySide::center) continue;
        const bool left = role.side == BodySide::left;
        const std::string_view suffix = left ? ".left" : ".right";
        if (!std::string_view(role.name).ends_with(suffix) || (left ? role.offset.x < 0.0 : role.offset.x > 0.0))
            return Result::failure(invalid("sided anatomy role '" + role.name + "' disagrees with its side"));
        const std::string other = role.name.substr(0U, role.name.size() - suffix.size()) + (left ? ".right" : ".left");
        if (!by_name.contains(other))
            return Result::failure(invalid("sided anatomy role '" + role.name + "' has no mirror"));
    }
    std::set<std::string> limb_names;
    for (const auto& limb : limbs) {
        if (!safe_name(limb.name) || !limb_names.insert(limb.name).second || limb.roles.empty())
            return Result::failure(invalid("anatomy limb '" + limb.name + "' is invalid"));
        for (const auto& role : limb.roles) {
            const auto found = by_name.find(role);
            if (found == by_name.end() || !found->second->required)
                return Result::failure(invalid("anatomy limb '" + limb.name + "' names a missing or optional role"));
        }
        if (!limb.contact.empty() &&
            std::find(limb.roles.begin(), limb.roles.end(), limb.contact) == limb.roles.end())
            return Result::failure(invalid("anatomy limb '" + limb.name + "' contact is not in the limb"));
    }
    return Result::success();
}

const AnatomyTemplate& anatomy_template(BodyPlan plan) {
    static const std::array<AnatomyTemplate, 5U> templates{
        make_biped_human(), make_quadruped(), make_avian(), make_serpentine(), make_piscine()};
    return templates[static_cast<std::size_t>(plan)];
}

core::Result<void> BodyProportions::validate() const {
    for (const double scale : {torso, neck, head, forelimb, hindlimb, wing, tail, digit, fin}) {
        if (!std::isfinite(scale) || scale < 0.05 || scale > 20.0)
            return core::Result<void>::failure(invalid("body proportion scales must lie in [0.05, 20]"));
    }
    if (!std::isfinite(size_m) || size_m < 0.0 || (size_m != 0.0 && (size_m < 1e-3 || size_m > 1e4)))
        return core::Result<void>::failure(invalid("body size must be zero (template default) or 1 mm to 10 km"));
    return core::Result<void>::success();
}

core::Result<BodyRig> generate_body_rig(const AnatomyTemplate& anatomy, const BodyProportions& proportions) {
    using Result = core::Result<BodyRig>;
    if (auto valid = anatomy.validate(); !valid) return Result::failure(valid.error());
    if (auto valid = proportions.validate(); !valid) return Result::failure(valid.error());
    const double size = proportions.size_m != 0.0 ? proportions.size_m : anatomy.reference_size_m;

    std::map<const AnatomySegmentChain*, std::uint32_t> counts;
    for (const auto& chain : anatomy.segment_chains) {
        const auto count = chain_count(chain, proportions);
        if (count < chain.min_count || count > chain.max_count)
            return Result::failure(invalid("segment count for '" + chain.name + "' must lie in [" +
                                           std::to_string(chain.min_count) + ", " +
                                           std::to_string(chain.max_count) + "]"));
        counts.emplace(&chain, count);
    }

    BodyRig rig;
    std::vector<KinematicNode> nodes;
    std::map<std::string, BodyRegion> regions_by_role;
    const auto resolve = [&](std::string_view parent) -> std::optional<JointId> {
        if (const auto found = rig.roles.find(std::string(parent)); found != rig.roles.end()) return found->second;
        if (const auto* chain = chain_end_of(anatomy, parent)) {
            const auto count = counts.at(chain);
            if (count == 0U) return std::nullopt;
            if (const auto found = rig.roles.find(segment_name(chain->name, count)); found != rig.roles.end())
                return found->second;
        }
        return std::nullopt;
    };
    const auto emit = [&](const std::string& role, std::optional<JointId> parent, core::Vec3d offset,
                          JointKind joint, BodyRegion region) {
        const JointId id{nodes.size() + 1U};
        KinematicNode node;
        node.id = id;
        node.parent = parent;
        node.rest.translation = offset * (size * region_scale(proportions, region));
        node.kind = joint;
        node.node_class = kinematic::NodeClass::skinned;
        node.semantic_type = anatomy_role_tag(role);
        nodes.push_back(std::move(node));
        rig.roles.emplace(role, id);
        regions_by_role.emplace(role, region);
    };

    // Emit in passes so a role may follow the chain it hangs off and a chain
    // may follow the role it grows from; the template order fixes the result.
    std::vector<bool> role_done(anatomy.roles.size(), false), chain_done(anatomy.segment_chains.size(), false);
    std::set<std::string> skipped;
    for (bool progress = true; progress;) {
        progress = false;
        for (std::size_t i = 0U; i < anatomy.roles.size(); ++i) {
            if (role_done[i]) continue;
            const auto& role = anatomy.roles[i];
            if (!role.required && !proportions.optional_roles) {
                role_done[i] = progress = true;
                skipped.insert(role.name);
                continue;
            }
            if (role.parent.empty()) {
                emit(role.name, std::nullopt, role.offset, role.joint, role.region);
                role_done[i] = progress = true;
                continue;
            }
            const auto* end_chain = chain_end_of(anatomy, role.parent);
            const bool parent_absent = skipped.contains(role.parent) ||
                (end_chain && counts.at(end_chain) == 0U) ||
                (segment_of(anatomy, role.parent) &&
                 segment_of(anatomy, role.parent)->second > counts.at(segment_of(anatomy, role.parent)->first));
            if (parent_absent) {
                role_done[i] = progress = true;
                skipped.insert(role.name);
                continue;
            }
            if (const auto parent = resolve(role.parent)) {
                emit(role.name, parent, role.offset, role.joint, role.region);
                role_done[i] = progress = true;
            }
        }
        for (std::size_t i = 0U; i < anatomy.segment_chains.size(); ++i) {
            if (chain_done[i]) continue;
            const auto& chain = anatomy.segment_chains[i];
            const auto count = counts.at(&chain);
            if (count == 0U || skipped.contains(chain.parent)) {
                chain_done[i] = progress = true;
                continue;
            }
            const auto parent = resolve(chain.parent);
            if (!parent) continue;
            const core::Vec3d step = chain.total_offset * (1.0 / static_cast<double>(count));
            std::optional<JointId> previous = parent;
            for (std::uint32_t k = 1U; k <= count; ++k) {
                const auto name = segment_name(chain.name, k);
                emit(name, previous, step, chain.joint, chain.region);
                previous = rig.roles.at(name);
            }
            chain_done[i] = progress = true;
        }
    }
    if (std::find(role_done.begin(), role_done.end(), false) != role_done.end() ||
        std::find(chain_done.begin(), chain_done.end(), false) != chain_done.end())
        return Result::failure(invalid("anatomy template has a role whose parent never resolves"));

    for (auto& node : nodes) {
        if (auto inserted = rig.graph.insert_node(node); !inserted) return Result::failure(inserted.error());
    }

    // Ground the body: its lowest contact rests on y = 0.
    std::optional<double> lowest;
    {
        const auto positions = world_positions(rig.graph);
        for (const auto& limb : anatomy.limbs) {
            if (limb.contact.empty()) continue;
            if (const auto found = rig.roles.find(limb.contact); found != rig.roles.end()) {
                const double y = positions.at(found->second).y;
                lowest = lowest ? std::min(*lowest, y) : y;
            }
        }
    }
    if (lowest && *lowest != 0.0) {
        const JointId root = rig.roles.at(anatomy.roles.front().name);
        KinematicGraph grounded;
        for (auto node : nodes) {
            if (node.parent == root) node.rest.translation.y -= *lowest;
            if (auto inserted = grounded.insert_node(std::move(node)); !inserted)
                return Result::failure(inserted.error());
        }
        rig.graph = std::move(grounded);
        lowest = 0.0;
    }
    if (auto valid = rig.graph.validate(); !valid) return Result::failure(valid.error());

    for (const auto& role : anatomy.roles) {
        if (role.side != BodySide::left) continue;
        const std::string right = role.name.substr(0U, role.name.size() - 5U) + ".right";
        const auto l = rig.roles.find(role.name);
        const auto r = rig.roles.find(right);
        if (l != rig.roles.end() && r != rig.roles.end()) rig.symmetry.push_back({l->second, r->second});
    }
    std::sort(rig.symmetry.begin(), rig.symmetry.end(),
              [](const SymmetryPair& a, const SymmetryPair& b) { return a.left_joint < b.left_joint; });

    for (const auto& limb : anatomy.limbs) {
        BodyLimbJoints joints{limb.name, limb.kind, limb.side, {}, std::nullopt};
        bool complete = true;
        for (const auto& role : limb.roles) {
            const auto found = rig.roles.find(role);
            if (found == rig.roles.end()) { complete = false; break; }
            joints.joints.push_back(found->second);
        }
        if (!complete) continue;
        if (!limb.contact.empty()) joints.contact = rig.roles.at(limb.contact);
        rig.limbs.push_back(std::move(joints));
    }

    std::set<std::string> tags;
    for (const auto& [role, region] : regions_by_role) tags.insert(std::string(body_region_name(region)));
    for (const auto& limb : rig.limbs) tags.insert(limb.name);
    rig.semantic_tags.assign(tags.begin(), tags.end());

    auto digest = rig.graph.canonical_digest();
    if (!digest) return Result::failure(digest.error());
    rig.receipt = {anatomy.plan, size, rig.graph.nodes().size(), rig.symmetry.size(), lowest, digest.value()};
    return Result::success(std::move(rig));
}

core::Result<ConformanceReport> check_body_conformance(const KinematicGraph& graph, const AnatomyTemplate& anatomy) {
    using Result = core::Result<ConformanceReport>;
    if (auto valid = anatomy.validate(); !valid) return Result::failure(valid.error());
    if (auto valid = graph.validate(); !valid) return Result::failure(valid.error());

    ConformanceReport report;
    report.plan = anatomy.plan;
    std::map<std::string, const AnatomyRole*> template_roles;
    for (const auto& role : anatomy.roles) template_roles.emplace(role.name, &role);
    const auto known = [&](std::string_view role) {
        if (template_roles.contains(std::string(role))) return true;
        const auto segment = segment_of(anatomy, role);
        return segment && segment->second >= 1U && segment->second <= segment->first->max_count;
    };

    std::map<std::string, JointId> present;
    std::map<JointId, std::string> role_of;
    for (const auto& [id, node] : graph.nodes()) {
        const auto role = anatomy_role_of(node);
        if (!role) continue;
        ++report.tagged_joint_count;
        const std::string name(*role);
        if (!known(name)) {
            report.findings.push_back({ConformanceIssue::unknown_role, name, id, "no such role in this plan"});
            continue;
        }
        if (!present.emplace(name, id).second) {
            report.findings.push_back({ConformanceIssue::duplicate_role, name, id,
                                       "role already tagged on joint " + std::to_string(present.at(name).value)});
            continue;
        }
        role_of.emplace(id, name);
    }
    report.matched_role_count = present.size();

    std::map<const AnatomySegmentChain*, std::uint32_t> counts;
    for (const auto& chain : anatomy.segment_chains) {
        std::uint32_t n = 0U;
        while (n < chain.max_count && present.contains(segment_name(chain.name, n + 1U))) ++n;
        counts.emplace(&chain, n);
        if (n < chain.min_count)
            report.findings.push_back({ConformanceIssue::missing_role, segment_name(chain.name, n + 1U),
                                       std::nullopt, "segment chain needs at least " +
                                       std::to_string(chain.min_count) + " segments"});
    }
    const auto resolve_parent = [&](std::string_view parent) -> std::string {
        if (const auto* chain = chain_end_of(anatomy, parent)) return segment_name(chain->name, counts.at(chain));
        return std::string(parent);
    };
    const auto expected_parent = [&](const std::string& role) -> std::string {
        if (const auto found = template_roles.find(role); found != template_roles.end())
            return found->second->parent.empty() ? std::string{} : resolve_parent(found->second->parent);
        const auto segment = segment_of(anatomy, role);
        if (segment->second == 1U) return resolve_parent(segment->first->parent);
        return segment_name(segment->first->name, segment->second - 1U);
    };

    for (const auto& role : anatomy.roles) {
        if (!role.required || present.contains(role.name)) continue;
        report.findings.push_back({ConformanceIssue::missing_role, role.name, std::nullopt, "required role is untagged"});
    }

    const auto positions = world_positions(graph);
    for (const auto& [id, role] : role_of) {
        std::string nearest;
        for (auto parent = graph.find(id)->parent; parent; parent = graph.find(*parent)->parent) {
            if (const auto found = role_of.find(*parent); found != role_of.end()) {
                nearest = found->second;
                break;
            }
        }
        const std::string expected = expected_parent(role);
        if (nearest != expected) {
            report.findings.push_back({ConformanceIssue::wrong_parent, role, id,
                                       "expected parent '" + expected + "', found '" + nearest + "'"});
        }
        const bool left = std::string_view(role).ends_with(".left");
        const bool right = std::string_view(role).ends_with(".right");
        const double x = positions.at(id).x;
        if ((left && x < 0.0) || (right && x > 0.0)) {
            report.findings.push_back({ConformanceIssue::wrong_side, role, id,
                                       "joint sits at x = " + std::to_string(x)});
        }
    }
    return Result::success(std::move(report));
}

} // namespace carto::character
