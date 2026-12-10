#include <carto/biological/fur_coat_texture.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace carto::biological {
namespace {

constexpr std::uint32_t kMaxExtent = FurCoatTexture::kMaxExtent;
constexpr std::size_t kMaxPathPoints = FurUvStrand::kMaxPathPoints;
constexpr std::array<std::uint8_t, 5U> kGuideMagic{'C', 'F', 'U', 'R', '1'};
constexpr std::array<std::uint8_t, 5U> kArtisticGuideMagic{'C', 'F', 'U', 'R', '2'};
constexpr std::array<std::uint8_t, 5U> kPaintedGuideMagic{'C', 'F', 'U', 'R', '3'};
constexpr LayerId kArtisticUnderfur{1U};
constexpr LayerId kArtisticGuardHair{2U};

void append_integer(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
    for (unsigned shift = 0U; shift < 64U; shift += 8U) {
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void append_real(std::vector<std::uint8_t>& bytes, double value) {
    append_integer(bytes, std::bit_cast<std::uint64_t>(value == 0.0 ? 0.0 : value));
}

void append_digest(std::vector<std::uint8_t>& bytes, const assets::Sha256Digest& digest) {
    bytes.insert(bytes.end(), digest.bytes.begin(), digest.bytes.end());
}

bool unit_value(double value) { return std::isfinite(value) && value >= 0.0 && value <= 1.0; }

bool valid_extent(std::uint64_t width, std::uint64_t height) {
    return width > 0U && height > 0U && width <= kMaxExtent && height <= kMaxExtent &&
        width * height <= FurCoatTexture::kMaxTexels;
}

bool valid_strand(const FurUvStrand& strand) {
    return strand.id != 0U && strand.path.size() >= 2U && strand.path.size() <= kMaxPathPoints &&
        std::isfinite(strand.root_width_texels) && strand.root_width_texels > 0.0 &&
        strand.root_width_texels <= FurUvStrand::kMaxWidthTexels && std::isfinite(strand.tip_width_texels) &&
        strand.tip_width_texels >= 0.0 && strand.tip_width_texels <= strand.root_width_texels &&
        unit_value(strand.opacity) && std::all_of(strand.root_linear_rgb.begin(), strand.root_linear_rgb.end(), unit_value) &&
        std::all_of(strand.tip_linear_rgb.begin(), strand.tip_linear_rgb.end(), unit_value) &&
        std::all_of(strand.path.begin(), strand.path.end(), [](const auto point) {
            return unit_value(point.x) && unit_value(point.y);
        });
}

bool encode_strands(const FurUvLayer& layer, std::vector<std::uint8_t>& bytes, std::size_t& remaining_segments) {
    if (layer.strands.empty() || layer.strands.size() > remaining_segments) return false;
    append_integer(bytes, layer.layer.value);
    append_integer(bytes, layer.strands.size());
    std::uint64_t previous_id = 0U;
    for (const auto& strand : layer.strands) {
        if (strand.id <= previous_id || !valid_strand(strand) || strand.path.size() - 1U > remaining_segments) return false;
        remaining_segments -= strand.path.size() - 1U;
        previous_id = strand.id;
        append_integer(bytes, strand.id);
        append_integer(bytes, strand.path.size());
        append_real(bytes, strand.root_width_texels);
        append_real(bytes, strand.tip_width_texels);
        append_real(bytes, strand.opacity);
        for (const auto color : strand.root_linear_rgb) append_real(bytes, color);
        for (const auto color : strand.tip_linear_rgb) append_real(bytes, color);
        for (const auto point : strand.path) {
            append_real(bytes, point.x);
            append_real(bytes, point.y);
        }
    }
    return true;
}

struct GuideReader {
    std::span<const std::uint8_t> remaining;
    bool valid = true;

    std::span<const std::uint8_t> take(std::size_t count) {
        if (count > remaining.size()) {
            valid = false;
            return {};
        }
        const auto bytes = remaining.first(count);
        remaining = remaining.subspan(count);
        return bytes;
    }

    std::uint64_t integer() {
        const auto bytes = take(8U);
        std::uint64_t value{};
        for (std::size_t i = 0U; i < bytes.size(); ++i)
            value |= static_cast<std::uint64_t>(bytes[i]) << (8U * i);
        return value;
    }

    double real() {
        const auto raw = integer();
        if (raw == 0x8000000000000000ULL) valid = false; // writer canonicalizes zero
        return std::bit_cast<double>(raw);
    }

    assets::Sha256Digest digest() {
        assets::Sha256Digest result;
        const auto bytes = take(result.bytes.size());
        std::copy(bytes.begin(), bytes.end(), result.bytes.begin());
        return result;
    }
};

bool write_stroke_sizes(std::vector<std::uint8_t>& bytes, std::span<const std::size_t> groups,
                        std::size_t strand_count) {
    if (groups.size() > strand_count) return false;
    append_integer(bytes, groups.size());
    for (const auto count : groups) {
        if (count == 0U || count > strand_count) return false;
        append_integer(bytes, count);
        strand_count -= count;
    }
    return true;
}

bool read_stroke_sizes(GuideReader& reader, std::vector<std::size_t>& groups, std::size_t strand_count) {
    const auto count = reader.integer();
    if (!reader.valid || count > strand_count || count > reader.remaining.size() / 8U) return false;
    groups.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t i = 0U; i < count; ++i) {
        const auto size = reader.integer();
        if (!reader.valid || size == 0U || size > strand_count) return false;
        groups.push_back(static_cast<std::size_t>(size));
        strand_count -= static_cast<std::size_t>(size);
    }
    return true;
}

bool read_strands(GuideReader& reader, LayerId& layer, std::vector<FurUvStrand>& strands, std::size_t& remaining_segments) {
    layer.value = reader.integer();
    const auto count = reader.integer();
    constexpr std::size_t kMinimumStrandBytes = 120U; // 15 little-endian words
    if (!reader.valid || !layer || count == 0U || count > remaining_segments ||
        count > reader.remaining.size() / kMinimumStrandBytes) return false;
    strands.reserve(static_cast<std::size_t>(count));
    std::uint64_t previous_id = 0U;
    for (std::uint64_t index = 0U; index < count; ++index) {
        FurUvStrand strand;
        strand.id = reader.integer();
        const auto points = reader.integer();
        if (!reader.valid || points < 2U || points > kMaxPathPoints || points - 1U > remaining_segments)
            return false;
        strand.root_width_texels = reader.real();
        strand.tip_width_texels = reader.real();
        strand.opacity = reader.real();
        for (auto& color : strand.root_linear_rgb) color = reader.real();
        for (auto& color : strand.tip_linear_rgb) color = reader.real();
        strand.path.reserve(static_cast<std::size_t>(points));
        for (std::uint64_t n = 0U; n < points; ++n) strand.path.push_back({reader.real(), reader.real()});
        if (!reader.valid || strand.id <= previous_id || !valid_strand(strand)) return false;
        previous_id = strand.id;
        remaining_segments -= static_cast<std::size_t>(points - 1U);
        strands.push_back(std::move(strand));
    }
    return true;
}

struct Pixel {
    std::array<float, 3U> color{}; // premultiplied and linear
    float alpha{};
    float relief{};
};

struct FurDirection {
    // A doubled angle represents an axis, so reversing a strand does not
    // cancel its highlight. The oriented vector helps keep nearby signs stable.
    core::Vec2d axis{}, oriented{};

    void cover(core::Vec2d direction, double weight, double transmission) {
        const core::Vec2d axial{direction.x * direction.x - direction.y * direction.y,
                                2.0 * direction.x * direction.y};
        axis = axis * transmission + axial * weight;
        oriented = oriented * transmission + direction * weight;
    }
};

Pixel over(const Pixel& front, const Pixel& back) {
    const float transmitted = 1.0F - front.alpha;
    return {{front.color[0] + transmitted * back.color[0], front.color[1] + transmitted * back.color[1],
             front.color[2] + transmitted * back.color[2]}, front.alpha + transmitted * back.alpha,
            front.relief + transmitted * back.relief};
}

template<class Sample>
float decode_srgb(Sample channel) {
    const float value = static_cast<float>(channel) / std::numeric_limits<Sample>::max();
    return value <= 0.04045F ? value / 12.92F : std::pow((value + 0.055F) / 1.055F, 2.4F);
}

template<class Sample>
Pixel skin_pixel(std::span<const Sample> samples, std::size_t i) {
    Pixel skin;
    if (samples.empty()) return skin;
    const auto base = samples.subspan(i * 4U, 4U);
    skin.alpha = static_cast<float>(base[3U]) / std::numeric_limits<Sample>::max();
    for (std::size_t c = 0U; c < skin.color.size(); ++c)
        skin.color[c] = skin.alpha * decode_srgb(base[c]);
    return skin;
}

bool valid_skin(const FurCoatTextureRequest& request) {
    const auto count = static_cast<std::uint64_t>(request.width) * request.height * 4U;
    if (!request.skin_rgba16.empty()) return request.skin_rgba.empty() && request.skin_rgba16.size() == count;
    return request.skin_rgba.empty() || request.skin_rgba.size() == count;
}

template<class Sample = std::uint8_t>
Sample quantize(float value) {
    return static_cast<Sample>(std::lround(std::clamp(value, 0.0F, 1.0F) * std::numeric_limits<Sample>::max()));
}

template<class Sample, class BaseSample>
void store_base(std::span<const BaseSample> base, std::vector<Sample>& output) {
    if constexpr (sizeof(Sample) == sizeof(BaseSample)) {
        output.insert(output.end(), base.begin(), base.end());
    } else {
        for (const auto sample : base) {
            output.push_back(quantize<Sample>(static_cast<float>(sample) / std::numeric_limits<BaseSample>::max()));
        }
    }
}

std::vector<std::uint8_t> display_rgba8(std::span<const std::uint16_t> samples) {
    std::vector<std::uint8_t> preview;
    preview.reserve(samples.size());
    store_base(samples, preview);
    return preview;
}

std::array<float, 4U> straight_rgba(const Pixel& pixel) {
    std::array<float, 4U> rgba{};
    std::size_t index = 0U;
    for (const auto channel : pixel.color) {
        const float linear = pixel.alpha > 0.0F ? std::clamp(channel / pixel.alpha, 0.0F, 1.0F) : 0.0F;
        rgba[index++] = linear <= 0.0031308F ? 12.92F * linear : 1.055F * std::pow(linear, 1.0F / 2.4F) - 0.055F;
    }
    rgba[3U] = pixel.alpha;
    return rgba;
}

void store_rgba(const Pixel& pixel, std::vector<std::uint8_t>& output, std::vector<std::uint16_t>* precise) {
    const auto rgba = straight_rgba(pixel);
    for (const auto channel : rgba) output.push_back(quantize(channel));
    if (precise) {
        for (const auto channel : rgba) precise->push_back(quantize<std::uint16_t>(channel));
    }
}

assets::Sha256Digest digest_rgba16(std::span<const std::uint16_t> samples) {
    std::vector<std::uint8_t> canonical;
    canonical.reserve(samples.size() * 2U);
    for (const auto sample : samples) {
        canonical.push_back(static_cast<std::uint8_t>(sample >> 8U));
        canonical.push_back(static_cast<std::uint8_t>(sample));
    }
    return assets::sha256(canonical);
}

core::Result<std::vector<Pixel>> rasterize_layer(
    const FurUvLayer& layer, std::uint32_t width, std::uint32_t height, std::size_t& remaining_visits,
    std::span<const std::uint8_t> region_coverage, bool relief,
    std::span<const std::uint32_t> region_islands, std::span<const std::uint32_t> strand_islands,
    std::span<FurDirection> directions, double anisotropy,
    std::span<const std::array<float, 4U>> uv_to_tangent) {
    using Result = core::Result<std::vector<Pixel>>;
    const auto texels = static_cast<std::size_t>(width) * height;
    std::vector<Pixel> pixels(texels);
    struct Hit { float coverage{}, progress{}, crown{}; std::uint8_t segment{}; };
    std::vector<Hit> hits(texels);
    std::vector<std::size_t> touched;
    for (std::size_t strand_index = 0U; strand_index < layer.strands.size(); ++strand_index) {
        const auto& strand = layer.strands[strand_index];
        const auto strand_island = strand_islands.empty() ? 0U : strand_islands[strand_index];
        std::array<core::Vec2d, kMaxPathPoints> points;
        std::array<double, kMaxPathPoints> distance{};
        const auto count = strand.path.size();
        for (std::size_t i = 0U; i < count; ++i) {
            points[i] = {strand.path[i].x * width, strand.path[i].y * height};
            if (i == 0U) continue;
            const auto delta = points[i] - points[i - 1U];
            const double length = std::hypot(delta.x, delta.y);
            if (length < 1.0e-9) return Result::failure({core::ErrorCode::invalid_argument, "fur path contains a degenerate segment"});
            distance[i] = distance[i - 1U] + length;
        }
        const double limit = FurUvStrand::coverage_radius_texels(strand.root_width_texels);
        for (std::size_t i = 1U; i < count; ++i) {
            const auto a = points[i - 1U];
            const auto b = points[i];
            const auto axis = b - a;
            const int top = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y) - limit)));
            const int bottom = std::min(static_cast<int>(height), static_cast<int>(std::ceil(std::max(a.y, b.y) + limit)));
            const double squared_length = axis.length_squared();
            for (int y = top; y < bottom; ++y) {
                // Any contributing center is within the maximum radius of
                // a segment point no more than that far from this row in Y.
                // Bound those segment points first, then expand their X span.
                const double row = y + 0.5;
                double x0 = a.x, x1 = b.x;
                if (axis.y != 0.0) {
                    const double t0 = std::clamp((row - limit - a.y) / axis.y, 0.0, 1.0);
                    const double t1 = std::clamp((row + limit - a.y) / axis.y, 0.0, 1.0);
                    x0 = std::lerp(a.x, b.x, t0);
                    x1 = std::lerp(a.x, b.x, t1);
                }
                const int left = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - limit)));
                const int right = std::min(static_cast<int>(width), static_cast<int>(std::ceil(std::max(x0, x1) + limit)));
                const auto visits = static_cast<std::size_t>(right - left);
                if (visits > remaining_visits)
                    return Result::failure({core::ErrorCode::unsupported, "fur bake exceeds the bounded texel visit budget"});
                remaining_visits -= visits;
                for (int x = left; x < right; ++x) {
                    const auto index = static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x);
                    if (!region_coverage.empty() && region_coverage[index] == 0U) continue;
                    if (strand_island != 0U && region_islands[index] != strand_island) continue;
                    const auto relative = core::Vec2d{x + 0.5, y + 0.5} - a;
                    const double along = std::clamp((relative.x * axis.x + relative.y * axis.y) / squared_length, 0.0, 1.0);
                    const double progress = std::lerp(distance[i - 1U], distance[i], along) / distance[count - 1U];
                    const double width_at_hit = std::lerp(strand.root_width_texels, strand.tip_width_texels, progress);
                    const auto offset = relative - axis * along;
                    const double distance_from_strand = std::hypot(offset.x, offset.y);
                    const auto coverage = static_cast<float>(std::clamp(
                        FurUvStrand::coverage_radius_texels(width_at_hit) - distance_from_strand, 0.0, 1.0));
                    auto& hit = hits[index];
                    if (coverage <= hit.coverage) continue;
                    if (hit.coverage == 0.0F) touched.push_back(index);
                    const double radius = width_at_hit * 0.5;
                    const double crown = relief
                        ? std::sqrt(std::max(0.0, radius * radius - distance_from_strand * distance_from_strand)) : 0.0;
                    hit = {coverage, static_cast<float>(progress), static_cast<float>(crown), static_cast<std::uint8_t>(i)};
                }
            }
        }
        for (const auto index : touched) {
            const auto hit = hits[index];
            Pixel front;
            front.alpha = hit.coverage * static_cast<float>(strand.opacity);
            front.relief = hit.crown * front.alpha;
            if (!directions.empty()) {
                core::Vec2d direction{};
                if (front.alpha > 0.0F && anisotropy > 0.0) {
                    auto delta = strand.path[hit.segment] - strand.path[hit.segment - 1U];
                    if (!uv_to_tangent.empty()) {
                        const auto& matrix = uv_to_tangent[index];
                        delta = {matrix[0] * delta.x + matrix[1] * delta.y,
                                 matrix[2] * delta.x + matrix[3] * delta.y};
                    }
                    const double length = std::hypot(delta.x, delta.y);
                    if (!std::isfinite(length) || length <= 0.0)
                        return Result::failure({core::ErrorCode::validation_failed, "fur strand has no tangent direction at a covered texel"});
                    direction = delta * (1.0 / length);
                }
                directions[index].cover(direction, front.alpha * anisotropy, 1.0F - front.alpha);
            }
            for (std::size_t c = 0U; c < front.color.size(); ++c) {
                front.color[c] = front.alpha * static_cast<float>(
                    std::lerp(strand.root_linear_rgb[c], strand.tip_linear_rgb[c], static_cast<double>(hit.progress)));
            }
            pixels[index] = over(front, pixels[index]);
            hits[index] = {};
        }
        touched.clear();
    }
    return Result::success(std::move(pixels));
}

