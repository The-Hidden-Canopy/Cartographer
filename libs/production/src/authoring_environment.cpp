#include <algorithm>
#include <bit>
#include <carto/production/authoring_environment.hpp>
#include <cmath>
#include <numbers>

namespace carto::production {
namespace {
using core::Vec3d;
constexpr double pi = std::numbers::pi;
core::Diagnostic invalid(const char *s) { return {core::ErrorCode::invalid_argument, s}; }
double radical(unsigned n) {
    double v = 0, place = .5;
    while (n) {
        v += (n & 1) * place;
        n >>= 1;
        place *= .5;
    }
    return v;
}
core::Vec2d uv(Vec3d n) {
    return {std::atan2(n.z, n.x) / (2 * pi) + .5, std::acos(std::clamp(n.y, -1., 1.)) / pi};
}
Vec3d direction(unsigned x, unsigned y, unsigned w, unsigned h) {
    const double p = 2 * pi * ((x + .5) / w - .5), t = pi * (y + .5) / h;
    return {std::sin(t) * std::cos(p), std::cos(t), std::sin(t) * std::sin(p)};
}
template <class Fetch>
std::array<double, 4> bilinear(core::Vec2d p, unsigned w, unsigned h, bool wrap, Fetch fetch) {
    const double x = p.x * w - .5, y = p.y * h - .5;
    const auto x0 = int(std::floor(x)), y0 = int(std::floor(y));
    std::array<double, 4> out{};
    for (int dy = 0; dy < 2; ++dy)
        for (int dx = 0; dx < 2; ++dx) {
            const int sx =
                wrap ? ((x0 + dx) % int(w) + int(w)) % int(w) : std::clamp(x0 + dx, 0, int(w) - 1);
            const int sy = std::clamp(y0 + dy, 0, int(h) - 1);
            const auto c = fetch(unsigned(sx), unsigned(sy));
            const double weight = (dx ? x - x0 : 1 - (x - x0)) * (dy ? y - y0 : 1 - (y - y0));
            for (unsigned i = 0; i < 4; ++i)
                out[i] += c[i] * weight;
        }
    return out;
}
Vec3d source_sample(const project::AuthoredEnvironment &e, Vec3d d) {
    const auto c = bilinear(uv(d), e.width, e.height, true, [&](auto x, auto y) {
        const auto p = e.linear_radiance[std::size_t(y) * e.width + x];
        return std::array<double, 4>{p.x, p.y, p.z, 1};
    });
    return {c[0], c[1], c[2]};
}
Vec3d to_world(Vec3d n, Vec3d p) {
    const auto tangent =
        core::cross(std::abs(n.z) < .999 ? Vec3d{0, 0, 1} : Vec3d{1, 0, 0}, n).normalized();
    return tangent * p.x + core::cross(n, tangent) * p.y + n * p.z;
}
Vec3d ggx(unsigned i, unsigned count, double roughness) {
    // Match the current direct-light GGX alpha convention, including its floor.
    const double alpha = std::max(.045 * .045, roughness * roughness), u = (i + .5) / count,
                 v = radical(i);
    const double z = std::sqrt((1 - v) / ((1 - v) + alpha * alpha * v)),
                 s = std::sqrt(std::max(0., 1 - z * z)), p = 2 * pi * u;
    return {s * std::cos(p), s * std::sin(p), z};
}
double smith(double nv, double roughness) {
    const double a = std::max(.045 * .045, roughness * roughness), k = (a + 1) * (a + 1) / 8;
    return nv / std::max(nv * (1 - k) + k, 1e-12);
}
std::array<float, 4> lut_value(double nv, double roughness) {
    Vec3d view{std::sqrt(std::max(0., 1 - nv * nv)), 0, nv};
    double a = 0, b = 0;
    for (unsigned i = 0; i < 256; ++i) {
        const auto h = ggx(i, 256, roughness);
        const double vh = std::max(0., core::dot(view, h));
        const auto l = h * (2 * vh) - view;
        if (l.z <= 0)
            continue;
        const double g =
            smith(l.z, roughness) * smith(nv, roughness) * vh / std::max(h.z * nv, 1e-12);
        const double f = std::pow(1 - vh, 5);
        a += (1 - f) * g;
        b += f * g;
    }
    return {float(a / 256), float(b / 256), 0, 1};
}
std::array<double, 4> atlas_sample(const EnvironmentLighting &p, unsigned row, unsigned w,
                                   unsigned h, core::Vec2d coordinate, bool wrap = true,
                                   unsigned column = 0) {
    return bilinear(coordinate, w, h, wrap, [&](auto x, auto y) {
        return p.atlas()[std::size_t(row + y) * p.atlas_width() + column + x];
    });
}
} // namespace
core::Result<assets::Sha256Digest>
environment_content_digest(const project::AuthoredEnvironment &e) {
    if (auto valid = e.validate(); !valid)
        return core::Result<assets::Sha256Digest>::failure(valid.error());
    std::vector<std::uint8_t> bytes;
    const auto append = [&](std::uint64_t x) {
        for (unsigned i = 0; i < 8; ++i)
            bytes.push_back(std::uint8_t(x >> (i * 8)));
    };
    // Algorithm version is part of the derived identity. Source metadata that
    // changes orientation/power does not force rebuilding all convolutions.
    append(2);
    append(e.width);
    append(e.height);
    for (const auto c : e.linear_radiance)
        for (auto x : {c.x, c.y, c.z})
            append(std::bit_cast<std::uint64_t>(x));
    return core::Result<assets::Sha256Digest>::success(assets::sha256(bytes));
}
EnvironmentLightingQuality environment_quality_for_source(std::uint32_t width) noexcept {
    return width > 512U ? EnvironmentLightingQuality::reference :
           width > 256U ? EnvironmentLightingQuality::ultra :
           width > EnvironmentLighting::width ? EnvironmentLightingQuality::high : EnvironmentLightingQuality::standard;
}
unsigned environment_atlas_width(EnvironmentLightingQuality quality) noexcept {
    switch (quality) {
    case EnvironmentLightingQuality::standard: return 128U;
    case EnvironmentLightingQuality::high: return 256U;
    case EnvironmentLightingQuality::ultra: return 512U;
    case EnvironmentLightingQuality::reference: return 1024U;
    }
    return 0U;
}
core::Result<std::shared_ptr<const EnvironmentLighting>>
compile_environment_lighting(const project::AuthoredEnvironment &e) {
    return compile_environment_lighting(e, environment_quality_for_source(e.width), {});
}
core::Result<std::shared_ptr<const EnvironmentLighting>>
compile_environment_lighting(const project::AuthoredEnvironment &e, EnvironmentLightingQuality quality) {
    return compile_environment_lighting(e, quality, {});
}
core::Result<std::shared_ptr<const EnvironmentLighting>>
compile_environment_lighting(const project::AuthoredEnvironment &e, EnvironmentLightingQuality quality,
                             EnvironmentLightingBudget budget) {
    using Result = core::Result<std::shared_ptr<const EnvironmentLighting>>;
    const unsigned atlas_width = environment_atlas_width(quality);
    if (!atlas_width)
        return Result::failure(invalid("unknown environment lighting quality"));
    if (!budget.max_atlas_bytes || budget.max_atlas_bytes > 256ULL * 1024ULL * 1024ULL ||
        !budget.max_prefilter_samples || budget.max_prefilter_samples > 1024ULL * 1024ULL * 1024ULL ||
        !budget.max_transition_bytes || budget.max_transition_bytes > 512ULL * 1024ULL * 1024ULL)
        return Result::failure(invalid("environment lighting budget is invalid"));
    const std::uint64_t atlas_bytes = std::uint64_t(atlas_width) * (atlas_width + 79ULL) * 16ULL;
    std::uint64_t samples = 32ULL * 16ULL * 128ULL + 64ULL * 64ULL * 256ULL;
    for (unsigned level = 0; level < EnvironmentLighting::levels; ++level) {
        const auto w = atlas_width >> std::min(level, 4U);
        samples += std::uint64_t(w) * (w / 2U) * 128ULL;
    }
    if (atlas_bytes > budget.max_atlas_bytes || samples > budget.max_prefilter_samples)
        return Result::failure(invalid("environment atlas or prefilter work exceeds the configured budget"));
    auto digest = environment_content_digest(e);
    if (!digest)
        return Result::failure(digest.error());
    auto product = std::shared_ptr<EnvironmentLighting>(new EnvironmentLighting);
    product->source_digest_ = digest.value();
    product->atlas_width_ = atlas_width;
    product->atlas_.resize(std::size_t(atlas_width) * product->atlas_height());
    const auto store = [&](unsigned x, unsigned y, Vec3d c) {
        product->atlas_[std::size_t(y) * atlas_width + x] = {float(c.x), float(c.y), float(c.z),
                                                                1};
    };
    for (unsigned level = 0; level < product->levels; ++level) {
        const unsigned w = atlas_width >> std::min(level, 4U), h = w / 2;
        const unsigned floor_width = atlas_width / 16;
        const unsigned row = level < 5 ? atlas_width - w : atlas_width - floor_width;
        const unsigned column = level < 5 ? 0 : (level - 4) * floor_width;
        const double roughness = double(level) / (product->levels - 1);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const auto n = direction(x, y, w, h);
                Vec3d total{};
                double weight = 0;
                for (unsigned i = 0; i < 128; ++i) {
                    const auto half = to_world(n, ggx(i, 128, roughness));
                    const auto l = half * (2 * core::dot(n, half)) - n;
                    const double nl = std::max(0., core::dot(n, l));
                    if (nl > 0) {
                        total = total + source_sample(e, l) * nl;
                        weight += nl;
                    }
                }
                store(column + x, row + y, total * (1 / std::max(weight, 1e-12)));
            }
    }
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 32; ++x) {
            const auto n = direction(x, y, 32, 16);
            Vec3d total{};
            for (unsigned i = 0; i < 128; ++i) {
                const double u = (i + .5) / 128, v = radical(i), p = 2 * pi * u;
                total = total + source_sample(
                                    e, to_world(n, {std::sqrt(v) * std::cos(p),
                                                    std::sqrt(v) * std::sin(p), std::sqrt(1 - v)}));
            }
            store(x, atlas_width - 1 + y, total * (1. / 128)); // cosine average = E/pi
        }
    static const auto lut = [] {
        std::array<std::array<float, 4>, 64 * 64> values{};
        for (unsigned y = 0; y < 64; ++y)
            for (unsigned x = 0; x < 64; ++x)
                values[y * 64 + x] = lut_value((x + .5) / 64, (y + .5) / 64);
        return values;
    }();
    for (unsigned y = 0; y < 64; ++y)
        for (unsigned x = 0; x < 64; ++x)
            product->atlas_[std::size_t(atlas_width + 15 + y) * atlas_width + x] =
                lut[y * 64 + x];
    return Result::success(std::move(product));
}
Vec3d EnvironmentLighting::diffuse(Vec3d n) const {
    n = n.normalized();
    if (!n.finite())
        return n;
    const auto c = atlas_sample(*this, atlas_width_ - 1, 32, 16, uv(n));
    return {c[0], c[1], c[2]};
}
Vec3d EnvironmentLighting::specular(Vec3d r, double roughness) const {
    r = r.normalized();
    if (!r.finite())
        return r;
    if (!std::isfinite(roughness)) {
        const auto v = std::numeric_limits<double>::quiet_NaN();
        return {v, v, v};
    }
    const double level = std::clamp(roughness, 0., 1.) * (levels - 1);
    const unsigned a = unsigned(std::floor(level)), b = std::min(a + 1, levels - 1);
    const auto sample = [&](unsigned i) {
        const unsigned w = atlas_width_ >> std::min(i, 4U);
        const unsigned floor_width = atlas_width_ / 16;
        return atlas_sample(*this, i < 5 ? atlas_width_ - w : atlas_width_ - floor_width,
                            w, w / 2, uv(r), true, i < 5 ? 0 : (i - 4) * floor_width);
    };
    const auto x = sample(a), y = sample(b);
    const double t = level - a;
    return {x[0] * (1 - t) + y[0] * t, x[1] * (1 - t) + y[1] * t, x[2] * (1 - t) + y[2] * t};
}
std::array<double, 2> EnvironmentLighting::brdf(double nv, double roughness) const {
    if (!std::isfinite(nv) || !std::isfinite(roughness)) {
        const auto v = std::numeric_limits<double>::quiet_NaN();
        return {v, v};
    }
    const auto c = atlas_sample(*this, atlas_width_ + 15, 64, 64,
                                {std::clamp(nv, 0., 1.), std::clamp(roughness, 0., 1.)}, false);
    return {c[0], c[1]};
}
core::Result<Vec3d> evaluate_environment_lighting(const EnvironmentLighting &p,
                                                  const project::AuthoredEnvironment &e,
                                                  const render::StandardMaterial &m, Vec3d n,
                                                  Vec3d v, double ao, std::optional<Vec3d> clearcoat_normal,
                                                  std::optional<Vec3d> specular_normal) {
    using Result = core::Result<Vec3d>;
    if (auto valid = m.validate(); !valid)
        return Result::failure(valid.error());
    if (m.clearcoat_map || m.clearcoat_roughness_map)
        return Result::failure({core::ErrorCode::unsupported,
                                "environment lighting cannot sample clearcoat texture maps"});
    if (!std::isfinite(e.rotation_radians) || std::abs(e.rotation_radians) > 1e6 ||
        !std::isfinite(e.intensity) || e.intensity < 0 || e.intensity > 1e4)
        return Result::failure(invalid("environment orientation/intensity is invalid"));
    auto coat_normal = clearcoat_normal.value_or(n).normalized();
    n = n.normalized();
    v = v.normalized();
    const auto reflection_normal = specular_normal.value_or(n).normalized();
    if (!n.finite() || !v.finite() || !coat_normal.finite() || !reflection_normal.finite() ||
        n.length_squared() < 1e-12 || v.length_squared() < 1e-12 ||
        coat_normal.length_squared() < 1e-12 || reflection_normal.length_squared() < 1e-12 ||
        !std::isfinite(ao) || ao < 0 || ao > 1)
        return Result::failure(invalid("environment surface is invalid"));
    const double nv = std::max(0., core::dot(n, v));
    const double specular_nv = std::max(0., core::dot(reflection_normal, v));
    const double coat_nv = std::max(0., core::dot(coat_normal, v));
    if (!e.enabled || e.intensity == 0 || (nv <= 0 && coat_nv <= 0 && specular_nv <= 0))
        return Result::success({});
    const double c = std::cos(e.rotation_radians), s = std::sin(e.rotation_radians);
    const auto rotate = [&](Vec3d d) { return Vec3d{c * d.x - s * d.z, d.y, s * d.x + c * d.z}; };
    const auto reflection = rotate(reflection_normal * (2 * specular_nv) - v);
    const auto coat_reflection = rotate(coat_normal * (2 * coat_nv) - v);
    const auto diffuse = p.diffuse(rotate(n)), specular = p.specular(reflection, m.roughness),
               coat = p.specular(coat_reflection, m.clearcoat_roughness);
    const auto lut = p.brdf(specular_nv, m.roughness), coat_lut = p.brdf(coat_nv, m.clearcoat_roughness);
    const Vec3d base{m.base_color_factor.x, m.base_color_factor.y, m.base_color_factor.z};
    const double transmission = m.transmission * (1 - m.metallic);
    const auto f0 = base * m.metallic +
                    Vec3d{m.dielectric_f0, m.dielectric_f0, m.dielectric_f0} * (1 - m.metallic);
    const auto diffuse_weight = (Vec3d{1, 1, 1} - f0) * (1 - m.metallic);
    const auto diffuse_term =
        core::componentwise_multiply(core::componentwise_multiply(diffuse, base), diffuse_weight) *
        (ao * (1 - transmission));
    const auto specular_term =
        core::componentwise_multiply(specular, f0 * lut[0] + Vec3d{lut[1], lut[1], lut[1]});
    const double attenuation = 1 - m.clearcoat * (.04 + .96 * std::pow(1 - coat_nv, 5));
    auto hdr = (((nv > 0 ? diffuse_term : Vec3d{}) +
                 (specular_nv > 0 ? specular_term : Vec3d{})) * attenuation +
                      (coat_nv > 0 ? coat * (m.clearcoat * (.04 * coat_lut[0] + coat_lut[1])) : Vec3d{})) *
                     e.intensity;
    if (transmission > 0 && nv > 0) {
        // Match the native authoring preview: refract the environment, not
        // scene geometry, then apply authored Beer-Lambert attenuation.
        const double eta = 1 / m.ior;
        const Vec3d incident = v * -1;
        const double cosine = core::dot(n, incident);
        const double discriminant = 1 - eta * eta * (1 - cosine * cosine);
        const auto refracted = discriminant < 0
            ? incident - n * (2 * cosine)
            : incident * eta - n * (eta * cosine + std::sqrt(discriminant));
        const double path = m.thickness / std::max(std::abs(core::dot(refracted, n)), .2);
        Vec3d absorption{1, 1, 1};
        if (m.attenuation_distance > 0 && path > 0) {
            const double exponent = path / m.attenuation_distance;
            absorption = {std::pow(m.attenuation_color.x, exponent),
                          std::pow(m.attenuation_color.y, exponent),
                          std::pow(m.attenuation_color.z, exponent)};
        }
        const double fresnel = m.dielectric_f0 + (1 - m.dielectric_f0) * std::pow(1 - nv, 5);
        const auto transmitted = p.specular(rotate(refracted), m.roughness);
        hdr = hdr + core::componentwise_multiply(core::componentwise_multiply(transmitted, base), absorption) *
                        (transmission * (1 - fresnel) * ao * e.intensity);
    }
    if (!hdr.finite())
        return Result::failure(invalid("environment radiance overflow"));
    return Result::success(hdr);
}
} // namespace carto::production
