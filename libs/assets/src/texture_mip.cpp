#include <carto/assets/texture_mip.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace carto::assets {
namespace {

constexpr std::array<std::uint8_t, 12U> kMipMagic{
    'C', 'A', 'R', 'T', 'O', '_', 'M', 'I', 'P', 'S', 0U, 0U};

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        output.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void append_u64(std::vector<std::uint8_t>& output, std::uint64_t value) {
    for (unsigned shift = 0U; shift < 64U; shift += 8U) {
        output.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

bool read_u32(
    std::span<const std::uint8_t> bytes,
    std::size_t& cursor,
    std::uint32_t& value) {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(value)) return false;
    value = 0U;
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        value |= static_cast<std::uint32_t>(bytes[cursor++]) << shift;
    }
    return true;
}

bool read_u64(
    std::span<const std::uint8_t> bytes,
    std::size_t& cursor,
    std::uint64_t& value) {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(value)) return false;
    value = 0U;
    for (unsigned shift = 0U; shift < 64U; shift += 8U) {
        value |= static_cast<std::uint64_t>(bytes[cursor++]) << shift;
    }
    return true;
}

bool safe_text(std::string_view value, std::size_t maximum) {
    return !value.empty() && value.size() <= maximum &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return byte >= 0x21U && byte <= 0x7eU;
        });
}

double srgb_to_linear(double value) {
    return value <= 0.04045
        ? value / 12.92
        : std::pow((value + 0.055) / 1.055, 2.4);
}

double linear_to_srgb(double value) {
    value = std::clamp(value, 0.0, 1.0);
    return value <= 0.0031308
        ? value * 12.92
        : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
}

template<class Sample>
Sample quantize(double value) {
    constexpr long max_code = std::numeric_limits<Sample>::max();
    return static_cast<Sample>(std::clamp(std::lround(value * max_code), 0L, max_code));
}

template<class Level, class Sample>
std::size_t alpha_coverage(
    const Level& level, Sample cutoff) {
    std::size_t result = 0U;
    for (std::size_t offset = 3U; offset < level.pixels.size(); offset += 4U) {
        if (level.pixels[offset] >= cutoff) ++result;
    }
    return result;
}

template<class Level, class Sample>
void preserve_coverage(
    Level& level,
    std::size_t source_covered,
    std::size_t source_pixels,
    Sample cutoff) {
    const std::size_t destination_pixels =
        static_cast<std::size_t>(level.width) * level.height;
    std::size_t desired = static_cast<std::size_t>(std::llround(
        static_cast<long double>(source_covered) * destination_pixels /
        static_cast<long double>(source_pixels)));
    if (source_covered > 0U && desired == 0U) desired = 1U;
    if (source_covered < source_pixels && desired == destination_pixels &&
        destination_pixels > 1U) {
        --desired;
    }
    desired = std::min(desired, destination_pixels);
    if (alpha_coverage(level, cutoff) == desired) return;

    std::vector<std::size_t> order(destination_pixels);
    std::iota(order.begin(), order.end(), 0U);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t left, std::size_t right) {
        return level.pixels[left * 4U + 3U] > level.pixels[right * 4U + 3U];
    });
    for (std::size_t rank = 0U; rank < order.size(); ++rank) {
        auto& alpha = level.pixels[order[rank] * 4U + 3U];
        if (rank < desired && alpha < cutoff) alpha = cutoff;
        if (rank >= desired && alpha >= cutoff) {
            alpha = cutoff == 0U ? Sample{} : static_cast<Sample>(cutoff - 1U);
        }
    }
}

