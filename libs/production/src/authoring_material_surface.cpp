#include <carto/production/authoring_material.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace carto::production {
namespace {
using Value = std::array<double, 4>;
using Kind = project::MaterialGraphNodeKind;
using Type = project::MaterialGraphValueType;
template <class T> T need(core::Result<T> result) {
    if (!result)
        throw std::runtime_error(result.error().message);
    return std::move(result.value());
}
void need(core::Result<void> result) {
    if (!result)
        throw std::runtime_error(result.error().message);
}
core::Diagnostic invalid(std::string message) {
    return {core::ErrorCode::validation_failed,
            "authoring surface material: " + std::move(message)};
}
} // namespace
assets::TextureSourceLimits authoring_texture_limits() {
    assets::TextureSourceLimits l;
    // Budgeted 4K: one 4096x4096 map is 64 MB decoded and about 85 MB with mips.
    l.max_source_bytes = 96U * 1024U * 1024U;
    l.max_dimension = 4096;
    l.max_pixels = 16'777'216;
    return l;
}
namespace {
constexpr std::uint64_t kDecodedBudget = 256U * 1024U * 1024U, kMipBudget = 352U * 1024U * 1024U;
// Leave room for the five RGBA16 coat maps plus retained scene sources.
constexpr std::uint64_t kHighPrecisionSourceBudget = 256U * 1024U * 1024U;
constexpr std::size_t kTextureSourceBudget = 64;
struct BoundTexture {
    render::TextureRef binding;
    project::SamplerIntent sampler;
    std::shared_ptr<const assets::Rgba8MipChain> mips;
    std::shared_ptr<const assets::Rgba16MipChain> mips16;
};
double linear(double x) { return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4); }
Value lerp(Value a, const Value &b, double t) {
    for (unsigned i = 0; i < 4; ++i)
        a[i] = a[i] * (1 - t) + b[i] * t;
    return a;
}
std::int64_t address(std::int64_t i, std::int64_t n, project::SamplerAddressMode mode) {
    if (mode == project::SamplerAddressMode::clamp_to_edge)
        return std::clamp(i, std::int64_t{0}, n - 1);
    const auto period = mode == project::SamplerAddressMode::repeat ? n : 2 * n;
    i = (i % period + period) % period;
    return i < n ? i : period - 1 - i;
}
core::Vec2d transform_uv(core::Vec2d v, const render::TextureTransform &t, bool derivative) {
    if (!derivative)
        v = {v.x - t.pivot.x, v.y - t.pivot.y};
    v = {v.x * t.scale.x, v.y * t.scale.y};
    const double c = std::cos(t.rotation), s = std::sin(t.rotation);
    v = {c * v.x - s * v.y, s * v.x + c * v.y};
    return derivative ? v : core::Vec2d{v.x + t.pivot.x + t.offset.x, v.y + t.pivot.y + t.offset.y};
}
// Express a texture-space normal in the mesh tangent frame after the
// authored UV transform. Degenerate UV Jacobians have no stable tangent frame.
core::Vec3d normal_in_mesh_frame(core::Vec3d n, const render::TextureTransform &t) {
    const double cosine = std::cos(t.rotation), sine = std::sin(t.rotation);
    const double a = cosine * t.scale.x, b = -sine * t.scale.y;
    const double c = sine * t.scale.x, d = cosine * t.scale.y;
    const double largest = std::max({std::abs(a), std::abs(b), std::abs(c), std::abs(d)});
    if (!std::isfinite(largest) || largest <= 0)
        throw std::runtime_error("normal-map UV transform has no stable tangent frame");
    const double det = (a / largest) * (d / largest) - (b / largest) * (c / largest);
    if (!std::isfinite(det) || std::abs(det) <= 1e-6)
        throw std::runtime_error("normal-map UV transform has no stable tangent frame");
    const double orientation = det < 0 ? -1 : 1;
    const double magnitude = std::hypot(d / largest, c / largest);
    const double x = (d / largest) * orientation / magnitude;
    const double y = (-c / largest) * orientation / magnitude;
    return {x * n.x - y * orientation * n.y, y * n.x + x * orientation * n.y, n.z};
}
// Check the narrowed Jacobian before publishing a GPU packet. A valid double
// transform can underflow or lose its determinant in float32 shader math.
void validate_gpu_normal_frame(const render::TextureTransform &t) {
    const auto fits = [](double v) {
        return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max();
    };
    const double cosine = std::cos(t.rotation), sine = std::sin(t.rotation);
    if (!fits(t.scale.x) || !fits(t.scale.y) || !fits(cosine) || !fits(sine))
        throw std::runtime_error("normal-map UV frame is not representable in float32");
    const float sx = static_cast<float>(t.scale.x), sy = static_cast<float>(t.scale.y);
    const float c = static_cast<float>(cosine), s = static_cast<float>(sine);
    if (std::abs(sx) < std::numeric_limits<float>::min() ||
        std::abs(sy) < std::numeric_limits<float>::min())
        throw std::runtime_error("normal-map UV frame underflows in float32");
    const float a = c * sx, b = -s * sy, q = s * sx, d = c * sy;
    const float largest = std::max({std::abs(a), std::abs(b), std::abs(q), std::abs(d)});
    if (!std::isfinite(largest) || largest <= 0.0F)
        throw std::runtime_error("normal-map UV frame is not representable in float32");
    const float det = (a / largest) * (d / largest) - (b / largest) * (q / largest);
    if (!std::isfinite(det) || std::abs(det) <= 1.0e-6F)
        throw std::runtime_error("normal-map UV frame loses its determinant in float32");
}
Value texel(const BoundTexture &t, const assets::Rgba8MipLevel &level, std::int64_t x,
            std::int64_t y) {
    x = address(x, level.width, t.sampler.address_u);
    y = address(y, level.height, t.sampler.address_v);
    const auto offset =
        (static_cast<std::size_t>(y) * level.width + static_cast<std::size_t>(x)) * 4;
    Value value{};
    for (unsigned c = 0; c < 4; ++c)
        value[c] = level.pixels[offset + c] / 255.0;
    if (t.mips->color_space == assets::ColorSpace::srgb)
        for (unsigned c = 0; c < 3; ++c)
            value[c] = linear(value[c]);
    return value;
}
Value texel(const BoundTexture &t, const assets::Rgba16MipLevel &level, std::int64_t x,
            std::int64_t y) {
    x = address(x, level.width, t.sampler.address_u);
    y = address(y, level.height, t.sampler.address_v);
    const auto offset = (static_cast<std::size_t>(y) * level.width + static_cast<std::size_t>(x)) * 4;
    Value value{};
    for (unsigned c = 0; c < 4; ++c) value[c] = level.pixels[offset + c] / 65535.0;
    if (t.mips16->color_space == assets::ColorSpace::srgb)
        for (unsigned c = 0; c < 3; ++c) value[c] = linear(value[c]);
    return value;
}
Value map_texture_channels(const Value& value, const render::ChannelMapping& mapping) {
    Value mapped{};
    for (unsigned c = 0; c < 4; ++c) {
        const auto channel = static_cast<unsigned>(mapping.rgba[c]);
        mapped[c] = channel < 4    ? value[channel]
                    : channel < 8  ? 1 - value[channel - 4]
                    : channel == 8 ? 0
                                   : 1;
    }
    return mapped;
}
template <class Level>
Value level_sample_impl(const BoundTexture &t, const Level &level, core::Vec2d uv, bool minifying,
                        bool axial) {
    const auto load = [&](std::int64_t x, std::int64_t y) -> Value {
        const Value value = texel(t, level, x, y);
        if (!axial) return value;
        const Value mapped = map_texture_channels(value, t.binding.channels);
        const auto moment = assets::anisotropy_axis_moment(mapped[0], mapped[1], mapped[2]);
        return {moment[0], moment[1], 0.0, mapped[3]};
    };
    const double x = uv.x * level.width - .5, y = uv.y * level.height - .5;
    const auto filter = minifying ? t.sampler.minification : t.sampler.magnification;
    if (filter == project::SamplerFilter::nearest)
        return load(static_cast<std::int64_t>(std::floor(x + .5)),
                    static_cast<std::int64_t>(std::floor(y + .5)));
    const auto ix = static_cast<std::int64_t>(std::floor(x)),
               iy = static_cast<std::int64_t>(std::floor(y));
    return lerp(
        lerp(load(ix, iy), load(ix + 1, iy), x - std::floor(x)),
        lerp(load(ix, iy + 1), load(ix + 1, iy + 1), x - std::floor(x)),
        y - std::floor(y));
}
Value level_sample(const BoundTexture &t, unsigned mip, core::Vec2d uv, bool minifying, bool axial) {
    return t.mips16 ? level_sample_impl(t, t.mips16->levels[mip], uv, minifying, axial)
                    : level_sample_impl(t, t.mips->levels[mip], uv, minifying, axial);
}
Value sample(const BoundTexture &t, core::Vec2d uv, core::Vec2d dx, core::Vec2d dy, bool axial = false) {
    uv = transform_uv(uv, t.binding.transform, false);
    dx = transform_uv(dx, t.binding.transform, true);
    dy = transform_uv(dy, t.binding.transform, true);
    if (!uv.finite() || !dx.finite() || !dy.finite() || std::abs(uv.x) > 1e6 ||
        std::abs(uv.y) > 1e6)
        throw std::runtime_error(
            "texture coordinates/derivatives exceed the finite sampling bound");
    const auto width = t.mips16 ? t.mips16->levels.front().width : t.mips->levels.front().width;
    const auto height = t.mips16 ? t.mips16->levels.front().height : t.mips->levels.front().height;
    // GPU addressing converts scaled coordinates to signed 32-bit texels.
    // Keep headroom for bilinear neighbours even at the largest admitted mip.
    const double coordinate_limit = std::min(1e6, 1e9 / std::max(width, height));
    if (std::abs(uv.x) > coordinate_limit || std::abs(uv.y) > coordinate_limit)
        throw std::runtime_error("texture coordinates exceed the texel conversion bound");
    const double lx = std::hypot(dx.x * width, dx.y * height),
                 ly = std::hypot(dy.x * width, dy.y * height);
    const auto rho = std::max(lx, ly);
    if (!std::isfinite(rho))
        throw std::runtime_error("texture footprint overflow");
    // Match the GPU sampler: preserve magnification, otherwise bound the
    // elongated footprint to eight taps along its major derivative.
    const double minor = std::max(std::min(lx, ly), 1e-6);
    const unsigned taps = rho > 1.0 && t.sampler.mip != project::SamplerFilter::none
        ? static_cast<unsigned>(std::clamp(std::ceil(rho / minor), 1.0, 8.0))
        : 1U;
    const core::Vec2d major = lx >= ly ? dx : dy;
    const auto last = static_cast<unsigned>((t.mips16 ? t.mips16->levels.size() : t.mips->levels.size()) - 1);
    const double lod = t.sampler.mip == project::SamplerFilter::none ? 0.0
        : std::clamp(std::log2(std::max(1.0, rho / taps)), 0.0, double(last));
    const auto lo = static_cast<unsigned>(std::floor(lod));
    Value value{};
    for (unsigned k = 0; k < taps; ++k) {
        const double offset = (double(k) + 0.5) / double(taps) - 0.5;
        const core::Vec2d at{uv.x + major.x * offset, uv.y + major.y * offset};
        if (!at.finite() || std::abs(at.x) > coordinate_limit || std::abs(at.y) > coordinate_limit)
            throw std::runtime_error("anisotropic sample coordinates exceed the finite sampling bound");
        const Value tap = t.sampler.mip != project::SamplerFilter::linear
                              ? level_sample(t, static_cast<unsigned>(std::round(lod)), at, rho > 1, axial)
                              : lerp(level_sample(t, lo, at, rho > 1, axial),
                                     level_sample(t, std::min(lo + 1, last), at, rho > 1, axial), lod - lo);
        for (unsigned c = 0; c < 4; ++c) value[c] += tap[c];
    }
    for (unsigned c = 0; c < 4; ++c) value[c] /= double(taps);
    if (!axial) return map_texture_channels(value, t.binding.channels);

    // Keep the evaluated optical sample in its authored RG direction / B
    // strength convention. Resolve the reflection axis modulo pi.
    const double coherence = std::min(1.0, std::hypot(value[0], value[1]));
    if (coherence <= 1.0e-6) return {.5, .5, 0.0, value[3]};
    const double angle = .5 * std::atan2(value[1], value[0]);
    return {.5 + .5 * std::cos(angle), .5 + .5 * std::sin(angle), coherence, value[3]};
}
enum class Parameter { base, emission, alpha, roughness, metallic, f0, coat, coat_roughness, u, v,
                       transmission, ior, thickness, attenuation_distance, anisotropy,
                       anisotropy_rotation, attenuation_color, u1, v1 };
