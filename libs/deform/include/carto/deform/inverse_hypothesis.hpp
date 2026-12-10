#pragma once

#include <carto/deform/skin.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace carto::deform {

struct InverseSkinHypothesis {
    std::string identity;
    SkinMethod method = SkinMethod::linear_blend;
    kinematic::SkinBinding binding;
    JointPoseSet poses;
};

// Each seed is an explicitly supplied rig/binding and pose, not inferred
// anatomy. Expansion varies only the caller-selected deformation method.
struct InverseSkinHypothesisSeed {
    std::string identity;
    kinematic::SkinBinding binding;
    JointPoseSet poses;
};

struct InverseSkinHypothesisScore {
    std::string identity;
    assets::Sha256Digest hypothesis_digest;
    DeviationSummary observed_deviation;
    assets::Sha256Digest evaluated_positions_digest;
    bool evaluated = false;
    std::string evaluation_diagnostic;
};

struct InverseSkinHypothesisSearch {
    std::uint64_t source_mesh_asset = 0U;
    assets::Sha256Digest source_mesh_digest;
    assets::Sha256Digest bind_positions_digest;
    assets::Sha256Digest observed_positions_digest;
    assets::Sha256Digest candidate_set_digest;
    std::vector<InverseSkinHypothesisScore> ranked_candidates;
    // Every non-dominated candidate is retained; the evaluator never picks
    // a winner when candidates trade mean error against maximum error.
    std::vector<assets::Sha256Digest> pareto_frontier;
    bool ambiguous_frontier = false;

    [[nodiscard]] core::Result<void> validate() const;
};

struct ExpandedInverseSkinSearch {
    // Keep the exact candidates so a human-selected digest can be rerun.
    std::vector<InverseSkinHypothesis> hypotheses;
    InverseSkinHypothesisSearch search;
};

struct LockedInverseSkinHypothesis {
    std::uint64_t source_mesh_asset = 0U;
    assets::Sha256Digest source_mesh_digest;
    assets::Sha256Digest bind_positions_digest;
    assets::Sha256Digest candidate_set_digest;
    assets::Sha256Digest hypothesis_digest;
    assets::Sha256Digest observed_positions_digest;
    std::string reviewer_decision;

    [[nodiscard]] core::Result<void> validate() const;
};

struct InverseSkinRerun {
    assets::Sha256Digest source_mesh_digest_before;
    assets::Sha256Digest source_mesh_digest_after;
    assets::Sha256Digest bind_positions_digest;
    assets::Sha256Digest hypothesis_digest;
    assets::Sha256Digest evaluated_positions_digest;
    DeviationSummary observed_deviation;
    std::vector<core::Vec3d> positions;
};

[[nodiscard]] core::Result<assets::Sha256Digest> inverse_skin_hypothesis_digest(
    const InverseSkinHypothesis& hypothesis);

// Produces a bounded, deterministic candidate list for the existing search.
// No mesh, graph, weights, poses, or human selection are created or changed.
[[nodiscard]] core::Result<std::vector<InverseSkinHypothesis>> expand_inverse_skin_methods(
    std::span<const InverseSkinHypothesisSeed> seeds,
    std::span<const SkinMethod> methods,
    std::size_t max_candidates);

// Explore explicit offsets in the supplied world-pose coordinate frame for
// one joint. These are candidate proposals, not estimated joint motion.
[[nodiscard]] core::Result<std::vector<InverseSkinHypothesis>> expand_inverse_skin_joint_translations(
    const InverseSkinHypothesisSeed& seed,
    kinematic::JointId joint,
    std::span<const core::Vec3d> offsets,
    std::span<const SkinMethod> methods,
    std::size_t max_candidates);

// Evaluates an explicit bounded hypothesis set against observed positions.
// This is review evidence over caller-supplied rigs, not automatic anatomy or
// rig inference. All candidates and Pareto trade-offs remain inspectable.
[[nodiscard]] core::Result<InverseSkinHypothesisSearch> search_inverse_skin_hypotheses(
    std::uint64_t source_mesh_asset,
    assets::Sha256Digest source_mesh_digest,
    std::span<const core::Vec3d> bind_positions,
    std::span<const core::Vec3d> observed_positions,
    std::span<const InverseSkinHypothesis> hypotheses,
    double error_tolerance = 1e-6);

[[nodiscard]] core::Result<ExpandedInverseSkinSearch> search_inverse_skin_seed_methods(
    std::uint64_t source_mesh_asset,
    assets::Sha256Digest source_mesh_digest,
    std::span<const core::Vec3d> bind_positions,
    std::span<const core::Vec3d> observed_positions,
    std::span<const InverseSkinHypothesisSeed> seeds,
    std::span<const SkinMethod> methods,
    std::size_t max_candidates,
    double error_tolerance = 1e-6);

[[nodiscard]] core::Result<ExpandedInverseSkinSearch> search_inverse_skin_joint_translations(
    std::uint64_t source_mesh_asset,
    assets::Sha256Digest source_mesh_digest,
    std::span<const core::Vec3d> bind_positions,
    std::span<const core::Vec3d> observed_positions,
    const InverseSkinHypothesisSeed& seed,
    kinematic::JointId joint,
    std::span<const core::Vec3d> offsets,
    std::span<const SkinMethod> methods,
    std::size_t max_candidates,
    double error_tolerance = 1e-6);

[[nodiscard]] core::Result<LockedInverseSkinHypothesis> lock_inverse_skin_hypothesis(
    const InverseSkinHypothesisSearch& search,
    const assets::Sha256Digest& hypothesis_digest,
    std::string reviewer_decision);

// Re-evaluates one locked hypothesis from the exact original source. Source
// digest equality is returned as evidence; no source mesh or project is edited.
[[nodiscard]] core::Result<InverseSkinRerun> rerun_locked_inverse_skin_hypothesis(
    const LockedInverseSkinHypothesis& locked,
    const InverseSkinHypothesis& hypothesis,
    std::span<const core::Vec3d> bind_positions,
    std::span<const core::Vec3d> observed_positions,
    assets::Sha256Digest current_source_mesh_digest);

} // namespace carto::deform
