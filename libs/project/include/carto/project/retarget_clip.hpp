#pragma once

#include <carto/core/revision.hpp>
#include <carto/motion/layers.hpp>
#include <carto/motion/retarget.hpp>
#include <carto/pose/fk.hpp>
#include <carto/scene/scene.hpp>

namespace carto::project {

struct RetargetClipLayer {
    std::string name;
    std::string source_clip;
    assets::Sha256Digest source_samples_digest;
    motion::LayerKind kind = motion::LayerKind::override_layer;
    double weight = 1.0;
    bool muted = false;
    std::int64_t first = 0;
    std::int64_t last = 0;
    std::int64_t source_first = 0;
    std::int64_t additive_reference = 0;
    // An empty mask addresses every animated joint in the source sample.
    std::vector<kinematic::JointId> joints;
    [[nodiscard]] bool operator==(const RetargetClipLayer&) const noexcept = default;
};

// An authored exact-tick clip on a pinned destination rig. Source evidence
// remains historical after edits to the source workspace. Root motion is kept
// as a proposal, outside the channel sampled for playback.
struct RetargetClip {
    static constexpr std::size_t kMaxSamples = 481U;
    static constexpr std::size_t kMaxJointSamples = 131'072U;
    static constexpr std::size_t kMaxBytes = 32U * 1024U * 1024U;
    static constexpr std::size_t kMaxLayers = 16U;

    std::string source_namespace;
    std::string source_rig;
    std::string destination_rig;
    assets::Sha256Digest workspace_digest;
    assets::Sha256Digest source_rig_digest;
    assets::Sha256Digest destination_rig_digest;
    scene::ObjectId object;
    character::RationalTime first;
    std::int64_t baked_first_tick = 0;
    std::size_t baked_samples = 0U;
    motion::RetargetMap mapping;
    motion::RetargetPolicy policy;
    motion::RetargetReceipt bake_receipt;
    std::optional<motion::RootMotionProposal> root_proposal;
    std::vector<pose::LocalPose> samples;
    // Bottom-to-top. Sources are unlayered baked samples, so evaluation is
    // finite even when two clips reference each other's base recordings.
    std::vector<RetargetClipLayer> layers;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] core::Result<std::string> serialize() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> unlayered_digest() const;
    [[nodiscard]] static core::Result<RetargetClip> deserialize(std::string_view bytes);

private:
    [[nodiscard]] core::Result<std::string> serialize_impl(bool include_layers) const;
};

struct SerializedRetargetClip {
    core::Revision revision;
    std::string bytes;
    assets::Sha256Digest digest;
};

} // namespace carto::project