template<class Level, class Sample>
Level downsample(
    const Level& source,
    TextureSemantic semantic,
    ColorSpace color_space,
    std::optional<Sample> mask_cutoff,
    std::span<const float> source_coverage,
    std::vector<float>& reduced_coverage) {
    constexpr double max_code = std::numeric_limits<Sample>::max();
    constexpr double half_code = max_code * 0.5;
    Level output;
    output.width = std::max(1U, source.width / 2U);
    output.height = std::max(1U, source.height / 2U);
    const auto pixels = static_cast<std::size_t>(output.width) * output.height;
    output.pixels.resize(pixels * 4U);
    const bool masked_color = mask_cutoff.has_value();
    const bool axis_filter = semantic == TextureSemantic::anisotropy;
    const bool integral_footprints = !masked_color &&
        (source.width == 1U || source.width % 2U == 0U) &&
        (source.height == 1U || source.height % 2U == 0U);
    if (masked_color) reduced_coverage.resize(pixels);

    const auto end_sample = [](std::uint64_t boundary, std::uint32_t extent) {
        return static_cast<std::uint32_t>((boundary + extent - 1U) / extent);
    };
    const auto overlap = [](std::uint64_t begin, std::uint64_t end,
        std::uint32_t sample, std::uint32_t extent) {
        const auto left = std::max(begin, static_cast<std::uint64_t>(sample) * extent);
        const auto right = std::min(end, static_cast<std::uint64_t>(sample + 1U) * extent);
        return static_cast<double>(right - left);
    };

    for (std::uint32_t y = 0U; y < output.height; ++y) {
        for (std::uint32_t x = 0U; x < output.width; ++x) {
            std::array<double, 4U> sum{};
            std::array<double, 2U> oriented{};
            double samples = 0.0;
            const auto y_begin = static_cast<std::uint64_t>(y) * source.height;
            const auto y_end = static_cast<std::uint64_t>(y + 1U) * source.height;
            const auto x_begin = static_cast<std::uint64_t>(x) * source.width;
            const auto x_end = static_cast<std::uint64_t>(x + 1U) * source.width;
            const auto source_y_begin = static_cast<std::uint32_t>(y_begin / output.height);
            const auto source_y_end = end_sample(y_end, output.height);
            const auto source_x_begin = static_cast<std::uint32_t>(x_begin / output.width);
            const auto source_x_end = end_sample(x_end, output.width);
            for (std::uint32_t source_y = source_y_begin;
                 source_y < source_y_end;
                 ++source_y) {
                const double y_weight = integral_footprints
                    ? 1.0 : overlap(y_begin, y_end, source_y, output.height);
                for (std::uint32_t source_x = source_x_begin;
                     source_x < source_x_end;
                     ++source_x) {
                    const double weight = integral_footprints
                        ? 1.0 : y_weight * overlap(x_begin, x_end, source_x, output.width);
                    const std::size_t offset =
                        (static_cast<std::size_t>(source_y) * source.width + source_x) * 4U;
                    double alpha = source.pixels[offset + 3U] / max_code;
                    if (masked_color) {
                        alpha = source_coverage.empty()
                            ? static_cast<double>(source.pixels[offset + 3U] >= *mask_cutoff)
                            : source_coverage[offset / 4U];
                    }
                    if (semantic == TextureSemantic::normal) {
                        sum[0U] += (source.pixels[offset] / half_code - 1.0) * weight;
                        sum[1U] += (source.pixels[offset + 1U] / half_code - 1.0) * weight;
                        sum[2U] += (source.pixels[offset + 2U] / half_code - 1.0) * weight;
                    } else if (semantic == TextureSemantic::anisotropy) {
                        const double dx = source.pixels[offset] / half_code - 1.0;
                        const double dy = source.pixels[offset + 1U] / half_code - 1.0;
                        const double length_squared = dx * dx + dy * dy;
                        if (length_squared > 1.0e-4) {
                            const double strength = source.pixels[offset + 2U] / max_code;
                            // Squaring the unit complex direction makes +d
                            // and -d reinforce the same reflection axis.
                            sum[0U] += (dx * dx - dy * dy) * strength * weight / length_squared;
                            sum[1U] += (2.0 * dx * dy) * strength * weight / length_squared;
                            const double oriented_weight = strength * weight / std::sqrt(length_squared);
                            oriented[0U] += dx * oriented_weight;
                            oriented[1U] += dy * oriented_weight;
                        }
                    } else {
                        for (std::size_t channel = 0U; channel < 3U; ++channel) {
                            const double encoded = source.pixels[offset + channel] / max_code;
                            const double linear = color_space == ColorSpace::srgb
                                ? srgb_to_linear(encoded)
                                : encoded;
                            sum[channel] += linear * (masked_color ? alpha : 1.0) * weight;
                        }
                    }
                    sum[3U] += alpha * weight;
                    samples += weight;
                }
            }
            const std::size_t destination =
                (static_cast<std::size_t>(y) * output.width + x) * 4U;
            if (semantic == TextureSemantic::normal) {
                const double length = std::hypot(std::hypot(sum[0U], sum[1U]), sum[2U]);
                if (std::isfinite(length) && length > 1e-12) {
                    output.pixels[destination] = quantize<Sample>(sum[0U] / length * 0.5 + 0.5);
                    output.pixels[destination + 1U] = quantize<Sample>(sum[1U] / length * 0.5 + 0.5);
                    output.pixels[destination + 2U] = quantize<Sample>(sum[2U] / length * 0.5 + 0.5);
                } else {
                    output.pixels[destination] = quantize<Sample>(0.5);
                    output.pixels[destination + 1U] = quantize<Sample>(0.5);
                    output.pixels[destination + 2U] = std::numeric_limits<Sample>::max();
                }
            } else if (axis_filter) {
                const auto coherence = quantize<Sample>(std::hypot(sum[0U], sum[1U]) / samples);
                double dx = 0.0, dy = 0.0;
                if (coherence != 0U) {
                    const double angle = 0.5 * std::atan2(sum[1U], sum[0U]);
                    dx = std::cos(angle);
                    dy = std::sin(angle);
                    if (dx * oriented[0U] + dy * oriented[1U] < -1.0e-12) { dx = -dx; dy = -dy; }
                }
                output.pixels[destination] = quantize<Sample>(dx * 0.5 + 0.5);
                output.pixels[destination + 1U] = quantize<Sample>(dy * 0.5 + 0.5);
                output.pixels[destination + 2U] = coherence;
            } else {
                for (std::size_t channel = 0U; channel < 3U; ++channel) {
                    const double weight = masked_color ? sum[3U] : samples;
                    const double averaged = weight > 0.0 ? sum[channel] / weight : 0.0;
                    output.pixels[destination + channel] = quantize<Sample>(
                        color_space == ColorSpace::srgb
                            ? linear_to_srgb(averaged)
                            : averaged);
                }
            }
            const double coverage = sum[3U] / samples;
            auto alpha = quantize<Sample>(coverage);
            if (masked_color) {
                reduced_coverage[destination / 4U] = static_cast<float>(coverage);
                if (coverage > 0.0 && alpha == 0U) alpha = 1U;
            }
            output.pixels[destination + 3U] = alpha;
        }
    }
    return output;
}

