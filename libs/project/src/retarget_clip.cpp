#include <carto/project/retarget_clip.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>

namespace carto::project {
namespace {

core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}

bool digest(std::istream& input, assets::Sha256Digest& result) {
    std::string text;
    if (!(input >> text)) return false;
    const auto parsed = assets::Sha256Digest::from_hex(text);
    if (!parsed) return false;
    result = parsed.value();
    return true;
}

bool read_joints(std::istream& input, std::vector<kinematic::JointId>& joints) {
    std::size_t count = 0U;
    if (!(input >> count) || count > motion::RetargetReceipt::kMaxJoints) return false;
    joints.resize(count);
    for (auto& joint : joints) if (!(input >> joint.value)) return false;
    return true;
}

void write_joints(std::ostream& output, const std::vector<kinematic::JointId>& joints) {
    output << joints.size();
    for (const auto joint : joints) output << ' ' << joint.value;
    output << '\n';
}

} // namespace

core::Result<void> RetargetClip::validate() const {
    using Result = core::Result<void>;
    const auto fail = [](const char* message) { return Result::failure(invalid(message)); };
    const auto valid_text = [](std::string_view text) {
        return !text.empty() && text.size() <= 128U && std::all_of(text.begin(), text.end(), [](unsigned char c) {
            return c >= 0x21U && c < 0x7fU;
        });
    };
    const auto maximum_tick = std::numeric_limits<std::int64_t>::max();
    if (!valid_text(source_namespace) || !valid_text(source_rig) || !valid_text(destination_rig) ||
        source_rig == destination_rig || !object || workspace_digest.is_zero() || source_rig_digest.is_zero() ||
        destination_rig_digest.is_zero() || !first.validate() || samples.size() < 2U || samples.size() > kMaxSamples ||
        baked_samples < samples.size() || baked_samples > kMaxSamples || first.tick < baked_first_tick ||
        baked_first_tick > maximum_tick - static_cast<std::int64_t>(baked_samples - 1U) ||
        first.tick > maximum_tick - static_cast<std::int64_t>(samples.size() - 1U) ||
        first.tick + static_cast<std::int64_t>(samples.size() - 1U) >
            baked_first_tick + static_cast<std::int64_t>(baked_samples - 1U))
        return fail("retarget clip identity or interval is invalid");
    const auto mapping_digest = mapping.canonical_digest();
    const auto policy_digest = policy.canonical_digest();
    if (!mapping_digest || mapping_digest.value() != bake_receipt.map_digest ||
        !policy_digest || policy_digest.value() != bake_receipt.policy_digest ||
        policy.root_motion != character::RootMotionPolicy::proposal_only || !bake_receipt.validate() ||
        mapping.entries.size() != bake_receipt.mapped_joint_count)
        return fail("retarget clip map, policy or bake receipt is invalid");
    auto receipt = bake_receipt;
    if (!receipt.refresh_digest() || receipt.receipt_digest != bake_receipt.receipt_digest)
        return fail("retarget clip bake receipt digest does not match its evidence");
    std::set<kinematic::JointId> animated;
    for (const auto& pair : mapping.entries) if (pair.source != policy.root) animated.insert(pair.target);
    if (animated.empty() || animated.size() > kMaxJointSamples / samples.size())
        return fail("retarget clip has no animated joints or exceeds its sample budget");
    for (const auto& sample : samples) {
        if (sample.size() != animated.size()) return fail("retarget clip sample is missing mapped joints");
        for (const auto& [joint, local] : sample) {
            if (!animated.contains(joint) || !local.finite())
                return fail("retarget clip sample contains an unmapped joint or invalid transform");
        }
    }
    if (static_cast<bool>(policy.root) != root_proposal.has_value() || (policy.root && !mapping.find_source(policy.root)))
        return fail("retarget clip root proposal does not match the map");
    if (root_proposal) {
        if (!root_proposal->validate() || root_proposal->times.size() != samples.size())
            return fail("retarget clip root proposal does not match the interval");
        for (std::size_t i = 0; i < samples.size(); ++i) {
            if (root_proposal->times[i].tick != first.tick + static_cast<std::int64_t>(i) ||
                root_proposal->times[i].ticks_per_second != first.ticks_per_second)
                return fail("retarget clip root proposal has an off-grid sample");
        }
    }
    if (layers.size() > kMaxLayers) return fail("retarget clip exceeds its layer count");
    std::set<std::string_view> layer_names;
    const auto last = first.tick + static_cast<std::int64_t>(samples.size() - 1U);
    for (const auto& layer : layers) {
        const auto identity = [](std::string_view name) {
            return !name.empty() && name.size() <= 128U && std::all_of(name.begin(), name.end(), [](unsigned char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       c == '-' || c == '_' || c == '.';
            });
        };
        if (!identity(layer.name) || !layer_names.insert(layer.name).second || !identity(layer.source_clip) ||
            layer.source_samples_digest.is_zero() ||
            (layer.kind != motion::LayerKind::override_layer && layer.kind != motion::LayerKind::additive) ||
            !std::isfinite(layer.weight) || layer.weight < 0.0 || layer.weight > 1.0 ||
            layer.first < first.tick || layer.last > last || layer.last < layer.first ||
            layer.source_first > maximum_tick - (layer.last - layer.first) ||
            layer.joints.size() > motion::AnimationLayer::kMaxCurvesPerLayer ||
            !std::is_sorted(layer.joints.begin(), layer.joints.end()) ||
            std::adjacent_find(layer.joints.begin(), layer.joints.end()) != layer.joints.end() ||
            (!layer.joints.empty() && !layer.joints.front()))
            return fail("retarget clip layer has invalid identity, time, weight, source pin, or joint mask");
    }
    return Result::success();
}

