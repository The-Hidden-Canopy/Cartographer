#pragma once

#include <carto/core/revision.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/kinematic/graph.hpp>
#include <carto/weights/paint.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace carto::weights {

// Portable unadmitted single-stamp candidate. Structural validity does not
// establish who authored it, that it was reviewed, or that its pins are live.
// The accepted rig record and historical transfer remain separate and intact.
struct PaintedWeightCandidate {
    static constexpr std::size_t kMaxSerializedBytes =
        kinematic::SkinBinding::kMaxSerializedBytes + PaintReceipt::kMaxSerializedBytes + 4096U;

    assets::Sha256Digest accepted_rig_digest;
    assets::Sha256Digest source_geometry_digest;
    core::Revision source_mesh_revision;
    PaintOutput output;

    [[nodiscard]] core::Result<void> validate() const;
    // Replays the one stamp against the supplied current source. The caller
    // must independently resolve and authorize the exact accepted rig digest.
    // Masked or locked candidates are unsupported until their source data is
    // carried and admitted; this operation never changes its inputs.
    [[nodiscard]] core::Result<void> validate_against(
        const geometry::EditableMesh& mesh, const kinematic::KinematicGraph& graph,
        const kinematic::SkinBinding& input, const assets::Sha256Digest& expected_rig_digest) const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] static core::Result<PaintedWeightCandidate> deserialize(std::string_view bytes);
    [[nodiscard]] core::Result<assets::Sha256Digest> canonical_digest() const;
};

} // namespace carto::weights