core::Result<void> validate_structure(
    const Rgba8MipChain& chain,
    const TextureSourceLimits& limits) {
    if (auto result = limits.validate(); !result) return result;
    const bool masked = chain.algorithm == kRgba8MaskedColorMipAlgorithm ||
                        chain.algorithm == kRgba8LegacyMaskedColorMipAlgorithm;
    const bool anisotropy = chain.algorithm == kRgba8AnisotropyMipAlgorithm ||
                            chain.algorithm == kRgba8LegacyAnisotropyMipAlgorithm;
    if (chain.artifact_version != kRgba8MipArtifactVersion ||
        (chain.algorithm != kRgba8MipAlgorithm && chain.algorithm != kRgba8LegacyMipAlgorithm &&
         !masked && !anisotropy) ||
        (anisotropy != (chain.semantic == TextureSemantic::anisotropy)) ||
        (masked &&
            chain.semantic != TextureSemantic::base_color && chain.semantic != TextureSemantic::data) ||
        !safe_text(chain.algorithm, 64U) ||
        chain.source.bytes == 0U || chain.source.bytes > limits.max_source_bytes ||
        chain.source.digest.is_zero() || !safe_text(chain.source.media_type, 127U) ||
        chain.levels.empty() || chain.levels.size() > limits.max_mip_levels ||
        chain.color_space != expected_color_space(chain.semantic)) {
        return core::Result<void>::failure(validation(
            "RGBA8 mip chain source, algorithm, semantic, or level identity is invalid"));
    }
    switch (chain.semantic) {
    case TextureSemantic::base_color:
    case TextureSemantic::normal:
    case TextureSemantic::metallic_roughness:
    case TextureSemantic::occlusion:
    case TextureSemantic::emissive:
    case TextureSemantic::height:
    case TextureSemantic::mask:
    case TextureSemantic::hdri:
    case TextureSemantic::data:
    case TextureSemantic::anisotropy:
        break;
    default:
        return core::Result<void>::failure(validation(
            "RGBA8 mip chain contains an unknown semantic"));
    }
    std::uint32_t expected_width = chain.levels.front().width;
    std::uint32_t expected_height = chain.levels.front().height;
    if (expected_width == 0U || expected_height == 0U ||
        expected_width > limits.max_dimension || expected_height > limits.max_dimension ||
        static_cast<std::uint64_t>(expected_width) * expected_height > limits.max_pixels) {
        return core::Result<void>::failure(validation(
            "RGBA8 mip chain base extent exceeds its bounds"));
    }
    std::uint64_t resident_bytes = 0U;
    for (std::size_t index = 0U; index < chain.levels.size(); ++index) {
        const Rgba8MipLevel& level = chain.levels[index];
        const std::uint64_t expected_bytes =
            static_cast<std::uint64_t>(expected_width) * expected_height * 4U;
        if (level.width != expected_width || level.height != expected_height ||
            level.pixels.size() != expected_bytes ||
            resident_bytes > kMaxRgba8MipArtifactBytes - expected_bytes) {
            return core::Result<void>::failure(validation(
                "RGBA8 mip level dimensions or byte count are non-canonical"));
        }
        resident_bytes += expected_bytes;
        if (index + 1U < chain.levels.size()) {
            if (expected_width == 1U && expected_height == 1U) {
                return core::Result<void>::failure(validation(
                    "RGBA8 mip chain contains levels after the terminal texel"));
            }
            expected_width = std::max(1U, expected_width / 2U);
            expected_height = std::max(1U, expected_height / 2U);
        }
    }
    if (chain.levels.back().width != 1U || chain.levels.back().height != 1U) {
        return core::Result<void>::failure(validation(
            "RGBA8 mip chain must terminate at one texel"));
    }
    return core::Result<void>::success();
}