template<class Sample, class BaseSample>
void store_anisotropy(const FurDirection& coat, double skin_transmission, double skin_alpha,
                      std::span<const BaseSample> base, std::vector<Sample>& output) {
    constexpr auto full = std::numeric_limits<Sample>::max();
    constexpr auto neutral = static_cast<Sample>(full / 2U + 1U);
    constexpr double base_full = std::numeric_limits<BaseSample>::max();
    FurDirection skin;
    if (!base.empty()) {
        if (skin_transmission == 1.0) {
            store_base(base, output);
            return;
        }
        const core::Vec2d direction{2.0 * base[0] / base_full - 1.0, 2.0 * base[1] / base_full - 1.0};
        if (const double length = std::hypot(direction.x, direction.y); length > 0.01)
            skin.cover(direction * (1.0 / length), skin_transmission * skin_alpha * base[2] / base_full, 0.0);
    }
    const auto axis = coat.axis + skin.axis;
    const auto strength = quantize<Sample>(static_cast<float>(std::hypot(axis.x, axis.y)));
    if (strength == 0U) {
        output.insert(output.end(), {neutral, neutral, 0U, full});
        return;
    }
    const double angle = 0.5 * std::atan2(axis.y, axis.x);
    core::Vec2d direction{std::cos(angle), std::sin(angle)};
    const auto oriented = coat.oriented + skin.oriented;
    if (direction.x * oriented.x + direction.y * oriented.y < 0.0) direction = direction * -1.0;
    output.insert(output.end(), {quantize<Sample>(static_cast<float>(0.5 + 0.5 * direction.x)),
        quantize<Sample>(static_cast<float>(0.5 + 0.5 * direction.y)), strength, full});
}

} // namespace

