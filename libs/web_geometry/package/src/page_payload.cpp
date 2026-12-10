#include <carto/web_geometry/page_payload.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <utility>

namespace carto::web_geometry {

namespace {

constexpr std::size_t kHeaderBytes = 12U;
constexpr std::size_t kClusterHeaderBytes = 8U;
constexpr std::size_t kTriangleBytes = 4U + 8U + 3U * 6U * sizeof(double);
constexpr std::size_t kMaxPageBytes = 64U * 1024U * 1024U;
constexpr std::uint32_t kMaxClusters = 1'000'000U;
constexpr std::uint32_t kMaxTriangles = 10'000'000U;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

class Reader final {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    [[nodiscard]] bool read_u32(std::uint32_t& value) noexcept {
        if (remaining() < sizeof(value)) return false;
        value = 0U;
        for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
            value |= static_cast<std::uint32_t>(bytes_[offset_ + shift / 8U]) << shift;
        }
        offset_ += sizeof(value);
        return true;
    }

    [[nodiscard]] bool read_u64(std::uint64_t& value) noexcept {
        if (remaining() < sizeof(value)) return false;
        value = 0U;
        for (std::uint32_t shift = 0U; shift < 64U; shift += 8U) {
            value |= static_cast<std::uint64_t>(bytes_[offset_ + shift / 8U]) << shift;
        }
        offset_ += sizeof(value);
        return true;
    }

    [[nodiscard]] bool read_f64(double& value) noexcept {
        std::uint64_t bits = 0U;
        if (!read_u64(bits)) return false;
        value = std::bit_cast<double>(bits);
        return true;
    }

    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - offset_; }

    [[nodiscard]] bool read_magic() noexcept {
        if (remaining() < kRuntimePagePayloadMagic.size() ||
            bytes_[offset_] != kRuntimePagePayloadMagic[0] ||
            bytes_[offset_ + 1U] != kRuntimePagePayloadMagic[1] ||
            bytes_[offset_ + 2U] != kRuntimePagePayloadMagic[2] ||
            bytes_[offset_ + 3U] != kRuntimePagePayloadMagic[3]) {
            return false;
        }
        offset_ += kRuntimePagePayloadMagic.size();
        return true;
    }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t offset_ = 0U;
};

using ClipPoint = std::array<double, 4U>;
constexpr double kMinimumClipW = 1e-12;

ClipPoint project_point(const OverlayProjection& projection, core::Vec3d point) {
    ClipPoint projected{};
    for (std::size_t row = 0U; row < projected.size(); ++row) {
        const auto* m = projection.values.data() + row * 4U;
        projected[row] = m[0] * point.x + m[1] * point.y + m[2] * point.z + m[3];
    }
    return projected;
}

std::vector<core::Vec2d> clipped_outline(std::array<ClipPoint, 3U> triangle) {
    double scale = 0.0;
    for (const auto& point : triangle)
        for (const double component : point) scale = std::max(scale, std::abs(component));
    if (scale < kMinimumClipW) return {};
    for (auto& point : triangle)
        for (double& component : point) component /= scale;

    std::vector<ClipPoint> polygon(triangle.begin(), triangle.end()), clipped;
    const auto clip = [&](const auto& distance) {
        if (polygon.empty()) return;
        clipped.clear();
        auto previous = polygon.back();
        double previous_distance = distance(previous);
        for (const auto& point : polygon) {
            const double current_distance = distance(point);
            const bool inside = current_distance >= 0.0;
            if (inside != (previous_distance >= 0.0)) {
                const double t = previous_distance / (previous_distance - current_distance);
                ClipPoint intersection{};
                for (std::size_t i = 0U; i < intersection.size(); ++i)
                    intersection[i] = std::lerp(previous[i], point[i], t);
                clipped.push_back(intersection);
            }
            if (inside) clipped.push_back(point);
            previous = point;
            previous_distance = current_distance;
        }
        polygon.swap(clipped);
    };
    clip([&](const ClipPoint& point) { return point[3] - kMinimumClipW / scale; });
    clip([](const ClipPoint& point) { return point[2]; });
    clip([](const ClipPoint& point) { return point[3] - point[2]; });
    for (std::size_t axis = 0U; axis < 2U; ++axis) {
        clip([axis](const ClipPoint& point) { return point[3] + point[axis]; });
        clip([axis](const ClipPoint& point) { return point[3] - point[axis]; });
    }
    if (polygon.size() < 3U) return {};
    std::vector<core::Vec2d> outline;
    outline.reserve(polygon.size());
    for (const auto& point : polygon) {
        if (!(point[3] > 0.0)) return {};
        outline.push_back({std::clamp(point[0] / point[3], -1.0, 1.0),
                           std::clamp(point[1] / point[3], -1.0, 1.0)});
    }
    return outline;
}

} // namespace

