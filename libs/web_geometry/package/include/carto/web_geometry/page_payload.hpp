#pragma once

#include <carto/web_geometry/overlay.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace carto::web_geometry {

struct RuntimePagePayloadTriangle {
    std::uint32_t source_triangle = 0U;
    geometry::FaceId source_face;
    std::array<core::Vec3d, 3> positions{};
    std::array<core::Vec3d, 3> normals{};
};

struct RuntimePagePayloadCluster {
    ClusterId cluster = 0U;
    std::vector<RuntimePagePayloadTriangle> triangles;
};

struct RuntimePagePayload {
    std::vector<RuntimePagePayloadCluster> clusters;
};

struct RuntimeClusterPointerHit {
    geometry::FaceId source_face;
    std::uint32_t source_triangle = 0U;
    double normalized_depth = 0.0;
    // The hit triangle clipped to the captured viewport, in normalized x/y.
    std::vector<core::Vec2d> outline_ndc;
};

struct RuntimeClusterPointerResult {
    std::optional<RuntimeClusterPointerHit> hit{};
    bool ambiguous = false;
};

// The page payload is a vendor-neutral little-endian record stream. It is
// derived geometry only and never carries mutable authoring state.
[[nodiscard]] core::Result<RuntimePagePayload> decode_runtime_page_payload(
    std::span<const std::uint8_t> payload);

// Samples the decoded triangles of one representation. Uses the supplied
// viewport's clip range and reports equal-depth ties between distinct faces.
// Neither scene occlusion nor material coverage is part of this query.
[[nodiscard]] core::Result<RuntimeClusterPointerResult> sample_runtime_cluster_pointer(
    const RuntimePagePayloadCluster& cluster, const OverlayProjection& projection,
    OverlayViewport viewport, double pixel_x, double pixel_y);

} // namespace carto::web_geometry
