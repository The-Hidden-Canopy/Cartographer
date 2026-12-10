#include <carto/render/material.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <utility>

namespace carto::render {

namespace {

using carto::core::Vec3d;

constexpr double kPi = std::numbers::pi_v<double>;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

bool finite_nonnegative(double value) {
    return std::isfinite(value) && value >= 0.0;
}

Vec3d add(Vec3d left, Vec3d right) {
    return left + right;
}

Vec3d scale(Vec3d value, double factor) {
    return value * factor;
}

Vec3d multiply(Vec3d left, Vec3d right) {
    return core::componentwise_multiply(left, right);
}

Vec3d clamp01(Vec3d value) {
    return {
        std::clamp(value.x, 0.0, 1.0),
        std::clamp(value.y, 0.0, 1.0),
        std::clamp(value.z, 0.0, 1.0),
    };
}

bool finite(Vec3d value) {
    return value.finite();
}

} // namespace

core::Result<void> ChannelMapping::validate() const {
    const auto valid_channel = [](TextureChannel channel) {
        switch (channel) {
        case TextureChannel::red:
        case TextureChannel::green:
        case TextureChannel::blue:
        case TextureChannel::alpha:
        case TextureChannel::one_minus_red:
        case TextureChannel::one_minus_green:
        case TextureChannel::one_minus_blue:
        case TextureChannel::one_minus_alpha:
        case TextureChannel::constant_zero:
        case TextureChannel::constant_one:
            return true;
        }
        return false;
    };
    for (const TextureChannel channel : rgba) {
        if (!valid_channel(channel)) {
            return core::Result<void>::failure(invalid(
                "texture channel mapping contains an unknown channel"));
        }
    }
    return core::Result<void>::success();
}

core::Result<void> TextureTransform::validate() const {
    if (!offset.finite() || !scale.finite() || !pivot.finite() ||
        !std::isfinite(rotation)) {
        return core::Result<void>::failure(invalid(
            "texture transform must contain finite values"));
    }
    if (std::abs(scale.x) <= 1e-12 || std::abs(scale.y) <= 1e-12) {
        return core::Result<void>::failure(validation(
            "texture transform scale must be non-zero"));
    }
    return core::Result<void>::success();
}

core::Result<void> TextureRef::validate() const {
    if (!asset) {
        if (!(*this == TextureRef{})) {
            return core::Result<void>::failure(validation(
                "unbound texture references cannot carry hidden binding state"));
        }
        return core::Result<void>::success();
    }
    if (uv_set == 0U) {
        return core::Result<void>::failure(validation(
            "texture bindings require an explicit non-zero UV set identity"));
    }
    switch (interpretation) {
    case TextureInterpretation::asset:
    case TextureInterpretation::linear:
    case TextureInterpretation::srgb:
        break;
    default:
        return core::Result<void>::failure(invalid(
            "texture binding contains an unknown color interpretation"));
    }
    switch (normal_convention) {
    case NormalConvention::directx_y_minus:
    case NormalConvention::opengl_y_plus:
        break;
    default:
        return core::Result<void>::failure(invalid(
            "texture binding contains an unknown normal convention"));
    }
    if (auto result = transform.validate(); !result) return result;
    return channels.validate();
}

core::Result<void> StandardMaterial::validate() const {
    if (!base_color_factor.finite() || !emissive_factor.finite()) {
        return core::Result<void>::failure(
            invalid("material factors must contain finite values"));
    }
    if (base_color_factor.x < 0.0 || base_color_factor.y < 0.0 ||
        base_color_factor.z < 0.0 || base_color_factor.w < 0.0 ||
        base_color_factor.w > 1.0) {
        return core::Result<void>::failure(
            validation("material base color factors must be non-negative with alpha in range"));
    }
    if (!std::isfinite(metallic) || metallic < 0.0 || metallic > 1.0 ||
        !std::isfinite(roughness) || roughness < 0.0 || roughness > 1.0 ||
        !finite_nonnegative(normal_scale) || !std::isfinite(occlusion_strength) ||
        occlusion_strength < 0.0 || occlusion_strength > 1.0 ||
        !finite_nonnegative(emissive_strength) ||
        !std::isfinite(dielectric_f0) || dielectric_f0 < 0.0 || dielectric_f0 > 1.0 ||
        !std::isfinite(clearcoat) || clearcoat < 0.0 || clearcoat > 1.0 ||
        !std::isfinite(clearcoat_roughness) ||
        clearcoat_roughness < 0.0 || clearcoat_roughness > 1.0 ||
        !finite_nonnegative(clearcoat_normal_scale) ||
        !std::isfinite(alpha_cutoff) ||
        alpha_cutoff < 0.0 || alpha_cutoff > 1.0 ||
        !std::isfinite(ior) || ior < 1.0 || ior > 4.0 ||
        !std::isfinite(transmission) || transmission < 0.0 || transmission > 1.0 ||
        !finite_nonnegative(thickness) || !finite_nonnegative(attenuation_distance) ||
        !attenuation_color.finite() || attenuation_color.x < 0.0 || attenuation_color.x > 1.0 ||
        attenuation_color.y < 0.0 || attenuation_color.y > 1.0 ||
        attenuation_color.z < 0.0 || attenuation_color.z > 1.0 ||
        !std::isfinite(anisotropy) || anisotropy < 0.0 || anisotropy > 1.0 ||
        !std::isfinite(anisotropy_rotation) || std::abs(anisotropy_rotation) > 6.2831853071795862) {
        return core::Result<void>::failure(
            invalid("material scalar factors are outside their supported ranges"));
    }
    if (emissive_factor.x < 0.0 || emissive_factor.y < 0.0 || emissive_factor.z < 0.0) {
        return core::Result<void>::failure(
            validation("material emissive factors must be non-negative"));
    }
    switch (alpha_mode) {
    case AlphaMode::opaque:
    case AlphaMode::masked:
    case AlphaMode::blended:
        break;
    default:
        return core::Result<void>::failure(invalid(
            "material alpha mode is unknown"));
    }
    for (const TextureRef* binding : {
             &base_color, &metallic_roughness, &normal, &occlusion, &emissive,
             &transmission_map, &thickness_map, &anisotropy_map,
             &clearcoat_map, &clearcoat_roughness_map, &clearcoat_normal_map}) {
        if (auto result = binding->validate(); !result) return result;
    }
    return core::Result<void>::success();
}

core::Result<void> MaterialAsset::validate() const {
    if (id == 0U || name.empty()) {
        return core::Result<void>::failure(invalid(
            "material asset identity and display name are required"));
    }
    return definition.validate();
}

core::Result<PbrEvaluation> evaluate_pbr_reference(
    const StandardMaterial& material,
    const PbrSurface& surface,
    const PbrLight& light) {
    if (auto result = material.validate(); !result) {
        return core::Result<PbrEvaluation>::failure(result.error());
    }
    if (material.clearcoat_map || material.clearcoat_roughness_map || material.clearcoat_normal_map) {
        return core::Result<PbrEvaluation>::failure(core::Diagnostic(
            core::ErrorCode::unsupported,
            "PBR reference evaluation cannot sample clearcoat texture maps"));
    }
    if (material.anisotropy_map) {
        return core::Result<PbrEvaluation>::failure(core::Diagnostic(
            core::ErrorCode::unsupported, "PBR reference evaluation requires sampled anisotropy factors"));
    }
    if (!surface.normal.finite() || (surface.clearcoat_normal && !surface.clearcoat_normal->finite()) ||
        !surface.view_direction.finite() ||
        !surface.irradiance.finite() || !surface.prefiltered_environment.finite() ||
        !light.direction_to_light.finite() || !light.radiance.finite() ||
        !std::isfinite(surface.brdf_lut[0]) || !std::isfinite(surface.brdf_lut[1])) {
        return core::Result<PbrEvaluation>::failure(
            invalid("PBR reference inputs must be finite"));
    }

    const Vec3d normal = surface.normal.normalized();
    const Vec3d coat_normal = surface.clearcoat_normal.value_or(surface.normal).normalized();
    const Vec3d view = surface.view_direction.normalized();
    const Vec3d light_direction = light.direction_to_light.normalized();
    if (!finite(normal) || !finite(coat_normal) || !finite(view) || !finite(light_direction) ||
        coat_normal.length_squared() < 1e-12) {
        return core::Result<PbrEvaluation>::failure(
            validation("PBR reference directions must be non-degenerate"));
    }
    if (material.anisotropy > 0.0 && surface.anisotropy_tangent) {
        const auto& frame = *surface.anisotropy_tangent;
        const Vec3d tangent{frame.x, frame.y, frame.z};
        const auto projected = tangent - normal * core::dot(normal, tangent);
        const double length = projected.length();
        if (!tangent.finite() || !std::isfinite(length) || length < 1e-6 || std::abs(frame.w) != 1.0)
            return core::Result<PbrEvaluation>::failure(validation("anisotropic PBR requires a finite, nondegenerate tangent frame"));
    }

    const double n_dot_l = std::max(0.0, core::dot(normal, light_direction));
    const double n_dot_v = std::max(0.0, core::dot(normal, view));
    const Vec3d base_color{
        material.base_color_factor.x,
        material.base_color_factor.y,
        material.base_color_factor.z,
    };
    const Vec3d dielectric_f0{
        material.dielectric_f0,
        material.dielectric_f0,
        material.dielectric_f0,
    };
    const Vec3d f0 = add(
        scale(dielectric_f0, 1.0 - material.metallic),
        scale(base_color, material.metallic));
    const double transmission = material.transmission * (1.0 - material.metallic);
    const Vec3d dielectric_diffuse_weight =
        scale(Vec3d{1.0, 1.0, 1.0} - f0, (1.0 - material.metallic) * (1.0 - transmission));
    Vec3d direct_diffuse{};
    Vec3d direct_specular{};
    Vec3d clearcoat_specular{};
    if (n_dot_l > 0.0 && n_dot_v > 0.0) {
        const Vec3d half_vector = (view + light_direction).normalized();
        if (!finite(half_vector)) {
            return core::Result<PbrEvaluation>::failure(
                validation("PBR reference half-vector is non-degenerate"));
        }
        const double n_dot_h = std::clamp(core::dot(normal, half_vector), 0.0, 1.0);
        const double v_dot_h = std::max(0.0, core::dot(view, half_vector));
        // Apply the 0.045 floor to perceptual roughness before squaring.
        const double alpha = std::max(0.045 * 0.045, material.roughness * material.roughness);
        const double alpha_squared = alpha * alpha;
        const double denominator = (1.0 - n_dot_h * n_dot_h) + alpha_squared * n_dot_h * n_dot_h;
        double distribution = alpha_squared / (kPi * denominator * denominator);
        if (material.anisotropy > 0.0 && surface.anisotropy_tangent) {
            const auto& authored = *surface.anisotropy_tangent;
            const Vec3d direction{authored.x, authored.y, authored.z};
            const auto tangent = (direction - normal * core::dot(normal, direction)).normalized();
            if (!tangent.finite() || tangent.length_squared() < 1e-12 ||
                (authored.w != -1.0 && authored.w != 1.0))
                return core::Result<PbrEvaluation>::failure(validation("PBR anisotropy needs a valid shading tangent"));
            const auto bitangent = core::cross(normal, tangent) * authored.w;
            const double cosine = std::cos(material.anisotropy_rotation);
            const double sine = std::sin(material.anisotropy_rotation);
            const auto rotated_tangent = tangent * cosine + bitangent * sine;
            const auto rotated_bitangent = core::cross(normal, rotated_tangent) * authored.w;
            const double alpha_t = std::lerp(alpha, 1.0, material.anisotropy * material.anisotropy);
            const double half_t = core::dot(half_vector, rotated_tangent) / alpha_t;
            const double half_b = core::dot(half_vector, rotated_bitangent) / alpha;
            const double ellipse = half_t * half_t + half_b * half_b + n_dot_h * n_dot_h;
            distribution = 1.0 / (kPi * alpha_t * alpha * ellipse * ellipse);
        }
        const auto smith_term = [alpha](double n_dot_x) {
            const double k = (alpha + 1.0) * (alpha + 1.0) / 8.0;
            return n_dot_x / (n_dot_x * (1.0 - k) + k);
        };
        const double geometry = smith_term(n_dot_l) * smith_term(n_dot_v);
        const double fresnel_factor = std::pow(1.0 - v_dot_h, 5.0);
        const Vec3d fresnel = add(f0, scale(
            Vec3d{1.0, 1.0, 1.0} - f0, fresnel_factor));
        constexpr double clearcoat_f0 = 0.04;
        const double clearcoat_fresnel = clearcoat_f0 +
            (1.0 - clearcoat_f0) * fresnel_factor;
        const double base_attenuation =
            std::clamp(1.0 - material.clearcoat * clearcoat_fresnel, 0.0, 1.0);
        const Vec3d diffuse_weight = scale(
            Vec3d{1.0, 1.0, 1.0} - fresnel, (1.0 - material.metallic) * (1.0 - transmission));
        direct_diffuse = scale(
            multiply(diffuse_weight, base_color),
            base_attenuation * n_dot_l / kPi);
        direct_specular = scale(
            fresnel,
            base_attenuation * distribution * geometry * n_dot_l /
                std::max(1e-12, 4.0 * n_dot_l * n_dot_v));
    }
    const double coat_n_dot_l = std::max(0.0, core::dot(coat_normal, light_direction));
    const double coat_n_dot_v = std::max(0.0, core::dot(coat_normal, view));
    if (coat_n_dot_l > 0.0 && coat_n_dot_v > 0.0) {
        const Vec3d half_vector = (view + light_direction).normalized();
        if (!finite(half_vector) || half_vector.length_squared() < 1e-12)
            return core::Result<PbrEvaluation>::failure(validation("clearcoat half-vector is degenerate"));
        const double coat_n_dot_h = std::clamp(core::dot(coat_normal, half_vector), 0.0, 1.0);
        const double v_dot_h = std::max(0.0, core::dot(view, half_vector));
        const double clearcoat_fresnel = 0.04 + 0.96 * std::pow(1.0 - v_dot_h, 5.0);
        const double clearcoat_alpha = std::max(
            0.045 * 0.045, material.clearcoat_roughness * material.clearcoat_roughness);
        const double clearcoat_alpha_squared = clearcoat_alpha * clearcoat_alpha;
        const double clearcoat_denominator =
            (1.0 - coat_n_dot_h * coat_n_dot_h) + clearcoat_alpha_squared * coat_n_dot_h * coat_n_dot_h;
        const double clearcoat_distribution = clearcoat_alpha_squared /
            (kPi * clearcoat_denominator * clearcoat_denominator);
        const auto clearcoat_smith = [clearcoat_alpha](double n_dot_x) {
            const double k =
                (clearcoat_alpha + 1.0) * (clearcoat_alpha + 1.0) / 8.0;
            return n_dot_x / (n_dot_x * (1.0 - k) + k);
        };
        const double clearcoat_geometry =
            clearcoat_smith(coat_n_dot_l) * clearcoat_smith(coat_n_dot_v);
        const double clearcoat_value = material.clearcoat * clearcoat_fresnel *
            clearcoat_distribution * clearcoat_geometry * coat_n_dot_l /
            std::max(1e-12, 4.0 * coat_n_dot_l * coat_n_dot_v);
        clearcoat_specular = {
            clearcoat_value, clearcoat_value, clearcoat_value};
    }

    constexpr double clearcoat_f0 = 0.04;
    const double clearcoat_view_fresnel = clearcoat_f0 +
        (1.0 - clearcoat_f0) * std::pow(1.0 - coat_n_dot_v, 5.0);
    const double ibl_base_attenuation =
        std::clamp(1.0 - material.clearcoat * clearcoat_view_fresnel, 0.0, 1.0);
    const Vec3d ibl_diffuse = multiply(surface.irradiance, scale(
        multiply(dielectric_diffuse_weight, base_color),
        material.occlusion_strength * ibl_base_attenuation));
    const Vec3d specular_brdf = add(
        scale(f0, surface.brdf_lut[0]),
        Vec3d{surface.brdf_lut[1], surface.brdf_lut[1], surface.brdf_lut[1]});
    const Vec3d base_ibl_specular = scale(
        multiply(surface.prefiltered_environment, specular_brdf), ibl_base_attenuation);
    const double clearcoat_ibl_brdf = material.clearcoat *
        (clearcoat_f0 * surface.brdf_lut[0] + surface.brdf_lut[1]);
    const Vec3d clearcoat_ibl_specular =
        surface.prefiltered_environment * clearcoat_ibl_brdf;
    const Vec3d ibl_specular = add(base_ibl_specular, clearcoat_ibl_specular);
    const Vec3d emissive = material.emissive_factor * material.emissive_strength;
    const Vec3d lit_direct = multiply(
        add(add(direct_diffuse, direct_specular), clearcoat_specular), light.radiance);
    const Vec3d hdr = add(add(lit_direct, add(ibl_diffuse, ibl_specular)), emissive);
    if (!finite(hdr)) {
        return core::Result<PbrEvaluation>::failure(
            validation("PBR reference evaluation produced non-finite HDR radiance"));
    }
    return core::Result<PbrEvaluation>::success(PbrEvaluation{
        direct_diffuse,
        direct_specular,
        clearcoat_specular,
        ibl_diffuse,
        ibl_specular,
        emissive,
        hdr,
    });
}

core::Result<Vec3d> apply_exposure(Vec3d linear_hdr, double exposure_compensation) {
    if (!linear_hdr.finite() || !std::isfinite(exposure_compensation)) {
        return core::Result<Vec3d>::failure(invalid("exposure inputs must be finite"));
    }
    const double multiplier = std::exp2(exposure_compensation);
    const Vec3d exposed = linear_hdr * multiplier;
    if (!exposed.finite()) {
        return core::Result<Vec3d>::failure(
            validation("exposure produced non-finite radiance"));
    }
    return core::Result<Vec3d>::success(exposed);
}

core::Result<Vec3d> tone_map(Vec3d linear_hdr, ToneMapMode mode) {
    if (!linear_hdr.finite()) {
        return core::Result<Vec3d>::failure(invalid("tone-map input must be finite"));
    }
    const auto neutral = [](double value) { return value / (1.0 + std::max(0.0, value)); };
    const auto aces = [](double value) {
        const double x = std::max(0.0, value);
        constexpr double a = 2.51;
        constexpr double b = 0.03;
        constexpr double c = 2.43;
        constexpr double d = 0.59;
        constexpr double e = 0.14;
        return std::clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
    };
    Vec3d mapped{};
    switch (mode) {
    case ToneMapMode::aces_fitted:
        mapped = {aces(linear_hdr.x), aces(linear_hdr.y), aces(linear_hdr.z)};
        break;
    case ToneMapMode::neutral:
        mapped = {neutral(linear_hdr.x), neutral(linear_hdr.y), neutral(linear_hdr.z)};
        break;
    case ToneMapMode::linear_diagnostic:
        mapped = clamp01(linear_hdr);
        break;
    }
    return core::Result<Vec3d>::success(mapped);
}

core::Result<Vec3d> linear_to_srgb(Vec3d linear_color) {
    if (!linear_color.finite()) {
        return core::Result<Vec3d>::failure(invalid("sRGB input must be finite"));
    }
    const auto encode = [](double value) {
        const double clamped = std::clamp(value, 0.0, 1.0);
        return clamped <= 0.0031308
            ? clamped * 12.92
            : 1.055 * std::pow(clamped, 1.0 / 2.4) - 0.055;
    };
    return core::Result<Vec3d>::success({
        encode(linear_color.x), encode(linear_color.y), encode(linear_color.z)});
}

} // namespace carto::render