assets::Sha256Digest fur_skin_digest16(std::span<const std::uint16_t> samples) {
    return digest_rgba16(samples);
}

core::Result<std::vector<std::uint8_t>> encode_fur_coat_guides(
    const FurCoatTextureRequest& request, std::array<std::span<const std::size_t>, 2U> painted_strokes) {
    using Result = core::Result<std::vector<std::uint8_t>>;
    const bool artistic = request.mode == FurCoatGuideMode::artistic;
    const bool source_valid = artistic
        ? request.expected_authoring_digest.is_zero() && request.artistic_uv_set != 0U &&
            request.underfur.layer == kArtisticUnderfur && request.guard_hair.layer == kArtisticGuardHair
        : request.mode == FurCoatGuideMode::biological_source &&
            !request.expected_authoring_digest.is_zero() && request.artistic_uv_set == 0U;
    if (!valid_extent(request.width, request.height) || !source_valid ||
        request.surface_digest.is_zero() || !request.underfur.layer || !request.guard_hair.layer ||
        request.underfur.layer == request.guard_hair.layer ||
        !valid_skin(request)) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur guides require a source, a bounded UV canvas and two distinct layers"});
    }
    try {
        const bool painted = !painted_strokes[0U].empty() || !painted_strokes[1U].empty();
        const auto& magic = painted ? kPaintedGuideMagic : artistic ? kArtisticGuideMagic : kGuideMagic;
        std::vector<std::uint8_t> bytes(magic.begin(), magic.end());
        if (painted) append_integer(bytes, static_cast<std::uint64_t>(request.mode));
        append_digest(bytes, request.expected_authoring_digest);
        append_digest(bytes, request.surface_digest);
        append_integer(bytes, request.width);
        append_integer(bytes, request.height);
        if (artistic) append_integer(bytes, request.artistic_uv_set);
        append_digest(bytes, request.skin_rgba16.empty() ? assets::sha256(request.skin_rgba) : fur_skin_digest16(request.skin_rgba16));
        std::size_t remaining_segments = FurCoatTexture::kMaxSegments;
        if (!encode_strands(request.underfur, bytes, remaining_segments) ||
            !encode_strands(request.guard_hair, bytes, remaining_segments) || bytes.size() > FurCoatGuideSource::kMaxBytes) {
            return Result::failure({core::ErrorCode::invalid_argument, "fur strand IDs, attributes, UV paths or segment count are invalid"});
        }
        if (painted && (!write_stroke_sizes(bytes, painted_strokes[0U], request.underfur.strands.size()) ||
            !write_stroke_sizes(bytes, painted_strokes[1U], request.guard_hair.strands.size()) ||
            bytes.size() > FurCoatGuideSource::kMaxBytes)) {
            return Result::failure({core::ErrorCode::invalid_argument, "fur stroke groups exceed their strand or file bounds"});
        }
        return Result::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return Result::failure({core::ErrorCode::invalid_state, "fur guide encoding could not allocate its buffers"});
    }
}