core::Result<RuntimePagePayload> decode_runtime_page_payload(
    std::span<const std::uint8_t> payload) {
    if (payload.size() < kHeaderBytes || payload.size() > kMaxPageBytes) {
        return core::Result<RuntimePagePayload>::failure(validation(
            "web geometry runtime page payload is outside the bounded size"));
    }
    Reader reader(payload);
    if (!reader.read_magic()) {
        return core::Result<RuntimePagePayload>::failure(
            invalid("web geometry runtime page payload magic is unsupported"));
    }
    std::uint32_t version = 0U;
    std::uint32_t cluster_count = 0U;
    if (!reader.read_u32(version) || version != kRuntimePagePayloadVersion ||
        !reader.read_u32(cluster_count) || cluster_count == 0U ||
        cluster_count > kMaxClusters || cluster_count > reader.remaining() / (kClusterHeaderBytes + kTriangleBytes)) {
        return core::Result<RuntimePagePayload>::failure(
            invalid("web geometry runtime page payload header is invalid"));
    }

    RuntimePagePayload result;
    result.clusters.reserve(cluster_count);
    std::set<ClusterId> cluster_ids;
    std::size_t triangle_total = 0U;
    for (std::uint32_t cluster_index = 0U; cluster_index < cluster_count; ++cluster_index) {
        RuntimePagePayloadCluster cluster;
        std::uint32_t triangle_count = 0U;
        if (!reader.read_u32(cluster.cluster) || !reader.read_u32(triangle_count) ||
            !cluster_ids.insert(cluster.cluster).second || triangle_count == 0U ||
            triangle_count > kMaxTriangles ||
            triangle_total > kMaxTriangles - triangle_count ||
            static_cast<std::size_t>(triangle_count) > reader.remaining() / kTriangleBytes) {
            return core::Result<RuntimePagePayload>::failure(validation(
                "web geometry runtime page cluster record is invalid"));
        }
        triangle_total += triangle_count;
        cluster.triangles.resize(triangle_count);
        for (auto& triangle : cluster.triangles) {
            std::uint64_t face = 0U;
            if (!reader.read_u32(triangle.source_triangle) || !reader.read_u64(face) ||
                face == 0U) {
                return core::Result<RuntimePagePayload>::failure(invalid(
                    "web geometry runtime page triangle identity is truncated"));
            }
            triangle.source_face = geometry::FaceId{face};
            for (std::size_t corner = 0U; corner < 3U; ++corner) {
                auto& position = triangle.positions[corner];
                auto& normal = triangle.normals[corner];
                if (!reader.read_f64(position.x) || !reader.read_f64(position.y) ||
                    !reader.read_f64(position.z) || !reader.read_f64(normal.x) ||
                    !reader.read_f64(normal.y) || !reader.read_f64(normal.z) ||
                    !position.finite() || !normal.finite()) {
                    return core::Result<RuntimePagePayload>::failure(invalid(
                        "web geometry runtime page triangle geometry is invalid"));
                }
            }
        }
        result.clusters.push_back(std::move(cluster));
    }
    if (reader.remaining() != 0U) {
        return core::Result<RuntimePagePayload>::failure(validation(
            "web geometry runtime page payload contains trailing data"));
    }
    return core::Result<RuntimePagePayload>::success(std::move(result));
}

