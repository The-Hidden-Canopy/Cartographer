#pragma once

#include <carto/core/result.hpp>
#include <carto/kinematic/graph.hpp>
#include <carto/kinematic/skin.hpp>
#include <carto/scene/scene.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace carto::project {

enum class ImportedSkinChannelPath : std::uint8_t { translation, rotation, scale };
enum class ImportedSkinInterpolation : std::uint8_t { step, linear };

// One source animation channel, kept as authored keys: times are seconds,
// values hold 3 (translation, scale) or 4 (rotation xyzw) numbers per key.
struct ImportedSkinChannel {
    kinematic::JointId joint;
    ImportedSkinChannelPath path = ImportedSkinChannelPath::translation;
    ImportedSkinInterpolation interpolation = ImportedSkinInterpolation::linear;
    std::vector<double> times;
    std::vector<double> values;
    [[nodiscard]] bool operator==(const ImportedSkinChannel&) const noexcept = default;
};

struct ImportedSkinClip {
    std::string name;
    std::vector<ImportedSkinChannel> channels;
    [[nodiscard]] bool operator==(const ImportedSkinClip&) const noexcept = default;
};

// A skin captured from an imported source: the skinned scene object, the
// kinematic graph it binds to (stored in the project's kinematic graph table),
// the scene object that carries each joint, the per-vertex weights and the
// source clips. Joint i of the graph has JointId i + 1 and is carried by
// joint_objects[i]. Weight vertex indices are compiled-mesh vertex indices.
struct ImportedSkin {
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::size_t kMaxJoints = 1'024U;
    static constexpr std::size_t kMaxClips = 256U;
    static constexpr std::size_t kMaxChannelsPerClip = 4'096U;
    static constexpr std::size_t kMaxKeysPerChannel = 65'536U;
    static constexpr std::size_t kMaxNameBytes = 256U;
    static constexpr std::size_t kMaxSerializedBytes =
        kinematic::SkinBinding::kMaxSerializedBytes + 64U * 1024U * 1024U;

    scene::ObjectId skinned_object;
    std::string graph_identity;
    std::vector<scene::ObjectId> joint_objects;
    kinematic::SkinBinding binding;
    std::vector<ImportedSkinClip> clips;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] static core::Result<ImportedSkin> deserialize(std::string_view text);
    [[nodiscard]] bool operator==(const ImportedSkin& other) const noexcept;
};

struct SerializedImportedSkin {
    core::Revision revision{1U};
    std::string bytes;
    assets::Sha256Digest digest;
    [[nodiscard]] bool operator==(const SerializedImportedSkin&) const noexcept = default;
};

} // namespace carto::project