core::Result<FurCoatGuideSource> decode_fur_coat_guides(std::span<const std::uint8_t> bytes) {
    using Result = core::Result<FurCoatGuideSource>;
    const auto invalid = [] {
        return Result::failure({core::ErrorCode::invalid_argument, "fur guide file has an invalid CFUR header, value, or resource bound"});
    };
    if (bytes.size() < kGuideMagic.size() || bytes.size() > FurCoatGuideSource::kMaxBytes) return invalid();
    const bool painted = std::equal(kPaintedGuideMagic.begin(), kPaintedGuideMagic.end(), bytes.begin());
    bool artistic = std::equal(kArtisticGuideMagic.begin(), kArtisticGuideMagic.end(), bytes.begin());
    if (!painted && !artistic && !std::equal(kGuideMagic.begin(), kGuideMagic.end(), bytes.begin())) return invalid();
    try {
        GuideReader reader{bytes.subspan(kGuideMagic.size())};
        if (painted) {
            const auto mode = reader.integer();
            if (!reader.valid || (mode != static_cast<std::uint64_t>(FurCoatGuideMode::biological_source) &&
                mode != static_cast<std::uint64_t>(FurCoatGuideMode::artistic))) return invalid();
            artistic = mode == static_cast<std::uint64_t>(FurCoatGuideMode::artistic);
        }
        FurCoatGuideSource source;
        source.authoring_digest = reader.digest();
        source.surface_digest = reader.digest();
        const auto width = reader.integer();
        const auto height = reader.integer();
        if (artistic) {
            const auto uv_set = reader.integer();
            if (uv_set == 0U || uv_set > std::numeric_limits<std::uint32_t>::max()) return invalid();
            source.mode = FurCoatGuideMode::artistic;
            source.artistic_uv_set = static_cast<std::uint32_t>(uv_set);
        }
        source.skin_digest = reader.digest();
        if (!reader.valid || !valid_extent(width, height) || source.authoring_digest.is_zero() != artistic ||
            source.surface_digest.is_zero() || source.skin_digest.is_zero()) return invalid();
        source.width = static_cast<std::uint32_t>(width);
        source.height = static_cast<std::uint32_t>(height);
        std::size_t remaining_segments = FurCoatTexture::kMaxSegments;
        if (!read_strands(reader, source.underfur, source.underfur_strands, remaining_segments) ||
            !read_strands(reader, source.guard_hair, source.guard_strands, remaining_segments) ||
            source.underfur == source.guard_hair) return invalid();
        if (painted && (!read_stroke_sizes(reader, source.painted_strokes[0U], source.underfur_strands.size()) ||
            !read_stroke_sizes(reader, source.painted_strokes[1U], source.guard_strands.size()) ||
            (source.painted_strokes[0U].empty() && source.painted_strokes[1U].empty()))) return invalid();
        if (!reader.remaining.empty()) return invalid();
        if (artistic && (source.underfur != kArtisticUnderfur || source.guard_hair != kArtisticGuardHair))
            return invalid();
        return Result::success(std::move(source));
    } catch (const std::bad_alloc&) {
        return Result::failure({core::ErrorCode::invalid_state, "fur guide decoding could not allocate its buffers"});
    }
}

