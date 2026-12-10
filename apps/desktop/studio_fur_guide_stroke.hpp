#pragma once

#include <carto/biological/fur_coat_texture.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace carto::studio {

// Draft history stores only the edited layer. Stable ID allocation remains
// outside history so a new edit cannot reuse an ID from a discarded edit.
class FurGuideDraftHistory {
public:
    struct LayerState {
        std::size_t layer{};
        std::vector<biological::FurUvStrand> strands;
        std::vector<std::size_t> stroke_sizes;

        [[nodiscard]] std::size_t bytes() const noexcept {
            std::size_t size = sizeof(LayerState) + strands.size() * sizeof(biological::FurUvStrand) +
                stroke_sizes.size() * sizeof(std::size_t);
            for (const auto& strand : strands) size += strand.path.size() * sizeof(core::Vec2d);
            return size;
        }
    };

    [[nodiscard]] static LayerState capture(const biological::FurCoatGuideSource& source, std::size_t layer) {
        return {layer, layer == 0U ? source.underfur_strands : source.guard_strands, source.painted_strokes[layer]};
    }

    [[nodiscard]] bool can_undo() const noexcept { return !undo_.states.empty(); }
    [[nodiscard]] bool can_redo() const noexcept { return !redo_.states.empty(); }

    void record(LayerState prior) {
        undo_.push(std::move(prior));
        redo_.states.clear();
        redo_.bytes = 0U;
    }

    [[nodiscard]] std::optional<std::size_t> undo(biological::FurCoatGuideSource& source) {
        return restore(source, undo_, redo_);
    }

    [[nodiscard]] std::optional<std::size_t> redo(biological::FurCoatGuideSource& source) {
        return restore(source, redo_, undo_);
    }

private:
    struct Stack {
        static constexpr std::size_t kMaxEdits = 32U;
        static constexpr std::size_t kMaxBytes = 32U * 1024U * 1024U;
        std::deque<LayerState> states;
        std::size_t bytes{0U};

        void push(LayerState state) {
            const auto size = state.bytes();
            states.push_back(std::move(state));
            bytes += size;
            // Keep a contiguous undo chain. Older snapshots may be dropped,
            // but we never skip over an unrecorded edit.
            while (states.size() > kMaxEdits || bytes > kMaxBytes) {
                bytes -= states.front().bytes();
                states.pop_front();
            }
        }
    };

    [[nodiscard]] static std::optional<std::size_t> restore(
        biological::FurCoatGuideSource& source, Stack& from, Stack& to) {
        if (from.states.empty()) return std::nullopt;
        auto& saved = from.states.back();
        const auto layer = saved.layer;
        to.push(capture(source, layer));
        from.bytes -= saved.bytes();
        auto& strands = layer == 0U ? source.underfur_strands : source.guard_strands;
        strands = std::move(saved.strands);
        source.painted_strokes[layer] = std::move(saved.stroke_sizes);
        from.states.pop_back();
        return layer;
    }

    Stack undo_, redo_;
};

// Locally painted strokes describe a suffix of the draft. An imported
// prefix has no recoverable group boundaries in CFUR.
[[nodiscard]] inline bool remove_fur_draft_strand(std::vector<biological::FurUvStrand>& strands,
    std::vector<std::size_t>& painted_stroke_sizes, std::size_t index) {
    if (index >= strands.size()) return false;
    auto stroke_end = strands.size();
    auto selected_stroke = painted_stroke_sizes.end();
    for (auto stroke = painted_stroke_sizes.end(); stroke != painted_stroke_sizes.begin();) {
        --stroke;
        if (*stroke == 0U || *stroke > stroke_end) return false;
        const auto stroke_start = stroke_end - *stroke;
        if (index >= stroke_start && index < stroke_end) selected_stroke = stroke;
        stroke_end = stroke_start;
    }
    strands.erase(strands.begin() + static_cast<std::ptrdiff_t>(index));
    if (selected_stroke != painted_stroke_sizes.end() && --*selected_stroke == 0U)
        painted_stroke_sizes.erase(selected_stroke);
    return true;
}