std::vector<std::uint8_t> canonical_payload(const Rgba8MipChain& chain) {
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(
        std::min<std::uint64_t>(chain.resident_bytes() + 256U,
                                std::numeric_limits<std::size_t>::max())));
    output.insert(output.end(), kMipMagic.begin(), kMipMagic.end());
    append_u32(output, chain.artifact_version);
    append_u32(output, static_cast<std::uint32_t>(chain.algorithm.size()));
    output.insert(output.end(), chain.algorithm.begin(), chain.algorithm.end());
    output.insert(
        output.end(), chain.source.digest.bytes.begin(), chain.source.digest.bytes.end());
    append_u64(output, chain.source.bytes);
    append_u32(output, static_cast<std::uint32_t>(chain.source.media_type.size()));
    output.insert(
        output.end(), chain.source.media_type.begin(), chain.source.media_type.end());
    append_u32(output, static_cast<std::uint32_t>(chain.semantic));
    append_u32(output, static_cast<std::uint32_t>(chain.color_space));
    append_u32(output, static_cast<std::uint32_t>(chain.levels.size()));
    for (const Rgba8MipLevel& level : chain.levels) {
        append_u32(output, level.width);
        append_u32(output, level.height);
        append_u64(output, static_cast<std::uint64_t>(level.pixels.size()));
        output.insert(output.end(), level.pixels.begin(), level.pixels.end());
    }
    return output;
}

} // namespace

core::Result<void> Rgba8MipChain::validate(
    const TextureSourceLimits& limits) const {
    if (auto result = validate_structure(*this, limits); !result) return result;
    if (artifact_digest.is_zero() || artifact_digest != sha256(canonical_payload(*this))) {
        return core::Result<void>::failure(validation(
            "RGBA8 mip chain artifact digest does not match its canonical payload"));
    }
    return core::Result<void>::success();
}

core::Result<void> Rgba8MipChain::refresh_digest(
    const TextureSourceLimits& limits) {
    if (auto result = validate_structure(*this, limits); !result) return result;
    artifact_digest = sha256(canonical_payload(*this));
    return core::Result<void>::success();
}

std::uint64_t Rgba8MipChain::resident_bytes() const noexcept {
    std::uint64_t result = 0U;
    for (const Rgba8MipLevel& level : levels) {
        result += level.pixels.size();
    }
    return result;
}

