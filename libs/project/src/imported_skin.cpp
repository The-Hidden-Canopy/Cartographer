#include <carto/project/imported_skin.hpp>

#include <carto/core/compact_codec.hpp>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>

namespace carto::project {
namespace {

constexpr std::string_view kMagic = "CARTOGRAPHER_IMPORTED_SKIN";

core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}

core::Diagnostic parse_error(std::string message) {
    return {core::ErrorCode::validation_failed, std::move(message)};
}

bool valid_name(std::string_view text) {
    return !text.empty() && text.size() <= ImportedSkin::kMaxNameBytes &&
        std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20U || c == 0x7fU; });
}

std::size_t width(ImportedSkinChannelPath path) {
    return path == ImportedSkinChannelPath::rotation ? 4U : 3U;
}

std::string_view path_name(ImportedSkinChannelPath path) {
    switch (path) {
    case ImportedSkinChannelPath::translation: return "translation";
    case ImportedSkinChannelPath::rotation: return "rotation";
    case ImportedSkinChannelPath::scale: return "scale";
    }
    return "invalid";
}

// Influences as one compact block ("<vertices> <head bytes> <raw bytes>
// <crc32> <stored bytes> <base64>"): per influenced vertex the index delta,
// the influence count and each joint id as varints, then every weight as a
// float64, byte-plane shuffled. Weights round-trip bit for bit.
std::string encode_influences(const kinematic::SkinBinding& binding) {
    std::vector<std::uint8_t> head, weights;
    std::uint64_t previous = 0U;
    bool first = true;
    for (const auto& [vertex, list] : binding.influences) {
        core::compact::put_varint(head, first ? vertex : vertex - previous);
        previous = vertex;
        first = false;
        core::compact::put_varint(head, list.size());
        for (const auto& influence : list) {
            core::compact::put_varint(head, influence.joint.value);
            std::uint64_t bits = 0U;
            std::memcpy(&bits, &influence.weight, sizeof(bits));
            for (unsigned k = 0U; k < 8U; ++k) weights.push_back(static_cast<std::uint8_t>(bits >> (8U * k)));
        }
    }
    const auto shuffled = core::compact::shuffle(weights, 8U);
    const std::size_t head_bytes = head.size();
    head.insert(head.end(), shuffled.begin(), shuffled.end());
    const auto stored = core::compact::deflate(head);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << binding.influences.size() << ' ' << head_bytes << ' ' << head.size() << ' '
        << core::compact::crc32(head) << ' ' << stored.size() << ' '
        << core::compact::base64_encode(stored);
    return out.str();
}

core::Result<void> decode_influences(std::istream& input, kinematic::SkinBinding& binding) {
    using Result = core::Result<void>;
    std::uint64_t count = 0U, head_bytes = 0U, raw = 0U, crc = 0U, stored = 0U;
    std::string text;
    if (!(input >> count >> head_bytes >> raw >> crc >> stored >> text) || crc > 0xffffffffULL ||
        count > kinematic::SkinBinding::kMaxInfluencedVertices || head_bytes > raw ||
        raw > ImportedSkin::kMaxSerializedBytes || stored > ImportedSkin::kMaxSerializedBytes ||
        text.size() != ((stored + 2U) / 3U) * 4U)
        return Result::failure(parse_error("imported skin influence block header is invalid"));
    const auto bytes = core::compact::base64_decode(text);
    if (!bytes || bytes->size() != stored) return Result::failure(parse_error("imported skin influence block is malformed"));
    const auto block = core::compact::inflate(*bytes, static_cast<std::size_t>(raw));
    if (!block || core::compact::crc32(*block) != crc)
        return Result::failure(parse_error("imported skin influence block does not decompress or fails its checksum"));
    const std::span<const std::uint8_t> head(block->data(), static_cast<std::size_t>(head_bytes));
    const auto weights = core::compact::unshuffle(
        std::span<const std::uint8_t>(*block).subspan(static_cast<std::size_t>(head_bytes)), 8U);
    std::size_t pos = 0U, weight = 0U;
    std::uint64_t vertex = 0U;
    for (std::uint64_t i = 0U; i < count; ++i) {
        std::uint64_t delta = 0U, n = 0U;
        if (!core::compact::get_varint(head, pos, delta) || (i > 0U && delta == 0U) ||
            delta > kinematic::SkinBinding::kMaxVertexIndex - vertex ||
            !core::compact::get_varint(head, pos, n) || n == 0U || n > kinematic::SkinBinding::kMaxInfluencesPerVertex)
            return Result::failure(parse_error("imported skin influence record is invalid"));
        vertex += delta;
        std::vector<kinematic::JointInfluence> list;
        for (std::uint64_t k = 0U; k < n; ++k) {
            std::uint64_t joint = 0U;
            if (!core::compact::get_varint(head, pos, joint) || joint == 0U || joint > ImportedSkin::kMaxJoints ||
                (weight + 1U) * 8U > weights.size())
                return Result::failure(parse_error("imported skin influence joint is invalid"));
            std::uint64_t bits = 0U;
            for (unsigned b = 0U; b < 8U; ++b) bits |= std::uint64_t{weights[weight * 8U + b]} << (8U * b);
            ++weight;
            double w = 0.0;
            std::memcpy(&w, &bits, sizeof(w));
            list.push_back({kinematic::JointId{joint}, w});
        }
        binding.influences.emplace(static_cast<std::uint32_t>(vertex), std::move(list));
    }
    if (pos != head.size() || weight * 8U != weights.size())
        return Result::failure(parse_error("imported skin influence block has trailing data"));
    return Result::success();
}

} // namespace