static_assert(static_cast<unsigned>(Parameter::u1) == 17U && static_cast<unsigned>(Parameter::v1) == 18U,
              "authoring graph parameter indices must match the v9 shader");
Parameter parameter(std::string_view name, Type type) {
    if (type == Type::color) {
        if (name == "base_color")
            return Parameter::base;
        if (name == "emissive")
            return Parameter::emission;
        if (name == "attenuation_color")
            return Parameter::attenuation_color;
    } else {
        if (name == "alpha")
            return Parameter::alpha;
        if (name == "roughness")
            return Parameter::roughness;
        if (name == "metallic")
            return Parameter::metallic;
        if (name == "dielectric_f0")
            return Parameter::f0;
        if (name == "clearcoat")
            return Parameter::coat;
        if (name == "clearcoat_roughness")
            return Parameter::coat_roughness;
        if (name == "uv.u")
            return Parameter::u;
        if (name == "uv.v")
            return Parameter::v;
        if (name == "uv1.u") return Parameter::u1;
        if (name == "uv1.v") return Parameter::v1;
        if (name == "transmission") return Parameter::transmission;
        if (name == "ior") return Parameter::ior;
        if (name == "thickness") return Parameter::thickness;
        if (name == "attenuation_distance") return Parameter::attenuation_distance;
        if (name == "anisotropy") return Parameter::anisotropy;
        if (name == "anisotropy_rotation") return Parameter::anisotropy_rotation;
    }
    throw std::runtime_error("unbound graph parameter: " + std::string(name));
}
Value parameter_value(Parameter p, const render::StandardMaterial &m, core::Vec2d uv, core::Vec2d uv1) {
    switch (p) {
    case Parameter::base:
        return {m.base_color_factor.x, m.base_color_factor.y, m.base_color_factor.z,
                m.base_color_factor.w};
    case Parameter::emission:
        return {m.emissive_factor.x * m.emissive_strength,
                m.emissive_factor.y * m.emissive_strength,
                m.emissive_factor.z * m.emissive_strength, 1};
    case Parameter::alpha:
        return {m.base_color_factor.w};
    case Parameter::roughness:
        return {m.roughness};
    case Parameter::metallic:
        return {m.metallic};
    case Parameter::f0:
        return {m.dielectric_f0};
    case Parameter::coat:
        return {m.clearcoat};
    case Parameter::coat_roughness:
        return {m.clearcoat_roughness};
    case Parameter::u:
        return {uv.x};
    case Parameter::v:
        return {uv.y};
    case Parameter::u1:
        return {uv1.x};
    case Parameter::v1:
        return {uv1.y};
    case Parameter::transmission: return {m.transmission};
    case Parameter::ior: return {m.ior};
    case Parameter::thickness: return {m.thickness};
    case Parameter::attenuation_distance: return {m.attenuation_distance};
    case Parameter::anisotropy: return {m.anisotropy};
    case Parameter::anisotropy_rotation: return {m.anisotropy_rotation};
    case Parameter::attenuation_color:
        return {m.attenuation_color.x, m.attenuation_color.y, m.attenuation_color.z, 1};
    }
    return {};
}
} // namespace