namespace {

core::Result<Rgba8MipChain> generate_mips_from_pixels(
    const BlobRef& source, std::uint32_t width, std::uint32_t height,
    std::span<const std::uint8_t> pixels,
    const Rgba8MipOptions& options,
    const TextureSourceLimits& limits) {
    if (options.color_space != expected_color_space(options.semantic)) {
        return core::Result<Rgba8MipChain>::failure(validation(
            "mip-generation color space does not match the texture semantic"));
    }
    if (options.preserve_alpha_coverage && options.alpha_cutoff == 0U) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "alpha-coverage preservation requires a non-zero cutoff"));
    }
    if (options.preserve_alpha_coverage && options.semantic == TextureSemantic::anisotropy) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "anisotropy mips do not encode alpha coverage"));
    }
    if (options.filter_masked_color && (!options.preserve_alpha_coverage ||
        (options.semantic != TextureSemantic::base_color && options.semantic != TextureSemantic::data))) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "masked-color filtering requires base-color/data semantics and explicit alpha coverage"));
    }

    Rgba8MipChain result;
    if (options.filter_masked_color) result.algorithm = kRgba8MaskedColorMipAlgorithm;
    if (options.semantic == TextureSemantic::anisotropy) result.algorithm = kRgba8AnisotropyMipAlgorithm;
    result.source = source;
    result.semantic = options.semantic;
    result.color_space = options.color_space;
    result.levels.push_back({width, height, {pixels.begin(), pixels.end()}});
    const std::size_t source_pixels = static_cast<std::size_t>(width) * height;
    const std::size_t source_covered = options.preserve_alpha_coverage
        ? alpha_coverage(result.levels.front(), options.alpha_cutoff)
        : 0U;
    // A sparse strand can fall below one alpha code before the 1x1 level.
    // Keep its unquantized coverage for the next color reduction.
    std::vector<float> source_coverage, reduced_coverage;
    while (result.levels.back().width != 1U || result.levels.back().height != 1U) {
        if (result.levels.size() >= limits.max_mip_levels) {
            return core::Result<Rgba8MipChain>::failure(validation(
                "complete RGBA8 mip chain exceeds the configured level bound"));
        }
        Rgba8MipLevel level = downsample(
            result.levels.back(), options.semantic, options.color_space,
            options.filter_masked_color ? std::optional{options.alpha_cutoff} : std::nullopt,
            source_coverage, reduced_coverage);
        source_coverage.swap(reduced_coverage);
        if (options.preserve_alpha_coverage && !options.filter_masked_color) {
            preserve_coverage(
                level, source_covered, source_pixels, options.alpha_cutoff);
        }
        result.levels.push_back(std::move(level));
    }
    if (options.filter_masked_color) {
        // The admitted alpha at one level does not weight the next level's color.
        for (std::size_t index = 1U; index < result.levels.size(); ++index)
            preserve_coverage(result.levels[index], source_covered, source_pixels, options.alpha_cutoff);
    }
    if (auto digest_result = result.refresh_digest(limits); !digest_result) {
        return core::Result<Rgba8MipChain>::failure(digest_result.error());
    }
    if (auto validation_result = result.validate(limits); !validation_result) {
        return core::Result<Rgba8MipChain>::failure(validation_result.error());
    }
    return core::Result<Rgba8MipChain>::success(std::move(result));
}

} // namespace

core::Result<Rgba8MipChain> generate_rgba8_mips(
    const DecodedRgba8Texture& decoded,
    const Rgba8MipOptions& options,
    const TextureSourceLimits& limits) {
    if (auto valid = decoded.validate(limits); !valid)
        return core::Result<Rgba8MipChain>::failure(valid.error());
    return generate_mips_from_pixels(decoded.admission.source, decoded.admission.width,
        decoded.admission.height, decoded.pixels, options, limits);
}

core::Result<Rgba8MipChain> recook_rgba8_mips(
    const Rgba8MipChain& source,
    const Rgba8MipOptions& options,
    const TextureSourceLimits& limits) {
    if (auto valid = source.validate(limits); !valid)
        return core::Result<Rgba8MipChain>::failure(valid.error());
    const auto& base = source.levels.front();
    return generate_mips_from_pixels(source.source, base.width, base.height, base.pixels, options, limits);
}

core::Result<std::vector<std::uint8_t>> serialize_rgba8_mip_chain(
    const Rgba8MipChain& chain,
    const TextureSourceLimits& limits) {
    if (auto result = chain.validate(limits); !result) {
        return core::Result<std::vector<std::uint8_t>>::failure(result.error());
    }
    auto bytes = canonical_payload(chain);
    if (bytes.size() > kMaxRgba8MipArtifactBytes - chain.artifact_digest.bytes.size()) {
        return core::Result<std::vector<std::uint8_t>>::failure(validation(
            "RGBA8 mip artifact exceeds its serialized byte bound"));
    }
    bytes.insert(
        bytes.end(), chain.artifact_digest.bytes.begin(), chain.artifact_digest.bytes.end());
    return core::Result<std::vector<std::uint8_t>>::success(std::move(bytes));
}

