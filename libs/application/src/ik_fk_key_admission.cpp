#include "authoring_justification.hpp"
#include "ik_fk_workspace_policy.hpp"
#include <carto/application/application.hpp>
#include <carto/character/rig_record.hpp>
#include <carto/pose/rotation.hpp>
#include <carto/weights/auto_weight.hpp>
#include <carto/workspace/commands.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <locale>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <utility>
#include <vector>

namespace carto::application {
namespace {
constexpr std::uint64_t kMaxLinearReviewIntervals = 480U;
core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}
core::Diagnostic stale(std::string message) {
    return {core::ErrorCode::stale_data, std::move(message)};
}
std::string hex_text(std::string_view text) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(text.size() * 2U);
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        result.push_back(digits[c >> 4U]);
        result.push_back(digits[c & 15U]);
    }
    return result;
}
assets::Sha256Digest digest(std::string_view bytes) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

const pose::IkFkAuthoring* find_workspace_limb(
    const project::AcceptedAutorigBundle& accepted, character::ControlId mode) {
    if (!mode && accepted.ik_fk.size() == 1U) return &accepted.ik_fk.front();
    const auto found = std::find_if(accepted.ik_fk.begin(), accepted.ik_fk.end(),
        [mode](const auto& config) { return config.mode_control == mode; });
    return found == accepted.ik_fk.end() ? nullptr : &*found;
}

bool limb_owns_track(const pose::IkFkAuthoring& limb, const workspace::ControlAxisTrack& track) {
    return track.control == limb.ik_target || (limb.ik_pole && track.control == *limb.ik_pole) ||
        track.control == limb.mode_control;
}

auto fk_joint_controls(const pose::IkFkAuthoring& limb) {
    return std::array{std::pair{limb.fk_root, limb.chain.root}, std::pair{limb.fk_mid, limb.chain.mid},
        std::pair{limb.fk_effector, limb.chain.effector}};
}

bool limb_owns_fk_track(const pose::IkFkAuthoring& limb, const workspace::ControlAxisTrack& track) {
    return track.role == workspace::ControlTrackRole::fk_rotation &&
        (track.control == limb.fk_root || track.control == limb.fk_mid || track.control == limb.fk_effector);
}

auto curve_key_at_or_after(const motion::KeyedCurve& curve, std::int64_t at) {
    return std::lower_bound(curve.keys.begin(), curve.keys.end(), at,
        [](const auto& key, std::int64_t value) { return key.time.tick < value; });
}

bool same_key_grid(const motion::KeyedCurve& first, const motion::KeyedCurve& other) {
    return first.timebase_ticks_per_second == other.timebase_ticks_per_second &&
        std::equal(first.keys.begin(), first.keys.end(), other.keys.begin(), other.keys.end(),
            [](const auto& a, const auto& b) { return a.time.tick == b.time.tick; });
}

// A detached workspace is explicitly adopted; no other workspace or journal
// is written. Legacy temporal references are quarantined because their v1
// locale-dependent digests cannot be safely rebound here.
core::Result<void> validate_workspace(const workspace::CharacterSourceStore& store,
    const project::AcceptedAutorigBundle& accepted, const project::ProjectDocument& document) {
    if (std::locale() != std::locale::classic())
        return core::Result<void>::failure(invalid("legacy graph codecs require the classic C++ locale"));
    if (auto r = store.validate(); !r) return r;
    if (store.bundles().size() != 1U)
        return core::Result<void>::failure(invalid("control workspace must contain exactly one character"));
    const auto& bundle = store.bundles().begin()->second;
    const auto& source = accepted.reviewed.acceptance;
    const auto* root = document.scene().find(bundle.definition.root);
    const auto world = document.scene().world_transform(bundle.definition.root);
    if (bundle.definition.project_namespace != document.source_namespace() ||
        bundle.definition.source_revision != source.mesh_revision ||
        bundle.definition.source_digest != source.mesh_geometry_digest || !root ||
        !root->mesh_asset || *root->mesh_asset != source.source.asset_id || !world)
        return core::Result<void>::failure(stale("workspace character is not bound to the current scene source"));
    if (root->locked)
        return core::Result<void>::failure(invalid("locked scene source cannot receive authored control keys"));
    const auto& transform = world.value();
    if (transform.translation.x != 0.0 || transform.translation.y != 0.0 || transform.translation.z != 0.0 ||
        transform.rotation.x != 0.0 || transform.rotation.y != 0.0 || transform.rotation.z != 0.0 ||
        transform.rotation.w != 1.0 || transform.scale.x != 1.0 || transform.scale.y != 1.0 || transform.scale.z != 1.0)
        return core::Result<void>::failure(invalid("supported control frame requires an identity scene root transform"));
    if (bundle.motion || bundle.channel)
        return core::Result<void>::failure(invalid("legacy temporal channels are unsupported"));
    if (bundle.graph.nodes().size() > weights::AutoWeightRecipe::kMaxSolverJoints)
        return core::Result<void>::failure(invalid("control workspace exceeds the native AutoRig joint budget"));
    auto rig = character::rig_definition_digest(bundle.rig);
    auto graph = bundle.graph.canonical_digest();
    auto controls = bundle.rig.control_graph.canonical_digest();
    if (auto independent = detail::validate_independent_ik_fk_limbs(accepted.ik_fk, bundle.graph); !independent)
        return independent;
    if (!rig || !graph || !controls || bundle.definition.rig.rig != accepted.rig.id ||
        bundle.definition.rig.graph_digest != graph.value() || bundle.rig.id != accepted.rig.id ||
        bundle.definition.control_graph.owner != accepted.rig.id || bundle.definition.control_graph.digest != controls.value() ||
        bundle.control_axis_tracks.size() < accepted.ik_fk.size() * detail::kTracksPerIkFkLimb)
        return core::Result<void>::failure(stale("workspace rig, graph or component tracks do not match the accepted rig"));
    using Role = workspace::ControlTrackRole;
    std::map<std::pair<character::ControlId, std::uint8_t>, Role> expected_tracks;
    std::map<character::ControlId, kinematic::JointId> fk_joints;
    for (const auto& config : accepted.ik_fk) {
        if (rig.value() != config.rig_digest || graph.value() != config.graph_digest)
            return core::Result<void>::failure(stale("an IK/FK limb has stale rig or graph pins"));
        for (auto id : {config.ik_target, *config.ik_pole, config.mode_control}) {
            const auto* control = bundle.rig.control_graph.find(id);
            if (!control) return core::Result<void>::failure(invalid("required control is absent"));
            const auto& t = control->transform;
            if (t.translation.x != 0.0 || t.translation.y != 0.0 || t.translation.z != 0.0 ||
                t.rotation.x != 0.0 || t.rotation.y != 0.0 || t.rotation.z != 0.0 || t.rotation.w != 1.0 ||
                t.scale.x != 1.0 || t.scale.y != 1.0 || t.scale.z != 1.0)
                return core::Result<void>::failure(invalid("supported controls require identity local display transforms"));
        }
        for (std::uint8_t axis = 0U; axis < 3U; ++axis) {
            expected_tracks.emplace(std::pair{config.ik_target, axis}, Role::ik_target);
            expected_tracks.emplace(std::pair{*config.ik_pole, axis}, Role::ik_pole);
        }
        expected_tracks.emplace(std::pair{config.mode_control, config.mode_axis}, Role::ik_fk_mode);
        for (const auto& [control, joint] : fk_joint_controls(config)) {
            fk_joints.emplace(control, joint);
            for (std::uint8_t axis = 3U; axis < 6U; ++axis)
                expected_tracks.emplace(std::pair{control, axis}, Role::fk_rotation);
        }
        const auto* mode = bundle.rig.control_graph.find(config.mode_control);
        if (mode->follow_space || !mode->affected_joints.empty())
            return core::Result<void>::failure(invalid("mode control must be isolated"));
    }
    std::map<character::ControlId, const motion::KeyedCurve*> control_curves;
    for (const auto& track : bundle.control_axis_tracks) {
        const bool fk = track.role == Role::fk_rotation;
        if (track.source_namespace != document.source_namespace() ||
            track.source_revision != accepted.reviewed.acceptance.mesh_revision ||
            track.rig_digest != rig.value() || track.graph_digest != graph.value() ||
            track.reference_frame != (fk ? "joint-rest-local" : "graph-world"))
            return core::Result<void>::failure(stale("control track source, rest graph or frame pin is stale"));
        const auto expected = expected_tracks.find({track.control, track.axis});
        if (expected == expected_tracks.end() || expected->second != track.role)
            return core::Result<void>::failure(invalid("unsupported control track role or axis"));
        if (fk) {
            const auto joint = fk_joints.at(track.control);
            const auto* control = bundle.rig.control_graph.find(track.control);
            const auto* node = bundle.graph.find(joint);
            const auto* limit = accepted.limits.find(joint);
            constexpr auto axes = character::kAxisRotateX | character::kAxisRotateY | character::kAxisRotateZ;
            if (!node || node->kind != kinematic::JointKind::ball || !control || control->follow_space ||
                control->allowed_axes != axes || control->affected_joints.size() != 1U || control->affected_joints.front() != joint ||
                !limit || !limit->angular_enabled)
                return core::Result<void>::failure(invalid("FK tracks require isolated XYZ rotation controls on bounded ball joints"));
            const std::array minimum{limit->angular_min.x, limit->angular_min.y, limit->angular_min.z};
            const std::array maximum{limit->angular_max.x, limit->angular_max.y, limit->angular_max.z};
            const auto low = std::max(minimum[track.axis - 3U], control->axis_minimum[track.axis]);
            const auto high = std::min(maximum[track.axis - 3U], control->axis_maximum[track.axis]);
            if (std::any_of(track.curve.keys.begin(), track.curve.keys.end(), [&](const auto& key) {
                    return key.value < low || key.value > high;
                }))
                return core::Result<void>::failure(invalid("an FK rotation exceeds its authored control or joint limit"));
        }
        const auto [curve, inserted] = control_curves.emplace(track.control, &track.curve);
        if (!inserted && (curve->second->interpolation != track.curve.interpolation ||
                ((fk || track.curve.interpolation == motion::InterpolationKind::linear) && !same_key_grid(*curve->second, track.curve))))
            return core::Result<void>::failure(invalid("rotation or linear IK component tracks require synchronized key groups"));
        expected_tracks.erase(expected);
    }
    if (std::any_of(expected_tracks.begin(), expected_tracks.end(), [](const auto& row) {
            return row.second != Role::fk_rotation;
        })) return core::Result<void>::failure(invalid("the limb control group is missing required IK or mode tracks"));
    for (const auto& config : accepted.ik_fk) {
        const auto& target = *control_curves.at(config.ik_target);
        const auto& pole = *control_curves.at(*config.ik_pole);
        const auto& mode = *control_curves.at(config.mode_control);
        const motion::KeyedCurve* fk_grid = nullptr;
        std::size_t missing_fk_axes = 0U;
        for (const auto& [control, joint] : fk_joint_controls(config)) {
            (void)joint;
            for (std::uint8_t axis = 3U; axis < 6U; ++axis)
                missing_fk_axes += expected_tracks.contains({control, axis});
            const auto found = control_curves.find(control);
            if (found == control_curves.end()) continue;
            if (!fk_grid) fk_grid = found->second;
            else if (!same_key_grid(*fk_grid, *found->second))
                return core::Result<void>::failure(invalid("a limb's FK joints must share one pose key grid"));
        }
        if (fk_grid && (missing_fk_axes || fk_grid->keys.front().time.tick != mode.keys.front().time.tick ||
                       fk_grid->timebase_ticks_per_second != mode.timebase_ticks_per_second))
            return core::Result<void>::failure(invalid("FK rotation tracks require complete pose groups on the mode timebase"));
        if (target.interpolation != pole.interpolation)
            return core::Result<void>::failure(invalid("a limb's target and pole must share an interpolation kind"));
        if (target.interpolation == motion::InterpolationKind::linear) {
            if (!same_key_grid(target, pole) || mode.timebase_ticks_per_second != target.timebase_ticks_per_second)
                return core::Result<void>::failure(invalid("linear target, pole and mode tracks require a common timebase"));
            for (const auto& key : mode.keys) {
                const auto companion = curve_key_at_or_after(target, key.time.tick);
                if (companion == target.keys.end() || companion->time.tick != key.time.tick)
                    return core::Result<void>::failure(invalid("linear IK requires complete target and pole keys at each mode boundary"));
            }
        }
    }
    for (const auto& [id, node] : bundle.rig.control_graph.nodes()) {
        (void)id;
        if (node.follow_space && find_workspace_limb(accepted, *node.follow_space))
            return core::Result<void>::failure(invalid("mode control has unsupported followers"));
    }
    return core::Result<void>::success();
}

struct PreparedKey {
    std::string result_bytes;
    assets::Sha256Digest proposal_digest;
    std::variant<pose::FkToIkControlFrameProposal, IkTargetKeyPreview, FkRotationKeyValues> proposal;
};

struct FkPoseBasis {
    FkRotationKeyValues rotations;
    pose::LocalPose locals;
};