core::Result<FurCoatGuideSource> prepare_fur_coat_guide_source(
    const BiologicalAuthoringDocument& document, const assets::Sha256Digest& surface_digest,
    std::uint32_t width, std::uint32_t height, LayerId underfur, LayerId guard_hair) {
    using Result = core::Result<FurCoatGuideSource>;
    if (!valid_extent(width, height) || surface_digest.is_zero()) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur guides require a bounded UV canvas and exact mesh"});
    }
    const auto under = document.layers().find(underfur);
    const auto guard = document.layers().find(guard_hair);
    if (under == document.layers().end() || guard == document.layers().end() || under->second.owner != guard->second.owner ||
        under->second.family != LayerFamily::fur || guard->second.family != LayerFamily::fur ||
        under->second.order >= guard->second.order) {
        return Result::failure({core::ErrorCode::invalid_argument, "use distinct ordered fur layers on the same surface"});
    }
    const auto owner = document.structures().find(under->second.owner);
    if (owner == document.structures().end() || owner->second.geometry_digest != surface_digest) {
        return Result::failure({core::ErrorCode::stale_data, "fur layers do not bind the supplied UV surface"});
    }
    const auto authoring = document.canonical_digest();
    if (!authoring) return Result::failure(authoring.error());
    return Result::success({authoring.value(), surface_digest, assets::sha256(std::span<const std::uint8_t>{}),
                            width, height, underfur, guard_hair, {}, {}});
}

core::Result<FurCoatGuideSource> prepare_artistic_fur_coat_guides(
    const assets::Sha256Digest& surface_digest, std::uint32_t uv_set, std::uint32_t width, std::uint32_t height) {
    using Result = core::Result<FurCoatGuideSource>;
    if (!valid_extent(width, height) || surface_digest.is_zero() || uv_set == 0U) {
        return Result::failure({core::ErrorCode::invalid_argument, "artistic fur requires an exact mesh and bounded UV canvas"});
    }
    return Result::success({{}, surface_digest, assets::sha256(std::span<const std::uint8_t>{}),
                            width, height, kArtisticUnderfur, kArtisticGuardHair, {}, {}, FurCoatGuideMode::artistic, uv_set});
}