core::Result<Rgba8MipChain> deserialize_rgba8_mip_chain(
    std::span<const std::uint8_t> bytes,
    const TextureSourceLimits& limits) {
    if (auto result = limits.validate(); !result) {
        return core::Result<Rgba8MipChain>::failure(result.error());
    }
    if (bytes.size() < kMipMagic.size() + 4U + 32U ||
        bytes.size() > kMaxRgba8MipArtifactBytes ||
        !std::equal(kMipMagic.begin(), kMipMagic.end(), bytes.begin())) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "RGBA8 mip artifact framing is invalid"));
    }

    std::size_t cursor = kMipMagic.size();
    Rgba8MipChain chain;
    std::uint32_t algorithm_bytes = 0U;
    std::uint32_t media_type_bytes = 0U;
    std::uint32_t semantic = 0U;
    std::uint32_t color_space = 0U;
    std::uint32_t level_count = 0U;
    if (!read_u32(bytes, cursor, chain.artifact_version) ||
        !read_u32(bytes, cursor, algorithm_bytes) || algorithm_bytes == 0U ||
        algorithm_bytes > 64U || cursor > bytes.size() ||
        bytes.size() - cursor < algorithm_bytes) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "RGBA8 mip artifact algorithm record is truncated or unbounded"));
    }
    chain.algorithm.assign(
        reinterpret_cast<const char*>(bytes.data() + cursor), algorithm_bytes);
    cursor += algorithm_bytes;
    if (cursor > bytes.size() ||
        bytes.size() - cursor < chain.source.digest.bytes.size()) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "RGBA8 mip artifact source digest is truncated"));
    }
    std::copy_n(
        bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
        chain.source.digest.bytes.size(), chain.source.digest.bytes.begin());
    cursor += chain.source.digest.bytes.size();
    if (!read_u64(bytes, cursor, chain.source.bytes) ||
        !read_u32(bytes, cursor, media_type_bytes) || media_type_bytes == 0U ||
        media_type_bytes > 127U || cursor > bytes.size() ||
        bytes.size() - cursor < media_type_bytes) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "RGBA8 mip artifact source identity is truncated or unbounded"));
    }
    chain.source.media_type.assign(
        reinterpret_cast<const char*>(bytes.data() + cursor), media_type_bytes);
    cursor += media_type_bytes;
    if (!read_u32(bytes, cursor, semantic) ||
        !read_u32(bytes, cursor, color_space) ||
        !read_u32(bytes, cursor, level_count) || level_count == 0U ||
        level_count > limits.max_mip_levels) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "RGBA8 mip artifact level header is invalid"));
    }
    chain.semantic = static_cast<TextureSemantic>(semantic);
    chain.color_space = static_cast<ColorSpace>(color_space);
    chain.levels.reserve(level_count);
    for (std::uint32_t index = 0U; index < level_count; ++index) {
        Rgba8MipLevel level;
        std::uint64_t pixel_bytes = 0U;
        std::uint64_t level_pixels = 0U;
        if (!read_u32(bytes, cursor, level.width) ||
            !read_u32(bytes, cursor, level.height) ||
            !read_u64(bytes, cursor, pixel_bytes) ||
            level.width == 0U || level.height == 0U ||
            level.width > limits.max_dimension || level.height > limits.max_dimension ||
            (level_pixels = static_cast<std::uint64_t>(level.width) * level.height) >
                limits.max_pixels ||
            pixel_bytes != level_pixels * 4U ||
            pixel_bytes > kMaxRgba8MipArtifactBytes || cursor > bytes.size() ||
            bytes.size() - cursor < pixel_bytes) {
            return core::Result<Rgba8MipChain>::failure(invalid(
                "RGBA8 mip artifact level is truncated or exceeds bounds"));
        }
        level.pixels.assign(
            bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
            bytes.begin() + static_cast<std::ptrdiff_t>(cursor + pixel_bytes));
        cursor += static_cast<std::size_t>(pixel_bytes);
        chain.levels.push_back(std::move(level));
    }
    if (cursor > bytes.size() ||
        bytes.size() - cursor != chain.artifact_digest.bytes.size()) {
        return core::Result<Rgba8MipChain>::failure(invalid(
            "RGBA8 mip artifact has a truncated digest or trailing data"));
    }
    std::copy_n(
        bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
        chain.artifact_digest.bytes.size(), chain.artifact_digest.bytes.begin());
    if (auto result = chain.validate(limits); !result) {
        return core::Result<Rgba8MipChain>::failure(result.error());
    }
    return core::Result<Rgba8MipChain>::success(std::move(chain));
}