core::Result<FkPoseBasis> sample_limb_fk(const workspace::CharacterSourceBundle& bundle, const pose::IkFkAuthoring& config,
    character::RationalTime tick, bool hold_at_ik_switch) {
    using Result = core::Result<FkPoseBasis>;
    if (hold_at_ik_switch) {
        const auto mode = std::find_if(bundle.control_axis_tracks.begin(), bundle.control_axis_tracks.end(),
            [&](const auto& track) { return track.control == config.mode_control; });
        const auto next = std::upper_bound(mode->curve.keys.begin(), mode->curve.keys.end(), tick.tick,
            [](std::int64_t at, const auto& key) { return at < key.time.tick; });
        if (next == mode->curve.keys.begin()) return Result::failure(invalid("there is no preceding IK activation"));
        tick.tick = std::prev(next)->time.tick;
    }
    FkPoseBasis basis;
    const auto joints = fk_joint_controls(config);
    for (std::size_t index = 0U; index < joints.size(); ++index) {
        const auto [control, joint] = joints[index];
        std::array<double, 3U> angles{};
        bool authored = false;
        for (const auto& track : bundle.control_axis_tracks) {
            if (track.control != control || track.role != workspace::ControlTrackRole::fk_rotation) continue;
            const auto sampled = track.curve.sample(tick);
            if (!sampled) return Result::failure(sampled.error());
            angles[track.axis - 3U] = sampled.value();
            authored = true;
        }
        if (!authored) continue;
        const core::Vec3d rotation{angles[0], angles[1], angles[2]};
        basis.rotations.radians[index] = rotation;
        if (rotation.x == 0.0 && rotation.y == 0.0 && rotation.z == 0.0) continue;
        auto rest = bundle.graph.find(joint)->rest;
        rest.rotation = (rest.rotation * pose::from_euler_xyz(rotation)).normalized();
        basis.locals.emplace(joint, rest);
    }
    return Result::success(std::move(basis));
}

bool poses_match(const pose::FkPose& before, const pose::FkPose& after, double max_position_jump) {
    if (before.world.size() != after.world.size()) return false;
    for (const auto& [joint, a] : before.world) {
        const auto found = after.world.find(joint);
        if (found == after.world.end()) return false;
        const auto& b = found->second;
        const double position = (a.translation - b.translation).length();
        const double scale = (a.scale - b.scale).length();
        const auto qa = a.rotation.normalized();
        const auto qb = b.rotation.normalized();
        const double q = std::abs(qa.x*qb.x + qa.y*qb.y + qa.z*qb.z + qa.w*qb.w);
        if (!std::isfinite(position) || position > max_position_jump ||
            !std::isfinite(scale) || scale > 1e-9 || !std::isfinite(q) ||
            2.0 * std::acos(std::clamp(q, 0.0, 1.0)) > 1e-6)
            return false;
    }
    return true;
}

core::Result<pose::IkChainResult> solve_authored_ik(const pose::IkFkAuthoring& config,
    const workspace::CharacterSourceBundle& bundle, const kinematic::JointLimitSet& limits,
    const pose::ControlValues& values, const pose::LocalPose& base, pose::IkControlState* decoded = nullptr) {
    using Result = core::Result<pose::IkChainResult>;
    pose::IkControlRigidFrame frame;
    auto authoring = config.canonical_digest();
    if (!authoring) return Result::failure(authoring.error());
    frame.authoring_digest = authoring.value();
    frame.frame_identity = "graph-world";
    frame.scene_unit_identity = "rig-default-scene-unit";
    frame.max_point_round_trip_error = 1e-9;
    frame.max_direction_round_trip_error = 1e-9;
    auto ik = pose::decode_ik_control_frame(frame, config, bundle.rig, bundle.graph, limits, values);
    if (!ik) return Result::failure(ik.error());
    pose::TwoBoneIkRequest request;
    request.root = config.chain.root; request.mid = config.chain.mid; request.effector = config.chain.effector;
    request.target = ik.value().target; request.pole_vector = ik.value().pole_vector; request.budget = config.budget;
    auto solved = pose::solve_two_bone(bundle.graph, base, &limits, request);
    if (!solved) return solved;
    if (!solved.value().converged) return Result::failure(invalid("authored IK control tracks do not converge"));
    for (const auto& [joint, transform] : solved.value().solved_locals) {
        if (!base.contains(joint)) continue;
        const auto& authored_rest = bundle.graph.find(joint)->rest;
        const auto* limit = limits.find(joint);
        const auto angles = pose::to_euler_xyz(pose::inverse(authored_rest.rotation) * transform.rotation);
        constexpr double epsilon = 1e-8;
        if (!limit || !limit->angular_enabled || !angles.finite() ||
            angles.x < limit->angular_min.x - epsilon || angles.x > limit->angular_max.x + epsilon ||
            angles.y < limit->angular_min.y - epsilon || angles.y > limit->angular_max.y + epsilon ||
            angles.z < limit->angular_min.z - epsilon || angles.z > limit->angular_max.z + epsilon)
            return Result::failure(invalid("IK from an FK pose exceeds the authored rest-relative angular limit"));
    }
    if (decoded) *decoded = ik.value();
    return solved;
}

core::Result<ControlWorkspacePoseView> evaluate_owned_pose(
    const workspace::CharacterSourceStore& store, const project::AcceptedAutorigBundle& accepted,
    const project::ProjectDocument& document, character::CharacterId character, character::RationalTime tick,
    character::ControlId chain_mode, pose::LocalPose* composed_locals = nullptr,
    const assets::Sha256Digest* validated_workspace_digest = nullptr) {
    using Result = core::Result<ControlWorkspacePoseView>;
    assets::Sha256Digest source_digest;
    if (validated_workspace_digest) source_digest = *validated_workspace_digest;
    else {
        if (auto r = validate_workspace(store, accepted, document); !r) return Result::failure(r.error());
        auto digest = store.canonical_digest();
        if (!digest) return Result::failure(digest.error());
        source_digest = digest.value();
    }
    if (!tick.validate()) return Result::failure(invalid("invalid exact control tick"));
    const auto* bundle = store.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    const auto* selected = find_workspace_limb(accepted, chain_mode);
    if (!selected) return Result::failure(invalid("select a declared IK/FK mode control for this workspace"));
    pose::ControlValues values;
    for (const auto& track : bundle->control_axis_tracks) {
        if (track.role == workspace::ControlTrackRole::fk_rotation) continue;
        if (track.curve.timebase_ticks_per_second != tick.ticks_per_second ||
            track.curve.keys.front().time.tick > tick.tick)
            return Result::failure(invalid("control track has no authored value at the exact tick"));
        auto sampled = track.curve.sample(tick);
        if (!sampled) return Result::failure(sampled.error());
        values[track.control][track.axis] = sampled.value();
    }
    pose::LocalPose locals;
    std::optional<pose::IkControlState> selected_ik;
    std::optional<FkRotationKeyValues> selected_fk;
    for (const auto& config : accepted.ik_fk) {
        const double mode = values.at(config.mode_control)[config.mode_axis];
        const bool ik = mode == config.ik_mode_value;
        if (!ik && mode != config.fk_mode_value)
            return Result::failure(invalid("control mode is neither authored FK nor IK"));
        auto basis = sample_limb_fk(*bundle, config, tick, ik);
        if (!basis) return Result::failure(basis.error());
        if (!ik) {
            if (config.mode_control == selected->mode_control) selected_fk = basis.value().rotations;
            locals.merge(basis.value().locals);
            continue;
        }
        pose::IkControlState decoded;
        auto solved = solve_authored_ik(config, *bundle, accepted.limits, values, basis.value().locals, &decoded);
        if (!solved) return Result::failure(solved.error());
        if (config.mode_control == selected->mode_control) selected_ik = decoded;
        // The workspace validated disjoint limb roots. Each solve owns only
        // its three local transforms, so siblings can compose in any order.
        locals.merge(solved.value().solved_locals);
        if (!solved.value().solved_locals.empty())
            return Result::failure(invalid("multiple IK/FK limbs solved the same joint"));
    }
    auto fk = pose::evaluate_fk(bundle->graph, locals);
    if (!fk) return Result::failure(fk.error());
    if (composed_locals) *composed_locals = std::move(locals);
    const auto mode = values.at(selected->mode_control)[selected->mode_axis] == selected->ik_mode_value
        ? pose::IkFkMode::ik : pose::IkFkMode::fk;
    return Result::success({mode, std::move(fk.value()), source_digest, {}, std::move(selected_ik), std::move(selected_fk)});
}

core::Result<void> validate_linear_ik_span(const workspace::CharacterSourceBundle& bundle,
    const kinematic::JointLimitSet& limits, const pose::IkFkAuthoring& config, const motion::KeyedCurve& mode,
    std::int64_t first, std::int64_t last);

core::Result<PreparedKey> prepare_key(workspace::CharacterSourceStore store,
    const project::AcceptedAutorigBundle& accepted, const project::ProjectDocument& document,
    character::CharacterId character, character::RationalTime tick, const pose::IkFkAuthoring& config) {
    using Result = core::Result<PreparedKey>;
    if (auto r = validate_workspace(store, accepted, document); !r) return Result::failure(r.error());
    if (!tick.validate() || tick.tick <= 0 || store.revision().exhausted() || store.revision().next().exhausted())
        return Result::failure(invalid("switch requires a positive exact tick and available workspace revision"));
    auto* bundle = store.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    const character::RationalTime previous{tick.tick - 1, tick.ticks_per_second};
    pose::ControlValues current;
    for (const auto& track : bundle->control_axis_tracks) {
        if (!limb_owns_track(config, track)) continue;
        if (track.curve.timebase_ticks_per_second != tick.ticks_per_second ||
            track.curve.keys.front().time.tick > previous.tick ||
            std::any_of(track.curve.keys.begin(), track.curve.keys.end(), [tick](const auto& key) {
                return key.time.tick == tick.tick;
            }))
            return Result::failure(invalid("each track requires a preceding key and no key at the switch tick"));
        auto sampled = track.curve.sample(previous);
        if (!sampled) return Result::failure(sampled.error());
        current[track.control][track.axis] = sampled.value();
    }
    if (current[config.mode_control][config.mode_axis] != config.fk_mode_value)
        return Result::failure(stale("source mode is not FK at the preceding tick"));
    pose::IkControlRigidFrame frame;
    auto authoring = config.canonical_digest();
    if (!authoring) return Result::failure(authoring.error());
    frame.authoring_digest = authoring.value();
    frame.frame_identity = "graph-world";
    frame.scene_unit_identity = "rig-default-scene-unit";
    frame.max_point_round_trip_error = 1e-9;
    frame.max_direction_round_trip_error = 1e-9;
    pose::LocalPose locals;
    auto before = evaluate_owned_pose(store, accepted, document, character, tick, config.mode_control, &locals);
    if (!before) return Result::failure(before.error());
    if (before.value().mode != pose::IkFkMode::fk)
        return Result::failure(invalid("the selected limb must evaluate as FK at the switch tick"));
    // Other limbs can be in IK. They are part of the continuity basis,
    // including exact-tick keys the candidate must leave alone.
    auto proposal = pose::propose_fk_to_ik_control_frame(frame, config, bundle->rig,
        bundle->graph, accepted.limits, locals, current);
    if (!proposal) return Result::failure(proposal.error());
    const auto& solved = proposal.value().decoded_solve.solved_locals;
    locals.insert(solved.begin(), solved.end());
    auto after = pose::evaluate_fk(bundle->graph, locals);
    if (!after) return Result::failure(after.error());
    if (!poses_match(before.value().pose, after.value(), config.max_position_jump))
        return Result::failure(invalid("matched switch exceeds the full rig continuity bound"));
    auto source_digest = store.canonical_digest();
    if (!source_digest) return Result::failure(source_digest.error());
    workspace::AnimateEditControlTracks edit;
    edit.expected_source_revision = store.revision();
    edit.expected_store_digest = source_digest.value();
    for (const auto& track : bundle->control_axis_tracks) {
        if (!limb_owns_track(config, track)) continue;
        const double value = track.control == config.mode_control ? config.ik_mode_value :
            proposal.value().candidate_values.at(track.control)[track.axis];
        edit.edits.push_back({track.control, track.axis, track.curve_digest, {tick, value, 0.0, 0.0}, true});
    }
    auto applied = workspace::apply_control_track_edits(*bundle, edit);
    if (!applied) return Result::failure(applied.error());
    const auto target = std::find_if(bundle->control_axis_tracks.begin(), bundle->control_axis_tracks.end(),
        [&config](const auto& track) { return track.control == config.ik_target; });
    if (target->curve.interpolation == motion::InterpolationKind::linear) {
        const auto mode = std::find_if(bundle->control_axis_tracks.begin(), bundle->control_axis_tracks.end(),
            [&config](const auto& track) { return track.control == config.mode_control; });
        const auto next_mode = std::next(curve_key_at_or_after(mode->curve, tick.tick));
        const auto last_target = target->curve.keys.back().time.tick;
        const auto last = next_mode == mode->curve.keys.end() ? last_target : std::min(last_target, next_mode->time.tick);
        if (auto verified = validate_linear_ik_span(*bundle, accepted.limits, config, mode->curve, tick.tick, last); !verified)
            return Result::failure(verified.error());
    }
    store.advance_revision();
    if (auto r = store.validate(); !r) return Result::failure(r.error());
    auto evaluated = evaluate_owned_pose(store, accepted, document, character, tick, config.mode_control);
    if (!evaluated || evaluated.value().mode != pose::IkFkMode::ik)
        return Result::failure(invalid("newly authored control tracks do not evaluate as IK"));
    if (!poses_match(after.value(), evaluated.value().pose, config.max_position_jump) ||
        !poses_match(before.value().pose, evaluated.value().pose, config.max_position_jump))
        return Result::failure(invalid("stored keys do not reproduce the reviewed full rig pose within the continuity bound"));
    auto result_bytes = store.serialize();
    std::ostringstream evidence;
    evidence.imbue(std::locale::classic());
    evidence << std::setprecision(17) << "CARTO_REST_IK_KEY_REVIEW_1\n" << source_digest.value().hex()
        << '\n' << digest(result_bytes).hex() << '\n' << authoring.value().hex() << '\n'
        << character.value << ' ' << tick.tick << ' ' << tick.ticks_per_second << '\n'
        << proposal.value().decoded_position_jump << ' ' << proposal.value().decoded_solve.residual << '\n';
    for (const auto& [joint, local] : proposal.value().decoded_solve.solved_locals)
        evidence << joint.value << ' ' << local.translation.x << ' ' << local.translation.y << ' '
            << local.translation.z << ' ' << local.rotation.x << ' ' << local.rotation.y << ' '
            << local.rotation.z << ' ' << local.rotation.w << ' ' << local.scale.x << ' '
            << local.scale.y << ' ' << local.scale.z << '\n';
    return Result::success({std::move(result_bytes), digest(evidence.str()), std::move(proposal.value())});
}