core::Result<void> ImportedSkin::validate() const {
    using Result = core::Result<void>;
    if (!skinned_object || graph_identity.empty() || graph_identity.size() > 128U ||
        joint_objects.empty() || joint_objects.size() > kMaxJoints || clips.size() > kMaxClips)
        return Result::failure(invalid("imported skin identity, joint count or clip count is invalid"));
    std::set<scene::ObjectId> objects;
    for (const auto object : joint_objects)
        if (!object || object == skinned_object || !objects.insert(object).second)
            return Result::failure(invalid("imported skin joint objects must be distinct and exclude the skin"));
    if (auto checked = binding.validate(); !checked) return checked;
    for (const auto& [vertex, weights] : binding.influences) {
        static_cast<void>(vertex);
        for (const auto& influence : weights)
            if (influence.joint.value > joint_objects.size())
                return Result::failure(invalid("imported skin weight addresses an absent joint"));
    }
    std::set<std::string> names;
    for (const auto& clip : clips) {
        if (!valid_name(clip.name) || !names.insert(clip.name).second || clip.channels.empty() ||
            clip.channels.size() > kMaxChannelsPerClip)
            return Result::failure(invalid("imported skin clip name or channel count is invalid"));
        std::set<std::pair<std::uint64_t, ImportedSkinChannelPath>> targets;
        for (const auto& channel : clip.channels) {
            if (!channel.joint || channel.joint.value > joint_objects.size() ||
                !targets.insert({channel.joint.value, channel.path}).second)
                return Result::failure(invalid("imported skin clip channel target is invalid or duplicated"));
            if (channel.times.empty() || channel.times.size() > kMaxKeysPerChannel ||
                channel.values.size() != channel.times.size() * width(channel.path))
                return Result::failure(invalid("imported skin clip channel key count is invalid"));
            for (std::size_t i = 0; i < channel.times.size(); ++i)
                if (!std::isfinite(channel.times[i]) || channel.times[i] < 0.0 ||
                    (i > 0U && !(channel.times[i - 1U] < channel.times[i])))
                    return Result::failure(invalid("imported skin clip key times must be finite and increasing"));
            for (std::size_t i = 0; i < channel.values.size(); ++i)
                if (!std::isfinite(channel.values[i]))
                    return Result::failure(invalid("imported skin clip key value is not finite"));
            if (channel.path == ImportedSkinChannelPath::rotation)
                for (std::size_t key = 0; key < channel.times.size(); ++key) {
                    const double* q = &channel.values[key * 4U];
                    if (std::abs(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3] - 1.0) > 1e-5)
                        return Result::failure(invalid("imported skin clip rotation key is not a unit quaternion"));
                }
        }
    }
    return Result::success();
}

std::string ImportedSkin::serialize() const {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::setprecision(17);
    output << kMagic << ' ' << kSchemaVersion << '\n';
    output << "SKINNED_OBJECT " << skinned_object.value << '\n';
    output << "GRAPH " << std::quoted(graph_identity) << '\n';
    output << "JOINT_OBJECTS " << joint_objects.size();
    for (const auto object : joint_objects) output << ' ' << object.value;
    output << '\n';
    // The binding header (mesh, graph, bind transform) stays readable text;
    // the per-vertex influences are one compact block.
    auto header = binding;
    header.influences.clear();
    output << "BINDING " << std::quoted(header.serialize()) << '\n';
    output << "INFLUENCES " << encode_influences(binding) << '\n';
    output << "CLIPS " << clips.size() << '\n';
    for (const auto& clip : clips) {
        output << "CLIP " << std::quoted(clip.name) << ' ' << clip.channels.size() << '\n';
        for (const auto& channel : clip.channels) {
            output << "CHANNEL " << channel.joint.value << ' ' << path_name(channel.path) << ' '
                   << (channel.interpolation == ImportedSkinInterpolation::step ? "step" : "linear") << ' '
                   << channel.times.size();
            for (const double time : channel.times) output << ' ' << time;
            for (const double value : channel.values) output << ' ' << value;
            output << '\n';
        }
    }
    output << "END\n";
    return output.str();
}