struct AuthoringTextureLibrary::Impl {
    struct Entry {
        project::TextureSourceRecord record;
        assets::DecodedRgba8Texture decoded;
        std::shared_ptr<const std::vector<std::uint8_t>> high_precision_png;
        std::map<std::tuple<assets::TextureSemantic, assets::ColorSpace, std::optional<std::uint8_t>>,
                 std::shared_ptr<const assets::Rgba8MipChain>>
            mips;
        std::map<std::tuple<assets::TextureSemantic, assets::ColorSpace, std::uint16_t>,
                 std::shared_ptr<const assets::Rgba16MipChain>> mips16;
    };
    mutable std::mutex mutex;
    std::map<assets::TextureAssetId, Entry> entries;
    std::uint64_t decoded_bytes = 0;
    std::uint64_t high_precision_source_bytes = 0;
    mutable std::uint64_t mip_bytes = 0;
};
AuthoringTextureLibrary::AuthoringTextureLibrary() : impl_(std::make_unique<Impl>()) {}
AuthoringTextureLibrary::~AuthoringTextureLibrary() = default;
core::Result<void> AuthoringTextureLibrary::admit(const project::TextureSourceRecord &record,
                                                  std::span<const std::uint8_t> encoded) {
    try {
        need(record.validate());
        const auto source = need(assets::inspect_texture_source(encoded, {}, authoring_texture_limits()));
        auto decoded = need(assets::decode_texture_rgba8(encoded, authoring_texture_limits()));
        if (decoded.admission.source.digest != record.content_digest ||
            decoded.admission.width != record.width || decoded.admission.height != record.height ||
            decoded.admission.format != record.format)
            throw std::runtime_error(
                "decoded texture does not match its authored digest/format/extent");
        std::lock_guard lock(impl_->mutex);
        auto old = impl_->entries.find(record.id);
        const auto prior = old == impl_->entries.end() ? 0U : old->second.decoded.pixels.size();
        const auto prior_source = old == impl_->entries.end() || !old->second.high_precision_png
                                      ? 0U : old->second.high_precision_png->size();
        const bool retain_png = source.format == assets::TextureSourceFormat::png &&
                                source.bit_depth == 16U;
        const auto source_size = retain_png ? encoded.size() : 0U;
        if ((old == impl_->entries.end() && impl_->entries.size() >= kTextureSourceBudget) ||
            impl_->decoded_bytes - prior + decoded.pixels.size() > kDecodedBudget)
            throw std::runtime_error("decoded texture library budget exceeded");
        if (source_size > kHighPrecisionSourceBudget -
                              (impl_->high_precision_source_bytes - prior_source))
            throw std::runtime_error("high-precision texture source budget exceeded");
        std::shared_ptr<const std::vector<std::uint8_t>> retained;
        if (retain_png)
            retained = std::make_shared<const std::vector<std::uint8_t>>(encoded.begin(), encoded.end());
        std::uint64_t retired = 0;
        if (old != impl_->entries.end()) {
            for (const auto &[key, chain] : old->second.mips) {
                static_cast<void>(key);
                retired += chain->resident_bytes();
            }
            for (const auto &[key, chain] : old->second.mips16) {
                static_cast<void>(key);
                retired += chain->resident_bytes();
            }
        }
        impl_->entries.insert_or_assign(record.id, Impl::Entry{record, std::move(decoded), std::move(retained), {}, {}});
        impl_->decoded_bytes =
            impl_->decoded_bytes - prior + impl_->entries.at(record.id).decoded.pixels.size();
        impl_->high_precision_source_bytes =
            impl_->high_precision_source_bytes - prior_source + source_size;
        impl_->mip_bytes -= retired;
        return core::Result<void>::success();
    } catch (const std::exception &e) {
        return core::Result<void>::failure(invalid(e.what()));
    }
}
core::Result<std::shared_ptr<const std::vector<std::uint8_t>>>
AuthoringTextureLibrary::high_precision_png(const project::TextureSourceRecord &record) const {
    using Result = core::Result<std::shared_ptr<const std::vector<std::uint8_t>>>;
    std::lock_guard lock(impl_->mutex);
    const auto found = impl_->entries.find(record.id);
    if (found == impl_->entries.end() ||
        found->second.record.content_digest != record.content_digest ||
        found->second.record.revision != record.revision ||
        found->second.record.width != record.width ||
        found->second.record.height != record.height ||
        found->second.record.format != record.format)
        return Result::failure(invalid("texture source is missing or stale in the decoded library"));
    return Result::success(found->second.high_precision_png);
}
core::Result<bool>
AuthoringTextureLibrary::source_has_color_metadata(const project::TextureSourceRecord &record) const {
    using Result = core::Result<bool>;
    std::lock_guard lock(impl_->mutex);
    const auto found = impl_->entries.find(record.id);
    if (found == impl_->entries.end() ||
        found->second.record.content_digest != record.content_digest ||
        found->second.record.revision != record.revision ||
        found->second.record.width != record.width ||
        found->second.record.height != record.height ||
        found->second.record.format != record.format)
        return Result::failure(invalid("texture source is missing or stale in the decoded library"));
    return Result::success(found->second.decoded.admission.has_color_encoding_metadata);
}
core::Result<std::shared_ptr<const assets::Rgba16MipChain>>
AuthoringTextureLibrary::prepare16(const project::TextureSourceRecord &record,
                                  assets::TextureSemantic semantic, assets::ColorSpace space,
                                  std::uint16_t cutoff) const {
    using Result = core::Result<std::shared_ptr<const assets::Rgba16MipChain>>;
    try {
        std::lock_guard lock(impl_->mutex);
        auto found = impl_->entries.find(record.id);
        if (found == impl_->entries.end() || found->second.record.content_digest != record.content_digest ||
            found->second.record.revision != record.revision || found->second.record.width != record.width ||
            found->second.record.height != record.height || found->second.record.format != record.format)
            throw std::runtime_error("texture source is missing or stale in the decoded library");
        auto &entry = found->second;
        if (!entry.high_precision_png) return Result::success({});
        const auto key = std::tuple{semantic, space, cutoff};
        if (const auto ready = entry.mips16.find(key); ready != entry.mips16.end())
            return Result::success(ready->second);
        std::uint64_t estimate = 0;
        auto width = record.width, height = record.height;
        while (true) {
            estimate += std::uint64_t(width) * height * 8U;
            if (width == 1 && height == 1) break;
            width = std::max(1U, width / 2U); height = std::max(1U, height / 2U);
        }
        if (estimate > kMipBudget - impl_->mip_bytes)
            throw std::runtime_error("high-precision semantic mip library budget exceeded");
        auto decoded = need(assets::decode_png_rgba16(*entry.high_precision_png, authoring_texture_limits()));
        auto mip = std::make_shared<const assets::Rgba16MipChain>(need(assets::generate_rgba16_mips(
            decoded, {semantic, space, cutoff, cutoff != 0U}, authoring_texture_limits())));
        entry.mips16.emplace(key, mip);
        impl_->mip_bytes += mip->resident_bytes();
        return Result::success(std::move(mip));
    } catch (const std::exception &e) {
        return Result::failure(invalid(e.what()));
    }
}
core::Result<std::shared_ptr<const assets::Rgba8MipChain>>
AuthoringTextureLibrary::prepare(const project::TextureSourceRecord &record,
                                 assets::TextureSemantic semantic, assets::ColorSpace space,
                                 std::optional<std::uint8_t> masked_color_cutoff) const {
    using Result = core::Result<std::shared_ptr<const assets::Rgba8MipChain>>;
    try {
        std::lock_guard lock(impl_->mutex);
        auto found = impl_->entries.find(record.id);
        if (found == impl_->entries.end() ||
            found->second.record.content_digest != record.content_digest ||
            found->second.record.revision != record.revision ||
            found->second.record.width != record.width ||
            found->second.record.height != record.height ||
            found->second.record.format != record.format)
            throw std::runtime_error("texture source is missing or stale in the decoded library");
        auto &entry = found->second;
        const auto key = std::tuple{semantic, space, masked_color_cutoff};
        if (const auto ready = entry.mips.find(key); ready != entry.mips.end())
            return Result::success(ready->second);
        auto mip = std::make_shared<const assets::Rgba8MipChain>(need(assets::generate_rgba8_mips(
            entry.decoded, {semantic, space, masked_color_cutoff.has_value(),
                masked_color_cutoff.value_or(128U), masked_color_cutoff.has_value()},
            authoring_texture_limits())));
        if (impl_->mip_bytes + mip->resident_bytes() > kMipBudget)
            throw std::runtime_error("semantic mip library budget exceeded");
        entry.mips.emplace(key, mip);
        impl_->mip_bytes += mip->resident_bytes();
        return Result::success(std::move(mip));
    } catch (const std::exception &e) {
        return Result::failure(invalid(e.what()));
    }
}
std::uint64_t AuthoringTextureLibrary::resident_bytes() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->decoded_bytes + impl_->mip_bytes + impl_->high_precision_source_bytes;
}

core::Result<std::shared_ptr<const AuthoringTextureLibrary>> AuthoringTextureLibrary::snapshot() const {
    return snapshot(std::span<const AuthoringTextureAdmission>{});
}

core::Result<std::shared_ptr<const AuthoringTextureLibrary>>
AuthoringTextureLibrary::snapshot(const project::TextureSourceRecord* extra_source,
                                  std::span<const std::uint8_t> extra_encoded) const {
    if (!extra_source) return snapshot();
    const std::array additions{AuthoringTextureAdmission{extra_source, extra_encoded}};
    return snapshot(additions);
}

core::Result<std::shared_ptr<const AuthoringTextureLibrary>>
AuthoringTextureLibrary::snapshot(std::span<const AuthoringTextureAdmission> additions) const {
    using Result = core::Result<std::shared_ptr<const AuthoringTextureLibrary>>;
    try {
        auto copy = std::make_shared<AuthoringTextureLibrary>();
        std::unique_lock lock(impl_->mutex);
        if (impl_->entries.size() > kTextureSourceBudget || impl_->decoded_bytes > kDecodedBudget ||
            impl_->high_precision_source_bytes > kHighPrecisionSourceBudget)
            return Result::failure(invalid("decoded library exceeds its snapshot budget"));
        std::uint64_t copied_bytes = 0;
        std::uint64_t copied_source_bytes = 0;
        for (const auto &[id, entry] : impl_->entries) {
            const auto &record = entry.record;
            const auto &decoded = entry.decoded;
            if (id != record.id || !record.validate() ||
                !decoded.validate(authoring_texture_limits()) ||
                decoded.admission.source.digest != record.content_digest ||
                decoded.admission.width != record.width ||
                decoded.admission.height != record.height ||
                decoded.admission.format != record.format)
                return Result::failure(invalid("decoded snapshot source is invalid or stale"));
            const auto size = static_cast<std::uint64_t>(decoded.pixels.size());
            if (size > kDecodedBudget - copied_bytes)
                return Result::failure(invalid("decoded snapshot exceeds its byte budget"));
            // Record and pixels are owned values. Do not copy the mutable mip
            // cache or share its maps with the source library.
            if (entry.high_precision_png) {
                const auto source_size = static_cast<std::uint64_t>(entry.high_precision_png->size());
                if (record.format != assets::TextureSourceFormat::png ||
                    source_size > kHighPrecisionSourceBudget - copied_source_bytes ||
                    assets::sha256(*entry.high_precision_png) != record.content_digest)
                    return Result::failure(invalid("high-precision snapshot source is invalid or stale"));
                copied_source_bytes += source_size;
            }
            copy->impl_->entries.emplace(id, Impl::Entry{record, decoded, entry.high_precision_png, {}, {}});
            copied_bytes += size;
        }
        if (copied_bytes != impl_->decoded_bytes)
            return Result::failure(invalid("decoded snapshot byte accounting is inconsistent"));
        if (copied_source_bytes != impl_->high_precision_source_bytes)
            return Result::failure(invalid("high-precision source byte accounting is inconsistent"));
        copy->impl_->decoded_bytes = copied_bytes;
        copy->impl_->high_precision_source_bytes = copied_source_bytes;
        lock.unlock();
        for (const auto& addition : additions) {
            if (!addition.source)
                return Result::failure(invalid("snapshot-only texture is missing its source record"));
            if (copy->impl_->entries.contains(addition.source->id))
                return Result::failure(invalid("snapshot-only texture ID conflicts with an admitted source"));
            if (auto admitted = copy->admit(*addition.source, addition.encoded); !admitted)
                return Result::failure(admitted.error());
        }
        return Result::success(std::shared_ptr<const AuthoringTextureLibrary>(std::move(copy)));
    } catch (const std::bad_alloc &) {
        return Result::failure({core::ErrorCode::invalid_state, "texture snapshot allocation failed"});
    } catch (const std::exception &e) {
        return Result::failure(invalid(e.what()));
    }
}