core::Result<PreparedKey> prepare_key_edit(
    workspace::CharacterSourceStore store, const project::AcceptedAutorigBundle& accepted,
    const project::ProjectDocument& document, character::CharacterId character,
    character::RationalTime from, character::RationalTime to, IkFkKeyChange change,
    const pose::IkFkAuthoring& config) {
    using Result = core::Result<PreparedKey>;
    if (auto valid = validate_workspace(store, accepted, document); !valid) return Result::failure(valid.error());
    if (!from.validate() || from.tick <= 0 || !character::same_timebase(from, to) ||
        (change == IkFkKeyChange::move && (to.tick <= 0 || to.tick == from.tick))) {
        return Result::failure(invalid("key editing requires distinct positive ticks on the original timebase"));
    }
    auto* bundle = store.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    const auto before = store.canonical_digest();
    if (!before) return Result::failure(before.error());

    workspace::AnimateEditControlTracks erase;
    erase.expected_source_revision = store.revision();
    erase.expected_store_digest = before.value();
    std::vector<assets::Sha256Digest> source_curves;
    for (const auto& track : bundle->control_axis_tracks) {
        if (!limb_owns_track(config, track)) continue;
        const auto& keys = track.curve.keys;
        if (track.curve.timebase_ticks_per_second != from.ticks_per_second || keys.size() < 2U ||
            keys.back().time.tick != from.tick) {
            return Result::failure(invalid("select the final complete FK-to-IK group and remove any later target keys first"));
        }
        if (change == IkFkKeyChange::move && to.tick <= keys[keys.size() - 2U].time.tick)
            return Result::failure(invalid("the move would cross or overwrite a preceding control key"));
        source_curves.push_back(track.curve_digest);
        erase.edits.push_back({track.control, track.axis, track.curve_digest, keys.back(), false});
    }
    if (auto erased = workspace::apply_control_track_edits(*bundle, erase); !erased)
        return Result::failure(erased.error());

    // Recreate the original group from the preceding FK basis. Every track
    // must match the original digest before this editor can move or erase it.
    auto original = prepare_key(store, accepted, document, character, from, config);
    if (!original) return Result::failure(original.error().with_context("replay original FK-to-IK group"));
    const auto rebuilt = workspace::CharacterSourceStore::deserialize(original.value().result_bytes);
    const auto* reconstructed = rebuilt ? rebuilt.value().find(character) : nullptr;
    if (!reconstructed) return Result::failure(stale("could not read the replayed FK-to-IK workspace"));
    std::vector<assets::Sha256Digest> replayed_curves;
    for (const auto& track : reconstructed->control_axis_tracks) {
        if (limb_owns_track(config, track)) replayed_curves.push_back(track.curve_digest);
    }
    if (source_curves != replayed_curves) {
        return Result::failure(stale("the terminal group does not reproduce the matched FK-to-IK keys"));
    }

    if (change == IkFkKeyChange::move) {
        auto moved = prepare_key(std::move(store), accepted, document, character, to, config);
        if (!moved) return Result::failure(moved.error().with_context("match FK-to-IK at the destination"));
        return moved;
    }
    store.advance_revision();
    auto evaluated = evaluate_owned_pose(store, accepted, document, character, from, config.mode_control);
    if (!evaluated || evaluated.value().mode != pose::IkFkMode::fk)
        return Result::failure(invalid("removing the matched group did not restore the preceding FK pose"));
    auto result_bytes = store.serialize();
    return Result::success({std::move(result_bytes), original.value().proposal_digest, std::move(original.value().proposal)});
}

core::Result<void> validate_linear_ik_span(const workspace::CharacterSourceBundle& bundle,
    const kinematic::JointLimitSet& limits, const pose::IkFkAuthoring& config, const motion::KeyedCurve& mode,
    std::int64_t first, std::int64_t last) {
    using Result = core::Result<void>;
    if (last < first || static_cast<std::uint64_t>(last) - static_cast<std::uint64_t>(first) > kMaxLinearReviewIntervals)
        return Result::failure(invalid("linear IK review is limited to 480 tick intervals per affected span"));
    const auto rest = pose::evaluate_fk(bundle.graph);
    if (!rest) return Result::failure(rest.error());
    const auto pivot = rest.value().world.at(config.chain.root).translation;
    std::vector<const workspace::ControlAxisTrack*> vectors;
    for (const auto& track : bundle.control_axis_tracks) {
        if (limb_owns_track(config, track) && track.control != config.mode_control) vectors.push_back(&track);
    }
    pose::ControlValues values;
    for (auto at = first;; ++at) {
        const character::RationalTime tick{at, mode.timebase_ticks_per_second};
        auto current_mode = mode.sample(tick);
        if (!current_mode) return Result::failure(current_mode.error());
        if (current_mode.value() == config.ik_mode_value) {
            for (const auto* track : vectors) {
                auto value = track->curve.sample(tick);
                if (!value) return Result::failure(value.error());
                values[track->control][track->axis] = value.value();
            }
            pose::IkControlState decoded;
            const auto basis = sample_limb_fk(bundle, config, tick, true);
            if (!basis) return Result::failure(basis.error());
            const auto solved = solve_authored_ik(config, bundle, limits, values, basis.value().locals, &decoded);
            if (!solved) return Result::failure(solved.error().with_context("linear IK at tick " + std::to_string(at)));
            const auto aim = (decoded.target - pivot).normalized();
            const auto pole = decoded.pole_vector->normalized();
            if (!core::cross(aim, pole).normalized().finite())
                return Result::failure(invalid("linear IK has no authored bend plane at tick " + std::to_string(at)));
        } else if (current_mode.value() != config.fk_mode_value) {
            return Result::failure(invalid("linear IK span contains an invalid mode value"));
        }
        if (at == last) break;
    }
    return Result::success();
}