namespace {

template<class Sample, class BaseSample>
std::vector<Sample> relief_normals(const FurCoatTextureRequest& request,
    std::span<const Pixel> underfur, std::span<const Pixel> guard_hair, std::span<const BaseSample> base_map) {
    constexpr auto full = std::numeric_limits<Sample>::max();
    constexpr auto neutral = static_cast<Sample>(full / 2U + 1U);
    constexpr double base_full = std::numeric_limits<BaseSample>::max();
    const double shared_strength = request.layer_relief ? 1.0 : request.relief_strength;
    const auto height = [&](std::size_t i) {
        if (request.layer_relief) {
            return static_cast<float>(request.layer_relief->guard_hair * guard_hair[i].relief +
                (1.0F - guard_hair[i].alpha) * request.layer_relief->underfur * underfur[i].relief);
        }
        return guard_hair[i].relief + (1.0F - guard_hair[i].alpha) * underfur[i].relief;
    };
    const auto covered = [&](std::size_t i) {
        return request.region_coverage.empty() || request.region_coverage[i] != 0U;
    };
    std::vector<Sample> rgba;
    rgba.reserve(underfur.size() * 4U);
    for (std::size_t i = 0U; i < underfur.size(); ++i) {
        const auto x = i % request.width;
        const auto y = i / request.width;
        const auto sample = [&](std::size_t neighbor) {
            const bool same_chart = request.region_islands.empty() ||
                request.region_islands[neighbor] == request.region_islands[i];
            return covered(neighbor) && same_chart ? height(neighbor) : height(i);
        };
        const double dx = covered(i) ? (sample(x + 1U < request.width ? i + 1U : i) -
            sample(x != 0U ? i - 1U : i)) * shared_strength * 0.5 : 0.0;
        const double dy = covered(i) ? (sample(y + 1U < request.height ? i + request.width : i) -
            sample(y != 0U ? i - request.width : i)) * shared_strength * 0.5 : 0.0;
        const auto base = base_map.empty() ? std::span<const BaseSample>{} : base_map.subspan(i * 4U, 4U);
        if (dx == 0.0 && dy == 0.0) {
            if (base.empty()) rgba.insert(rgba.end(), {neutral, neutral, full, full});
            else store_base(base, rgba);
            continue;
        }
        const auto detail = core::Vec3d{-dx, -dy, 1.0}.normalized();
        const auto normal = base.empty() ? detail
            : core::Vec3d{2.0 * base[0] / base_full - 1.0 + detail.x,
                         2.0 * base[1] / base_full - 1.0 + detail.y,
                         (2.0 * base[2] / base_full - 1.0) * detail.z}.normalized();
        rgba.insert(rgba.end(), {quantize<Sample>(static_cast<float>(normal.x * 0.5 + 0.5)),
            quantize<Sample>(static_cast<float>(normal.y * 0.5 + 0.5)),
            quantize<Sample>(static_cast<float>(normal.z * 0.5 + 0.5)), full});
    }
    return rgba;
}

core::Result<FurCoatTexture> rasterize_fur_coat(
    std::optional<AuthoringSourceIdentity> source, const FurCoatTextureRequest& request) {
    using Result = core::Result<FurCoatTexture>;
    const auto texels = static_cast<std::uint64_t>(request.width) * request.height;
    if (!valid_extent(request.width, request.height) || !valid_skin(request)) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur bake requires a bounded, matching UV canvas"});
    }
    if (!request.region_coverage.empty() && (request.region_coverage.size() != texels ||
            std::any_of(request.region_coverage.begin(), request.region_coverage.end(), [](auto value) { return value > 1U; }))) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur region coverage must be a matching binary texel mask"});
    }
    const bool has_relief = request.layer_relief ? request.layer_relief->enabled() : request.relief_strength > 0.0;
    const bool has_anisotropy = request.layer_anisotropy && request.layer_anisotropy->enabled();
    const auto valid_base16 = [&](auto samples, auto legacy, bool enabled) {
        return samples.empty() || (request.retain_texture_precision && enabled && legacy.empty() &&
            samples.size() == texels * 4U);
    };
    if ((request.layer_anisotropy && !request.layer_anisotropy->valid()) ||
            !valid_base16(request.base_anisotropy_rgba16, request.base_anisotropy_rgba, has_anisotropy) ||
            (!request.base_anisotropy_rgba.empty() &&
                (!has_anisotropy || request.base_anisotropy_rgba.size() != texels * 4U)) ||
            (!request.uv_to_tangent.empty() && (!has_anisotropy || request.uv_to_tangent.size() != texels))) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur anisotropy requires bounded strengths and matching tangent data"});
    }
    const bool has_strand_islands = !request.strand_islands[0U].empty() || !request.strand_islands[1U].empty();
    if (has_strand_islands) {
        const auto all_bound = [](std::span<const std::uint32_t> islands, const FurUvLayer& layer) {
            return islands.size() == layer.strands.size() &&
                std::none_of(islands.begin(), islands.end(), [](auto island) { return island == 0U; });
        };
        if (request.region_islands.empty() || !all_bound(request.strand_islands[0U], request.underfur) ||
            !all_bound(request.strand_islands[1U], request.guard_hair)) {
            return Result::failure({core::ErrorCode::invalid_argument, "fur requires one nonzero root chart per strand"});
        }
    }
    if (!request.region_islands.empty()) {
        if ((!has_relief && !has_anisotropy && !has_strand_islands) || request.region_islands.size() != texels ||
            request.region_coverage.size() != texels) {
            return Result::failure({core::ErrorCode::invalid_argument, "fur chart labels require matching region coverage"});
        }
        for (std::size_t i = 0U; i < request.region_islands.size(); ++i) {
            if ((request.region_islands[i] == 0U) != (request.region_coverage[i] == 0U)) {
                return Result::failure({core::ErrorCode::invalid_argument, "fur chart labels disagree with coverage"});
            }
        }
    }
    if (!unit_value(request.relief_strength) ||
        !valid_base16(request.base_normal_rgba16, request.base_normal_rgba, has_relief) ||
        (request.layer_relief && (!request.layer_relief->valid() || request.relief_strength != 0.0)) ||
        (!request.base_normal_rgba.empty() &&
            (!has_relief || request.base_normal_rgba.size() != texels * 4U))) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur relief requires bounded strength and matching normal pixels"});
    }
    try {
        auto identity = encode_fur_coat_guides(request, request.painted_strokes);
        if (!identity) return Result::failure(identity.error());
        const auto input_digest = assets::sha256(identity.value());
        std::size_t remaining_visits = FurCoatTexture::kMaxTexelVisits;
        std::vector<FurDirection> directions(has_anisotropy ? texels : 0U);
        const auto under_pixels = rasterize_layer(request.underfur, request.width, request.height, remaining_visits,
            request.region_coverage, request.layer_relief ? request.layer_relief->underfur > 0.0 : has_relief,
            request.region_islands, request.strand_islands[0U], directions,
            has_anisotropy ? request.layer_anisotropy->underfur : 0.0, request.uv_to_tangent);
        if (!under_pixels) return Result::failure(under_pixels.error());
        const auto guard_pixels = rasterize_layer(request.guard_hair, request.width, request.height, remaining_visits,
            request.region_coverage, request.layer_relief ? request.layer_relief->guard_hair > 0.0 : has_relief,
            request.region_islands, request.strand_islands[1U], directions,
            has_anisotropy ? request.layer_anisotropy->guard_hair : 0.0, request.uv_to_tangent);
        if (!guard_pixels) return Result::failure(guard_pixels.error());

        FurCoatTexture texture{std::move(source), request.expected_authoring_digest, request.surface_digest, input_digest, {},
            request.width, request.height, request.underfur.layer, request.guard_hair.layer, {}, {}, {}};
        texture.strand_source_bytes = std::move(identity).value();
        texture.underfur_rgba.reserve(texels * 4U);
        texture.guard_hair_rgba.reserve(texels * 4U);
        texture.coat_rgba.reserve(texels * 4U);
        const auto precise = [&](std::vector<std::uint16_t>& samples) -> std::vector<std::uint16_t>* {
            if (!request.retain_texture_precision) return nullptr;
            samples.reserve(texels * 4U);
            return &samples;
        };
        auto* under16 = precise(texture.underfur_rgba16);
        auto* guard16 = precise(texture.guard_hair_rgba16);
        auto* coat16 = precise(texture.coat_rgba16);
        if (has_anisotropy && !precise(texture.anisotropy_rgba16)) texture.anisotropy_rgba.reserve(texels * 4U);
        for (std::size_t i = 0U; i < texels; ++i) {
            const auto skin = request.skin_rgba16.empty() ? skin_pixel(request.skin_rgba, i) : skin_pixel(request.skin_rgba16, i);
            const auto& underfur = under_pixels.value()[i];
            const auto& guard_hair = guard_pixels.value()[i];
            store_rgba(underfur, texture.underfur_rgba, under16);
            store_rgba(guard_hair, texture.guard_hair_rgba, guard16);
            store_rgba(over(guard_hair, over(underfur, skin)), texture.coat_rgba, coat16);
            if (has_anisotropy) {
                const auto pixel = [i](auto map) { return map.empty() ? map : map.subspan(i * 4U, 4U); };
                const double skin_transmission = (1.0 - underfur.alpha) * (1.0 - guard_hair.alpha);
                if (!request.retain_texture_precision) {
                    store_anisotropy(directions[i], skin_transmission, skin.alpha,
                        pixel(request.base_anisotropy_rgba), texture.anisotropy_rgba);
                } else if (!request.base_anisotropy_rgba16.empty()) {
                    store_anisotropy(directions[i], skin_transmission, skin.alpha,
                        pixel(request.base_anisotropy_rgba16), texture.anisotropy_rgba16);
                } else {
                    store_anisotropy(directions[i], skin_transmission, skin.alpha,
                        pixel(request.base_anisotropy_rgba), texture.anisotropy_rgba16);
                }
            }
        }
        std::vector<FurDirection>{}.swap(directions);
        if (!texture.anisotropy_rgba16.empty()) texture.anisotropy_rgba = display_rgba8(texture.anisotropy_rgba16);
        std::vector<std::uint8_t> result_digest_input{'C', 'F', 'U', 'R', 'T', '1'};
        append_digest(result_digest_input, input_digest);
        append_digest(result_digest_input, assets::sha256(texture.underfur_rgba));
        append_digest(result_digest_input, assets::sha256(texture.guard_hair_rgba));
        append_digest(result_digest_input, assets::sha256(texture.coat_rgba));
        if (coat16) {
            result_digest_input.insert(result_digest_input.end(), {'R', 'G', 'B', 'A', '1', '6'});
            append_digest(result_digest_input, digest_rgba16(*under16));
            append_digest(result_digest_input, digest_rgba16(*guard16));
            append_digest(result_digest_input, digest_rgba16(*coat16));
        }
        if (!request.region_coverage.empty())
            append_digest(result_digest_input, assets::sha256(request.region_coverage));
        if (has_strand_islands) {
            result_digest_input.insert(result_digest_input.end(), {'U', 'V', '1'});
            for (const auto islands : {request.region_islands, request.strand_islands[0U], request.strand_islands[1U]}) {
                append_integer(result_digest_input, islands.size());
                for (const auto island : islands) append_integer(result_digest_input, island);
            }
        }
        if (request.layer_relief) {
            result_digest_input.insert(result_digest_input.end(), {'L', 'R', '1'});
            append_real(result_digest_input, request.layer_relief->underfur);
            append_real(result_digest_input, request.layer_relief->guard_hair);
        }
        if (has_relief) {
            if (request.retain_texture_precision) {
                texture.relief_normal_rgba16 = request.base_normal_rgba16.empty()
                    ? relief_normals<std::uint16_t>(request, under_pixels.value(), guard_pixels.value(), request.base_normal_rgba)
                    : relief_normals<std::uint16_t>(request, under_pixels.value(), guard_pixels.value(), request.base_normal_rgba16);
                texture.relief_normal_rgba = display_rgba8(texture.relief_normal_rgba16);
                append_digest(result_digest_input, digest_rgba16(request.base_normal_rgba16));
                append_digest(result_digest_input, digest_rgba16(texture.relief_normal_rgba16));
            } else {
                texture.relief_normal_rgba = relief_normals<std::uint8_t>(request, under_pixels.value(), guard_pixels.value(),
                    request.base_normal_rgba);
            }
            if (!request.layer_relief) append_real(result_digest_input, request.relief_strength);
            append_digest(result_digest_input, assets::sha256(request.base_normal_rgba));
            append_digest(result_digest_input, assets::sha256(texture.relief_normal_rgba));
        }
        if (has_anisotropy) {
            result_digest_input.insert(result_digest_input.end(), {'L', 'A', '1'});
            append_real(result_digest_input, request.layer_anisotropy->underfur);
            append_real(result_digest_input, request.layer_anisotropy->guard_hair);
            append_digest(result_digest_input, assets::sha256(request.base_anisotropy_rgba));
            append_digest(result_digest_input, assets::sha256(texture.anisotropy_rgba));
            if (request.retain_texture_precision) {
                append_digest(result_digest_input, digest_rgba16(request.base_anisotropy_rgba16));
                append_digest(result_digest_input, digest_rgba16(texture.anisotropy_rgba16));
            }
        }
        texture.texture_digest = assets::sha256(result_digest_input);
        return Result::success(std::move(texture));
    } catch (const std::bad_alloc&) {
        return Result::failure({core::ErrorCode::invalid_state, "fur texture bake could not allocate its bounded buffers"});
    }
}

} // namespace