core::Result<std::string> RetargetClip::serialize() const {
    return serialize_impl(true);
}

core::Result<assets::Sha256Digest> RetargetClip::unlayered_digest() const {
    using Result = core::Result<assets::Sha256Digest>;
    const auto bytes = serialize_impl(false);
    if (!bytes) return Result::failure(bytes.error());
    return Result::success(assets::sha256({reinterpret_cast<const std::uint8_t*>(bytes.value().data()), bytes.value().size()}));
}

core::Result<std::string> RetargetClip::serialize_impl(bool include_layers) const {
    using Result = core::Result<std::string>;
    if (const auto checked = validate(); !checked) return Result::failure(checked.error());
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const bool layered = include_layers && !layers.empty();
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << "CARTO_RETARGET_CLIP " << (layered ? 2 : 1) << '\n'
        << source_namespace << ' ' << source_rig << ' ' << destination_rig << ' ' << object.value << '\n'
        << workspace_digest.hex() << ' ' << source_rig_digest.hex() << ' ' << destination_rig_digest.hex() << '\n'
        << first.tick << ' ' << first.ticks_per_second << ' ' << baked_first_tick << ' ' << baked_samples << '\n'
        << std::quoted(mapping.serialize()) << '\n' << policy.translation_scale << ' ' << policy.root.value << '\n'
        << bake_receipt.mapped_joint_count << ' ' << bake_receipt.max_orientation_residual << ' '
        << bake_receipt.max_position_residual << ' ' << bake_receipt.source_digest.hex() << ' '
        << bake_receipt.destination_digest.hex() << ' ' << bake_receipt.map_digest.hex() << ' '
        << bake_receipt.policy_digest.hex() << ' ' << bake_receipt.receipt_digest.hex() << '\n';
    write_joints(out, bake_receipt.unmapped_source_joints);
    write_joints(out, bake_receipt.unmapped_target_joints);
    out << samples.size() << ' ' << samples.front().size() << '\n';
    for (std::size_t i = 0; i < samples.size(); ++i) {
        for (const auto& [joint, local] : samples[i]) {
            const auto& [t, q, s] = local;
            out << joint.value << ' ' << t.x << ' ' << t.y << ' ' << t.z << ' ' << q.x << ' ' << q.y << ' '
                << q.z << ' ' << q.w << ' ' << s.x << ' ' << s.y << ' ' << s.z << '\n';
        }
        if (root_proposal) {
            const auto& t = root_proposal->translations[i];
            const auto& q = root_proposal->rotations[i];
            out << t.x << ' ' << t.y << ' ' << t.z << ' ' << q.x << ' ' << q.y << ' ' << q.z << ' ' << q.w << '\n';
        }
    }
    if (layered) {
        out << "LAYERS " << layers.size() << '\n';
        for (const auto& layer : layers) {
            out << "LAYER " << layer.name << ' ' << layer.source_clip << ' ' << layer.source_samples_digest.hex() << ' '
                << (layer.kind == motion::LayerKind::additive ? "additive" : "override") << ' ' << layer.weight << ' '
                << (layer.muted ? 1 : 0) << ' ' << layer.first << ' ' << layer.last << ' ' << layer.source_first << ' '
                << layer.additive_reference << ' ';
            write_joints(out, layer.joints);
        }
    }
    out << "END\n";
    auto bytes = std::move(out).str();
    if (bytes.size() > kMaxBytes) return Result::failure(invalid("retarget clip exceeds its byte bound"));
    return Result::success(std::move(bytes));
}