core::Result<PreparedKey> prepare_target_key(
    workspace::CharacterSourceStore store, const project::AcceptedAutorigBundle& accepted,
    const project::ProjectDocument& document, character::CharacterId character, character::RationalTime tick,
    const pose::IkFkAuthoring& config, const std::optional<IkTargetKeyValues>& request) {
    using Result = core::Result<PreparedKey>;
    if (auto valid = validate_workspace(store, accepted, document); !valid) return Result::failure(valid.error());
    if (!tick.validate() || tick.tick <= 0 || store.revision().exhausted() || store.revision().next().exhausted())
        return Result::failure(invalid("target editing requires a positive exact tick and available workspace revision"));
    if (request && (!request->target.finite() || !request->pole_direction.finite()))
        return Result::failure(invalid("target and pole direction must be finite"));
    if (request && request->interpolation && *request->interpolation != motion::InterpolationKind::step &&
        *request->interpolation != motion::InterpolationKind::linear)
        return Result::failure(invalid("IK target and pole interpolation must be step or linear"));
    auto* bundle = store.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    const auto source_digest = store.canonical_digest();
    if (!source_digest) return Result::failure(source_digest.error());

    const auto key_at = [](const motion::KeyedCurve& curve, std::int64_t at) -> const motion::CurveKey* {
        const auto found = curve_key_at_or_after(curve, at);
        return found != curve.keys.end() && found->time.tick == at ? &*found : nullptr;
    };
    const motion::KeyedCurve* basis = nullptr;
    const motion::KeyedCurve* mode = nullptr;
    workspace::AnimateEditControlTracks erase;
    erase.expected_source_revision = store.revision();
    erase.expected_store_digest = source_digest.value();
    for (const auto& track : bundle->control_axis_tracks) {
        if (!limb_owns_track(config, track)) continue;
        if (track.curve.timebase_ticks_per_second != tick.ticks_per_second || track.curve.keys.front().time.tick >= tick.tick)
            return Result::failure(invalid("target group requires preceding authored keys on the exact timebase"));
        if (track.control == config.mode_control) {
            mode = &track.curve;
            continue;
        }
        if (!basis) basis = &track.curve;
        if (!same_key_grid(*basis, track.curve))
            return Result::failure(invalid("target and pole axes must form complete groups"));
        if (const auto* key = key_at(track.curve, tick.tick))
            erase.edits.push_back({track.control, track.axis, track.curve_digest, *key, false});
    }
    if (!basis || !mode || key_at(*mode, tick.tick))
        return Result::failure(invalid("target edits must stay between mode keys to preserve the matched switch"));
    auto mode_at_tick = mode->sample(tick);
    if (!mode_at_tick || mode_at_tick.value() != config.ik_mode_value)
        return Result::failure(invalid("the selected limb must already be in IK"));
    for (const auto& key : mode->keys) {
        if (!key_at(*basis, key.time.tick))
            return Result::failure(invalid("each mode key requires a complete companion target and pole group"));
    }
    if (!request && erase.edits.empty())
        return Result::failure(invalid("there is no target group at the requested tick"));

    const auto old_interpolation = basis->interpolation;
    const auto interpolation = request ? request->interpolation.value_or(old_interpolation) : old_interpolation;
    const auto previous = curve_key_at_or_after(*basis, tick.tick);
    const auto next = std::upper_bound(basis->keys.begin(), basis->keys.end(), tick.tick,
        [](std::int64_t at, const auto& key) { return at < key.time.tick; });
    auto review_first = std::prev(previous)->time.tick;
    auto review_last = next == basis->keys.end() ? tick.tick : next->time.tick;
    if (interpolation != old_interpolation) {
        const auto first_ik = std::find_if(mode->keys.begin(), mode->keys.end(), [&config](const auto& key) {
            return key.value == config.ik_mode_value;
        });
        if (first_ik == mode->keys.end()) return Result::failure(invalid("the limb has no authored IK interval"));
        review_first = first_ik->time.tick;
        review_last = std::max(tick.tick, basis->keys.back().time.tick);
    }
    if (!erase.edits.empty()) {
        if (auto applied = workspace::apply_control_track_edits(*bundle, erase); !applied)
            return Result::failure(applied.error());
    }
    if (request) {
        const std::array target{request->target.x, request->target.y, request->target.z};
        const std::array pole{request->pole_direction.x, request->pole_direction.y, request->pole_direction.z};
        workspace::AnimateEditControlTracks set;
        set.expected_source_revision = store.revision();
        for (const auto& track : bundle->control_axis_tracks) {
            if (!limb_owns_track(config, track) || track.control == config.mode_control) continue;
            const double value = track.control == config.ik_target ? target[track.axis] : pole[track.axis];
            set.edits.push_back({track.control, track.axis, track.curve_digest, {tick, value, 0.0, 0.0}, true});
        }
        const auto current_digest = store.canonical_digest();
        if (!current_digest) return Result::failure(current_digest.error());
        set.expected_store_digest = current_digest.value();
        if (auto applied = workspace::apply_control_track_edits(*bundle, set); !applied)
            return Result::failure(applied.error());
    }
    if (interpolation != old_interpolation) {
        for (auto& track : bundle->control_axis_tracks) {
            if (!limb_owns_track(config, track) || track.control == config.mode_control) continue;
            track.curve.interpolation = interpolation;
            auto hash = track.curve.canonical_digest();
            if (!hash) return Result::failure(hash.error());
            track.curve_digest = hash.value();
        }
    }
    if (interpolation == motion::InterpolationKind::linear) {
        if (auto verified = validate_linear_ik_span(*bundle, accepted.limits, config, *mode, review_first, review_last); !verified)
            return Result::failure(verified.error());
    }
    store.advance_revision();
    auto evaluated = evaluate_owned_pose(store, accepted, document, character, tick, config.mode_control);
    if (!evaluated) return Result::failure(evaluated.error());
    const auto& sampled = evaluated.value().selected_ik;
    if (!sampled || !sampled->pole_vector)
        return Result::failure(invalid("edited controls did not produce a selected IK limb"));
    const auto effector = evaluated.value().pose.world.at(config.chain.effector).translation;
    const double residual = (effector - sampled->target).length();
    if (!std::isfinite(residual)) return Result::failure(invalid("the solved target residual is not finite"));

    auto result_bytes = store.serialize();
    auto authoring = config.canonical_digest();
    if (!authoring) return Result::failure(authoring.error());
    std::ostringstream evidence;
    evidence.imbue(std::locale::classic());
    evidence << "CARTO_IK_TARGET_KEY_1\n" << source_digest.value().hex() << '\n' << digest(result_bytes).hex()
        << '\n' << authoring.value().hex() << '\n' << character.value << ' ' << tick.tick << ' '
        << tick.ticks_per_second << ' ' << (request ? "set" : "remove") << '\n';
    return Result::success({std::move(result_bytes), digest(evidence.str()),
        IkTargetKeyPreview{{sampled->target, *sampled->pole_vector, interpolation}, effector, residual}});
}
core::Result<PreparedKey> prepare_fk_rotation_key(workspace::CharacterSourceStore store,
    const project::AcceptedAutorigBundle& accepted, const project::ProjectDocument& document,
    character::CharacterId character, character::RationalTime tick, const pose::IkFkAuthoring& config,
    const std::optional<FkRotationKeyValues>& request) {
    using Result = core::Result<PreparedKey>;
    if (auto valid = validate_workspace(store, accepted, document); !valid) return Result::failure(valid.error());
    if (!tick.validate() || store.revision().exhausted() || store.revision().next().exhausted())
        return Result::failure(invalid("FK editing requires an exact tick and available workspace revision"));
    if (request && std::any_of(request->radians.begin(), request->radians.end(), [](const auto& r) { return !r.finite(); }))
        return Result::failure(invalid("FK rotation angles must be finite"));
    auto* bundle = store.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    auto source_digest = store.canonical_digest();
    if (!source_digest) return Result::failure(source_digest.error());

    const auto mode = std::find_if(bundle->control_axis_tracks.begin(), bundle->control_axis_tracks.end(),
        [&](const auto& track) { return track.control == config.mode_control; });
    const auto first_tick = mode->curve.keys.front().time;
    auto state = mode->curve.sample(tick);
    if (!state || state.value() != config.fk_mode_value || tick.tick < first_tick.tick)
        return Result::failure(invalid("an FK pose can only be edited within the limb's authored FK span"));
    auto authored = std::find_if(bundle->control_axis_tracks.begin(), bundle->control_axis_tracks.end(),
        [&](const auto& track) { return limb_owns_fk_track(config, track); });
    if (!request && (tick.tick == first_tick.tick || authored == bundle->control_axis_tracks.end()))
        return Result::failure(invalid("FK removal requires a pose key after the initial pose"));
    std::optional<std::int64_t> next_pose;
    if (authored != bundle->control_axis_tracks.end()) {
        const auto next = std::upper_bound(authored->curve.keys.begin(), authored->curve.keys.end(), tick.tick,
            [](std::int64_t at, const auto& key) { return at < key.time.tick; });
        if (next != authored->curve.keys.end()) next_pose = next->time.tick;
    }
    for (const auto& mode_key : mode->curve.keys) {
        if (mode_key.time.tick < tick.tick || (next_pose && mode_key.time.tick >= *next_pose) ||
            mode_key.value != config.ik_mode_value) continue;
        return Result::failure(invalid("edit would change the FK basis for an existing IK switch at tick " +
            std::to_string(mode_key.time.tick)));
    }

    const auto joints = fk_joint_controls(config);
    workspace::AnimateEditControlTracks erase;
    erase.expected_source_revision = store.revision();
    erase.expected_store_digest = source_digest.value();
    for (const auto& track : bundle->control_axis_tracks) {
        if (!limb_owns_fk_track(config, track)) continue;
        const auto key = curve_key_at_or_after(track.curve, tick.tick);
        if (key != track.curve.keys.end() && key->time.tick == tick.tick)
            erase.edits.push_back({track.control, track.axis, track.curve_digest, *key, false});
    }
    if (!request && erase.edits.empty()) return Result::failure(invalid("there is no FK pose key at the requested tick"));
    // A replacement of the initial anchor cannot erase the curve's only key.
    // Replacing an existing group updates the candidate's checked curves in
    // place and re-hashes them before re-opening the staged workspace.
    if (request && authored == bundle->control_axis_tracks.end()) {
        if (bundle->control_axis_tracks.size() + 9U > workspace::CharacterSourceBundle::kMaxControlAxisTracks)
            return Result::failure(invalid("FK pose tracks exceed the workspace track budget"));
        std::set<std::uint64_t> curve_ids;
        for (const auto& track : bundle->control_axis_tracks) curve_ids.insert(track.curve.id.value);
        std::uint64_t next_id = 1U;
        for (const auto& [control, joint] : joints) {
            (void)joint;
            for (std::uint8_t axis = 3U; axis < 6U; ++axis) {
                while (curve_ids.contains(next_id)) ++next_id;
                motion::KeyedCurve curve;
                curve.id = {next_id++};
                curve.timebase_ticks_per_second = tick.ticks_per_second;
                curve.interpolation = motion::InterpolationKind::step;
                curve.keys.push_back({first_tick, 0.0, 0.0, 0.0});
                auto hash = curve.canonical_digest();
                if (!hash) return Result::failure(hash.error());
                bundle->control_axis_tracks.push_back({control, axis, workspace::ControlTrackRole::fk_rotation,
                    workspace::ControlTrackSpace::raw_control_value, document.source_namespace(),
                    accepted.reviewed.acceptance.mesh_revision, "joint-rest-local", config.rig_digest, config.graph_digest,
                    std::move(curve), hash.value()});
            }
        }
        std::sort(bundle->control_axis_tracks.begin(), bundle->control_axis_tracks.end(), [](const auto& a, const auto& b) {
            return std::pair{a.control, a.axis} < std::pair{b.control, b.axis};
        });
    }
    if (request) {
        for (std::size_t joint = 0U; joint < joints.size(); ++joint) {
            const auto& rotation = request->radians[joint];
            const std::array values{rotation.x, rotation.y, rotation.z};
            for (auto& track : bundle->control_axis_tracks) {
                if (track.role != workspace::ControlTrackRole::fk_rotation || track.control != joints[joint].first) continue;
                auto at = std::lower_bound(track.curve.keys.begin(), track.curve.keys.end(), tick.tick,
                    [](const auto& key, std::int64_t value) { return key.time.tick < value; });
                const motion::CurveKey key{tick, values[track.axis - 3U], 0.0, 0.0};
                if (at == track.curve.keys.end() || at->time.tick != tick.tick) track.curve.keys.insert(at, key);
                else *at = key;
                auto hash = track.curve.canonical_digest();
                if (!hash) return Result::failure(hash.error());
                track.curve_digest = hash.value();
            }
        }
    } else if (auto applied = workspace::apply_control_track_edits(*bundle, erase); !applied) {
        return Result::failure(applied.error());
    }
    store.advance_revision();
    auto evaluated = evaluate_owned_pose(store, accepted, document, character, tick, config.mode_control);
    if (!evaluated) return Result::failure(evaluated.error());
    if (!evaluated.value().selected_fk) return Result::failure(invalid("edited pose did not evaluate as FK"));
    auto result_bytes = store.serialize();
    std::ostringstream evidence;
    evidence.imbue(std::locale::classic());
    evidence << "CARTO_FK_ROTATION_KEY_1\n" << source_digest.value().hex() << '\n' << digest(result_bytes).hex()
        << '\n' << config.mode_control.value << ' ' << character.value << ' ' << tick.tick << ' '
        << tick.ticks_per_second << ' ' << (request ? "set" : "remove") << '\n';
    return Result::success({std::move(result_bytes), digest(evidence.str()), *evaluated.value().selected_fk});
}
} // namespace

core::Result<DispatchReceipt> HumanApplicationAccess::adopt_control_workspace(
    ApplicationSession& session, const AdoptControlWorkspaceRequest& request) {
    return session.adopt_control_workspace(HumanActionAdmission{}, request);
}

core::Result<DispatchReceipt> HumanApplicationAccess::accept_ik_fk_key(
    ApplicationSession& session, IkFkKeyReview& review, std::string justification) {
    return session.accept_ik_fk_key(HumanActionAdmission{}, review, std::move(justification));
}

core::Result<DispatchReceipt> ApplicationSession::adopt_control_workspace(
    HumanActionAdmission, const AdoptControlWorkspaceRequest& request) {
    if (std::locale() != std::locale::classic() || active_source_ != OperationSource::human ||
        !detail::justification_valid(request.justification) || !journal_)
        return core::Result<DispatchReceipt>::failure(invalid("workspace adoption requires a saved project and explicit human justification"));
    if (document_.control_workspace())
        return core::Result<DispatchReceipt>::failure(stale("project already owns a control workspace"));
    auto rig = accepted_autorig(request.rig_identity, request.expected_project_generation, request.expected_project_revision);
    if (!rig) return core::Result<DispatchReceipt>::failure(rig.error());
    const auto row = document_.accepted_autorigs().find(request.rig_identity);
    if (rig.value().record_revision != request.expected_rig_revision || row->second.digest != request.expected_rig_digest)
        return core::Result<DispatchReceipt>::failure(stale("accepted rig changed before workspace adoption"));
    auto store = workspace::CharacterSourceStore::deserialize(request.workspace_bytes);
    if (!store || store.value().serialize() != request.workspace_bytes)
        return core::Result<DispatchReceipt>::failure(invalid("workspace must use the current canonical codec"));
    if (auto r = validate_workspace(store.value(), rig.value().bundle, document_); !r)
        return core::Result<DispatchReceipt>::failure(r.error());
    const auto& bundle = store.value().bundles().begin()->second;
    auto remaining_linear_ticks = kMaxLinearReviewIntervals + 1U;
    for (const auto& config : rig.value().bundle.ik_fk) {
        const auto target = std::find_if(bundle.control_axis_tracks.begin(), bundle.control_axis_tracks.end(),
            [&config](const auto& track) { return track.control == config.ik_target; });
        if (target->curve.interpolation != motion::InterpolationKind::linear) continue;
        const auto mode = std::find_if(bundle.control_axis_tracks.begin(), bundle.control_axis_tracks.end(),
            [&config](const auto& track) { return track.control == config.mode_control; });
        const auto first_ik = std::find_if(mode->curve.keys.begin(), mode->curve.keys.end(), [&config](const auto& key) {
            return key.value == config.ik_mode_value;
        });
        if (first_ik == mode->curve.keys.end()) continue;
        const auto first = first_ik->time.tick;
        const auto last = target->curve.keys.back().time.tick;
        const auto intervals = static_cast<std::uint64_t>(last) - static_cast<std::uint64_t>(first);
        if (intervals >= remaining_linear_ticks)
            return core::Result<DispatchReceipt>::failure(invalid("detached linear IK tracks exceed the workspace review budget"));
        remaining_linear_ticks -= intervals + 1U;
        if (auto verified = validate_linear_ik_span(bundle, rig.value().bundle.limits, config, mode->curve, first, last); !verified)
            return core::Result<DispatchReceipt>::failure(verified.error());
    }
    project::ProjectDocument candidate = document_;
    auto staged = candidate.set_control_workspace({}, document_.source_namespace(), request.rig_identity,
        request.expected_rig_revision, request.expected_rig_digest, request.workspace_bytes, digest(request.workspace_bytes));
    if (!staged) return core::Result<DispatchReceipt>::failure(staged.error());
    if (candidate.serialize().size() > 128ULL * 1024ULL * 1024ULL)
        return core::Result<DispatchReceipt>::failure(invalid("adopted project would exceed its readable bound"));
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Adopt Control Workspace"),
        "Adopt Control Workspace source=" + digest(request.workspace_bytes).hex() +
        " rig=" + request.expected_rig_digest.hex() + " reason_hex=" + hex_text(request.justification));
}