class FurGuideStroke {
public:
    void clear() noexcept {
        samples_.clear();
        cancelled_ = false;
    }

    void cancel() noexcept {
        samples_.clear();
        cancelled_ = true;
    }

    [[nodiscard]] bool cancelled() const noexcept { return cancelled_; }
    [[nodiscard]] bool empty() const noexcept { return samples_.empty(); }
    [[nodiscard]] std::span<const core::Vec2d> samples() const noexcept { return samples_; }

    void sample(core::Vec2d uv, core::Vec2d canvas, bool tip) {
        if (cancelled_) return;
        if (!samples_.empty()) {
            const auto delta = in_pixels(uv - samples_.back(), canvas);
            if (!tip && delta.length_squared() < 4.0) return;
            if (tip && (uv - samples_.back()).length_squared() <= 1.0e-18) {
                if (samples_.size() > 1U) samples_.back() = uv;
                return;
            }
        }
        if (samples_.size() == kMaxSamples) {
            cancel();
            return;
        }
        samples_.push_back(uv);
    }

    // Keep root and tip, then split at the furthest sampled deviation until
    // the guide is within one canvas pixel or exceeds the canonical knot bound.
    [[nodiscard]] std::vector<core::Vec2d> guide(core::Vec2d canvas) const {
        if (samples_.size() < 2U) return {};
        if (samples_.size() == 2U && in_pixels(samples_.back() - samples_.front(), canvas).length_squared() < 4.0)
            return {};
        std::array<bool, kMaxSamples> keep{};
        const auto last = samples_.size() - 1U;
        keep[0] = keep[last] = true;
        for (std::size_t points = 2U;; ++points) {
            std::size_t furthest = 0U;
            double error_squared = 1.0;
            for (std::size_t begin = 0U, end = 1U; end <= last; ++end) {
                if (!keep[end]) continue;
                const auto segment = in_pixels(samples_[end] - samples_[begin], canvas);
                const double length_squared = segment.length_squared();
                double furthest_along = 0.0;
                for (std::size_t i = begin + 1U; i < end; ++i) {
                    const auto offset = in_pixels(samples_[i] - samples_[begin], canvas);
                    const double along = length_squared > 0.0
                        ? std::clamp(core::dot(offset, segment) / length_squared, 0.0, 1.0) : 0.0;
                    // A reversal along a straight line also changes strand
                    // length and taper, even when its lateral error is zero.
                    const double reversal = std::max(0.0, furthest_along - along);
                    furthest_along = std::max(furthest_along, along);
                    const double error = std::max((offset - segment * along).length_squared(),
                        reversal * reversal * length_squared);
                    if (error <= error_squared) continue;
                    error_squared = error;
                    furthest = i;
                }
                begin = end;
            }
            if (furthest == 0U) break;
            if (points == biological::FurUvStrand::kMaxPathPoints) return {};
            keep[furthest] = true;
        }

        std::vector<core::Vec2d> path;
        path.reserve(biological::FurUvStrand::kMaxPathPoints);
        for (std::size_t i = 0U; i <= last; ++i) {
            if (!keep[i]) continue;
            if (!path.empty() && (samples_[i] - path.back()).length_squared() <= 1.0e-18) {
                if (i == last) return {};
                continue;
            }
            path.push_back(samples_[i]);
        }
        return path;
    }

private:
    static constexpr std::size_t kMaxSamples = 512U;

    [[nodiscard]] static core::Vec2d in_pixels(core::Vec2d uv, core::Vec2d canvas) noexcept {
        return {uv.x * canvas.x, uv.y * canvas.y};
    }

    std::vector<core::Vec2d> samples_;
    bool cancelled_ = false;
};

inline constexpr int kMaxFurStreamFibers = 32;
inline constexpr std::size_t kMaxFurStreamKnots = 17U;