namespace {
core::Result<void> validate16(const Rgba16MipChain& chain, const TextureSourceLimits& limits) {
    if (auto result = limits.validate(); !result) return result;
    if (chain.source.digest.is_zero() || chain.source.bytes == 0 ||
        chain.source.bytes > limits.max_source_bytes || chain.source.media_type != "image/png" ||
        chain.levels.empty() || chain.levels.size() > limits.max_mip_levels ||
        chain.color_space != expected_color_space(chain.semantic) ||
        (chain.semantic == TextureSemantic::anisotropy && chain.alpha_cutoff != 0U) ||
        (chain.masked_color && (chain.alpha_cutoff == 0 ||
          (chain.semantic != TextureSemantic::base_color && chain.semantic != TextureSemantic::data))))
        return core::Result<void>::failure(validation("RGBA16 mip source or options are invalid"));
    switch (chain.semantic) {
    case TextureSemantic::base_color: case TextureSemantic::normal:
    case TextureSemantic::metallic_roughness: case TextureSemantic::occlusion:
    case TextureSemantic::emissive: case TextureSemantic::height: case TextureSemantic::mask:
    case TextureSemantic::hdri: case TextureSemantic::data: case TextureSemantic::anisotropy: break;
    default: return core::Result<void>::failure(validation("RGBA16 mip semantic is invalid"));
    }
    auto width = chain.levels.front().width, height = chain.levels.front().height;
    if (!width || !height || width > limits.max_dimension || height > limits.max_dimension ||
        std::uint64_t(width) * height > limits.max_pixels)
        return core::Result<void>::failure(validation("RGBA16 mip extent exceeds limits"));
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < chain.levels.size(); ++i) {
        const auto& level = chain.levels[i];
        const std::uint64_t count = std::uint64_t(width) * height;
        if (count > kMaxRgba8MipArtifactBytes / 8U ||
            level.width != width || level.height != height ||
            level.pixels.size() != count * 4U ||
            total > kMaxRgba8MipArtifactBytes - count * 8U)
            return core::Result<void>::failure(validation("RGBA16 mip level dimensions or size are invalid"));
        total += count * 8U;
        if (i + 1 < chain.levels.size()) {
            if (width == 1 && height == 1)
                return core::Result<void>::failure(validation("RGBA16 mip chain extends beyond one texel"));
            width = std::max(1U, width / 2U); height = std::max(1U, height / 2U);
        }
    }
    if (width != 1 || height != 1)
        return core::Result<void>::failure(validation("RGBA16 mip chain must end at one texel"));
    return core::Result<void>::success();
}
constexpr std::string_view kLegacyRgba16Mip = "carto.rgba16-mip.area-box.v1";
constexpr std::string_view kRgba16Mip = "carto.rgba16-mip.area-box.v2";
constexpr std::string_view kLegacyAnisotropyMip16 = "carto.rgba16-mip.anisotropy-axis-box.v1";
constexpr std::string_view kAnisotropyMip16 = "carto.rgba16-mip.anisotropy-axis-box.v2";

std::vector<std::uint8_t> payload16(const Rgba16MipChain& chain,
                                   std::string_view axis_algorithm = kAnisotropyMip16,
                                   std::string_view regular_algorithm = kRgba16Mip) {
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>(chain.resident_bytes() + 256U));
    const std::string_view tag = chain.masked_color ? "carto.rgba16-mip.masked-color-box.v2" :
        chain.semantic == TextureSemantic::anisotropy ? axis_algorithm :
        regular_algorithm;
    out.insert(out.end(), tag.begin(), tag.end());
    out.insert(out.end(), chain.source.digest.bytes.begin(), chain.source.digest.bytes.end());
    append_u64(out, chain.source.bytes);
    append_u32(out, static_cast<std::uint32_t>(chain.semantic));
    append_u32(out, static_cast<std::uint32_t>(chain.color_space));
    append_u32(out, chain.alpha_cutoff);
    append_u32(out, chain.masked_color ? 1U : 0U);
    append_u32(out, static_cast<std::uint32_t>(chain.levels.size()));
    for (const auto& level : chain.levels) {
        append_u32(out, level.width); append_u32(out, level.height);
        for (const auto sample : level.pixels) {
            out.push_back(static_cast<std::uint8_t>(sample));
            out.push_back(static_cast<std::uint8_t>(sample >> 8U));
        }
    }
    return out;
}

} // namespace