core::Result<AdoptControlWorkspaceRequest> ApplicationSession::prepare_rest_control_workspace(
    std::string_view identity, character::CharacterId character_id, scene::ObjectId object,
    std::uint32_t ticks_per_second, std::uint64_t generation, core::Revision revision, std::string justification) const {
    using Result = core::Result<AdoptControlWorkspaceRequest>;
    const character::RationalTime zero{0, ticks_per_second};
    if (!journal_ || document_.control_workspace() || !character_id || !object || !zero.validate() ||
        !detail::justification_valid(justification)) {
        return Result::failure(invalid("initial workspace requires a saved project, fresh character ID, scene object, timebase and reason"));
    }
    const auto current = accepted_autorig(identity, generation, revision);
    if (!current) return Result::failure(current.error());
    const auto& accepted = current.value().bundle;
    const auto graph = kinematic::KinematicGraph::deserialize(accepted.reviewed.graph_bytes);
    if (!graph) return Result::failure(graph.error());
    if (graph.value().nodes().size() > weights::AutoWeightRecipe::kMaxSolverJoints)
        return Result::failure(invalid("control workspace exceeds the native AutoRig joint budget"));
    if (auto independent = detail::validate_independent_ik_fk_limbs(accepted.ik_fk, graph.value()); !independent)
        return Result::failure(independent.error());
    const auto& basis = accepted.ik_fk.front();
    const auto control_digest = accepted.rig.control_graph.canonical_digest();
    if (!control_digest) return Result::failure(control_digest.error());
    workspace::CharacterSourceBundle bundle;
    bundle.graph = graph.value();
    bundle.rig = accepted.rig;
    auto& source = bundle.definition;
    const auto& review = accepted.reviewed.acceptance;
    source.id = character_id;
    source.project_namespace = document_.source_namespace();
    source.source_revision = review.mesh_revision;
    source.source_digest = review.mesh_geometry_digest;
    source.root = object;
    source.mesh_refs = {review.source};
    source.rig = {accepted.rig.id, basis.graph_digest};
    source.control_graph = {accepted.rig.id, control_digest.value()};
    const auto coordinate_digest = character::coordinate_policy_digest(accepted.rig.rest_basis);
    if (!coordinate_digest) return Result::failure(coordinate_digest.error().with_context("initial workspace coordinate policy"));
    source.coordinate_policy_digest = coordinate_digest.value();
    const auto add_track = [&](character::ControlId id, std::uint8_t axis, workspace::ControlTrackRole role, double value) {
        const auto* control = accepted.rig.control_graph.find(id);
        if (!control || (control->allowed_axes & (1U << axis)) == 0U ||
            value < control->axis_minimum[axis] || value > control->axis_maximum[axis]) {
            return core::Result<void>::failure(invalid("initial rest value exceeds its declared control bound"));
        }
        motion::KeyedCurve curve;
        curve.id = {static_cast<std::uint64_t>(bundle.control_axis_tracks.size() + 1U)};
        curve.timebase_ticks_per_second = ticks_per_second;
        curve.interpolation = motion::InterpolationKind::step;
        curve.keys.push_back({zero, value, 0.0, 0.0});
        auto hash = curve.canonical_digest();
        if (!hash) return core::Result<void>::failure(hash.error());
        bundle.control_axis_tracks.push_back({id, axis, role, workspace::ControlTrackSpace::raw_control_value,
            source.project_namespace, source.source_revision, "graph-world", basis.rig_digest, basis.graph_digest,
            std::move(curve), hash.value()});
        return core::Result<void>::success();
    };
    for (const auto& config : accepted.ik_fk) {
        const auto matched = pose::propose_ik_fk_switch(config, accepted.rig, graph.value(), accepted.limits,
            pose::IkFkMode::ik, {});
        if (!matched) return Result::failure(matched.error().with_context("prepare limb " + std::to_string(config.mode_control.value)));
        const auto& values = matched.value().match.ik;
        if (!values.pole_vector) return Result::failure(invalid("an authored rest limb has no bend plane"));
        const std::array target{values.target.x, values.target.y, values.target.z};
        const std::array pole{values.pole_vector->x, values.pole_vector->y, values.pole_vector->z};
        for (std::uint8_t axis = 0U; axis < 3U; ++axis) {
            if (auto added = add_track(config.ik_target, axis, workspace::ControlTrackRole::ik_target, target[axis]); !added)
                return Result::failure(added.error());
            if (auto added = add_track(*config.ik_pole, axis, workspace::ControlTrackRole::ik_pole, pole[axis]); !added)
                return Result::failure(added.error());
        }
        if (auto added = add_track(config.mode_control, config.mode_axis, workspace::ControlTrackRole::ik_fk_mode, config.fk_mode_value);
                !added) return Result::failure(added.error());
    }
    std::sort(bundle.control_axis_tracks.begin(), bundle.control_axis_tracks.end(), [](const auto& a, const auto& b) {
        return std::pair{a.control, a.axis} < std::pair{b.control, b.axis};
    });
    workspace::CharacterSourceStore store;
    if (auto inserted = store.insert(std::move(bundle)); !inserted) return Result::failure(inserted.error());
    if (auto valid = validate_workspace(store, accepted, document_); !valid) return Result::failure(valid.error());
    return Result::success({generation, revision, std::string(identity), current.value().record_revision,
        current.value().record_digest, store.serialize(), std::move(justification)});
}

core::Result<IkFkKeyReview> ApplicationSession::review_ik_fk_key(
    std::string_view rig_identity, character::CharacterId character, character::RationalTime tick,
    std::uint64_t expected_generation, core::Revision expected_project_revision, character::ControlId chain_mode) const {
    return review_ik_fk_key_change(rig_identity, character, tick, tick, IkFkKeyChange::insert,
        expected_generation, expected_project_revision, chain_mode);
}

core::Result<IkFkKeyReview> ApplicationSession::review_ik_fk_key_edit(
    std::string_view rig_identity, character::CharacterId character, character::RationalTime source_tick,
    std::optional<character::RationalTime> destination_tick, std::uint64_t expected_generation,
    core::Revision expected_project_revision, character::ControlId chain_mode) const {
    return review_ik_fk_key_change(rig_identity, character, source_tick, destination_tick.value_or(source_tick),
        destination_tick ? IkFkKeyChange::move : IkFkKeyChange::remove, expected_generation, expected_project_revision, chain_mode);
}

core::Result<IkFkKeyReview> ApplicationSession::review_ik_target_key(
    std::string_view rig_identity, character::CharacterId character, character::RationalTime tick,
    std::optional<IkTargetKeyValues> controls, std::uint64_t expected_generation,
    core::Revision expected_project_revision, character::ControlId chain_mode) const {
    return review_ik_fk_key_change(rig_identity, character, tick, tick,
        controls ? IkFkKeyChange::set_target : IkFkKeyChange::remove_target,
        expected_generation, expected_project_revision, chain_mode, controls);
}

core::Result<IkFkKeyReview> ApplicationSession::review_fk_rotation_key(
    std::string_view rig_identity, character::CharacterId character, character::RationalTime tick,
    std::optional<FkRotationKeyValues> controls, std::uint64_t expected_generation,
    core::Revision expected_project_revision, character::ControlId chain_mode) const {
    return review_ik_fk_key_change(rig_identity, character, tick, tick,
        controls ? IkFkKeyChange::set_fk_rotation : IkFkKeyChange::remove_fk_rotation,
        expected_generation, expected_project_revision, chain_mode, std::nullopt, controls);
}

core::Result<IkFkKeyReview> ApplicationSession::review_ik_fk_key_change(
    std::string_view rig_identity, character::CharacterId character, character::RationalTime source_tick,
    character::RationalTime tick, IkFkKeyChange change, std::uint64_t expected_generation,
    core::Revision expected_project_revision, character::ControlId chain_mode,
    std::optional<IkTargetKeyValues> requested_target, std::optional<FkRotationKeyValues> requested_fk) const {
    using Result = core::Result<IkFkKeyReview>;
    if (std::locale() != std::locale::classic() || !ik_fk_review_identity_ || !document_.control_workspace())
        return Result::failure(invalid("project has no adopted control workspace"));
    auto rig = accepted_autorig(rig_identity, expected_generation, expected_project_revision);
    if (!rig) return Result::failure(rig.error());
    const auto& snapshot = *document_.control_workspace();
    const auto row = document_.accepted_autorigs().find(std::string(rig_identity));
    if (snapshot.source_namespace != document_.source_namespace() || snapshot.rig_identity != rig_identity ||
        snapshot.rig_revision != rig.value().record_revision || row == document_.accepted_autorigs().end() ||
        snapshot.rig_digest != row->second.digest)
        return Result::failure(stale("control workspace is bound to a different project or rig record"));
    auto store = workspace::CharacterSourceStore::deserialize(snapshot.bytes);
    if (!store || store.value().serialize() != snapshot.bytes || digest(snapshot.bytes) != snapshot.digest)
        return Result::failure(invalid("project control workspace failed integrity validation"));
    const auto* config = find_workspace_limb(rig.value().bundle, chain_mode);
    if (!config) return Result::failure(invalid("select a declared IK/FK mode control for this workspace"));
    auto prepared = [&]() -> core::Result<PreparedKey> {
        switch (change) {
        case IkFkKeyChange::insert:
            return prepare_key(std::move(store.value()), rig.value().bundle, document_, character, tick, *config);
        case IkFkKeyChange::move:
        case IkFkKeyChange::remove:
            return prepare_key_edit(std::move(store.value()), rig.value().bundle, document_, character, source_tick, tick, change, *config);
        case IkFkKeyChange::set_target:
        case IkFkKeyChange::remove_target:
            if (requested_target.has_value() == (change == IkFkKeyChange::set_target))
                return prepare_target_key(std::move(store.value()), rig.value().bundle, document_, character, tick, *config, requested_target);
            break;
        case IkFkKeyChange::set_fk_rotation:
        case IkFkKeyChange::remove_fk_rotation:
            if (requested_fk.has_value() == (change == IkFkKeyChange::set_fk_rotation))
                return prepare_fk_rotation_key(std::move(store.value()), rig.value().bundle, document_, character, tick, *config, requested_fk);
            break;
        }
        return core::Result<PreparedKey>::failure(invalid("invalid IK key operation or target payload"));
    }();
    if (!prepared) return Result::failure(prepared.error());
    IkFkKeyReview review;
    review.session_identity_ = ik_fk_review_identity_;
    review.generation_ = project_generation_;
    review.project_revision_ = document_.revision();
    review.workspace_revision_ = snapshot.revision;
    review.workspace_digest_ = snapshot.digest;
    review.rig_identity_ = std::string(rig_identity);
    review.rig_revision_ = rig.value().record_revision;
    review.rig_digest_ = row->second.digest;
    review.character_ = character;
    review.tick_ = tick;
    review.source_tick_ = source_tick;
    review.change_ = change;
    review.chain_mode_ = config->mode_control;
    review.requested_target_ = requested_target;
    review.requested_fk_ = requested_fk;
    std::ostringstream identity;
    identity.imbue(std::locale::classic());
    identity << "CARTO_PROJECT_IK_KEY_REVIEW_1\n" << std::quoted(document_.source_namespace()) << ' '
        << project_generation_ << ' ' << document_.revision().value() << ' ' << document_.scene().revision().value()
        << '\n' << std::quoted(review.rig_identity_) << ' ' << review.rig_revision_.value() << ' '
        << review.rig_digest_.hex() << '\n' << review.workspace_revision_.value() << ' '
        << review.workspace_digest_.hex() << '\n' << prepared.value().proposal_digest.hex() << '\n';
    if (change == IkFkKeyChange::move || change == IkFkKeyChange::remove) {
        identity << (change == IkFkKeyChange::move ? "move" : "remove") << ' ' << source_tick.tick << ' '
            << tick.tick << ' ' << tick.ticks_per_second << '\n' << digest(prepared.value().result_bytes).hex() << '\n';
    }
    review.proposal_digest_ = digest(identity.str());
    review.result_workspace_ = std::move(prepared.value().result_bytes);
    review.proposal_ = std::move(prepared.value().proposal);
    return Result::success(std::move(review));
}

core::Result<ControlWorkspaceView> ApplicationSession::control_workspace_source(
    std::uint64_t expected_generation, core::Revision expected_project_revision) const {
    using Result = core::Result<ControlWorkspaceView>;
    if (std::locale() != std::locale::classic())
        return Result::failure(invalid("control workspace requires the classic C++ locale"));
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision())
        return Result::failure(stale("control workspace read belongs to another project state"));
    if (!document_.control_workspace()) return Result::failure(invalid("project has no control workspace"));
    const auto& snapshot = *document_.control_workspace();
    auto store = workspace::CharacterSourceStore::deserialize(snapshot.bytes);
    if (!store || store.value().serialize() != snapshot.bytes || digest(snapshot.bytes) != snapshot.digest)
        return Result::failure(invalid("project control workspace failed integrity validation"));
    return Result::success({snapshot.revision, snapshot.digest, snapshot.source_namespace, snapshot.rig_identity,
        snapshot.rig_revision, snapshot.rig_digest, std::move(store.value())});
}

