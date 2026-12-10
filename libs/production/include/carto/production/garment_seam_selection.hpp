#pragma once

#include <carto/core/result.hpp>
#include <carto/geometry/mesh.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace carto::production {

struct GarmentSeam;

inline constexpr std::size_t kMaxGarmentSeamSelectedEdges = 512U;

struct GarmentSeamChains {
    // Each chain runs from its lower-ID endpoint. The chain with the lower
    // starting endpoint comes first; callers explicitly choose pairing direction.
    std::array<std::vector<geometry::VertexId>, 2U> vertices;
};

// Read-only selection decomposition. Requires sorted unique source edge IDs
// forming exactly two disjoint, open, unbranched boundary chains with the same
// vertex count. Refuses cycles and branches rather than inventing a pairing.
[[nodiscard]] core::Result<GarmentSeamChains> garment_seam_chains_from_edges(
    const geometry::EditableMesh& mesh, std::span<const geometry::EdgeId> edges);

// Resolves the stored chains to the exact sorted boundary edges used for review.
[[nodiscard]] core::Result<std::vector<geometry::EdgeId>> garment_seam_edges(
    const geometry::EditableMesh& mesh, const GarmentSeam& seam);

// Matches chain membership regardless of chain direction or side order; this
// does not assert that two seams use the same vertex-to-vertex pairing.
[[nodiscard]] bool garment_seam_matches_chains(
    const GarmentSeam& seam, const GarmentSeamChains& chains) noexcept;

} // namespace carto::production