core::Result<void> Rgba16MipChain::validate(const TextureSourceLimits& limits) const {
    if (auto r = validate16(*this, limits); !r) return r;
    if (!artifact_digest.is_zero()) {
        if (artifact_digest == sha256(payload16(*this))) return core::Result<void>::success();
        if (semantic == TextureSemantic::anisotropy &&
            artifact_digest == sha256(payload16(*this, kLegacyAnisotropyMip16))) return core::Result<void>::success();
        if (!masked_color && semantic != TextureSemantic::anisotropy &&
            artifact_digest == sha256(payload16(*this, kAnisotropyMip16, kLegacyRgba16Mip)))
            return core::Result<void>::success();
    }
    return core::Result<void>::failure(validation("RGBA16 mip digest mismatch"));
}
core::Result<void> Rgba16MipChain::refresh_digest(const TextureSourceLimits& limits) {
    if (auto r = validate16(*this, limits); !r) return r;
    artifact_digest = sha256(payload16(*this));
    return core::Result<void>::success();
}
std::uint64_t Rgba16MipChain::resident_bytes() const noexcept {
    std::uint64_t bytes = 0; for (const auto& level : levels) bytes += level.pixels.size() * 2U;
    return bytes;
}
namespace {
core::Result<Rgba16MipChain> generate_rgba16_mips_from_pixels(const BlobRef& source,
    std::uint32_t source_width, std::uint32_t source_height, std::span<const std::uint16_t> pixels,
    const Rgba16MipOptions& options, const TextureSourceLimits& limits) {
    using Result = core::Result<Rgba16MipChain>;
    if (options.color_space != expected_color_space(options.semantic) ||
        (options.semantic == TextureSemantic::anisotropy && options.alpha_cutoff != 0U) ||
        (options.masked_color && (options.alpha_cutoff == 0 ||
         (options.semantic != TextureSemantic::base_color && options.semantic != TextureSemantic::data))))
        return Result::failure(validation("RGBA16 mip generation options are invalid"));
    std::uint64_t bytes = 0;
    auto width = source_width, height = source_height;
    while (true) {
        const std::uint64_t level_pixels = std::uint64_t(width) * height;
        if (level_pixels > kMaxRgba8MipArtifactBytes / 8U ||
            bytes > kMaxRgba8MipArtifactBytes - level_pixels * 8U)
            return Result::failure(validation("RGBA16 mip chain exceeds its byte budget"));
        bytes += level_pixels * 8U;
        if (width == 1 && height == 1) break;
        width = std::max(1U, width / 2U); height = std::max(1U, height / 2U);
    }
    Rgba16MipChain chain;
    chain.source = source; chain.semantic = options.semantic;
    chain.color_space = options.color_space; chain.alpha_cutoff = options.alpha_cutoff;
    chain.masked_color = options.masked_color;
    chain.levels.push_back({source_width, source_height, {pixels.begin(), pixels.end()}});
    const auto original_count = std::size_t(source_width) * source_height;
    const auto covered = options.alpha_cutoff ? alpha_coverage(chain.levels.front(), options.alpha_cutoff) : 0U;
    {
        std::vector<float> source_coverage, reduced_coverage;
        const std::optional<std::uint16_t> mask_cutoff = chain.masked_color ? std::optional{chain.alpha_cutoff} : std::nullopt;
        while (chain.levels.back().width != 1 || chain.levels.back().height != 1) {
            if (chain.levels.size() >= limits.max_mip_levels)
                return Result::failure(validation("RGBA16 mip chain exceeds level budget"));
            auto next = downsample(chain.levels.back(), chain.semantic, chain.color_space, mask_cutoff,
                                   source_coverage, reduced_coverage);
            source_coverage.swap(reduced_coverage);
            if (options.alpha_cutoff && !chain.masked_color)
                preserve_coverage(next, covered, original_count, options.alpha_cutoff);
            chain.levels.push_back(std::move(next));
        }
    }
    if (chain.masked_color)
        for (std::size_t i = 1U; i < chain.levels.size(); ++i)
            preserve_coverage(chain.levels[i], covered, original_count, options.alpha_cutoff);
    if (auto r = chain.refresh_digest(limits); !r) return Result::failure(r.error());
    return Result::success(std::move(chain));
}
} // namespace

core::Result<Rgba16MipChain> generate_rgba16_mips(const DecodedRgba16Texture& decoded,
    const Rgba16MipOptions& options, const TextureSourceLimits& limits) {
    if (auto valid = decoded.validate(limits); !valid)
        return core::Result<Rgba16MipChain>::failure(valid.error());
    return generate_rgba16_mips_from_pixels(decoded.admission.source, decoded.admission.width,
        decoded.admission.height, decoded.pixels, options, limits);
}

core::Result<Rgba16MipChain> recook_rgba16_mips(const Rgba16MipChain& source,
    const Rgba16MipOptions& options, const TextureSourceLimits& limits) {
    if (auto valid = source.validate(limits); !valid)
        return core::Result<Rgba16MipChain>::failure(valid.error());
    const auto& base = source.levels.front();
    return generate_rgba16_mips_from_pixels(source.source, base.width, base.height, base.pixels, options, limits);
}

} // namespace carto::assets