namespace {

core::Result<ControlWorkspaceSkinView> preview_accepted_skin(
    const project::ProjectDocument& document, const project::AcceptedAutorigBundle& accepted,
    const kinematic::KinematicGraph& graph, scene::ObjectId object_id, const pose::FkPose& evaluated) {
    using Result = core::Result<ControlWorkspaceSkinView>;
    const auto& acceptance = accepted.reviewed.acceptance;
    const auto asset = acceptance.source.asset_id;
    const auto mesh = document.meshes().find(asset);
    const auto* object = document.scene().find(object_id);
    if (!object || !object->visible || object->mesh_asset != asset || mesh == document.meshes().end() ||
        mesh->second.revision() != acceptance.mesh_revision)
        return Result::failure(stale("the control workspace source mesh must be current and visible for preview"));
    auto compiled = mesh->second.compile();
    if (!compiled) return Result::failure(compiled.error());
    auto deformation = weights::preview_skin_pose(accepted.effective_skin_binding(), graph,
        evaluated, compiled.value().positions);
    if (!deformation) return Result::failure(deformation.error());
    return Result::success({object->id, asset, acceptance.mesh_revision,
        std::move(compiled.value().indices), std::move(deformation).value()});
}

core::Result<ControlWorkspacePoseView> evaluate_skin_on_pose(
    const project::ProjectDocument& document, const project::AcceptedAutorigBundle& accepted,
    const workspace::CharacterSourceBundle& bundle, ControlWorkspacePoseView evaluated) {
    using Result = core::Result<ControlWorkspacePoseView>;
    auto skin = preview_accepted_skin(document, accepted, bundle.graph, bundle.definition.root, evaluated.pose);
    if (!skin) return Result::failure(skin.error());
    evaluated.skin = std::move(skin).value();
    return Result::success(std::move(evaluated));
}

core::Result<kinematic::JointCorrespondence> correspondence_for(const project::ProjectDocument& document,
    const project::AcceptedAutorigBundle& rig, const kinematic::KinematicGraph& graph) {
    using Result = core::Result<kinematic::JointCorrespondence>;
    const auto& source = rig.reviewed.acceptance;
    kinematic::JointCorrespondence result;
    result.source_namespace = document.source_namespace();
    result.mesh_asset = source.source.asset_id;
    result.mesh_revision = source.mesh_revision;
    result.mesh_digest = source.mesh_geometry_digest;
    for (const auto& [id, node] : graph.nodes()) {
        kinematic::JointIdentityRecord entry{id, std::to_string(id.value), node.parent, node.rest,
            {{result.mesh_revision, result.mesh_digest, 0U, node.rest}}};
        if (auto inserted = result.insert(std::move(entry)); !inserted) return Result::failure(inserted.error());
    }
    return Result::success(std::move(result));
}

} // namespace

core::Result<ControlWorkspacePoseView> ApplicationSession::evaluate_control_workspace_pose(
    std::string_view rig_identity, character::CharacterId character, character::RationalTime tick,
    std::uint64_t expected_generation, core::Revision expected_project_revision, bool include_skin,
    character::ControlId chain_mode) const {
    using Result = core::Result<ControlWorkspacePoseView>;
    auto rig = accepted_autorig(rig_identity, expected_generation, expected_project_revision);
    if (!rig) return Result::failure(rig.error());
    if (!document_.control_workspace()) return Result::failure(invalid("project has no control workspace"));
    const auto& binding = *document_.control_workspace();
    const auto row = document_.accepted_autorigs().find(std::string(rig_identity));
    if (binding.source_namespace != document_.source_namespace() || binding.rig_identity != rig_identity ||
        binding.rig_revision != rig.value().record_revision || row == document_.accepted_autorigs().end() ||
        binding.rig_digest != row->second.digest)
        return Result::failure(stale("control workspace is bound to a different project or rig record"));
    auto source = control_workspace_source(expected_generation, expected_project_revision);
    if (!source) return Result::failure(source.error());
    const auto& accepted = rig.value().bundle;
    auto evaluated = evaluate_owned_pose(source.value().source, accepted, document_, character, tick, chain_mode);
    if (!evaluated || !include_skin) return evaluated;

    return evaluate_skin_on_pose(document_, accepted, *source.value().source.find(character), std::move(evaluated).value());
}

core::Result<io::GltfRigAnimation> ApplicationSession::prepare_control_workspace_glb_animation(
    std::string_view rig_identity, character::CharacterId character, character::ControlId chain_mode,
    character::RationalTime first, std::int64_t last_tick, std::uint64_t expected_generation,
    core::Revision expected_project_revision) const {
    using Animation = io::GltfRigAnimation;
    using Result = core::Result<Animation>;
    const auto intervals = static_cast<std::uint64_t>(last_tick) - static_cast<std::uint64_t>(first.tick);
    if (!first.validate() || last_tick <= first.tick || intervals >= Animation::kMaxSamples)
        return Result::failure(invalid("animated GLB requires an inclusive interval of 2 to 481 exact ticks"));

    auto source = control_workspace_source(expected_generation, expected_project_revision);
    if (!source) return Result::failure(source.error());
    auto rig = accepted_autorig(rig_identity, expected_generation, expected_project_revision);
    if (!rig) return Result::failure(rig.error());
    const auto& workspace = source.value();
    const auto& accepted = rig.value().bundle;
    if (workspace.source_namespace != document_.source_namespace() || workspace.rig_identity != rig_identity ||
        workspace.rig_revision != rig.value().record_revision || workspace.rig_digest != rig.value().record_digest)
        return Result::failure(stale("control workspace is bound to a different project or rig record"));
    if (const auto valid = validate_workspace(workspace.source, accepted, document_); !valid)
        return Result::failure(valid.error());
    const auto* bundle = workspace.source.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    if (bundle->graph.nodes().size() > Animation::kMaxJointSamples / (intervals + 1U))
        return Result::failure(invalid("animated GLB exceeds the joint sample budget"));

    Animation animation;
    animation.source_digest_ = digest(document_.serialize());
    animation.object_ = bundle->definition.root;
    animation.rig_identity_ = rig_identity;
    animation.first_ = first;
    animation.samples_.resize(static_cast<std::size_t>(intervals + 1U));
    for (std::size_t offset = 0; offset < animation.samples_.size(); ++offset) {
        const character::RationalTime tick{first.tick + static_cast<std::int64_t>(offset), first.ticks_per_second};
        auto sampled = evaluate_owned_pose(workspace.source, accepted, document_, character, tick, chain_mode,
            &animation.samples_[offset], &workspace.digest);
        if (!sampled) return Result::failure(sampled.error().with_context("animated GLB tick " + std::to_string(tick.tick)));
    }
    return Result::success(std::move(animation));
}

core::Result<ControlWorkspacePoseView> ApplicationSession::preview_ik_fk_key_skin(const IkFkKeyReview& review) const {
    using Result = core::Result<ControlWorkspacePoseView>;
    if (!review.active() || review.session_identity_.lock() != ik_fk_review_identity_ ||
        review.generation_ != project_generation_ || review.project_revision_ != document_.revision() ||
        !document_.control_workspace() || document_.control_workspace()->revision != review.workspace_revision_ ||
        document_.control_workspace()->digest != review.workspace_digest_)
        return Result::failure(stale("the reviewed key is no longer current in this session"));
    auto rig = accepted_autorig(review.rig_identity_, review.generation_, review.project_revision_);
    if (!rig) return Result::failure(rig.error());
    if (rig.value().record_revision != review.rig_revision_ || rig.value().record_digest != review.rig_digest_)
        return Result::failure(stale("the reviewed key belongs to a different rig record"));
    auto staged = workspace::CharacterSourceStore::deserialize(review.result_workspace_);
    if (!staged) return Result::failure(staged.error());
    const auto& accepted = rig.value().bundle;
    auto evaluated = evaluate_owned_pose(staged.value(), accepted, document_, review.character_, review.tick_, review.chain_mode_);
    if (!evaluated) return evaluated;
    return evaluate_skin_on_pose(document_, accepted, *staged.value().find(review.character_), std::move(evaluated).value());
}

namespace {

struct WorkspaceRetargetBasis {
    ControlWorkspaceView workspace;
    AcceptedAutorigView source;
    AcceptedAutorigView target;
    kinematic::KinematicGraph target_graph;
    kinematic::JointCorrespondence source_rests;
    kinematic::JointCorrespondence target_rests;
    motion::RetargetPolicy policy;
};

core::Result<WorkspaceRetargetBasis> prepare_workspace_retarget_basis(
    const ApplicationSession& session, const project::ProjectDocument& document, std::string_view source_rig,
    character::CharacterId character, std::string_view target_rig, scene::ObjectId target_object,
    const motion::RetargetMap& mapping, double translation_scale, std::uint64_t expected_generation,
    core::Revision expected_project_revision) {
    using Result = core::Result<WorkspaceRetargetBasis>;
    if (auto valid = mapping.validate(); !valid) return Result::failure(valid.error());
    auto workspace = session.control_workspace_source(expected_generation, expected_project_revision);
    if (!workspace) return Result::failure(workspace.error());
    if (source_rig != workspace.value().rig_identity || target_rig == source_rig)
        return Result::failure(invalid("retargeting requires the workspace rig and a distinct accepted destination rig"));
    auto from = session.accepted_autorig(source_rig, expected_generation, expected_project_revision);
    auto to = session.accepted_autorig(target_rig, expected_generation, expected_project_revision);
    if (!from) return Result::failure(from.error());
    if (!to) return Result::failure(to.error());
    if (workspace.value().source_namespace != document.source_namespace() ||
        workspace.value().rig_revision != from.value().record_revision || workspace.value().rig_digest != from.value().record_digest ||
        from.value().bundle.rig.rest_basis != to.value().bundle.rig.rest_basis)
        return Result::failure(stale("retargeting requires a current workspace rig and compatible coordinate policies"));
    if (const auto valid = validate_workspace(workspace.value().source, from.value().bundle, document); !valid)
        return Result::failure(valid.error());
    const auto* bundle = workspace.value().source.find(character);
    if (!bundle) return Result::failure(stale("workspace character identity changed"));
    const auto* destination = document.scene().find(target_object);
    if (!destination || !destination->visible || destination->mesh_asset != to.value().bundle.effective_skin_binding().mesh_asset)
        return Result::failure(stale("selected destination does not own the current accepted skin"));
    auto target_graph = kinematic::KinematicGraph::deserialize(to.value().bundle.reviewed.graph_bytes);
    if (!target_graph) return Result::failure(target_graph.error());

    motion::RetargetPolicy policy;
    policy.translation_scale = translation_scale;
    for (const auto& pair : mapping.entries) {
        const auto* left = bundle->graph.find(pair.source);
        const auto* right = target_graph.value().find(pair.target);
        if (!left || !right) return Result::failure(invalid("joint mapping names a joint outside its accepted rig"));
        if (left->parent.has_value() != right->parent.has_value())
            return Result::failure(invalid("a mapped skeleton root must pair with the other skeleton root"));
        if (!left->parent) policy.root = pair.source;
    }
    if (const auto valid = policy.validate(); !valid) return Result::failure(valid.error());
    auto source_rests = correspondence_for(document, from.value().bundle, bundle->graph);
    auto target_rests = correspondence_for(document, to.value().bundle, target_graph.value());
    if (!source_rests) return Result::failure(source_rests.error());
    if (!target_rests) return Result::failure(target_rests.error());
    return Result::success({std::move(workspace).value(), std::move(from).value(), std::move(to).value(),
        std::move(target_graph).value(), std::move(source_rests).value(), std::move(target_rests).value(), policy});
}

core::Result<void> validate_retargeted_locals(const kinematic::KinematicGraph& graph,
    const kinematic::JointLimitSet& limits, const pose::LocalPose& locals) {
    using Result = core::Result<void>;
    for (const auto& [id, local] : locals) {
        const auto* node = graph.find(id);
        if (!node || !node->parent || !local.finite())
            return Result::failure(invalid("retargeted locals require existing non-root joints and finite transforms"));
        const auto* limit = limits.find(id);
        if (!limit) continue;
        const auto& rest = node->rest;
        const auto exceeds = [](core::Vec3d value, core::Vec3d low, core::Vec3d high) {
            constexpr double e = 1e-8;
            return !value.finite() || value.x < low.x - e || value.x > high.x + e ||
                value.y < low.y - e || value.y > high.y + e || value.z < low.z - e || value.z > high.z + e;
        };
        if ((limit->angular_enabled && exceeds(pose::to_euler_xyz(pose::inverse(rest.rotation) * local.rotation),
                 limit->angular_min, limit->angular_max)) ||
            (limit->linear_enabled && exceeds(local.translation - rest.translation, limit->linear_min, limit->linear_max)))
            return Result::failure(invalid("retargeted pose exceeds destination limits at joint " + std::to_string(id.value)));
    }
    return Result::success();
}

core::Result<motion::RetargetResult> retarget_workspace_sample(
    const WorkspaceRetargetBasis& basis, const project::ProjectDocument& document, character::CharacterId character,
    character::ControlId chain_mode, character::RationalTime tick, const motion::RetargetMap& mapping) {
    using Result = core::Result<motion::RetargetResult>;
    motion::PoseSample sample;
    sample.time = tick;
    const auto evaluated = evaluate_owned_pose(basis.workspace.source, basis.source.bundle, document, character,
        tick, chain_mode, &sample.locals, &basis.workspace.digest);
    if (!evaluated) return Result::failure(evaluated.error());
    const auto& source_bundle = *basis.workspace.source.find(character);
    for (const auto& [id, node] : source_bundle.graph.nodes()) sample.locals.try_emplace(id, node.rest);
    auto retarget = motion::retarget_pose(basis.source_rests, basis.target_rests, mapping, basis.policy, sample);
    if (!retarget) return Result::failure(retarget.error());
    if (const auto valid = validate_retargeted_locals(basis.target_graph, basis.target.bundle.limits,
            retarget.value().pose.destination.locals); !valid)
        return Result::failure(valid.error());
    return retarget;
}

} // namespace