struct AuthoringMaterialProgram::Impl {
    struct Instruction {
        Kind kind;
        Type type;
        Value value{};
        Parameter parameter = Parameter::alpha;
        std::array<unsigned, 3> inputs{};
        unsigned texture = 0;
    };
    render::StandardMaterial source, base;
    std::vector<BoundTexture> textures;
    std::array<std::optional<unsigned>, kAuthoringMaterialMapCount> maps;
    std::vector<Instruction> instructions;
    project::MaterialGraphOutputs outputs;
    std::map<std::uint64_t, unsigned> slots;
    bool base_explicit_texture = false, emission_explicit_texture = false;
    bool coat_explicit_texture = false, coat_roughness_explicit_texture = false;
    std::optional<render::UvSetId> uv;
    std::optional<render::UvSetId> uv1;
};
std::optional<render::UvSetId> AuthoringMaterialProgram::uv_set() const {
    return impl_ ? impl_->uv : std::nullopt;
}
std::optional<render::UvSetId> AuthoringMaterialProgram::secondary_uv_set() const {
    return impl_ ? impl_->uv1 : std::nullopt;
}
bool AuthoringMaterialProgram::normal_mapping() const { return impl_ && (bool(impl_->maps[2]) || bool(impl_->maps[10])); }
bool AuthoringMaterialProgram::anisotropy_mapping() const {
    return impl_ && bool(impl_->maps[kAuthoringAnisotropyMapSlot]);
}
bool AuthoringMaterialProgram::requires_anisotropy_tangents() const {
    return anisotropy_mapping() ||
           (impl_ && impl_->base.anisotropy != 0.0 && impl_->base.anisotropy_tangent_uv_set != 0U);
}
bool AuthoringMaterialProgram::per_fragment() const {
    return impl_ && (!impl_->textures.empty() || !impl_->instructions.empty());
}
std::uint64_t AuthoringMaterialProgram::texture_bytes() const {
    std::uint64_t total = 0;
    std::set<const assets::Rgba8MipChain *> seen;
    std::set<const assets::Rgba16MipChain *> seen16;
    if (impl_)
        for (const auto &t : impl_->textures) {
            if (t.mips && seen.insert(t.mips.get()).second)
                total += t.mips->resident_bytes();
            if (t.mips16 && seen16.insert(t.mips16.get()).second)
                total += t.mips16->resident_bytes();
        }
    return total;
}
core::Result<AuthoringMaterialGpuPacket> AuthoringMaterialProgram::gpu_packet() const {
    return make_packet(false);
}
core::Result<AuthoringMaterialBakeMetadata> AuthoringMaterialProgram::bake_metadata() const {
    using Result = core::Result<AuthoringMaterialBakeMetadata>;
    if (!impl_) return Result::failure(invalid("material bake requires a compiled program"));
    auto packet = make_packet(true);
    if (!packet) return Result::failure(packet.error());
    AuthoringMaterialBakeMetadata result;
    result.material = packet.value().material;
    for (std::size_t i = 0; i < result.optical_maps.size(); ++i)
        result.optical_maps[i] = bool(impl_->maps[i + 5]);
    result.graph_transmission = impl_->outputs.transmission != 0;
    result.graph_anisotropy = impl_->outputs.anisotropy != 0;
    result.graph_clearcoat = impl_->outputs.clearcoat != 0;
    result.graph_clearcoat_roughness = impl_->outputs.clearcoat_roughness != 0;
    std::vector<bool> varies;
    varies.reserve(impl_->instructions.size());
    for (const auto& instruction : impl_->instructions) {
        bool varying = instruction.kind == Kind::texture_sample ||
            ((instruction.kind == Kind::parameter_scalar || instruction.kind == Kind::parameter_color) &&
             (instruction.parameter == Parameter::u || instruction.parameter == Parameter::v ||
              instruction.parameter == Parameter::u1 || instruction.parameter == Parameter::v1));
        const unsigned arity = instruction.kind == Kind::mix ? 3U :
            (instruction.kind == Kind::texture_sample || instruction.kind == Kind::add ||
             instruction.kind == Kind::multiply ? 2U : 0U);
        for (unsigned i = 0; i < arity; ++i) varying = varying || varies.at(instruction.inputs[i]);
        varies.push_back(varying);
    }
    if (result.graph_clearcoat) result.clearcoat_varies = varies.at(impl_->slots.at(impl_->outputs.clearcoat));
    if (result.graph_clearcoat_roughness)
        result.clearcoat_roughness_varies = varies.at(impl_->slots.at(impl_->outputs.clearcoat_roughness));
    result.clearcoat_maps = {bool(impl_->maps[8]), bool(impl_->maps[9])};
    result.base_normal_mapping = bool(impl_->maps[2]);
    result.clearcoat_normal_mapping = bool(impl_->maps[10]);
    result.digest = packet.value().digest;
    return Result::success(std::move(result));
}
core::Result<AuthoringMaterialGpuPacket> AuthoringMaterialProgram::make_packet(bool for_bake) const {
    using Result = core::Result<AuthoringMaterialGpuPacket>;
    try {
        if (for_bake && impl_ && impl_->uv1)
            throw std::runtime_error("two-UV material programs cannot use the single-tile bake");
        AuthoringMaterialGpuPacket packet;
        if (impl_) packet.secondary_uv_set = impl_->uv1;
        const auto count = impl_ ? impl_->instructions.size() : 0U;
        packet.material =
            impl_ ? (count ? impl_->source : impl_->base) : render::StandardMaterial{};
        // ABI v9 adds secondary-UV graph parameters to the v8 layout.
        constexpr std::size_t kInstructionBase = 56;
        packet.words.resize(((kInstructionBase + count * 3 + 31) / 32) * 32);
        const auto f = [](double v) {
            if (!std::isfinite(v) || std::abs(v) > std::numeric_limits<float>::max())
                throw std::runtime_error("GPU packet value exceeds finite float32");
            return static_cast<float>(v);
        };
        packet.words[0] = {9, f(double(count)),
                           f(impl_ ? unsigned(impl_->base_explicit_texture) +
                                         2U * unsigned(impl_->emission_explicit_texture) +
                                         4U * unsigned(impl_->coat_explicit_texture) +
                                         8U * unsigned(impl_->coat_roughness_explicit_texture)
                                   : 0),
                           0};
        packet.words[1] = packet.words[2] = {-1, -1, -1, -1};
        packet.words[3] = {f(packet.material.clearcoat), f(packet.material.clearcoat_roughness), 0,
                           0};
        const auto &v5 = packet.material;
        packet.words[24] = {f(v5.transmission), f(v5.ior), f(v5.thickness), f(v5.attenuation_distance)};
        packet.words[25] = {f(v5.attenuation_color.x), f(v5.attenuation_color.y), f(v5.attenuation_color.z),
                            f(v5.anisotropy)};
        packet.words[26] = {f(v5.anisotropy_rotation), 0, 0, 0};
        packet.words[27] = {-1, -1, 0, 0};
        packet.words[52] = {f(packet.material.metallic), f(packet.material.roughness),
                            f(packet.material.normal_scale), f(packet.material.occlusion_strength)};
        packet.words[53] = {f(packet.material.clearcoat_normal_scale), 0, 0, 0};
        std::vector<std::uint8_t> identity;
        const auto append_identity = [&](auto value) {
            const auto *bytes = reinterpret_cast<const std::uint8_t *>(&value);
            identity.insert(identity.end(), bytes, bytes + sizeof(value));
        };
        if (for_bake) {
            static constexpr std::string_view domain = "carto.authoring.cpu.bake.v3.normal-uv-frame";
            identity.insert(identity.end(), domain.begin(), domain.end());
            const auto& m = packet.material;
            for (const double value : {m.base_color_factor.x, m.base_color_factor.y, m.base_color_factor.z,
                     m.base_color_factor.w, m.metallic, m.roughness, m.normal_scale, m.occlusion_strength,
                     m.emissive_factor.x, m.emissive_factor.y, m.emissive_factor.z, m.emissive_strength,
                     m.dielectric_f0, m.clearcoat, m.clearcoat_roughness, m.clearcoat_normal_scale,
                     m.ior, m.transmission, m.thickness, m.attenuation_color.x, m.attenuation_color.y,
                     m.attenuation_color.z, m.attenuation_distance, m.anisotropy, m.anisotropy_rotation,
                     m.alpha_cutoff}) append_identity(value);
            append_identity(static_cast<unsigned>(m.alpha_mode));
        }
        if (impl_ && (impl_->maps[2] || impl_->maps[10])) {
            // The packet layout is unchanged, but transformed normal maps
            // now use their UV Jacobian to orient the tangent frame.
            static constexpr std::string_view domain = "carto.authoring.normal-uv-frame.v1";
            identity.insert(identity.end(), domain.begin(), domain.end());
        }
        if (impl_ && impl_->maps[kAuthoringAnisotropyMapSlot]) {
            static constexpr std::string_view domain = "carto.authoring.anisotropy-axis-filter.v1";
            identity.insert(identity.end(), domain.begin(), domain.end());
        }
        if (impl_)
            for (unsigned slot = 0; slot < packet.maps.size(); ++slot)
                if (impl_->maps[slot]) {
                    const auto &texture = impl_->textures[*impl_->maps[slot]];
                    packet.maps[slot] = texture.mips;
                    packet.maps16[slot] = texture.mips16;
                    const auto &sampler = texture.sampler;
                    const auto &t = texture.binding.transform;
                    if (!for_bake && (slot == 2U || slot == 10U)) validate_gpu_normal_frame(t);
                    const unsigned flags =
                        unsigned(sampler.minification == project::SamplerFilter::linear) |
                        (unsigned(sampler.magnification == project::SamplerFilter::linear) << 1) |
                        (unsigned(sampler.mip == project::SamplerFilter::linear) << 2) |
                        (unsigned(sampler.address_u) << 3) | (unsigned(sampler.address_v) << 5) |
                        (unsigned(texture.binding.normal_convention ==
                                  render::NormalConvention::opengl_y_plus)
                         << 7) |
                        (unsigned(texture.mips16 && texture.mips16->color_space == assets::ColorSpace::srgb) << 8) |
                        (unsigned(sampler.mip == project::SamplerFilter::none) << 9) |
                        (unsigned(impl_->uv1 && texture.binding.uv_set == *impl_->uv1) << 10);
                    const auto width = texture.mips16 ? texture.mips16->levels.front().width : texture.mips->levels.front().width;
                    const auto height = texture.mips16 ? texture.mips16->levels.front().height : texture.mips->levels.front().height;
                    const auto levels = texture.mips16 ? texture.mips16->levels.size() : texture.mips->levels.size();
                    const auto map_word = slot < 5 ? 4U + slot * 4U : 28U + (slot - 5U) * 4U;
                    packet.words[map_word] = {f(width), f(height), f(double(levels)), f(flags)};
                    packet.words[map_word + 1] = {f(t.offset.x), f(t.offset.y), f(t.scale.x),
                                                  f(t.scale.y)};
                    packet.words[map_word + 2] = {f(std::cos(t.rotation)), f(std::sin(t.rotation)),
                                                  f(t.pivot.x), f(t.pivot.y)};
                    for (unsigned c = 0; c < 4; ++c)
                        packet.words[map_word + 3][c] =
                            f(unsigned(texture.binding.channels.rgba[c]));
                    append_identity(texture.binding.asset);
                    append_identity(texture.binding.uv_set);
                    append_identity(texture.binding.sampler);
                    append_identity(sampler.revision.value());
                    const auto &digest = texture.mips16 ? texture.mips16->artifact_digest : texture.mips->artifact_digest;
                    identity.insert(identity.end(), digest.bytes.begin(), digest.bytes.end());
                }
        if (for_bake && impl_ && (impl_->maps[8] || impl_->maps[9] || impl_->maps[10])) {
            static constexpr std::string_view domain = "carto.authoring.cpu.clearcoat.v1";
            identity.insert(identity.end(), domain.begin(), domain.end());
            append_identity(impl_->base.clearcoat_normal_scale);
            for (unsigned slot = 8; slot < 11; ++slot) {
                const bool present = bool(impl_->maps[slot]);
                append_identity(present);
                if (!present) continue;
                const auto& texture = impl_->textures[*impl_->maps[slot]];
                const auto& binding = texture.binding;
                const auto& t = binding.transform;
                append_identity(binding.asset); append_identity(binding.uv_set); append_identity(binding.sampler);
                append_identity(texture.sampler.revision.value());
                append_identity(t.offset.x); append_identity(t.offset.y); append_identity(t.scale.x); append_identity(t.scale.y);
                append_identity(t.rotation); append_identity(t.pivot.x); append_identity(t.pivot.y);
                for (const auto channel : binding.channels.rgba) append_identity(static_cast<unsigned>(channel));
                append_identity(static_cast<unsigned>(binding.interpretation));
                append_identity(static_cast<unsigned>(binding.normal_convention));
                const auto& digest = texture.mips16 ? texture.mips16->artifact_digest : texture.mips->artifact_digest;
                identity.insert(identity.end(), digest.bytes.begin(), digest.bytes.end());
            }
        }
        if (count) {
            std::vector<unsigned> uses(count), registers(count);
            const auto arity = [](Kind kind) {
                return kind == Kind::color_channel ? 1U : kind == Kind::mix ? 3U
                       : (kind == Kind::texture_sample || kind == Kind::add ||
                          kind == Kind::multiply)
                           ? 2U
                           : 0U;
            };
            for (const auto &instruction : impl_->instructions)
                for (unsigned i = 0; i < arity(instruction.kind); ++i)
                    ++uses[instruction.inputs[i]];
            const auto &o = impl_->outputs;
            const std::array outputs{o.base_color, o.alpha,     o.roughness,          o.metallic,
                                     o.emissive,   o.clearcoat, o.clearcoat_roughness,
                                     o.transmission, o.anisotropy};
            for (auto id : outputs)
                if (id)
                    ++uses[impl_->slots.at(id)];
            std::array<bool, 32> occupied{};
            unsigned high = 0;
            for (unsigned i = 0; i < count; ++i) {
                const auto &n = impl_->instructions[i];
                auto &inputs = packet.words[kInstructionBase + 1 + i * 3];
                for (unsigned j = 0; j < arity(n.kind); ++j) {
                    const auto source = n.inputs[j];
                    inputs[1 + j] = f(registers[source]);
                    if (--uses[source] == 0)
                        occupied[registers[source]] = false;
                }
                const auto available = std::find(occupied.begin(), occupied.end(), false);
                if (available == occupied.end())
                    throw std::runtime_error("GPU graph exceeds 32 live registers");
                const auto destination = static_cast<unsigned>(available - occupied.begin());
                registers[i] = destination;
                occupied[destination] = uses[i] != 0;
                high = std::max(high, destination + 1);
                inputs[0] = f(destination);
                unsigned physical_map = 0;
                if (n.kind == Kind::texture_sample)
                    for (unsigned slot = 0; slot < packet.maps.size(); ++slot)
                        if (impl_->maps[slot] && *impl_->maps[slot] == n.texture) {
                            physical_map = slot;
                            break;
                        }
                packet.words[kInstructionBase + i * 3] = {f(unsigned(n.kind)), f(unsigned(n.type)),
                                            f(unsigned(n.parameter)), f(physical_map)};
                for (unsigned c = 0; c < 4; ++c)
                    packet.words[kInstructionBase + 2 + i * 3][c] = f(n.value[c]);
            }
            packet.words[0][3] = f(high);
            for (unsigned i = 0; i < 7; ++i)
                if (outputs[i])
                    packet.words[i < 4 ? 1 : 2][i < 4 ? i : i - 4] =
                        f(registers[impl_->slots.at(outputs[i])]);
            for (unsigned i = 7; i < outputs.size(); ++i)
                if (outputs[i])
                    packet.words[27][i - 7] = f(registers[impl_->slots.at(outputs[i])]);
        }
        const auto *first = reinterpret_cast<const std::uint8_t *>(packet.words.data());
        identity.insert(identity.end(), first,
                        first + packet.words.size() * sizeof(packet.words[0]));
        packet.digest = assets::sha256(identity);
        return Result::success(std::move(packet));
    } catch (const std::exception &e) {
        return Result::failure(invalid(e.what()));
    }
}
namespace {

std::uint16_t direct_color_mask_cutoff16(const render::StandardMaterial& material) {
    const auto alpha = material.base_color_factor.w;
    const auto cutoff = material.alpha_cutoff;
    if (material.alpha_mode != render::AlphaMode::masked || cutoff <= 0.0 || alpha < cutoff)
        return 0U;
    return static_cast<std::uint16_t>(std::clamp(std::ceil(cutoff / alpha * 65535.0), 1.0, 65535.0));
}

std::optional<std::uint8_t> direct_color_mask_cutoff(const render::StandardMaterial& material) {
    const auto alpha = material.base_color_factor.w;
    const auto cutoff = material.alpha_cutoff;
    if (material.alpha_mode != render::AlphaMode::masked || cutoff <= 0.0 || alpha < cutoff)
        return std::nullopt;
    unsigned threshold = 1U;
    while (threshold < 255U && double(threshold) / 255.0 * alpha < cutoff) ++threshold;
    return static_cast<std::uint8_t>(threshold);
}

BoundTexture prepare_bound_texture(const project::MaterialCatalog& catalog,
    const render::TextureBinding& ref, assets::TextureSemantic semantic,
    const AuthoringTextureLibrary* library, std::optional<std::uint8_t> masked_color_cutoff,
    std::uint16_t masked_color_cutoff16 = 0U) {
    if (!library) throw std::runtime_error("texture pixels are not admitted");
    const auto record = catalog.textures().find(ref.asset);
    if (record == catalog.textures().end()) throw std::runtime_error("texture source record is missing");
    auto space = assets::expected_color_space(semantic);
    if (ref.interpretation == render::TextureInterpretation::linear && space == assets::ColorSpace::srgb) {
        semantic = assets::TextureSemantic::data;
        space = assets::ColorSpace::linear;
    }
    if (ref.interpretation == render::TextureInterpretation::srgb && space != assets::ColorSpace::srgb)
        throw std::runtime_error("normal/data bindings cannot use sRGB interpretation");
    if (semantic == assets::TextureSemantic::anisotropy && ref.channels != render::ChannelMapping{})
        semantic = assets::TextureSemantic::data;
    BoundTexture bound;
    bound.binding = ref;
    if (ref.sampler) {
        const auto sampler = catalog.samplers().find(ref.sampler);
        if (sampler == catalog.samplers().end()) throw std::runtime_error("sampler identity does not resolve");
        bound.sampler = sampler->second;
        need(bound.sampler.validate());
    }
    bound.mips16 = need(library->prepare16(record->second, semantic, space, masked_color_cutoff16));
    if (!bound.mips16)
        bound.mips = need(library->prepare(record->second, semantic, space, masked_color_cutoff));
    return bound;
}

core::Vec3d effective_tangent_normal(const render::StandardMaterial& material, const Value& sample_value) {
    const double y = material.normal.normal_convention == render::NormalConvention::directx_y_minus ? -1.0 : 1.0;
    const auto normal = normal_in_mesh_frame(
        {(2.0 * sample_value[0] - 1.0) * material.normal_scale,
         (2.0 * sample_value[1] - 1.0) * material.normal_scale * y, 2.0 * sample_value[2] - 1.0},
        material.normal.transform).normalized();
    if (!normal.finite() || normal.length_squared() < 1e-12)
        throw std::runtime_error("normal map sample is degenerate");
    return normal;
}

std::pair<double, double> effective_metallic_roughness(const render::StandardMaterial& material, const Value& value) {
    return {material.metallic * value[2], material.roughness * value[1]};
}

double effective_occlusion(const render::StandardMaterial& material, double red) {
    return 1.0 + material.occlusion_strength * (red - 1.0);
}

void apply_sampled_anisotropy(render::StandardMaterial& material, const Value& sample) {
    const double x = 2.0 * sample[0] - 1.0;
    const double y = 2.0 * sample[1] - 1.0;
    // Filtered directions can cancel, including the neutral RG8 codes near
    // the center. An undefined direction contributes no directional lobe.
    if (x * x + y * y <= 1.0e-4) {
        material.anisotropy = 0.0;
        return;
    }
    material.anisotropy *= sample[2];
    material.anisotropy_rotation = std::remainder(
        material.anisotropy_rotation + std::atan2(y, x), 2.0 * std::numbers::pi_v<double>);
}

} // namespace

