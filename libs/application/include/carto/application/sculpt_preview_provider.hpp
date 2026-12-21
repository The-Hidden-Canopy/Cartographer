#pragma once

#include <carto/core/result.hpp>
#include <carto/geometry/compiled_mesh.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/production/sculpt_stack.hpp>

#include <cstddef>
#include <string_view>

namespace carto::application {

// Evaluates an authored SculptStack for display. A trusted host installs the
// provider; its evaluator is not part of this repository. Implementations must
// not mutate the source mesh or the stack, must keep the source's vertex IDs,
// triangle topology, edge mappings, and source revision, and must provide
// bounds containing every evaluated position. Evaluation failures must be
// reported rather than silently returning the unevaluated source as a fallback.
// The result is disposable derived geometry, never authoring truth. It may also
// be materialized for explicit mesh export after identity/topology validation.
// A provider that returns true from supports_background_evaluation() may have
// evaluate() called on worker threads, concurrently with itself.
class SculptPreviewProvider {
public:
    virtual ~SculptPreviewProvider() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual core::Result<geometry::CompiledMesh> evaluate(
        const geometry::EditableMesh& source,
        const production::SculptStack& stack) const = 0;
    [[nodiscard]] virtual bool supports_background_evaluation() const noexcept { return false; }
};

namespace detail {
// Both viewport and export consume this contract; keep their admission rules
// identical so malformed or stale provider products cannot cross either path.
[[nodiscard]] inline bool sculpt_preview_matches_source(
    const geometry::CompiledMesh& source, const geometry::CompiledMesh& product) noexcept {
    if (!product.valid() || product.source_revision != source.source_revision ||
        product.vertex_ids != source.vertex_ids || product.indices != source.indices ||
        product.triangle_faces != source.triangle_faces || product.triangle_edges != source.triangle_edges)
        return false;
    for (const auto& position : product.positions) {
        if (position.x < product.bounds.minimum.x || position.x > product.bounds.maximum.x ||
            position.y < product.bounds.minimum.y || position.y > product.bounds.maximum.y ||
            position.z < product.bounds.minimum.z || position.z > product.bounds.maximum.z)
            return false;
    }
    return true;
}
} // namespace detail

// Viewport-facing state of the optional evaluated preview. Without a provider
// the viewport always shows the authored source mesh.
struct SculptPreviewStatus {
    bool provider_installed = false;
    bool enabled = false;
    std::size_t evaluated_meshes = 0U;
    std::size_t refused_meshes = 0U;
    // Meshes whose background evaluation has not finished; they show the
    // authored source until a revalidated result arrives.
    std::size_t pending_meshes = 0U;
};

} // namespace carto::application