core::Result<ControlWorkspaceRetargetView> ApplicationSession::preview_control_workspace_retarget(
    std::string_view source_rig, character::CharacterId character, character::RationalTime tick,
    character::ControlId chain_mode, std::string_view target_rig, scene::ObjectId target_object,
    const motion::RetargetMap& mapping, double translation_scale, std::uint64_t expected_generation,
    core::Revision expected_project_revision) const {
    using Result = core::Result<ControlWorkspaceRetargetView>;
    auto basis = prepare_workspace_retarget_basis(*this, document_, source_rig, character, target_rig, target_object,
        mapping, translation_scale, expected_generation, expected_project_revision);
    if (!basis) return Result::failure(basis.error());
    auto retarget = retarget_workspace_sample(basis.value(), document_, character, chain_mode, tick, mapping);
    if (!retarget) return Result::failure(retarget.error());
    auto target_pose = pose::evaluate_fk(basis.value().target_graph, retarget.value().pose.destination.locals);
    if (!target_pose) return Result::failure(target_pose.error());
    auto skin = preview_accepted_skin(document_, basis.value().target.bundle, basis.value().target_graph, target_object, target_pose.value());
    if (!skin) return Result::failure(skin.error());
    return Result::success({std::move(skin).value(), std::move(retarget).value()});
}

core::Result<io::GltfRigAnimation> ApplicationSession::prepare_control_workspace_retarget_glb_animation(
    std::string_view source_rig, character::CharacterId character, character::ControlId chain_mode,
    character::RationalTime first, std::int64_t last_tick, std::string_view target_rig, scene::ObjectId target_object,
    const motion::RetargetMap& mapping, double translation_scale, std::uint64_t expected_generation,
    core::Revision expected_project_revision) const {
    using Animation = io::GltfRigAnimation;
    using Result = core::Result<Animation>;
    const auto intervals = static_cast<std::uint64_t>(last_tick) - static_cast<std::uint64_t>(first.tick);
    if (!first.validate() || last_tick <= first.tick || intervals >= Animation::kMaxSamples)
        return Result::failure(invalid("retargeted GLB requires an inclusive interval of 2 to 481 exact ticks"));
    auto prepared = prepare_workspace_retarget_basis(*this, document_, source_rig, character, target_rig, target_object,
        mapping, translation_scale, expected_generation, expected_project_revision);
    if (!prepared) return Result::failure(prepared.error());
    const auto& basis = prepared.value();
    const auto& source_graph = basis.workspace.source.find(character)->graph;
    const auto max_joints = Animation::kMaxJointSamples / (intervals + 1U);
    if (source_graph.nodes().size() > max_joints || basis.target_graph.nodes().size() > max_joints)
        return Result::failure(invalid("retargeted GLB exceeds the joint sample budget"));

    Animation animation;
    animation.source_digest_ = digest(document_.serialize());
    animation.object_ = target_object;
    animation.rig_identity_ = target_rig;
    animation.first_ = first;
    animation.samples_.reserve(static_cast<std::size_t>(intervals + 1U));
    auto& provenance = animation.retarget_.emplace();
    provenance.source_rig = source_rig;
    provenance.workspace_digest = basis.workspace.digest;
    provenance.source_rig_digest = basis.source.record_digest;
    provenance.destination_rig_digest = basis.target.record_digest;
    provenance.mapping = mapping;
    provenance.policy = basis.policy;
    for (std::uint64_t offset = 0U; offset <= intervals; ++offset) {
        const character::RationalTime tick{first.tick + static_cast<std::int64_t>(offset), first.ticks_per_second};
        auto sampled = retarget_workspace_sample(basis, document_, character, chain_mode, tick, mapping);
        if (!sampled) return Result::failure(invalid("Retarget at tick " + std::to_string(tick.tick) + " failed: " + sampled.error().message));
        auto& sample = sampled.value();
        auto& receipt = provenance.interval_receipt;
        if (offset == 0U) receipt = std::move(sample.receipt);
        else {
            receipt.max_position_residual = std::max(receipt.max_position_residual, sample.receipt.max_position_residual);
            receipt.max_orientation_residual = std::max(receipt.max_orientation_residual, sample.receipt.max_orientation_residual);
        }
        if (const auto& root = sample.pose.root_proposal) {
            if (!provenance.root_proposal) provenance.root_proposal.emplace();
            provenance.root_proposal->times.push_back(root->times.front());
            provenance.root_proposal->translations.push_back(root->translations.front());
            provenance.root_proposal->rotations.push_back(root->rotations.front());
        }
        animation.samples_.push_back(std::move(sample.pose.destination.locals));
    }
    if (provenance.root_proposal) {
        if (provenance.root_proposal->times.size() != animation.samples_.size())
            return Result::failure(invalid("retargeted GLB root proposal does not cover the entire interval"));
        if (const auto valid = provenance.root_proposal->validate(); !valid) return Result::failure(valid.error());
    }
    if (const auto refreshed = provenance.interval_receipt.refresh_digest(); !refreshed)
        return Result::failure(refreshed.error());
    return Result::success(std::move(animation));
}

core::Result<DispatchReceipt> ApplicationSession::save_retarget_clip(std::string name, const io::GltfRigAnimation& prepared,
    std::uint64_t expected_generation, core::Revision expected_project_revision, std::string justification) {
    using Result = core::Result<DispatchReceipt>;
    if (active_source_ != OperationSource::human || !journal_ || !detail::justification_valid(justification))
        return Result::failure(invalid("saving a retarget clip requires a human authoring reason and an active project journal"));
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision() ||
        prepared.source_digest() != digest(document_.serialize()))
        return Result::failure(stale("the prepared retarget clip belongs to a different project state"));
    const auto& lineage = prepared.retarget();
    if (!lineage || prepared.saved_clip()) return Result::failure(invalid("prepare a new retarget interval before saving it"));
    project::RetargetClip clip;
    clip.source_namespace = document_.source_namespace();
    clip.source_rig = lineage->source_rig;
    clip.destination_rig = prepared.rig_identity();
    clip.workspace_digest = lineage->workspace_digest;
    clip.source_rig_digest = lineage->source_rig_digest;
    clip.destination_rig_digest = lineage->destination_rig_digest;
    clip.object = prepared.object();
    clip.first = prepared.first();
    clip.baked_first_tick = clip.first.tick;
    clip.baked_samples = prepared.samples().size();
    clip.mapping = lineage->mapping;
    clip.policy = lineage->policy;
    clip.bake_receipt = lineage->interval_receipt;
    clip.root_proposal = lineage->root_proposal;
    clip.samples = prepared.samples();
    auto candidate = document_;
    const auto inserted = candidate.insert_retarget_clip(name, clip);
    if (!inserted) return Result::failure(inserted.error());
    if (candidate.serialize().size() > CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES)
        return Result::failure(invalid("retarget clip would exceed the readable project size"));
    const auto hash = candidate.retarget_clips().at(name).digest.hex();
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Save Retarget Clip"),
        "Save Retarget Clip name=" + name + " clip=" + hash + " reason_hex=" + hex_text(justification));
}

core::Result<RetargetClipRange> ApplicationSession::retarget_clip_range(std::string_view name,
    std::uint64_t expected_generation, core::Revision expected_project_revision) const {
    using Result = core::Result<RetargetClipRange>;
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision())
        return Result::failure(stale("retarget clip belongs to a different project state"));
    const auto found = document_.retarget_clips().find(std::string(name));
    if (found == document_.retarget_clips().end()) return Result::failure(invalid("the project has no clip with that name"));
    const auto clip = project::RetargetClip::deserialize(found->second.bytes);
    if (!clip) return Result::failure(clip.error());
    return Result::success({found->second.revision, clip.value().first,
        clip.value().first.tick + static_cast<std::int64_t>(clip.value().samples.size() - 1U), clip.value().object,
        clip.value().layers});
}

std::vector<std::string> ApplicationSession::retarget_clip_names(std::uint64_t expected_generation,
    core::Revision expected_project_revision) const {
    std::vector<std::string> names;
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision()) return names;
    names.reserve(document_.retarget_clips().size());
    for (const auto& entry : document_.retarget_clips()) names.push_back(entry.first);
    return names;
}

namespace {

struct ClipLayerSource {
    project::RetargetClip clip;
    assets::Sha256Digest digest;
};

using ClipLayerSources = std::map<std::string, ClipLayerSource>;

core::Result<ClipLayerSource> read_clip_layer_source(const project::ProjectDocument& document, const std::string& identity) {
    using Result = core::Result<ClipLayerSource>;
    const auto found = document.retarget_clips().find(identity);
    if (found == document.retarget_clips().end()) return Result::failure(stale("layer source clip is missing: " + identity));
    auto clip = project::RetargetClip::deserialize(found->second.bytes);
    if (!clip) return Result::failure(clip.error());
    const auto pin = clip.value().unlayered_digest();
    if (!pin) return Result::failure(pin.error());
    return Result::success({std::move(clip).value(), pin.value()});
}

core::Result<ClipLayerSources> resolve_clip_layers(const project::ProjectDocument& document,
    const project::RetargetClip& clip, std::optional<std::int64_t> tick = {}) {
    using Result = core::Result<ClipLayerSources>;
    ClipLayerSources sources;
    for (const auto& layer : clip.layers) {
        if (layer.muted || layer.weight == 0.0 || (tick && (*tick < layer.first || *tick > layer.last))) continue;
        auto found = sources.find(layer.source_clip);
        if (found == sources.end()) {
            auto source = read_clip_layer_source(document, layer.source_clip);
            if (!source) return Result::failure(source.error().with_context(layer.name));
            found = sources.emplace(layer.source_clip, std::move(source).value()).first;
        }
        const auto& source = found->second.clip;
        if (found->second.digest != layer.source_samples_digest || source.source_namespace != clip.source_namespace ||
            source.destination_rig != clip.destination_rig || source.destination_rig_digest != clip.destination_rig_digest ||
            source.object != clip.object || source.first.ticks_per_second != clip.first.ticks_per_second)
            return Result::failure(stale("layer source clip, rig, destination or timebase changed: " + layer.name));
        const auto source_last = source.first.tick + static_cast<std::int64_t>(source.samples.size() - 1U);
        if (layer.source_first < source.first.tick || layer.source_first + (layer.last - layer.first) > source_last ||
            (layer.kind == motion::LayerKind::additive &&
                (layer.additive_reference < source.first.tick || layer.additive_reference > source_last)))
            return Result::failure(invalid("layer source or additive reference is outside its clip: " + layer.name));
        if (std::any_of(layer.joints.begin(), layer.joints.end(), [&](auto joint) { return !source.samples.front().contains(joint); }))
            return Result::failure(invalid("layer mask names a joint outside its source pose: " + layer.name));
    }
    return Result::success(std::move(sources));
}

core::Result<pose::LocalPose> compose_clip_layers(const project::RetargetClip& clip, const ClipLayerSources& sources,
    const kinematic::KinematicGraph& graph, std::size_t offset) {
    using Result = core::Result<pose::LocalPose>;
    auto composed = clip.samples[offset];
    const auto tick = clip.first.tick + static_cast<std::int64_t>(offset);
    for (const auto& layer : clip.layers) {
        if (layer.muted || layer.weight == 0.0 || tick < layer.first || tick > layer.last) continue;
        const auto& source = sources.at(layer.source_clip).clip;
        const auto source_tick = layer.source_first + (tick - layer.first);
        const auto& source_pose = source.samples[static_cast<std::size_t>(source_tick - source.first.tick)];
        const bool additive = layer.kind == motion::LayerKind::additive;
        const auto* reference = additive ? &source.samples[static_cast<std::size_t>(layer.additive_reference - source.first.tick)] : nullptr;
        for (const auto& [joint, value] : source_pose) {
            if (!layer.joints.empty() && !std::binary_search(layer.joints.begin(), layer.joints.end(), joint)) continue;
            const auto* node = graph.find(joint);
            if (!node || !node->parent) return Result::failure(invalid("layer addresses a missing or root joint"));
            auto& local = composed.try_emplace(joint, node->rest).first->second;
            if (additive) {
                const auto& rest = reference->at(joint);
                if (rest.scale.x <= 0.0 || rest.scale.y <= 0.0 || rest.scale.z <= 0.0 ||
                    value.scale.x <= 0.0 || value.scale.y <= 0.0 || value.scale.z <= 0.0)
                    return Result::failure(invalid("additive layer requires positive source and reference joint scales"));
                local.translation = local.translation + (value.translation - rest.translation) * layer.weight;
                const auto delta = pose::inverse(rest.rotation) * value.rotation;
                local.rotation = (local.rotation * pose::nlerp(core::Quaternion::identity(), delta, layer.weight)).normalized();
                const core::Vec3d scale{value.scale.x / rest.scale.x, value.scale.y / rest.scale.y, value.scale.z / rest.scale.z};
                const core::Vec3d one{1.0, 1.0, 1.0};
                local.scale = core::componentwise_multiply(local.scale, one + (scale - one) * layer.weight);
            } else {
                local.translation = local.translation + (value.translation - local.translation) * layer.weight;
                local.rotation = pose::nlerp(local.rotation, value.rotation, layer.weight);
                local.scale = local.scale + (value.scale - local.scale) * layer.weight;
            }
            if (!local.finite() || local.scale.x == 0.0 || local.scale.y == 0.0 || local.scale.z == 0.0)
                return Result::failure(invalid("layer composition produced an invalid joint frame"));
        }
    }
    return Result::success(std::move(composed));
}

core::Result<std::vector<pose::LocalPose>> compose_clip_interval(const project::ProjectDocument& document,
    const project::RetargetClip& clip, const kinematic::KinematicGraph& graph, const kinematic::JointLimitSet& limits) {
    using Result = core::Result<std::vector<pose::LocalPose>>;
    const auto sources = resolve_clip_layers(document, clip);
    if (!sources) return Result::failure(sources.error());
    std::vector<pose::LocalPose> result;
    result.reserve(clip.samples.size());
    std::size_t joint_samples = 0U;
    for (std::size_t offset = 0U; offset < clip.samples.size(); ++offset) {
        auto sample = compose_clip_layers(clip, sources.value(), graph, offset);
        if (!sample) return Result::failure(sample.error());
        if (const auto valid = validate_retargeted_locals(graph, limits, sample.value()); !valid)
            return Result::failure(valid.error());
        joint_samples += sample.value().size();
        if (joint_samples > project::RetargetClip::kMaxJointSamples)
            return Result::failure(invalid("layered clip exceeds its joint sample budget"));
        result.push_back(std::move(sample).value());
    }
    return Result::success(std::move(result));
}

} // namespace