core::Result<RuntimeClusterPointerResult> sample_runtime_cluster_pointer(
    const RuntimePagePayloadCluster& cluster, const OverlayProjection& projection,
    OverlayViewport viewport, double pixel_x, double pixel_y) {
    using Result = core::Result<RuntimeClusterPointerResult>;
    if (auto valid = projection.validate(); !valid) return Result::failure(valid.error());
    if (auto valid = viewport.validate(); !valid) return Result::failure(valid.error());
    if (!std::isfinite(pixel_x) || !std::isfinite(pixel_y) || pixel_x < 0.0 || pixel_y < 0.0 ||
        pixel_x >= viewport.width || pixel_y >= viewport.height) {
        return Result::failure(invalid("web geometry pointer must be inside the captured viewport"));
    }
    const double x = 2.0 * pixel_x / viewport.width - 1.0;
    const double y = 1.0 - 2.0 * pixel_y / viewport.height;
    const auto cross_2d = [](core::Vec2d a, core::Vec2d b) { return a.x * b.y - a.y * b.x; };
    constexpr double kEdgeTolerance = 32.0 * std::numeric_limits<double>::epsilon();
    struct Candidate {
        const RuntimePagePayloadTriangle* triangle;
        double normalized_depth;
    };
    std::vector<Candidate> hits;
    for (const auto& triangle : cluster.triangles) {
        std::array<double, 3U> depth{}, clip_w{};
        std::array<core::Vec2d, 3U> offset{};
        double scale = 0.0;
        // Intersect the triangle with x_clip = x*w and y_clip = y*w in
        // homogeneous coordinates. Only the resulting hit needs to be clipped.
        for (std::size_t corner = 0U; corner < 3U; ++corner) {
            const auto point = project_point(projection, triangle.positions[corner]);
            clip_w[corner] = point[3];
            depth[corner] = point[2];
            offset[corner] = {point[0] - x * clip_w[corner], point[1] - y * clip_w[corner]};
            if (!offset[corner].finite() || !std::isfinite(depth[corner]) || !std::isfinite(clip_w[corner])) {
                return Result::failure(validation("web geometry triangle projection exceeded its finite range"));
            }
            scale = std::max({scale, std::abs(offset[corner].x), std::abs(offset[corner].y)});
        }
        if (scale == 0.0) continue;
        for (auto& value : offset) value = {value.x / scale, value.y / scale};
        std::array<double, 3U> barycentric{cross_2d(offset[1], offset[2]), cross_2d(offset[2], offset[0]),
                                          cross_2d(offset[0], offset[1])};
        const double determinant = barycentric[0] + barycentric[1] + barycentric[2];
        if (std::abs(determinant) <= kEdgeTolerance) continue;
        for (auto& weight : barycentric) weight /= determinant;
        if (std::any_of(barycentric.begin(), barycentric.end(), [](double weight) { return weight < -kEdgeTolerance; })) {
            continue;
        }
        double z_hit = 0.0;
        double w_hit = 0.0;
        for (std::size_t corner = 0U; corner < 3U; ++corner) {
            z_hit += barycentric[corner] * depth[corner];
            w_hit += barycentric[corner] * clip_w[corner];
        }
        if (!std::isfinite(z_hit) || !std::isfinite(w_hit)) {
            return Result::failure(validation("web geometry triangle hit exceeded its finite depth range"));
        }
        if (w_hit <= kMinimumClipW || z_hit < 0.0 || z_hit > w_hit) continue;
        hits.push_back({&triangle, z_hit / w_hit});
    }
    if (hits.empty()) return Result::success({});
    const auto nearest = std::min_element(hits.begin(), hits.end(), [](const auto& left, const auto& right) {
        if (left.normalized_depth != right.normalized_depth) return left.normalized_depth < right.normalized_depth;
        return left.triangle->source_triangle < right.triangle->source_triangle;
    });
    const bool ambiguous = std::any_of(hits.begin(), hits.end(), [&](const auto& other) {
        return other.triangle->source_face != nearest->triangle->source_face &&
               other.normalized_depth - nearest->normalized_depth <= 1e-12;
    });
    if (ambiguous) return Result::success({.ambiguous = true});
    const auto& triangle = *nearest->triangle;
    return Result::success({.hit = RuntimeClusterPointerHit{triangle.source_face, triangle.source_triangle,
        nearest->normalized_depth, clipped_outline({project_point(projection, triangle.positions[0]),
            project_point(projection, triangle.positions[1]), project_point(projection, triangle.positions[2])})}});
}

} // namespace carto::web_geometry