core::Result<ImportedSkin> ImportedSkin::deserialize(std::string_view text) {
    using Result = core::Result<ImportedSkin>;
    if (text.empty() || text.size() > kMaxSerializedBytes)
        return Result::failure(parse_error("imported skin text is empty or exceeds its byte bound"));
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    const auto token = [&input](std::string_view expected) {
        std::string value;
        return static_cast<bool>(input >> value) && value == expected;
    };
    std::uint32_t version = 0U;
    if (!token(kMagic) || !(input >> version))
        return Result::failure(parse_error("imported skin framing is invalid"));
    if (version != kSchemaVersion)
        return Result::failure({core::ErrorCode::version_mismatch, "imported skin schema version is not supported"});
    ImportedSkin skin;
    std::size_t joints = 0U;
    std::string binding_text;
    if (!token("SKINNED_OBJECT") || !(input >> skin.skinned_object.value) || !token("GRAPH") ||
        !(input >> std::quoted(skin.graph_identity)) || !token("JOINT_OBJECTS") || !(input >> joints) ||
        joints == 0U || joints > kMaxJoints)
        return Result::failure(parse_error("imported skin header is invalid"));
    skin.joint_objects.resize(joints);
    for (auto& object : skin.joint_objects)
        if (!(input >> object.value)) return Result::failure(parse_error("imported skin joint object is malformed"));
    if (!token("BINDING") || !(input >> std::quoted(binding_text)))
        return Result::failure(parse_error("imported skin binding is missing"));
    auto binding = kinematic::SkinBinding::deserialize(binding_text);
    if (!binding) return Result::failure(binding.error().with_context("imported skin binding"));
    skin.binding = std::move(binding.value());
    if (!skin.binding.influences.empty() || !token("INFLUENCES"))
        return Result::failure(parse_error("imported skin influence block is missing"));
    if (auto decoded = decode_influences(input, skin.binding); !decoded) return Result::failure(decoded.error());
    std::size_t clip_count = 0U;
    if (!token("CLIPS") || !(input >> clip_count) || clip_count > kMaxClips)
        return Result::failure(parse_error("imported skin clip table is invalid"));
    skin.clips.resize(clip_count);
    for (auto& clip : skin.clips) {
        std::size_t channels = 0U;
        if (!token("CLIP") || !(input >> std::quoted(clip.name)) || !(input >> channels) ||
            channels == 0U || channels > kMaxChannelsPerClip)
            return Result::failure(parse_error("imported skin clip header is invalid"));
        clip.channels.resize(channels);
        for (auto& channel : clip.channels) {
            std::string path, interpolation;
            std::size_t keys = 0U;
            if (!token("CHANNEL") || !(input >> channel.joint.value >> path >> interpolation >> keys) ||
                keys == 0U || keys > kMaxKeysPerChannel)
                return Result::failure(parse_error("imported skin clip channel header is invalid"));
            if (path == "translation") channel.path = ImportedSkinChannelPath::translation;
            else if (path == "rotation") channel.path = ImportedSkinChannelPath::rotation;
            else if (path == "scale") channel.path = ImportedSkinChannelPath::scale;
            else return Result::failure(parse_error("imported skin clip channel path is unknown"));
            if (interpolation == "step") channel.interpolation = ImportedSkinInterpolation::step;
            else if (interpolation == "linear") channel.interpolation = ImportedSkinInterpolation::linear;
            else return Result::failure(parse_error("imported skin clip interpolation is unknown"));
            channel.times.resize(keys);
            channel.values.resize(keys * width(channel.path));
            for (auto& time : channel.times)
                if (!(input >> time)) return Result::failure(parse_error("imported skin clip key time is malformed"));
            for (auto& value : channel.values)
                if (!(input >> value)) return Result::failure(parse_error("imported skin clip key value is malformed"));
        }
    }
    std::string trailing;
    if (!token("END") || (input >> trailing))
        return Result::failure(parse_error("imported skin is missing its END record or has trailing data"));
    if (auto checked = skin.validate(); !checked) return Result::failure(checked.error());
    if (skin.serialize() != text) return Result::failure(parse_error("imported skin bytes are not canonical"));
    return Result::success(std::move(skin));
}

bool ImportedSkin::operator==(const ImportedSkin& other) const noexcept {
    return serialize() == other.serialize();
}

} // namespace carto::project