core::Result<ControlWorkspaceSkinView> ApplicationSession::preview_saved_retarget_clip(std::string_view name, std::int64_t tick,
    std::uint64_t expected_generation, core::Revision expected_project_revision) const {
    using Result = core::Result<ControlWorkspaceSkinView>;
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision())
        return Result::failure(stale("retarget clip belongs to a different project state"));
    const auto found = document_.retarget_clips().find(std::string(name));
    if (found == document_.retarget_clips().end()) return Result::failure(invalid("the project has no clip with that name"));
    const auto decoded = project::RetargetClip::deserialize(found->second.bytes);
    if (!decoded) return Result::failure(decoded.error());
    const auto& clip = decoded.value();
    const auto offset = static_cast<std::uint64_t>(tick) - static_cast<std::uint64_t>(clip.first.tick);
    if (tick < clip.first.tick || offset >= clip.samples.size()) return Result::failure(invalid("tick is outside the saved clip"));
    const auto rig = accepted_autorig(clip.destination_rig, expected_generation, expected_project_revision);
    if (!rig) return Result::failure(rig.error());
    if (rig.value().record_digest != clip.destination_rig_digest) return Result::failure(stale("the clip's destination rig changed"));
    const auto graph = kinematic::KinematicGraph::deserialize(rig.value().bundle.reviewed.graph_bytes);
    if (!graph) return Result::failure(graph.error());
    const auto sources = resolve_clip_layers(document_, clip, tick);
    if (!sources) return Result::failure(sources.error());
    const auto composed = compose_clip_layers(clip, sources.value(), graph.value(), static_cast<std::size_t>(offset));
    if (!composed) return Result::failure(composed.error());
    const auto& locals = composed.value();
    if (const auto valid = validate_retargeted_locals(graph.value(), rig.value().bundle.limits, locals); !valid)
        return Result::failure(valid.error());
    const auto evaluated = pose::evaluate_fk(graph.value(), locals);
    if (!evaluated) return Result::failure(evaluated.error());
    return preview_accepted_skin(document_, rig.value().bundle, graph.value(), clip.object, evaluated.value());
}

core::Result<io::GltfRigAnimation> ApplicationSession::prepare_saved_retarget_glb_animation(std::string_view name,
    std::uint64_t expected_generation, core::Revision expected_project_revision) const {
    using Result = core::Result<io::GltfRigAnimation>;
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision())
        return Result::failure(stale("retarget clip belongs to a different project state"));
    const auto found = document_.retarget_clips().find(std::string(name));
    if (found == document_.retarget_clips().end()) return Result::failure(invalid("the project has no clip with that name"));
    auto decoded = project::RetargetClip::deserialize(found->second.bytes);
    if (!decoded) return Result::failure(decoded.error());
    auto& clip = decoded.value();
    const auto rig = accepted_autorig(clip.destination_rig, expected_generation, expected_project_revision);
    if (!rig) return Result::failure(rig.error());
    if (rig.value().record_digest != clip.destination_rig_digest) return Result::failure(stale("the clip's destination rig changed"));
    const auto graph = kinematic::KinematicGraph::deserialize(rig.value().bundle.reviewed.graph_bytes);
    if (!graph) return Result::failure(graph.error());
    auto samples = compose_clip_interval(document_, clip, graph.value(), rig.value().bundle.limits);
    if (!samples) return Result::failure(samples.error());
    io::GltfRigAnimation animation;
    animation.source_digest_ = digest(document_.serialize());
    animation.object_ = clip.object;
    animation.rig_identity_ = std::move(clip.destination_rig);
    animation.first_ = clip.first;
    animation.samples_ = std::move(samples).value();
    animation.retarget_ = io::GltfRetargetLineage{std::move(clip.source_rig), clip.workspace_digest, clip.source_rig_digest,
        clip.destination_rig_digest, std::move(clip.mapping), clip.policy, std::move(clip.bake_receipt), std::move(clip.root_proposal)};
    animation.saved_clip_ = io::GltfSavedClipPin{std::string(name), found->second.digest, clip.baked_first_tick, clip.baked_samples};
    return Result::success(std::move(animation));
}

core::Result<DispatchReceipt> ApplicationSession::trim_retarget_clip(std::string_view name, core::Revision clip_revision,
    std::int64_t first, std::int64_t last, std::uint64_t expected_generation,
    core::Revision expected_project_revision, std::string justification) {
    using Result = core::Result<DispatchReceipt>;
    if (active_source_ != OperationSource::human || !journal_ || !detail::justification_valid(justification))
        return Result::failure(invalid("trimming a retarget clip requires a human authoring reason and an active project journal"));
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision())
        return Result::failure(stale("retarget clip belongs to a different project state"));
    auto candidate = document_;
    const std::string identity(name);
    const auto trimmed = candidate.trim_retarget_clip(identity, clip_revision, first, last);
    if (!trimmed) return Result::failure(trimmed.error());
    if (candidate.serialize().size() > CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES)
        return Result::failure(invalid("trimmed clip would exceed the readable project size"));
    const auto before = document_.retarget_clips().at(identity).digest.hex();
    const auto after = candidate.retarget_clips().at(identity).digest.hex();
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Trim Retarget Clip"),
        "Trim Retarget Clip name=" + identity + " before=" + before + " after=" + after + " reason_hex=" + hex_text(justification));
}

core::Result<DispatchReceipt> ApplicationSession::set_retarget_clip_layers(std::string_view name,
    core::Revision clip_revision, std::vector<project::RetargetClipLayer> layers, std::uint64_t expected_generation,
    core::Revision expected_project_revision, std::string justification) {
    using Result = core::Result<DispatchReceipt>;
    if (active_source_ != OperationSource::human || !journal_ || !detail::justification_valid(justification))
        return Result::failure(invalid("editing retarget layers requires a human authoring reason and an active project journal"));
    if (expected_generation != project_generation_ || expected_project_revision != document_.revision())
        return Result::failure(stale("retarget clip belongs to a different project state"));
    const std::string identity(name);
    const auto found = document_.retarget_clips().find(identity);
    if (found == document_.retarget_clips().end() || found->second.revision != clip_revision)
        return Result::failure(stale("retarget clip revision changed"));
    if (layers.size() > project::RetargetClip::kMaxLayers)
        return Result::failure(invalid("retarget clip exceeds its layer limit"));
    auto decoded = project::RetargetClip::deserialize(found->second.bytes);
    if (!decoded) return Result::failure(decoded.error());
    auto& clip = decoded.value();
    for (auto& layer : layers) {
        if (!layer.source_samples_digest.is_zero()) continue;
        const auto source = read_clip_layer_source(document_, layer.source_clip);
        if (!source) return Result::failure(source.error());
        layer.source_samples_digest = source.value().digest;
    }
    clip.layers = layers;
    if (const auto valid = clip.validate(); !valid) return Result::failure(valid.error());
    const auto rig = accepted_autorig(clip.destination_rig, expected_generation, expected_project_revision);
    if (!rig) return Result::failure(rig.error());
    if (rig.value().record_digest != clip.destination_rig_digest) return Result::failure(stale("the clip's destination rig changed"));
    const auto graph = kinematic::KinematicGraph::deserialize(rig.value().bundle.reviewed.graph_bytes);
    if (!graph) return Result::failure(graph.error());
    const auto composed = compose_clip_interval(document_, clip, graph.value(), rig.value().bundle.limits);
    if (!composed) return Result::failure(composed.error());
    auto candidate = document_;
    const auto changed = candidate.set_retarget_clip_layers(identity, clip_revision, std::move(layers));
    if (!changed) return Result::failure(changed.error());
    if (candidate.serialize().size() > CARTOGRAPHER_PROJECT_TEXT_LIMIT_BYTES)
        return Result::failure(invalid("layered clip would exceed the readable project size"));
    const auto after = candidate.retarget_clips().at(identity).digest.hex();
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Edit Retarget Layers"),
        "Edit Retarget Layers name=" + identity + " before=" + found->second.digest.hex() +
        " after=" + after + " reason_hex=" + hex_text(justification));
}

core::Result<DispatchReceipt> ApplicationSession::accept_ik_fk_key(
    HumanActionAdmission, IkFkKeyReview& review, std::string justification) {
    const auto session = review.session_identity_.lock();
    if (std::locale() != std::locale::classic() || !review.active() || !session || session != ik_fk_review_identity_ ||
        active_source_ != OperationSource::human || !journal_ || !detail::justification_valid(justification))
        return core::Result<DispatchReceipt>::failure(invalid("key acceptance requires an active same-session human review and saved journal"));
    if (review.generation_ != project_generation_ || review.project_revision_ != document_.revision() ||
        !document_.control_workspace() || document_.control_workspace()->revision != review.workspace_revision_ ||
        document_.control_workspace()->digest != review.workspace_digest_)
        return core::Result<DispatchReceipt>::failure(stale("reviewed project or workspace has changed"));
    auto checked = review_ik_fk_key_change(review.rig_identity_, review.character_, review.source_tick_, review.tick_,
        review.change_, review.generation_, review.project_revision_, review.chain_mode_, review.requested_target_, review.requested_fk_);
    if (!checked) return core::Result<DispatchReceipt>::failure(checked.error());
    if (checked.value().rig_revision_ != review.rig_revision_ || checked.value().rig_digest_ != review.rig_digest_ ||
        checked.value().proposal_digest_ != review.proposal_digest_ || checked.value().result_workspace_ != review.result_workspace_)
        return core::Result<DispatchReceipt>::failure(stale("reviewed key proposal no longer reproduces"));
    project::ProjectDocument candidate = document_;
    auto staged = candidate.set_control_workspace(review.workspace_revision_, document_.source_namespace(),
        review.rig_identity_, review.rig_revision_, review.rig_digest_, review.result_workspace_, digest(review.result_workspace_));
    if (!staged) return core::Result<DispatchReceipt>::failure(staged.error());
    if (candidate.serialize().size() > 128ULL * 1024ULL * 1024ULL)
        return core::Result<DispatchReceipt>::failure(invalid("keyed project would exceed its readable bound"));
    editor::ProjectCommandAdmission admission;
    std::string label;
    switch (review.change_) {
    case IkFkKeyChange::insert: label = "Accept IK/FK Keys"; break;
    case IkFkKeyChange::move: label = "Move IK/FK Keys"; break;
    case IkFkKeyChange::remove: label = "Remove IK/FK Keys"; break;
    case IkFkKeyChange::set_target: label = "Set IK Target Keys"; break;
    case IkFkKeyChange::remove_target: label = "Remove IK Target Keys"; break;
    case IkFkKeyChange::set_fk_rotation: label = "Set FK Rotation Keys"; break;
    case IkFkKeyChange::remove_fk_rotation: label = "Remove FK Rotation Keys"; break;
    }
    auto result = execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), label),
        label + " proposal=" + review.proposal_digest_.hex() + " workspace=" +
        review.workspace_digest_.hex() + " result=" + digest(review.result_workspace_).hex() +
        " mode_control=" + std::to_string(review.chain_mode_.value) + " reason_hex=" + hex_text(justification));
    if (result) review.cancel();
    return result;
}
} // namespace carto::application