// The stroke supplies flow in texture-pixel space. Each fiber starts at a
// different distance along it and tracks the local tangent as the stroke bends.
[[nodiscard]] inline std::vector<biological::FurUvStrand> fur_stream_candidates(
    const biological::FurUvStrand& style, core::Vec2d extent, int count,
    double spread, double fiber_length) {
    std::array<double, biological::FurUvStrand::kMaxPathPoints> distance{};
    std::array<core::Vec2d, biological::FurUvStrand::kMaxPathPoints> pixels{};
    const auto& path = style.path;
    if (path.size() < 2U || path.size() > pixels.size() || count < 1 || count > kMaxFurStreamFibers ||
        !extent.finite() || extent.x <= 0.0 || extent.y <= 0.0 ||
        !std::isfinite(spread) || spread <= 0.0 || !std::isfinite(fiber_length) || fiber_length <= 0.0) return {};
    if (!std::all_of(path.begin(), path.end(), [](const auto uv) {
        return uv.finite() && uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0;
    })) return {};
    for (std::size_t i = 0U; i < path.size(); ++i) {
        pixels[i] = {path[i].x * extent.x, path[i].y * extent.y};
        if (i != 0U) {
            const double step = std::sqrt((pixels[i] - pixels[i - 1U]).length_squared());
            distance[i] = distance[i - 1U] + step;
        }
    }
    const auto distances = std::span(distance).first(path.size());
    const double total = distances.back();
    const auto sample = [&](double along) {
        const auto found = std::upper_bound(distances.begin(), distances.end(), along);
        if (found == distances.end()) return pixels[path.size() - 1U];
        const auto end = static_cast<std::size_t>(found - distances.begin());
        const double t = (along - distance[end - 1U]) / (distance[end] - distance[end - 1U]);
        return pixels[end - 1U] + (pixels[end] - pixels[end - 1U]) * t;
    };
    // A local fixed-width hash varies neighboring fibers without global RNG
    // state. Saved guides carry the explicit paths and styles.
    std::uint64_t seed = style.id;
    const auto random_unit = [&seed] {
        seed += 0x9e3779b97f4a7c15ULL;
        auto bits = seed;
        bits = (bits ^ (bits >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        bits = (bits ^ (bits >> 27U)) * 0x94d049bb133111ebULL;
        return static_cast<double>((bits ^ (bits >> 31U)) >> 40U) / 16'777'216.0;
    };
    std::vector<biological::FurUvStrand> fibers;
    fibers.reserve(static_cast<std::size_t>(count));
    if (total < 2.0) return fibers;
    for (int i = 0; i < count; ++i) {
        const double length = std::min(total, fiber_length * std::lerp(0.65, 1.25, random_unit()));
        const double root = (total - length) * (static_cast<double>(i) + random_unit()) / count;
        const double offset = spread * (random_unit() - 0.5);
        const double drift = spread * 0.30 * (random_unit() - 0.5);
        const double width_scale = std::lerp(0.7, 1.25, random_unit());
        const auto segments = std::clamp(static_cast<std::size_t>(std::ceil(length / 4.0)),
            std::size_t{2U}, kMaxFurStreamKnots - 1U);
        auto fiber = style;
        fiber.path.clear();
        fiber.path.reserve(segments + 1U);
        fiber.root_width_texels *= width_scale;
        fiber.tip_width_texels *= width_scale;
        fiber.opacity *= std::lerp(0.7, 1.0, random_unit());
        for (std::size_t knot = 0U; knot <= segments; ++knot) {
            const double t = static_cast<double>(knot) / static_cast<double>(segments);
            const double along = root + length * t;
            const auto direction = sample(std::min(total, along + 2.0)) - sample(std::max(0.0, along - 2.0));
            const double magnitude = std::sqrt(direction.length_squared());
            if (magnitude <= 1.0e-8) break;
            const core::Vec2d normal{-direction.y / magnitude, direction.x / magnitude};
            const auto point = sample(along) + normal * (offset + drift * t * t);
            const core::Vec2d uv{point.x / extent.x, point.y / extent.y};
            if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 ||
                (!fiber.path.empty() && (uv - fiber.path.back()).length_squared() <= 1.0e-18)) break;
            fiber.path.push_back(uv);
        }
        if (fiber.path.size() == segments + 1U) fibers.push_back(std::move(fiber));
    }
    return fibers;
}

} // namespace carto::studio