core::Result<RetargetClip> RetargetClip::deserialize(std::string_view bytes) {
    using Result = core::Result<RetargetClip>;
    const auto fail = [](const char* message) { return Result::failure(invalid(message)); };
    if (bytes.empty() || bytes.size() > kMaxBytes) return fail("retarget clip exceeds its byte bound");
    std::istringstream in{std::string(bytes)};
    in.imbue(std::locale::classic());
    RetargetClip clip;
    std::string magic, map_bytes;
    unsigned version = 0U;
    auto& receipt = clip.bake_receipt;
    if (!(in >> magic >> version) || magic != "CARTO_RETARGET_CLIP" || (version != 1U && version != 2U) ||
        !(in >> clip.source_namespace >> clip.source_rig >> clip.destination_rig >> clip.object.value) ||
        !digest(in, clip.workspace_digest) || !digest(in, clip.source_rig_digest) || !digest(in, clip.destination_rig_digest) ||
        !(in >> clip.first.tick >> clip.first.ticks_per_second >> clip.baked_first_tick >> clip.baked_samples >>
          std::quoted(map_bytes) >> clip.policy.translation_scale >> clip.policy.root.value >>
          receipt.mapped_joint_count >> receipt.max_orientation_residual >> receipt.max_position_residual) ||
        !digest(in, receipt.source_digest) || !digest(in, receipt.destination_digest) || !digest(in, receipt.map_digest) ||
        !digest(in, receipt.policy_digest) || !digest(in, receipt.receipt_digest) ||
        !read_joints(in, receipt.unmapped_source_joints) || !read_joints(in, receipt.unmapped_target_joints))
        return fail("retarget clip metadata is invalid");
    auto mapping = motion::RetargetMap::deserialize(map_bytes);
    if (!mapping) return Result::failure(mapping.error());
    clip.mapping = std::move(mapping).value();
    std::size_t frames = 0U, joints = 0U;
    if (!(in >> frames >> joints) || frames < 2U || frames > kMaxSamples || joints == 0U ||
        joints > kMaxJointSamples / frames || clip.first.tick > std::numeric_limits<std::int64_t>::max() -
            static_cast<std::int64_t>(frames - 1U))
        return fail("retarget clip sample table exceeds its bounds");
    clip.samples.resize(frames);
    if (clip.policy.root) clip.root_proposal.emplace();
    for (std::size_t i = 0; i < frames; ++i) {
        for (std::size_t j = 0; j < joints; ++j) {
            kinematic::JointId joint;
            core::Transform local;
            auto& [t, q, s] = local;
            if (!(in >> joint.value >> t.x >> t.y >> t.z >> q.x >> q.y >> q.z >> q.w >> s.x >> s.y >> s.z) ||
                !clip.samples[i].emplace(joint, local).second)
                return fail("retarget clip joint sample is invalid");
        }
        if (clip.root_proposal) {
            core::Vec3d t;
            core::Quaternion q;
            if (!(in >> t.x >> t.y >> t.z >> q.x >> q.y >> q.z >> q.w)) return fail("invalid root proposal sample");
            clip.root_proposal->times.push_back({clip.first.tick + static_cast<std::int64_t>(i), clip.first.ticks_per_second});
            clip.root_proposal->translations.push_back(t);
            clip.root_proposal->rotations.push_back(q);
        }
    }
    if (version == 2U) {
        std::size_t count = 0U;
        if (!(in >> magic >> count) || magic != "LAYERS" || count == 0U || count > kMaxLayers)
            return fail("invalid retarget clip layer table");
        clip.layers.resize(count);
        for (auto& layer : clip.layers) {
            std::string kind;
            unsigned muted = 0U;
            if (!(in >> magic >> layer.name >> layer.source_clip) || magic != "LAYER" ||
                !digest(in, layer.source_samples_digest) ||
                !(in >> kind >> layer.weight >> muted >> layer.first >> layer.last >> layer.source_first >> layer.additive_reference) ||
                muted > 1U || (kind != "override" && kind != "additive") || !read_joints(in, layer.joints))
                return fail("invalid retarget clip layer");
            layer.kind = kind == "additive" ? motion::LayerKind::additive : motion::LayerKind::override_layer;
            layer.muted = muted != 0U;
        }
    }
    const auto canonical = clip.serialize();
    if (!canonical) return Result::failure(canonical.error());
    if (canonical.value() != bytes) return fail("retarget clip bytes are noncanonical");
    return Result::success(std::move(clip));
}

} // namespace carto::project