core::Result<FurCoatTexture> bake_fur_coat_texture(
    const BiologicalAuthoringDocument& document, const FurCoatTextureRequest& request) {
    using Result = core::Result<FurCoatTexture>;
    if (request.mode != FurCoatGuideMode::biological_source)
        return Result::failure({core::ErrorCode::invalid_argument, "biological fur bake requires a CFUR1 source"});
    try {
        const auto guide = prepare_fur_coat_guide_source(document, request.surface_digest,
            request.width, request.height, request.underfur.layer, request.guard_hair.layer);
        if (!guide) return Result::failure(guide.error());
        if (guide.value().authoring_digest != request.expected_authoring_digest)
            return Result::failure({core::ErrorCode::stale_data, "fur bake source digest changed or is missing"});
        return rasterize_fur_coat(document.source, request);
    } catch (const std::bad_alloc&) {
        return Result::failure({core::ErrorCode::invalid_state, "fur bake could not allocate its source data"});
    }
}

core::Result<FurCoatTexture> bake_artistic_fur_coat_texture(const FurCoatTextureRequest& request) {
    if (request.mode != FurCoatGuideMode::artistic)
        return core::Result<FurCoatTexture>::failure({core::ErrorCode::invalid_argument, "artistic fur bake requires a CFUR2 source"});
    return rasterize_fur_coat(std::nullopt, request);
}