namespace {

template<class Sample>
bool valid_material_raster_extent(std::uint32_t width, std::uint32_t height) {
    constexpr std::uint32_t edge = 2048U;
    constexpr std::uint64_t texels = sizeof(Sample) == 2U ? std::uint64_t{edge} * edge : 1'048'576U;
    return width != 0U && height != 0U && width <= edge && height <= edge &&
        static_cast<std::uint64_t>(width) * height <= texels;
}

template<class Sample>
core::Result<std::vector<Sample>> rasterize_base_color(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    using Result = core::Result<std::vector<Sample>>;
    if (!valid_material_raster_extent<Sample>(width, height)) {
        return Result::failure({core::ErrorCode::invalid_argument, "base-color raster exceeds its canvas bounds"});
    }
    try {
        need(material.validate());
        std::optional<BoundTexture> binding;
        if (material.base_color)
            binding = prepare_bound_texture(catalog, material.base_color, assets::TextureSemantic::base_color,
                textures, direct_color_mask_cutoff(material), direct_color_mask_cutoff16(material));
        const auto factor = material.base_color_factor;
        const core::Vec2d dx{1.0 / width, 0.0}, dy{0.0, 1.0 / height};
        constexpr auto full = std::numeric_limits<Sample>::max();
        const auto code = [](double value) {
            return static_cast<Sample>(std::lround(std::clamp(value, 0.0, 1.0) * full));
        };
        const auto color_code = [&code](double linear) {
            if (!std::isfinite(linear) || linear < -1e-12 || linear > 1.0 + 1e-12)
                throw std::runtime_error("sampled base color cannot be stored as normalized sRGB");
            return code(linear <= 0.0031308 ? 12.92 * linear
                : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055);
        };
        std::vector<Sample> pixels;
        pixels.reserve(static_cast<std::size_t>(width) * height * 4U);
        for (std::uint32_t y = 0U; y < height; ++y) {
            for (std::uint32_t x = 0U; x < width; ++x) {
                const Value sampled = binding ? sample(*binding, {(x + 0.5) / width, (y + 0.5) / height}, dx, dy)
                    : Value{1.0, 1.0, 1.0, 1.0};
                pixels.push_back(color_code(sampled[0] * factor.x));
                pixels.push_back(color_code(sampled[1] * factor.y));
                pixels.push_back(color_code(sampled[2] * factor.z));
                pixels.push_back(material.alpha_mode == render::AlphaMode::opaque ? full : code(sampled[3] * factor.w));
            }
        }
        return Result::success(std::move(pixels));
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

} // namespace

core::Result<std::vector<std::uint8_t>> rasterize_authoring_base_color(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    return rasterize_base_color<std::uint8_t>(catalog, material, width, height, textures);
}

core::Result<std::vector<std::uint16_t>> rasterize_authoring_base_color16(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    return rasterize_base_color<std::uint16_t>(catalog, material, width, height, textures);
}

namespace {

template<class Sample>
Sample quantize_fur_data(double value) {
    return static_cast<Sample>(std::lround(std::clamp(value, 0.0, 1.0) * std::numeric_limits<Sample>::max()));
}

template<class Sample>
core::Result<std::vector<Sample>> rasterize_tangent_normal(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary& textures) {
    using Result = core::Result<std::vector<Sample>>;
    if (!material.normal || !valid_material_raster_extent<Sample>(width, height)) {
        return Result::failure({core::ErrorCode::invalid_argument, "normal raster requires a binding and bounded canvas"});
    }
    try {
        need(material.validate());
        const auto binding = prepare_bound_texture(catalog, material.normal, assets::TextureSemantic::normal,
            &textures, std::nullopt);
        const core::Vec2d dx{1.0 / width, 0.0}, dy{0.0, 1.0 / height};
        const auto component = [](double value) {
            return quantize_fur_data<Sample>(value * 0.5 + 0.5);
        };
        std::vector<Sample> pixels;
        pixels.reserve(static_cast<std::size_t>(width) * height * 4U);
        for (std::uint32_t y = 0U; y < height; ++y) {
            for (std::uint32_t x = 0U; x < width; ++x) {
                const auto normal = effective_tangent_normal(material,
                    sample(binding, {(x + 0.5) / width, (y + 0.5) / height}, dx, dy));
                pixels.insert(pixels.end(), {component(normal.x), component(normal.y), component(normal.z),
                    std::numeric_limits<Sample>::max()});
            }
        }
        return Result::success(std::move(pixels));
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

template<class Sample>
core::Result<std::vector<Sample>> rasterize_occlusion(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary& textures) {
    using Result = core::Result<std::vector<Sample>>;
    if (!material.occlusion || !valid_material_raster_extent<Sample>(width, height))
        return Result::failure({core::ErrorCode::invalid_argument, "occlusion raster requires a binding and bounded canvas"});
    try {
        need(material.validate());
        const auto binding = prepare_bound_texture(catalog, material.occlusion, assets::TextureSemantic::occlusion,
            &textures, std::nullopt);
        const core::Vec2d dx{1.0 / width, 0.0}, dy{0.0, 1.0 / height};
        std::vector<Sample> pixels;
        pixels.reserve(static_cast<std::size_t>(width) * height * 4U);
        for (std::uint32_t y = 0U; y < height; ++y) {
            for (std::uint32_t x = 0U; x < width; ++x) {
                const auto sampled = sample(binding, {(x + 0.5) / width, (y + 0.5) / height}, dx, dy);
                const auto value = quantize_fur_data<Sample>(effective_occlusion(material, sampled[0]));
                pixels.insert(pixels.end(), {value, value, value, std::numeric_limits<Sample>::max()});
            }
        }
        return Result::success(std::move(pixels));
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

template<class Sample>
core::Result<std::vector<Sample>> rasterize_anisotropy(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    using Result = core::Result<std::vector<Sample>>;
    if (!valid_material_raster_extent<Sample>(width, height))
        return Result::failure({core::ErrorCode::invalid_argument, "anisotropy raster exceeds its canvas bounds"});
    try {
        need(material.validate());
        std::optional<BoundTexture> binding;
        if (material.anisotropy_map && material.anisotropy > 0.0)
            binding = prepare_bound_texture(catalog, material.anisotropy_map,
                assets::TextureSemantic::anisotropy, textures, std::nullopt);
        const core::Vec2d dx{1.0 / width, 0.0}, dy{0.0, 1.0 / height};
        auto resolved = material;
        std::vector<Sample> pixels;
        constexpr auto full = std::numeric_limits<Sample>::max();
        constexpr auto neutral = static_cast<Sample>(full / 2U + 1U);
        pixels.reserve(static_cast<std::size_t>(width) * height * 4U);
        for (std::uint32_t y = 0U; y < height; ++y) {
            for (std::uint32_t x = 0U; x < width; ++x) {
                resolved.anisotropy = material.anisotropy;
                resolved.anisotropy_rotation = material.anisotropy_rotation;
                if (binding) apply_sampled_anisotropy(resolved,
                    sample(*binding, {(x + 0.5) / width, (y + 0.5) / height}, dx, dy, true));
                const auto strength = quantize_fur_data<Sample>(resolved.anisotropy);
                if (strength == 0U) {
                    pixels.insert(pixels.end(), {neutral, neutral, 0U, full});
                    continue;
                }
                const double angle = resolved.anisotropy_rotation;
                pixels.insert(pixels.end(), {quantize_fur_data<Sample>(.5 + .5 * std::cos(angle)),
                    quantize_fur_data<Sample>(.5 + .5 * std::sin(angle)), strength, full});
            }
        }
        return Result::success(std::move(pixels));
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

template<class Sample>
core::Result<std::vector<Sample>> rasterize_metallic_roughness(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    using Result = core::Result<std::vector<Sample>>;
    if (!valid_material_raster_extent<Sample>(width, height)) {
        return Result::failure({core::ErrorCode::invalid_argument, "metallic-roughness raster exceeds its canvas bounds"});
    }
    try {
        need(material.validate());
        std::optional<BoundTexture> binding;
        if (material.metallic_roughness)
            binding = prepare_bound_texture(catalog, material.metallic_roughness,
                assets::TextureSemantic::metallic_roughness, textures, std::nullopt);
        const core::Vec2d dx{1.0 / width, 0.0}, dy{0.0, 1.0 / height};
        constexpr auto full = std::numeric_limits<Sample>::max();
        std::vector<Sample> pixels;
        pixels.reserve(static_cast<std::size_t>(width) * height * 4U);
        for (std::uint32_t y = 0U; y < height; ++y) {
            for (std::uint32_t x = 0U; x < width; ++x) {
                const auto value = binding ? sample(*binding, {(x + 0.5) / width, (y + 0.5) / height}, dx, dy)
                    : Value{1.0, 1.0, 1.0, 1.0};
                const auto [metallic, roughness] = effective_metallic_roughness(material, value);
                pixels.insert(pixels.end(), {full, quantize_fur_data<Sample>(roughness),
                    quantize_fur_data<Sample>(metallic), full});
            }
        }
        return Result::success(std::move(pixels));
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

} // namespace

core::Result<std::vector<std::uint8_t>> rasterize_authoring_tangent_normal(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary& textures) {
    return rasterize_tangent_normal<std::uint8_t>(catalog, material, width, height, textures);
}

core::Result<std::vector<std::uint8_t>> rasterize_authoring_occlusion(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary& textures) {
    return rasterize_occlusion<std::uint8_t>(catalog, material, width, height, textures);
}

core::Result<std::vector<std::uint8_t>> rasterize_authoring_anisotropy(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    return rasterize_anisotropy<std::uint8_t>(catalog, material, width, height, textures);
}

core::Result<std::vector<std::uint8_t>> rasterize_authoring_metallic_roughness(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, const AuthoringTextureLibrary* textures) {
    return rasterize_metallic_roughness<std::uint8_t>(catalog, material, width, height, textures);
}

core::Result<std::vector<std::uint16_t>> rasterize_authoring_fur_data16(
    const project::MaterialCatalog& catalog, const render::StandardMaterial& material,
    std::uint32_t width, std::uint32_t height, assets::TextureSemantic semantic,
    const AuthoringTextureLibrary* textures) {
    using Semantic = assets::TextureSemantic;
    if (semantic == Semantic::normal && textures)
        return rasterize_tangent_normal<std::uint16_t>(catalog, material, width, height, *textures);
    if (semantic == Semantic::occlusion && textures)
        return rasterize_occlusion<std::uint16_t>(catalog, material, width, height, *textures);
    if (semantic == Semantic::anisotropy)
        return rasterize_anisotropy<std::uint16_t>(catalog, material, width, height, textures);
    if (semantic == Semantic::metallic_roughness)
        return rasterize_metallic_roughness<std::uint16_t>(catalog, material, width, height, textures);
    return core::Result<std::vector<std::uint16_t>>::failure({core::ErrorCode::invalid_argument,
        "fur data raster requires a supported semantic and its source texture library"});
}

core::Result<AuthoringMaterialProgram>
compile_authoring_material(const project::MaterialCatalog &catalog, render::MaterialId id,
                           std::optional<project::MaterialVariantId> variant,
                           const AuthoringTextureLibrary *library) {
    using Result = core::Result<AuthoringMaterialProgram>;
    try {
        auto program = std::make_shared<AuthoringMaterialProgram::Impl>();
        program->source = program->base = need(catalog.resolve_material(id, variant));
        if (program->base.normal)
            (void)normal_in_mesh_frame({0, 0, 1}, program->base.normal.transform);
        if (program->base.clearcoat_normal_map)
            (void)normal_in_mesh_frame({0, 0, 1}, program->base.clearcoat_normal_map.transform);
        if (program->base.alpha_mode == render::AlphaMode::blended)
            throw std::runtime_error("alpha blending is not supported");
        const std::array refs{program->base.base_color, program->base.metallic_roughness,
                              program->base.normal, program->base.occlusion,
                              program->base.emissive, program->base.transmission_map,
                              program->base.thickness_map, program->base.anisotropy_map,
                              program->base.clearcoat_map, program->base.clearcoat_roughness_map,
                              program->base.clearcoat_normal_map};
        if (program->base.normal && program->base.clearcoat_normal_map &&
            program->base.normal.uv_set != program->base.clearcoat_normal_map.uv_set)
            throw std::runtime_error("base and clearcoat normals must share the tangent UV set");
        if (program->base.normal) program->uv = program->base.normal.uv_set;
        else if (program->base.clearcoat_normal_map) program->uv = program->base.clearcoat_normal_map.uv_set;
        if (program->base.anisotropy_map ||
            (program->base.anisotropy != 0.0 && program->base.anisotropy_tangent_uv_set != 0U)) {
            const auto tangent_uv = program->base.anisotropy_tangent_uv();
            if (program->uv && *program->uv != tangent_uv)
                throw std::runtime_error("anisotropy and normal maps must share the tangent UV set");
            program->uv = tangent_uv;
        }
        constexpr std::array semantics{
            assets::TextureSemantic::base_color, assets::TextureSemantic::metallic_roughness,
            assets::TextureSemantic::normal, assets::TextureSemantic::occlusion,
            assets::TextureSemantic::emissive, assets::TextureSemantic::data,
            assets::TextureSemantic::data, assets::TextureSemantic::anisotropy,
            assets::TextureSemantic::data, assets::TextureSemantic::data,
            assets::TextureSemantic::normal};
        static_assert(std::tuple_size_v<decltype(refs)> == kAuthoringMaterialMapCount &&
                      semantics.size() == kAuthoringMaterialMapCount);
        for (unsigned slot = 0; slot < refs.size(); ++slot)
            if (refs[slot]) {
                if (!program->uv) program->uv = refs[slot].uv_set;
                else if (*program->uv != refs[slot].uv_set) {
                    if (program->uv1 && *program->uv1 != refs[slot].uv_set)
                        throw std::runtime_error("material programs support at most two UV identities");
                    program->uv1 = refs[slot].uv_set;
                }
                // A fragment graph may replace alpha independently of this
                // map, so only derive coverage for direct, constant-factor
                // base-color bindings whose mask predicate is known here.
                const bool direct_color = slot == 0U && !catalog.material_graph_bindings().contains(id);
                const auto masked_color_cutoff = direct_color ? direct_color_mask_cutoff(program->base) : std::nullopt;
                const auto masked_color_cutoff16 = direct_color ? direct_color_mask_cutoff16(program->base) : std::uint16_t{0U};
                program->maps[slot] = static_cast<unsigned>(program->textures.size());
                program->textures.push_back(prepare_bound_texture(catalog, refs[slot], semantics[slot], library,
                    masked_color_cutoff, masked_color_cutoff16));
            }
        const auto binding = catalog.material_graph_bindings().find(id);
        if (binding != catalog.material_graph_bindings().end()) {
            const auto &graph = catalog.material_graphs().at(binding->second.graph_identity);
            if (graph.nodes.size() > 128)
                throw std::runtime_error("128-node graph execution budget exceeded");
            auto current = project::validate_material_graph_source(
                graph, binding->second.graph_identity, binding->second.source_revision,
                binding->second.source_digest);
            if (!current)
                return Result::failure(
                    current.error().with_context("authoring surface material graph"));
            const auto &o = graph.outputs;
            if (o.normal || o.occlusion || o.subsurface || o.sheen || o.opacity || o.displacement)
                throw std::runtime_error(
                    "graph surface outputs outside the bounded standard subset");
            bool dynamic = false;
            for (const auto &n : graph.nodes)
                dynamic |= n.kind == Kind::texture_sample || n.parameter_name == "uv.u" ||
                           n.parameter_name == "uv.v" || n.parameter_name == "uv1.u" ||
                           n.parameter_name == "uv1.v";
            if (!dynamic)
                program->base = need(resolve_authoring_material(catalog, id, variant));
            else {
                program->outputs = o;
                std::vector<bool> texture_dependency;
                for (auto node_id : need(graph.topological_order())) {
                    const auto &n = *graph.find(node_id);
                    if (n.kind == Kind::unsupported || n.inputs.size() > 3)
                        throw std::runtime_error("unsupported graph node " + std::to_string(n.id));
                    AuthoringMaterialProgram::Impl::Instruction instruction{n.kind, n.value_type,
                                                                            n.constants};
                    bool uses_texture = n.kind == Kind::texture_sample;
                    for (unsigned i = 0; i < n.inputs.size(); ++i) {
                        instruction.inputs[i] = program->slots.at(n.inputs[i]);
                        uses_texture = uses_texture || texture_dependency[instruction.inputs[i]];
                    }
                    switch (n.kind) {
                    case Kind::constant_scalar:
                    case Kind::constant_color:
                    case Kind::add:
                    case Kind::multiply:
                    case Kind::mix:
                    case Kind::color_channel:
                        break;
                    case Kind::parameter_scalar:
                    case Kind::parameter_color: {
                        const auto value = binding->second.inputs.parameters.find(n.parameter_name);
                        if (value != binding->second.inputs.parameters.end()) {
                            if (value->second.type != n.value_type)
                                throw std::runtime_error("graph parameter binding has the wrong type: " + n.parameter_name);
                            instruction.kind = n.value_type == Type::scalar ? Kind::constant_scalar : Kind::constant_color;
                            instruction.value = value->second.components;
                            break;
                        }
                        instruction.parameter = parameter(n.parameter_name, n.value_type);
                        if (instruction.parameter == Parameter::u ||
                            instruction.parameter == Parameter::v) {
                            if (!program->uv)
                                program->uv = render::kUv0;
                        }
                        if ((instruction.parameter == Parameter::u1 || instruction.parameter == Parameter::v1) &&
                            !program->uv1)
                            throw std::runtime_error("secondary UV graph parameters require a second authored material UV set");
                        break;
                    }
                    case Kind::surface_input: {
                        const auto value = binding->second.inputs.surface_inputs.find(n.surface_input);
                        if (value == binding->second.inputs.surface_inputs.end() || value->second.type != n.value_type)
                            throw std::runtime_error("graph surface input is missing or mistyped at node " + std::to_string(n.id));
                        instruction.kind = n.value_type == Type::scalar ? Kind::constant_scalar : Kind::constant_color;
                        instruction.value = value->second.components;
                        break;
                    }
                    case Kind::texture_sample: {
                        std::optional<unsigned> selected;
                        for (unsigned i = 0; i < program->textures.size(); ++i) {
                            const auto &t = program->textures[i];
                            if (t.binding.asset != n.texture_asset || t.binding.uv_set != n.uv_set)
                                continue;
                            if (selected && (program->textures[*selected].binding != t.binding ||
                                             program->textures[*selected].mips != t.mips ||
                                             program->textures[*selected].mips16 != t.mips16))
                                throw std::runtime_error("graph texture binding is ambiguous "
                                                         "across authored material slots");
                            selected = i;
                        }
                        if (!selected)
                            throw std::runtime_error("graph texture node requires a matching "
                                                     "authored material texture/UV binding");
                        instruction.texture = *selected;
                        break;
                    }
                    default:
                        throw std::runtime_error("unsupported graph node " + std::to_string(n.id));
                    }
                    program->slots.emplace(n.id,
                                           static_cast<unsigned>(program->instructions.size()));
                    program->instructions.push_back(instruction);
                    texture_dependency.push_back(uses_texture);
                }
                program->base_explicit_texture =
                    texture_dependency.at(program->slots.at(o.base_color));
                program->emission_explicit_texture =
                    o.emissive && texture_dependency.at(program->slots.at(o.emissive));
                program->coat_explicit_texture =
                    o.clearcoat && texture_dependency.at(program->slots.at(o.clearcoat));
                program->coat_roughness_explicit_texture =
                    o.clearcoat_roughness && texture_dependency.at(program->slots.at(o.clearcoat_roughness));
            }
        }
        return Result::success(AuthoringMaterialProgram(std::move(program)));
    } catch (const std::exception &e) {
        return Result::failure(invalid(e.what()));
    }
}
core::Result<AuthoringMaterialSample>
AuthoringMaterialProgram::evaluate(const AuthoringSurfaceSample &surface) const {
    using Result = core::Result<AuthoringMaterialSample>;
    try {
        if (!impl_)
            return Result::success({});
        if (!surface.uv.finite() || !surface.uv_dx.finite() || !surface.uv_dy.finite())
            throw std::runtime_error("nonfinite surface UV");
        if (impl_->uv1 && (!surface.uv1 || !surface.uv1_dx || !surface.uv1_dy ||
                           !surface.uv1->finite() || !surface.uv1_dx->finite() || !surface.uv1_dy->finite()))
            throw std::runtime_error("secondary material UV coordinates and derivatives are required");
        auto result = AuthoringMaterialSample{impl_->base};
        auto &m = result.material;
        if (!impl_->instructions.empty()) {
            std::array<Value, 128> values{};
            // Coordinate derivative propagation keeps graph UV arithmetic and
            // texture minification coupled instead of silently sampling mip zero.
            std::array<Value, 128> dx{}, dy{};
            for (unsigned slot = 0; slot < impl_->instructions.size(); ++slot) {
                const auto &n = impl_->instructions[slot];
                auto &value = values[slot];
                if (n.kind == Kind::constant_scalar || n.kind == Kind::constant_color)
                    value = n.value;
                else if (n.kind == Kind::parameter_scalar || n.kind == Kind::parameter_color) {
                    value = parameter_value(n.parameter, impl_->source, surface.uv,
                                            surface.uv1.value_or(core::Vec2d{}));
                    if (n.parameter == Parameter::u) {
                        dx[slot][0] = surface.uv_dx.x;
                        dy[slot][0] = surface.uv_dy.x;
                    }
                    if (n.parameter == Parameter::v) {
                        dx[slot][0] = surface.uv_dx.y;
                        dy[slot][0] = surface.uv_dy.y;
                    }
                    if (n.parameter == Parameter::u1) {
                        dx[slot][0] = surface.uv1_dx->x;
                        dy[slot][0] = surface.uv1_dy->x;
                    }
                    if (n.parameter == Parameter::v1) {
                        dx[slot][0] = surface.uv1_dx->y;
                        dy[slot][0] = surface.uv1_dy->y;
                    }
                } else if (n.kind == Kind::texture_sample) {
                    const auto a = n.inputs[0], b = n.inputs[1];
                    value = sample(impl_->textures[n.texture], {values[a][0], values[b][0]},
                                   {dx[a][0], dx[b][0]}, {dy[a][0], dy[b][0]});
                    // Screen derivatives of sampled color use adjacent samples.
                    const auto vx = sample(impl_->textures[n.texture],
                                           {values[a][0] + dx[a][0], values[b][0] + dx[b][0]},
                                           {dx[a][0], dx[b][0]}, {dy[a][0], dy[b][0]});
                    const auto vy = sample(impl_->textures[n.texture],
                                           {values[a][0] + dy[a][0], values[b][0] + dy[b][0]},
                                           {dx[a][0], dx[b][0]}, {dy[a][0], dy[b][0]});
                    for (unsigned c = 0; c < 4; ++c) {
                        dx[slot][c] = vx[c] - value[c];
                        dy[slot][c] = vy[c] - value[c];
                    }
                } else if (n.kind == Kind::color_channel) {
                    const auto source = n.inputs[0];
                    const auto channel = static_cast<unsigned>(n.value[0]);
                    value[0] = values[source][channel];
                    dx[slot][0] = dx[source][channel];
                    dy[slot][0] = dy[source][channel];
                } else {
                    const auto a = n.inputs[0], b = n.inputs[1], w = n.inputs[2];
                    for (unsigned c = 0; c < (n.type == Type::scalar ? 1U : 4U); ++c) {
                        if (n.kind == Kind::add) {
                            value[c] = values[a][c] + values[b][c];
                            dx[slot][c] = dx[a][c] + dx[b][c];
                            dy[slot][c] = dy[a][c] + dy[b][c];
                        } else if (n.kind == Kind::multiply) {
                            value[c] = values[a][c] * values[b][c];
                            dx[slot][c] = dx[a][c] * values[b][c] + values[a][c] * dx[b][c];
                            dy[slot][c] = dy[a][c] * values[b][c] + values[a][c] * dy[b][c];
                        } else {
                            const auto weight = values[w][0];
                            value[c] = values[a][c] * (1 - weight) + values[b][c] * weight;
                            dx[slot][c] = dx[a][c] * (1 - weight) + dx[b][c] * weight +
                                          (values[b][c] - values[a][c]) * dx[w][0];
                            dy[slot][c] = dy[a][c] * (1 - weight) + dy[b][c] * weight +
                                          (values[b][c] - values[a][c]) * dy[w][0];
                        }
                    }
                }
                for (unsigned c = 0; c < 4; ++c)
                    if (!std::isfinite(value[c]) || !std::isfinite(dx[slot][c]) ||
                        !std::isfinite(dy[slot][c]) || std::abs(value[c]) > 1e12)
                        throw std::runtime_error("nonfinite/excessive graph intermediate");
            }
            const auto output = [&](auto id) -> const Value & {
                return values[impl_->slots.at(id)];
            };
            const auto &o = impl_->outputs;
            const auto color = output(o.base_color);
            m.base_color_factor = {color[0], color[1], color[2], output(o.alpha)[0]};
            m.roughness = output(o.roughness)[0];
            m.metallic = output(o.metallic)[0];
            if (o.emissive) {
                const auto e = output(o.emissive);
                m.emissive_factor = {e[0], e[1], e[2]};
                m.emissive_strength = 1;
            }
            if (o.clearcoat)
                m.clearcoat = output(o.clearcoat)[0];
            if (o.clearcoat_roughness)
                m.clearcoat_roughness = output(o.clearcoat_roughness)[0];
            if (o.transmission)
                m.transmission = output(o.transmission)[0];
            if (o.anisotropy)
                m.anisotropy = output(o.anisotropy)[0];
        }
        result.clearcoat_factors = {m.clearcoat, m.clearcoat_roughness};
        const auto mapped = [&](unsigned slot) {
            const auto &texture = impl_->textures[*impl_->maps[slot]];
            const bool axial = slot == kAuthoringAnisotropyMapSlot;
            if (impl_->uv1 && texture.binding.uv_set == *impl_->uv1)
                return sample(texture, *surface.uv1, *surface.uv1_dx, *surface.uv1_dy, axial);
            return sample(texture, surface.uv, surface.uv_dx, surface.uv_dy, axial);
        };
        if (impl_->maps[0]) {
            const auto t = mapped(0);
            if (!impl_->base_explicit_texture) {
                m.base_color_factor.x *= t[0];
                m.base_color_factor.y *= t[1];
                m.base_color_factor.z *= t[2];
            }
            m.base_color_factor.w *= t[3];
        }
        if (impl_->maps[1]) {
            const auto [metallic, roughness] = effective_metallic_roughness(m, mapped(1));
            m.roughness = roughness;
            m.metallic = metallic;
        }
        if (impl_->maps[2]) {
            result.tangent_normal = effective_tangent_normal(m, mapped(2));
            result.normal_mapped = true;
        }
        if (impl_->maps[3])
            result.ambient_occlusion = m.occlusion_strength =
                effective_occlusion(m, mapped(3)[0]);
        else
            // The sampled material carries the evaluated multiplier. The
            // authored strength remains in the source even without a map.
            m.occlusion_strength = 1.0;
        if (impl_->maps[4] && !impl_->emission_explicit_texture) {
            const auto t = mapped(4);
            m.emissive_factor = core::componentwise_multiply(m.emissive_factor, {t[0], t[1], t[2]});
        }
        if (impl_->maps[5]) {
            result.optical_texels[0] = mapped(5);
            m.transmission *= (*result.optical_texels[0])[0];
        }
        if (impl_->maps[6]) {
            result.optical_texels[1] = mapped(6);
            m.thickness *= (*result.optical_texels[1])[1];
        }
        if (impl_->maps[kAuthoringAnisotropyMapSlot]) {
            result.optical_texels[2] = mapped(kAuthoringAnisotropyMapSlot);
            apply_sampled_anisotropy(m, *result.optical_texels[2]);
        }
        if (impl_->maps[8]) {
            result.clearcoat_texels[0] = mapped(8);
            if (!impl_->coat_explicit_texture) m.clearcoat *= (*result.clearcoat_texels[0])[0];
        }
        if (impl_->maps[9]) {
            result.clearcoat_texels[1] = mapped(9);
            if (!impl_->coat_roughness_explicit_texture)
                m.clearcoat_roughness *= (*result.clearcoat_texels[1])[1];
        }
        if (impl_->maps[10]) {
            const auto t = mapped(10);
            const double green = m.clearcoat_normal_map.normal_convention ==
                render::NormalConvention::directx_y_minus ? -1 : 1;
            result.clearcoat_tangent_normal = normal_in_mesh_frame({
                (2 * t[0] - 1) * m.clearcoat_normal_scale,
                (2 * t[1] - 1) * m.clearcoat_normal_scale * green, 2 * t[2] - 1},
                m.clearcoat_normal_map.transform).normalized();
            if (!result.clearcoat_tangent_normal.finite() || result.clearcoat_tangent_normal.length_squared() < 1e-12)
                throw std::runtime_error("clearcoat normal map sample is degenerate");
            result.clearcoat_normal_mapped = true;
        }
        // These are evaluated factors; no caller should multiply sampled maps
        // again.
        m.base_color = {};
        m.metallic_roughness = {};
        m.normal = {};
        m.occlusion = {};
        m.emissive = {};
        m.transmission_map = {};
        m.thickness_map = {};
        m.anisotropy_map = {};
        m.clearcoat_map = {};
        m.clearcoat_roughness_map = {};
        m.clearcoat_normal_map = {};
        need(m.validate());
        return Result::success(std::move(result));
    } catch (const std::exception &e) {
        return Result::failure(invalid(e.what()));
    }
}
} // namespace carto::production