namespace carto::render {
core::Result<std::vector<std::uint8_t>> encode_display_rgba8(std::span<const core::Vec3d> hdr,
                                                             std::span<const std::uint8_t> coverage,
                                                             double exposure_ev, ToneMapMode mode) {
    using Result = core::Result<std::vector<std::uint8_t>>;
    const auto index = static_cast<unsigned>(mode);
    const double multiplier = std::exp2(exposure_ev);
    if (hdr.size() != coverage.size() || index > 2U || !std::isfinite(exposure_ev) ||
        !std::isfinite(multiplier) || hdr.size() > std::numeric_limits<std::size_t>::max() / 4U)
        return Result::failure(invalid("invalid display encoding batch"));
    static const auto thresholds = [] {
        std::array<std::array<double, 255U>, 3U> tables{};
        for (std::size_t byte = 0U; byte < 255U; ++byte) {
            const double encoded = (static_cast<double>(byte) + 0.5) / 255.0;
            const double linear =
                encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
            const double a = 2.51 - 2.43 * linear, b = 0.03 - 0.59 * linear, c = -0.14 * linear;
            tables[0U][byte] = (-b + std::sqrt(b * b - 4.0 * a * c)) / (2.0 * a);
            tables[1U][byte] = linear / (1.0 - linear);
            tables[2U][byte] = linear;
        }
        return tables;
    }();
    const auto &table = thresholds[index];
    std::vector<std::uint8_t> output(hdr.size() * 4U);
    for (std::size_t p = 0U; p < hdr.size(); ++p) {
        if (coverage[p] == 0U)
            continue;
        const std::array<double, 3U> values{hdr[p].x * multiplier, hdr[p].y * multiplier,
                                            hdr[p].z * multiplier};
        for (std::size_t c = 0U; c < 3U; ++c) {
            if (!std::isfinite(values[c]))
                return Result::failure(invalid("nonfinite exposed display pixel"));
            output[p * 4U + c] = static_cast<std::uint8_t>(
                std::upper_bound(table.begin(), table.end(), values[c]) - table.begin());
        }
        output[p * 4U + 3U] = coverage[p];
    }
    return Result::success(std::move(output));
}
} // namespace carto::render