namespace {

template<class Sample>
core::Result<std::vector<Sample>> bake_fur_occlusion(
    const FurCoatTexture& texture, std::span<const std::uint32_t> islands,
    std::span<const Sample> under_samples, std::span<const Sample> guard_samples,
    std::span<const Sample> base_occlusion, const FurLayerOcclusion& strengths) {
    using Result = core::Result<std::vector<Sample>>;
    constexpr auto full_code = std::numeric_limits<Sample>::max();
    if (!valid_extent(texture.width, texture.height) || !strengths.valid())
        return Result::failure({core::ErrorCode::invalid_argument, "fur occlusion needs a bounded canvas and unit strengths"});
    const auto texels = static_cast<std::size_t>(texture.width) * texture.height;
    const auto sample_count = texels * 4U;
    if (islands.size() != texels || under_samples.size() != sample_count ||
        guard_samples.size() != sample_count || (!base_occlusion.empty() && base_occlusion.size() != sample_count))
        return Result::failure({core::ErrorCode::invalid_argument, "fur occlusion requires matching coverage, chart and base maps"});
    try {
        std::vector<Sample> output(sample_count);
        for (std::uint32_t y = 0U; y < texture.height; ++y) {
            for (std::uint32_t x = 0U; x < texture.width; ++x) {
                const auto index = static_cast<std::size_t>(y) * texture.width + x;
                const auto offset = index * 4U;
                const auto chart = islands[index];
                const auto base = base_occlusion.empty() ? full_code : base_occlusion[offset];
                auto value = base;
                if (chart != 0U) {
                    unsigned underfur = 0U, guard_hair = 0U, weight_sum = 0U;
                    const auto left = x == 0U ? 0U : x - 1U;
                    const auto top = y == 0U ? 0U : y - 1U;
                    const auto right = std::min(x + 1U, texture.width - 1U);
                    const auto bottom = std::min(y + 1U, texture.height - 1U);
                    for (auto v = top; v <= bottom; ++v) {
                        for (auto u = left; u <= right; ++u) {
                            const auto neighbor = static_cast<std::size_t>(v) * texture.width + u;
                            if (islands[neighbor] != chart) continue;
                            const unsigned weight = (u == x ? 2U : 1U) * (v == y ? 2U : 1U);
                            const auto alpha = neighbor * 4U + 3U;
                            underfur += weight * under_samples[alpha];
                            guard_hair += weight * guard_samples[alpha];
                            weight_sum += weight;
                        }
                    }
                    const double full = static_cast<double>(full_code) * weight_sum;
                    const double underfur_visibility = 1.0 - guard_samples[offset + 3U] / static_cast<double>(full_code);
                    const double underfur_open = 1.0 - strengths.underfur * underfur_visibility * underfur / full;
                    const double guard_open = 1.0 - strengths.guard_hair * guard_hair / full;
                    value = static_cast<Sample>(std::lround(base * underfur_open * guard_open));
                }
                output[offset] = output[offset + 1U] = output[offset + 2U] = value;
                output[offset + 3U] = full_code;
            }
        }
        return Result::success(std::move(output));
    } catch (const std::bad_alloc&) {
        return Result::failure({core::ErrorCode::invalid_state, "fur occlusion could not allocate its bounded texture"});
    }
}

} // namespace

core::Result<std::vector<std::uint8_t>> bake_fur_coverage_occlusion(
    const FurCoatTexture& texture, std::span<const std::uint32_t> islands,
    std::span<const std::uint8_t> base_occlusion, const FurLayerOcclusion& strengths) {
    return bake_fur_occlusion<std::uint8_t>(texture, islands, texture.underfur_rgba, texture.guard_hair_rgba,
        base_occlusion, strengths);
}

core::Result<std::vector<std::uint16_t>> bake_fur_coverage_occlusion16(
    const FurCoatTexture& texture, std::span<const std::uint32_t> islands,
    std::span<const std::uint16_t> base_occlusion, const FurLayerOcclusion& strengths) {
    return bake_fur_occlusion<std::uint16_t>(texture, islands, texture.underfur_rgba16, texture.guard_hair_rgba16,
        base_occlusion, strengths);
}

} // namespace carto::biological
