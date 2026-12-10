#pragma once

#include <carto/geometry/mesh.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace carto::geometry {

struct BoundaryBridgeOptions {
    static constexpr std::size_t max_loop_edges = 256U;
    static constexpr std::size_t max_panels = 2U * max_loop_edges;
    // Relative to the two seed edges. Empty chooses the shortest admitted
    // correspondence. The bridge reverses each source boundary winding.
    std::optional<std::uint32_t> offset;
    std::uint32_t material_region = 0U;
    bool crease_rims = false;
    bool allow_unequal_loops = false;
    bool match_uv_strip_aspect = false;
    bool isolate_uv_strip = false;

    [[nodiscard]] bool operator==(const BoundaryBridgeOptions&) const noexcept = default;
};

struct BoundaryBridgeObstacleTriangle {
    static constexpr std::size_t max_triangles = 16'384U;
    std::uint64_t object{};
    FaceId face;
    // Positions use the bridge's source-mesh coordinates. IDs from another
    // mesh never establish shared contact with a bridge rim.
    std::array<core::Vec3d, 3U> points{};
};

struct BoundaryBridgeRealization {
    struct PanelTriangle {
        FaceId face;
        std::array<core::Vec3d, 3U> points{};
    };
    struct StripUvPreview {
        attributes::UvSetId set;
        std::vector<std::array<core::Vec2d, 2U>> triangle_edges;
    };
    std::size_t first_loop_edges{};
    std::size_t second_loop_edges{};
    std::size_t offset{};
    std::vector<PanelTriangle> triangles;
    std::optional<core::Vec2d> strip_uv_extent;
    std::optional<std::uint32_t> strip_udim_tile;
    std::optional<StripUvPreview> strip_uv_preview;
};

[[nodiscard]] core::Result<EditableMesh> bridge_boundary_loops(
    const EditableMesh& source, EdgeId first, EdgeId second, const BoundaryBridgeOptions& options);
[[nodiscard]] core::Result<EditableMesh> bridge_boundary_loops(
    const EditableMesh& source, EdgeId first, EdgeId second, const BoundaryBridgeOptions& options,
    std::span<const BoundaryBridgeObstacleTriangle> obstacles);
// Optional review evidence, populated only on successful realization.
[[nodiscard]] core::Result<EditableMesh> bridge_boundary_loops(
    const EditableMesh& source, EdgeId first, EdgeId second, const BoundaryBridgeOptions& options,
    std::span<const BoundaryBridgeObstacleTriangle> obstacles, BoundaryBridgeRealization* realization);

} // namespace carto::geometry
