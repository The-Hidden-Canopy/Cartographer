#include <carto/project/material_catalog.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <limits>
#include <set>
#include <span>
#include <set>
#include <sstream>
#include <system_error>
#include <type_traits>
#include <utility>

namespace carto::project {
namespace {

constexpr std::string_view kMagic = "CARTOGRAPHER_MATERIAL_CATALOG";
constexpr std::size_t kMaxNameBytes = 256U;
constexpr std::size_t kMaxLocatorBytes = 1'024U;
constexpr std::size_t kMaxProvenanceBytes = 512U;
constexpr std::uint32_t kMaxTextureDimension = 16'384U;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

core::Diagnostic parse_error(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

bool safe_text(std::string_view value, std::size_t maximum, bool allow_empty = false) {
    if ((!allow_empty && value.empty()) || value.size() > maximum) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
        return byte >= 0x20U && byte != 0x7fU && byte != '\t' &&
            byte != '\r' && byte != '\n';
    });
}

bool safe_relative_locator(std::string_view value) {
    if (!safe_text(value, kMaxLocatorBytes) || value.find("://") != std::string_view::npos) {
        return false;
    }
    // A locator travels with the project, so it is judged by the same rules on
    // every host: no drive or UNC root, no leading separator and no ".."
    // segment under either separator, whatever the local path syntax is.
    if (value.front() == '/' || value.front() == '\\') return false;
    if (value.size() >= 2U && value[1] == ':' &&
        ((value[0] >= 'A' && value[0] <= 'Z') || (value[0] >= 'a' && value[0] <= 'z'))) {
        return false;
    }
    std::size_t start = 0U;
    while (start <= value.size()) {
        const auto end = value.find_first_of("/\\", start);
        const auto part = value.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part == "..") return false;
        if (end == std::string_view::npos) break;
        start = end + 1U;
    }
    const std::filesystem::path path(value);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) return false;
    return true;
}

bool valid_texture_format(assets::TextureSourceFormat format) {
    switch (format) {
    case assets::TextureSourceFormat::png:
    case assets::TextureSourceFormat::jpeg:
    case assets::TextureSourceFormat::tga:
    case assets::TextureSourceFormat::dds:
    case assets::TextureSourceFormat::exr:
    case assets::TextureSourceFormat::pfm:
        return true;
    }
    return false;
}

bool valid_address_mode(SamplerAddressMode mode) {
    switch (mode) {
    case SamplerAddressMode::repeat:
    case SamplerAddressMode::mirrored_repeat:
    case SamplerAddressMode::clamp_to_edge:
        return true;
    }
    return false;
}

bool valid_filter(SamplerFilter filter) {
    switch (filter) {
    case SamplerFilter::nearest:
    case SamplerFilter::linear:
        return true;
    case SamplerFilter::none:
        return false;
    }
    return false;
}

template <typename Key, typename Value>
core::Result<void> insert_unique(
    std::map<Key, Value>& destination,
    Key key,
    Value value,
    std::string_view label) {
    if (destination.size() >= MaterialCatalog::kMaxRecordsPerKind) {
        return core::Result<void>::failure(validation(
            std::string(label) + " collection has reached its bounded capacity"));
    }
    const auto [iterator, inserted] = destination.emplace(key, std::move(value));
    static_cast<void>(iterator);
    if (!inserted) {
        return core::Result<void>::failure(invalid(
            std::string(label) + " identity is duplicated"));
    }
    return core::Result<void>::success();
}

template <typename T>
bool read_unsigned(std::istream& input, T& value) {
    static_assert(std::is_integral_v<T> && std::is_unsigned_v<T>);
    std::string token;
    if (!(input >> token)) return false;
    T parsed = 0U;
    const auto result = std::from_chars(
        token.data(), token.data() + token.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) {
        return false;
    }
    value = parsed;
    return true;
}

bool read_count(std::istream& input, std::size_t maximum, std::size_t& value) {
    std::uint64_t encoded = 0U;
    if (!read_unsigned(input, encoded) || encoded > maximum ||
        encoded > std::numeric_limits<std::size_t>::max()) {
        return false;
    }
    value = static_cast<std::size_t>(encoded);
    return true;
}

bool read_presence(std::istream& input, bool& present) {
    unsigned encoded = 0U;
    if (!read_unsigned(input, encoded) || encoded > 1U) return false;
    present = encoded != 0U;
    return true;
}

bool require_token(std::istream& input, std::string_view expected) {
    std::string token;
    return static_cast<bool>(input >> token) && token == expected;
}

template <typename Enum>
bool read_enum(std::istream& input, unsigned maximum, Enum& value) {
    unsigned encoded = 0U;
    if (!read_unsigned(input, encoded) || encoded > maximum) return false;
    value = static_cast<Enum>(encoded);
    return true;
}

void write_material_graph_value(std::ostream& output, const MaterialGraphValue& value) {
    output << static_cast<unsigned>(value.type);
    for (const double component : value.components) output << ' ' << component;
}

bool read_material_graph_value(std::istream& input, MaterialGraphValue& value) {
    if (!read_enum(input, static_cast<unsigned>(MaterialGraphValueType::normal), value.type)) {
        return false;
    }
    for (double& component : value.components) {
        if (!(input >> component)) return false;
    }
    return static_cast<bool>(value.validate());
}

void write_texture_ref(std::ostream& output, const render::TextureRef& value) {
    output << value.asset << ' ' << value.uv_set << ' ' << value.sampler << ' '
           << value.transform.offset.x << ' ' << value.transform.offset.y << ' '
           << value.transform.scale.x << ' ' << value.transform.scale.y << ' '
           << value.transform.rotation << ' '
           << value.transform.pivot.x << ' ' << value.transform.pivot.y;
    for (const render::TextureChannel channel : value.channels.rgba) {
        output << ' ' << static_cast<unsigned>(channel);
    }
    output << ' ' << static_cast<unsigned>(value.interpretation)
           << ' ' << static_cast<unsigned>(value.normal_convention);
}

bool read_texture_ref(std::istream& input, render::TextureRef& value) {
    unsigned channels[4]{};
    unsigned interpretation = 0U;
    unsigned normal_convention = 0U;
    if (!read_unsigned(input, value.asset) || !read_unsigned(input, value.uv_set) ||
        !read_unsigned(input, value.sampler) ||
        !(input >> value.transform.offset.x >> value.transform.offset.y >>
          value.transform.scale.x >> value.transform.scale.y >>
          value.transform.rotation >> value.transform.pivot.x >>
          value.transform.pivot.y)) {
        return false;
    }
    for (unsigned& channel : channels) {
        if (!read_unsigned(input, channel) ||
            channel > static_cast<unsigned>(render::TextureChannel::constant_one)) {
            return false;
        }
    }
    if (!read_unsigned(input, interpretation) ||
        interpretation > static_cast<unsigned>(render::TextureInterpretation::srgb) ||
        !read_unsigned(input, normal_convention) ||
        normal_convention > static_cast<unsigned>(render::NormalConvention::opengl_y_plus)) {
        return false;
    }
    for (std::size_t index = 0U; index < 4U; ++index) {
        value.channels.rgba[index] = static_cast<render::TextureChannel>(channels[index]);
    }
    value.interpretation = static_cast<render::TextureInterpretation>(interpretation);
    value.normal_convention = static_cast<render::NormalConvention>(normal_convention);
    return true;
}

void write_standard_material(std::ostream& output, const render::StandardMaterial& value) {
    output << value.base_color_factor.x << ' ' << value.base_color_factor.y << ' '
           << value.base_color_factor.z << ' ' << value.base_color_factor.w << ' '
           << value.metallic << ' ' << value.roughness << ' ' << value.normal_scale << ' '
           << value.occlusion_strength << ' ' << value.emissive_factor.x << ' '
           << value.emissive_factor.y << ' ' << value.emissive_factor.z << ' '
           << value.emissive_strength << ' ' << value.dielectric_f0 << ' '
           << value.clearcoat << ' ' << value.clearcoat_roughness << ' '
           << static_cast<unsigned>(value.alpha_mode) << ' ' << value.alpha_cutoff << ' ';
    write_texture_ref(output, value.base_color);
    output << ' ';
    write_texture_ref(output, value.metallic_roughness);
    output << ' ';
    write_texture_ref(output, value.normal);
    output << ' ';
    write_texture_ref(output, value.occlusion);
    output << ' ';
    write_texture_ref(output, value.emissive);
}

bool read_standard_material(std::istream& input, render::StandardMaterial& value) {
    unsigned alpha_mode = 0U;
    if (!(input >> value.base_color_factor.x >> value.base_color_factor.y >>
          value.base_color_factor.z >> value.base_color_factor.w >> value.metallic >>
          value.roughness >> value.normal_scale >> value.occlusion_strength >>
          value.emissive_factor.x >> value.emissive_factor.y >> value.emissive_factor.z >>
          value.emissive_strength >> value.dielectric_f0 >> value.clearcoat >>
          value.clearcoat_roughness) ||
        !read_unsigned(input, alpha_mode) ||
        alpha_mode > static_cast<unsigned>(render::AlphaMode::blended) ||
        !(input >> value.alpha_cutoff) ||
        !read_texture_ref(input, value.base_color) ||
        !read_texture_ref(input, value.metallic_roughness) ||
        !read_texture_ref(input, value.normal) ||
        !read_texture_ref(input, value.occlusion) ||
        !read_texture_ref(input, value.emissive)) {
        return false;
    }
    value.alpha_mode = static_cast<render::AlphaMode>(alpha_mode);
    return true;
}

template <typename T>
void write_optional_scalar(std::ostream& output, const std::optional<T>& value) {
    output << (value.has_value() ? 1U : 0U);
    if (value.has_value()) output << ' ' << value.value();
    output << ' ';
}

template <typename T>
bool read_optional_scalar(std::istream& input, std::optional<T>& value) {
    bool present = false;
    if (!read_presence(input, present)) return false;
    if (!present) {
        value.reset();
        return true;
    }
    T decoded{};
    if (!(input >> decoded)) return false;
    value = decoded;
    return true;
}

void write_optional_vec4(std::ostream& output, const std::optional<core::Vec4d>& value) {
    output << (value.has_value() ? 1U : 0U);
    if (value.has_value()) {
        output << ' ' << value->x << ' ' << value->y << ' ' << value->z << ' ' << value->w;
    }
    output << ' ';
}

bool read_optional_vec4(std::istream& input, std::optional<core::Vec4d>& value) {
    bool present = false;
    if (!read_presence(input, present)) return false;
    if (!present) {
        value.reset();
        return true;
    }
    core::Vec4d decoded;
    if (!(input >> decoded.x >> decoded.y >> decoded.z >> decoded.w)) return false;
    value = decoded;
    return true;
}

void write_optional_vec3(std::ostream& output, const std::optional<core::Vec3d>& value) {
    output << (value.has_value() ? 1U : 0U);
    if (value.has_value()) output << ' ' << value->x << ' ' << value->y << ' ' << value->z;
    output << ' ';
}

bool read_optional_vec3(std::istream& input, std::optional<core::Vec3d>& value) {
    bool present = false;
    if (!read_presence(input, present)) return false;
    if (!present) {
        value.reset();
        return true;
    }
    core::Vec3d decoded;
    if (!(input >> decoded.x >> decoded.y >> decoded.z)) return false;
    value = decoded;
    return true;
}

void write_optional_alpha(std::ostream& output, const std::optional<render::AlphaMode>& value) {
    output << (value.has_value() ? 1U : 0U);
    if (value.has_value()) output << ' ' << static_cast<unsigned>(value.value());
    output << ' ';
}

bool read_optional_alpha(std::istream& input, std::optional<render::AlphaMode>& value) {
    bool present = false;
    if (!read_presence(input, present)) return false;
    if (!present) {
        value.reset();
        return true;
    }
    render::AlphaMode decoded;
    if (!read_enum(input, static_cast<unsigned>(render::AlphaMode::blended), decoded)) {
        return false;
    }
    value = decoded;
    return true;
}

void write_optional_texture(
    std::ostream& output,
    const std::optional<render::TextureRef>& value) {
    output << (value.has_value() ? 1U : 0U);
    if (value.has_value()) {
        output << ' ';
        write_texture_ref(output, value.value());
    }
    output << ' ';
}

bool read_optional_texture(
    std::istream& input,
    std::optional<render::TextureRef>& value) {
    bool present = false;
    if (!read_presence(input, present)) return false;
    if (!present) {
        value.reset();
        return true;
    }
    render::TextureRef decoded;
    if (!read_texture_ref(input, decoded)) return false;
    value = decoded;
    return true;
}

void write_overrides(std::ostream& output, const MaterialVariantOverride& value) {
    write_optional_vec4(output, value.base_color_factor);
    write_optional_scalar(output, value.metallic);
    write_optional_scalar(output, value.roughness);
    write_optional_scalar(output, value.normal_scale);
    write_optional_scalar(output, value.occlusion_strength);
    write_optional_vec3(output, value.emissive_factor);
    write_optional_scalar(output, value.emissive_strength);
    write_optional_scalar(output, value.dielectric_f0);
    write_optional_scalar(output, value.clearcoat);
    write_optional_scalar(output, value.clearcoat_roughness);
    write_optional_alpha(output, value.alpha_mode);
    write_optional_scalar(output, value.alpha_cutoff);
    write_optional_texture(output, value.base_color);
    write_optional_texture(output, value.metallic_roughness);
    write_optional_texture(output, value.normal);
    write_optional_texture(output, value.occlusion);
    write_optional_texture(output, value.emissive);
}

bool read_overrides(std::istream& input, MaterialVariantOverride& value) {
    return read_optional_vec4(input, value.base_color_factor) &&
        read_optional_scalar(input, value.metallic) &&
        read_optional_scalar(input, value.roughness) &&
        read_optional_scalar(input, value.normal_scale) &&
        read_optional_scalar(input, value.occlusion_strength) &&
        read_optional_vec3(input, value.emissive_factor) &&
        read_optional_scalar(input, value.emissive_strength) &&
        read_optional_scalar(input, value.dielectric_f0) &&
        read_optional_scalar(input, value.clearcoat) &&
        read_optional_scalar(input, value.clearcoat_roughness) &&
        read_optional_alpha(input, value.alpha_mode) &&
        read_optional_scalar(input, value.alpha_cutoff) &&
        read_optional_texture(input, value.base_color) &&
        read_optional_texture(input, value.metallic_roughness) &&
        read_optional_texture(input, value.normal) &&
        read_optional_texture(input, value.occlusion) &&
        read_optional_texture(input, value.emissive);
}

void apply_overrides(
    render::StandardMaterial& target,
    const MaterialVariantOverride& source) {
    if (source.base_color_factor) target.base_color_factor = *source.base_color_factor;
    if (source.metallic) target.metallic = *source.metallic;
    if (source.roughness) target.roughness = *source.roughness;
    if (source.normal_scale) target.normal_scale = *source.normal_scale;
    if (source.occlusion_strength) target.occlusion_strength = *source.occlusion_strength;
    if (source.emissive_factor) target.emissive_factor = *source.emissive_factor;
    if (source.emissive_strength) target.emissive_strength = *source.emissive_strength;
    if (source.dielectric_f0) target.dielectric_f0 = *source.dielectric_f0;
    if (source.clearcoat) target.clearcoat = *source.clearcoat;
    if (source.clearcoat_roughness) target.clearcoat_roughness = *source.clearcoat_roughness;
    if (source.clearcoat_normal_scale) target.clearcoat_normal_scale = *source.clearcoat_normal_scale;
    if (source.alpha_mode) target.alpha_mode = *source.alpha_mode;
    if (source.alpha_cutoff) target.alpha_cutoff = *source.alpha_cutoff;
    if (source.base_color) target.base_color = *source.base_color;
    if (source.metallic_roughness) target.metallic_roughness = *source.metallic_roughness;
    if (source.normal) target.normal = *source.normal;
    if (source.occlusion) target.occlusion = *source.occlusion;
    if (source.emissive) target.emissive = *source.emissive;
    if (source.ior) target.ior = *source.ior;
    if (source.transmission) target.transmission = *source.transmission;
    if (source.thickness) target.thickness = *source.thickness;
    if (source.attenuation_color) target.attenuation_color = *source.attenuation_color;
    if (source.attenuation_distance) target.attenuation_distance = *source.attenuation_distance;
    if (source.transmission_map) target.transmission_map = *source.transmission_map;
    if (source.thickness_map) target.thickness_map = *source.thickness_map;
    if (source.anisotropy) target.anisotropy = *source.anisotropy;
    if (source.anisotropy_rotation) target.anisotropy_rotation = *source.anisotropy_rotation;
    if (source.anisotropy_map) target.anisotropy_map = *source.anisotropy_map;
    if (source.anisotropy_tangent_uv_set) target.anisotropy_tangent_uv_set = *source.anisotropy_tangent_uv_set;
    if (source.clearcoat_map) target.clearcoat_map = *source.clearcoat_map;
    if (source.clearcoat_roughness_map) target.clearcoat_roughness_map = *source.clearcoat_roughness_map;
    if (source.clearcoat_normal_map) target.clearcoat_normal_map = *source.clearcoat_normal_map;
}

bool clearcoat_authored(const render::StandardMaterial& value) {
    return value.clearcoat_normal_scale != 1.0 || value.clearcoat_map ||
        value.clearcoat_roughness_map || value.clearcoat_normal_map;
}

bool clearcoat_overridden(const MaterialVariantOverride& value) {
    return value.clearcoat_normal_scale || value.clearcoat_map ||
        value.clearcoat_roughness_map || value.clearcoat_normal_map;
}

void write_clearcoat(std::ostream& output, const render::StandardMaterial& value) {
    output << value.clearcoat_normal_scale << ' ';
    write_texture_ref(output, value.clearcoat_map); output << ' ';
    write_texture_ref(output, value.clearcoat_roughness_map); output << ' ';
    write_texture_ref(output, value.clearcoat_normal_map);
}

bool read_clearcoat(std::istream& input, render::StandardMaterial& value) {
    return static_cast<bool>(input >> value.clearcoat_normal_scale) &&
        read_texture_ref(input, value.clearcoat_map) &&
        read_texture_ref(input, value.clearcoat_roughness_map) &&
        read_texture_ref(input, value.clearcoat_normal_map);
}

void write_clearcoat_overrides(std::ostream& output, const MaterialVariantOverride& value) {
    write_optional_scalar(output, value.clearcoat_normal_scale);
    write_optional_texture(output, value.clearcoat_map);
    write_optional_texture(output, value.clearcoat_roughness_map);
    write_optional_texture(output, value.clearcoat_normal_map);
}

bool read_clearcoat_overrides(std::istream& input, MaterialVariantOverride& value) {
    return read_optional_scalar(input, value.clearcoat_normal_scale) &&
        read_optional_texture(input, value.clearcoat_map) &&
        read_optional_texture(input, value.clearcoat_roughness_map) &&
        read_optional_texture(input, value.clearcoat_normal_map);
}

// ---- Material V5: transmission and volume ---------------------------------
// Pre-V5 material and variant records are unchanged; V5 data (transmission,
// volume, anisotropy) travels in two trailing sections listing only users.
bool volume_authored(const render::StandardMaterial& value) {
    return value.ior != 1.5 || value.transmission != 0.0 || value.thickness != 0.0 ||
        value.attenuation_color.x != 1.0 || value.attenuation_color.y != 1.0 ||
        value.attenuation_color.z != 1.0 || value.attenuation_distance != 0.0 ||
        static_cast<bool>(value.transmission_map) || static_cast<bool>(value.thickness_map) ||
        value.anisotropy != 0.0 || value.anisotropy_rotation != 0.0 || static_cast<bool>(value.anisotropy_map);
}

bool volume_overridden(const MaterialVariantOverride& value) {
    return value.ior || value.transmission || value.thickness || value.attenuation_color ||
        value.attenuation_distance || value.transmission_map || value.thickness_map ||
        value.anisotropy || value.anisotropy_rotation || value.anisotropy_map;
}

void write_volume(std::ostream& output, const render::StandardMaterial& value) {
    output << value.ior << ' ' << value.transmission << ' ' << value.thickness << ' '
           << value.attenuation_color.x << ' ' << value.attenuation_color.y << ' '
           << value.attenuation_color.z << ' ' << value.attenuation_distance << ' '
           << value.anisotropy << ' ' << value.anisotropy_rotation << ' ';
    write_texture_ref(output, value.transmission_map);
    output << ' ';
    write_texture_ref(output, value.thickness_map);
    output << ' ';
    write_texture_ref(output, value.anisotropy_map);
}

bool read_volume(std::istream& input, render::StandardMaterial& value) {
    return static_cast<bool>(input >> value.ior >> value.transmission >> value.thickness >>
               value.attenuation_color.x >> value.attenuation_color.y >> value.attenuation_color.z >>
               value.attenuation_distance >> value.anisotropy >> value.anisotropy_rotation) &&
        read_texture_ref(input, value.transmission_map) && read_texture_ref(input, value.thickness_map) &&
        read_texture_ref(input, value.anisotropy_map);
}

void write_volume_overrides(std::ostream& output, const MaterialVariantOverride& value) {
    write_optional_scalar(output, value.ior);
    write_optional_scalar(output, value.transmission);
    write_optional_scalar(output, value.thickness);
    write_optional_vec3(output, value.attenuation_color);
    write_optional_scalar(output, value.attenuation_distance);
    write_optional_scalar(output, value.anisotropy);
    write_optional_scalar(output, value.anisotropy_rotation);
    write_optional_texture(output, value.transmission_map);
    write_optional_texture(output, value.thickness_map);
    write_optional_texture(output, value.anisotropy_map);
}

bool read_volume_overrides(std::istream& input, MaterialVariantOverride& value) {
    return read_optional_scalar(input, value.ior) && read_optional_scalar(input, value.transmission) &&
        read_optional_scalar(input, value.thickness) && read_optional_vec3(input, value.attenuation_color) &&
        read_optional_scalar(input, value.attenuation_distance) &&
        read_optional_scalar(input, value.anisotropy) && read_optional_scalar(input, value.anisotropy_rotation) &&
        read_optional_texture(input, value.transmission_map) && read_optional_texture(input, value.thickness_map) &&
        read_optional_texture(input, value.anisotropy_map);
}

template <typename Callback>
core::Result<void> for_each_texture_binding(
    const render::StandardMaterial& material,
    Callback&& callback) {
    for (const render::TextureRef* binding : {
             &material.base_color,
             &material.metallic_roughness,
             &material.normal,
             &material.occlusion,
             &material.emissive,
             &material.transmission_map,
             &material.thickness_map,
             &material.anisotropy_map, &material.clearcoat_map,
             &material.clearcoat_roughness_map, &material.clearcoat_normal_map}) {
        if (!binding->asset) continue;
        if (auto result = callback(*binding); !result) return result;
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<std::vector<assets::Sha256Digest>> TextureSourceRecord::lineage_digests() const {
    using Result = core::Result<std::vector<assets::Sha256Digest>>;
    std::vector<assets::Sha256Digest> digests;
    std::vector<std::string_view> keys;
    if (provenance.starts_with("cartographer.bake_adoption.v1;"))
        keys = {"artifact=", "receipt=", "reason="};
    else if (provenance.starts_with("cartographer.bake_adoption.v2;"))
        keys = {"artifact=", "input_artifact=", "receipt=", "reason="};
    else if (provenance.starts_with("cartographer.pbr_pack.v1;"))
        keys = {"roughness.R=", "metallic.R="};
    else if (provenance.starts_with("cartographer.fur_coat.v1;")) {
        keys = {"inputs=", "reason="};
        if (provenance.find(";skin=") != std::string::npos) keys.push_back("skin=");
        if (provenance.find(";skin_source=") != std::string::npos) keys.push_back("skin_source=");
        if (provenance.find(";receipt=") != std::string::npos) keys.push_back("receipt=");
        if (provenance.find(";coverage=") != std::string::npos) keys.push_back("coverage=");
        if (provenance.find(";normal_source=") != std::string::npos) keys.push_back("normal_source=");
        if (provenance.find(";normal_base=") != std::string::npos) keys.push_back("normal_base=");
        if (provenance.find(";mr_base=") != std::string::npos) keys.push_back("mr_base=");
        if (provenance.find(";mr_source=") != std::string::npos) keys.push_back("mr_source=");
    }
    for (const auto key : keys) {
        const auto marker = ";" + std::string(key);
        const auto start = provenance.find(marker);
        if (start == std::string::npos)
            return Result::failure(invalid("generated texture lineage is incomplete"));
        const auto value_start = start + marker.size();
        const auto end = provenance.find(';', value_start);
        const auto digest = assets::Sha256Digest::from_hex(std::string_view(provenance).substr(
            value_start, end == std::string::npos ? end : end - value_start));
        if (!digest || digest.value().is_zero())
            return Result::failure(invalid("generated texture lineage digest is invalid"));
        digests.push_back(digest.value());
    }
    return Result::success(std::move(digests));
}

core::Result<void> TextureSourceRecord::validate() const {
    const bool dimensions_known = width != 0U || height != 0U;
    if (id == 0U || !safe_text(name, kMaxNameBytes) ||
        !safe_relative_locator(relative_locator) || content_digest.is_zero() ||
        !valid_texture_format(format) || !safe_text(provenance, kMaxProvenanceBytes) ||
        revision.exhausted() ||
        (dimensions_known && (width == 0U || height == 0U ||
            width > kMaxTextureDimension || height > kMaxTextureDimension))) {
        return core::Result<void>::failure(invalid(
            "texture source identity, locator, digest, format, dimensions, or provenance is invalid"));
    }
    const auto lineage = lineage_digests();
    if (!lineage) return core::Result<void>::failure(lineage.error());
    return core::Result<void>::success();
}

core::Result<void> SamplerIntent::validate() const {
    if (id == 0U || !safe_text(name, kMaxNameBytes) ||
        !valid_address_mode(address_u) || !valid_address_mode(address_v) ||
        !valid_address_mode(address_w) || !valid_filter(minification) ||
        !valid_filter(magnification) || (!valid_filter(mip) && mip != SamplerFilter::none) || revision.exhausted()) {
        return core::Result<void>::failure(invalid(
            "sampler identity, name, addressing, or filtering is invalid"));
    }
    return core::Result<void>::success();
}

bool MaterialVariantOverride::empty() const noexcept {
    return !base_color_factor && !metallic && !roughness && !normal_scale &&
        !occlusion_strength && !emissive_factor && !emissive_strength &&
        !dielectric_f0 && !clearcoat && !clearcoat_roughness && !alpha_mode &&
        !alpha_cutoff && !base_color && !metallic_roughness && !normal &&
        !occlusion && !emissive && !ior && !transmission && !thickness &&
        !attenuation_color && !attenuation_distance && !transmission_map && !thickness_map &&
        !anisotropy && !anisotropy_rotation && !anisotropy_map && !anisotropy_tangent_uv_set &&
        !clearcoat_normal_scale && !clearcoat_map && !clearcoat_roughness_map && !clearcoat_normal_map;
}

core::Result<void> MaterialVariantOverride::validate() const {
    if (empty()) {
        return core::Result<void>::failure(invalid(
            "material variant must contain at least one explicit override"));
    }
    render::StandardMaterial candidate;
    apply_overrides(candidate, *this);
    return candidate.validate();
}

core::Result<void> MaterialVariant::validate() const {
    if (id == 0U || base_material == 0U || !safe_text(name, kMaxNameBytes) ||
        permitted_mesh_assets.size() > MaterialCatalog::kMaxVariantMeshScope ||
        revision.exhausted()) {
        return core::Result<void>::failure(invalid(
            "material variant identity, name, base, or scope is invalid"));
    }
    if (!std::is_sorted(permitted_mesh_assets.begin(), permitted_mesh_assets.end()) ||
        std::adjacent_find(permitted_mesh_assets.begin(), permitted_mesh_assets.end()) !=
            permitted_mesh_assets.end() ||
        std::any_of(permitted_mesh_assets.begin(), permitted_mesh_assets.end(),
            [](std::uint64_t value) { return value == 0U; })) {
        return core::Result<void>::failure(validation(
            "material variant mesh scope must be non-zero, sorted, and unique"));
    }
    return overrides.validate();
}

core::Result<void> MaterialRegionAssignment::validate() const {
    if (key.mesh_asset == 0U || key.region_id == 0U || material == 0U ||
        (variant.has_value() && variant.value() == 0U)) {
        return core::Result<void>::failure(invalid(
            "material-region assignment identities must be non-zero"));
    }
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::insert_texture(TextureSourceRecord texture) {
    if (auto result = texture.validate(); !result) return result;
    const auto identity = texture.id;
    return insert_unique(textures_, identity, std::move(texture), "texture source");
}
core::Result<void> MaterialCatalog::replace_texture(TextureSourceRecord texture) {
    if (auto result = texture.validate(); !result) return result;
    const auto found = textures_.find(texture.id);
    if (found == textures_.end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "cannot replace a missing texture source"));
    }
    if (texture.revision <= found->second.revision) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "replacement texture revision must advance its source revision"));
    }
    found->second = std::move(texture);
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::insert_sampler(SamplerIntent sampler) {
    if (auto result = sampler.validate(); !result) return result;
    const auto identity = sampler.id;
    return insert_unique(samplers_, identity, std::move(sampler), "sampler intent");
}

core::Result<void> MaterialCatalog::insert_material(render::MaterialAsset material) {
    if (auto result = material.validate(); !result) return result;
    if (!safe_text(material.name, kMaxNameBytes) || material.revision.exhausted()) {
        return core::Result<void>::failure(invalid(
            "material display name or revision is invalid"));
    }
    const auto identity = material.id;
    return insert_unique(materials_, identity, std::move(material), "material source");
}

core::Result<void> MaterialCatalog::replace_material(render::MaterialAsset material) {
    if (auto result = material.validate(); !result) return result;
    if (!safe_text(material.name, kMaxNameBytes) || material.revision.exhausted()) {
        return core::Result<void>::failure(invalid(
            "material display name or revision is invalid"));
    }
    const auto found = materials_.find(material.id);
    if (found == materials_.end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "cannot replace a missing material source"));
    }
    if (material.revision <= found->second.revision) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "replacement material revision must advance its source revision"));
    }
    found->second = std::move(material);
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::insert_variant(MaterialVariant variant) {
    if (auto result = variant.validate(); !result) return result;
    const auto identity = variant.id;
    return insert_unique(variants_, identity, std::move(variant), "material variant");
}

core::Result<void> MaterialCatalog::insert_assignment(MaterialRegionAssignment assignment) {
    if (auto result = assignment.validate(); !result) return result;
    const auto identity = assignment.key;
    return insert_unique(assignments_, identity, std::move(assignment),
        "material-region assignment");
}

core::Result<void> MaterialCatalog::replace_assignment(
    MaterialRegionAssignment assignment) {
    if (auto result = assignment.validate(); !result) return result;
    const auto found = assignments_.find(assignment.key);
    if (found == assignments_.end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "cannot replace a missing material-region assignment"));
    }
    found->second = std::move(assignment);
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::erase_assignment(MaterialRegionKey key) {
    if (key.mesh_asset == 0U || key.region_id == 0U) {
        return core::Result<void>::failure(invalid(
            "material-region assignment identity must be non-zero"));
    }
    if (assignments_.erase(key) == 0U) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "cannot erase a missing material-region assignment"));
    }
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::insert_material_graph(MaterialGraph graph) {
    if (auto result = graph.validate(); !result) return result;
    auto identity = graph.identity;
    return insert_unique(material_graphs_, std::move(identity), std::move(graph),
        "material graph");
}

core::Result<void> MaterialCatalog::replace_material_graph(MaterialGraph graph) {
    if (auto result = graph.validate(); !result) return result;
    const auto found = material_graphs_.find(graph.identity);
    if (found == material_graphs_.end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found, "cannot replace a missing material graph"));
    }
    found->second = std::move(graph);
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::bind_material_graph(
    render::MaterialId material,
    std::string graph_identity) {
    if (material == 0U || !safe_text(graph_identity, MaterialGraph::kMaxIdentityBytes)) {
        return core::Result<void>::failure(invalid(
            "material graph binding requires a material and a safe graph identity"));
    }
    if (!materials_.contains(material)) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "material graph binding references a missing material"));
    }
    if (!material_graphs_.contains(graph_identity)) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "material graph binding references a missing graph source"));
    }
    const auto& graph = material_graphs_.at(graph_identity);
    const auto graph_digest = graph.canonical_digest();
    if (!graph_digest) {
        return core::Result<void>::failure(graph_digest.error().with_context(
            "material graph binding source digest"));
    }
    const auto found = material_graph_bindings_.find(material);
    if (found != material_graph_bindings_.end() &&
        found->second.graph_identity == graph_identity &&
        found->second.source_revision == graph.revision &&
        found->second.source_digest == graph_digest.value()) {
        return core::Result<void>::failure(invalid(
            "material is already bound to this graph source"));
    }
    MaterialGraphEvaluationInputs retained_inputs;
    if (found != material_graph_bindings_.end() &&
        found->second.graph_identity == graph_identity) {
        retained_inputs = found->second.inputs;
    }
    material_graph_bindings_.insert_or_assign(material, MaterialGraphBinding{
        std::move(graph_identity), graph.revision, graph_digest.value(),
        std::move(retained_inputs)});
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::set_material_graph_inputs(
    render::MaterialId material,
    std::string_view graph_identity,
    core::Revision graph_revision,
    const assets::Sha256Digest& graph_digest,
    MaterialGraphEvaluationInputs inputs) {
    const auto binding = material_graph_bindings_.find(material);
    if (material == 0U || binding == material_graph_bindings_.end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "material has no graph binding to receive persistent inputs"));
    }
    const auto graph = material_graphs_.find(std::string(graph_identity));
    if (graph == material_graphs_.end()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "persistent graph inputs reference a missing graph source"));
    }
    const auto actual_digest = graph->second.canonical_digest();
    if (!actual_digest || graph->second.revision != graph_revision ||
        actual_digest.value() != graph_digest ||
        binding->second.graph_identity != graph_identity ||
        binding->second.source_revision != graph_revision ||
        binding->second.source_digest != graph_digest) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data,
            "persistent graph inputs do not match the current pinned graph source"));
    }
    if (auto valid = validate_material_graph_input_subset(graph->second, inputs); !valid) {
        return core::Result<void>::failure(
            valid.error().with_context("persistent material graph inputs"));
    }
    if (binding->second.inputs == inputs) {
        return core::Result<void>::failure(invalid(
            "persistent material graph inputs are unchanged"));
    }

    std::size_t input_count = inputs.parameters.size() + inputs.surface_inputs.size();
    if (input_count > kMaxMaterialGraphBindingInputValues) {
        return core::Result<void>::failure(validation(
            "material graph binding inputs exceed their aggregate catalog bound"));
    }
    for (const auto& [other_material, other_binding] : material_graph_bindings_) {
        if (other_material == material) continue;
        const std::size_t other_count = other_binding.inputs.parameters.size() +
            other_binding.inputs.surface_inputs.size();
        if (other_count > kMaxMaterialGraphBindingInputValues - input_count) {
            return core::Result<void>::failure(validation(
                "material graph binding inputs exceed their aggregate catalog bound"));
        }
        input_count += other_count;
    }
    if (input_count > kMaxMaterialGraphBindingInputValues) {
        return core::Result<void>::failure(validation(
            "material graph binding inputs exceed their aggregate catalog bound"));
    }
    binding->second.inputs = std::move(inputs);
    return core::Result<void>::success();
}

core::Result<void> MaterialCatalog::unbind_material_graph(render::MaterialId material) {
    if (material == 0U) {
        return core::Result<void>::failure(invalid(
            "material graph unbinding requires a non-zero material identity"));
    }
    if (material_graph_bindings_.erase(material) == 0U) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::not_found,
            "material has no graph source binding to remove"));
    }
    return core::Result<void>::success();
}

bool MaterialCatalog::empty() const noexcept {
    return textures_.empty() && samplers_.empty() && materials_.empty() &&
        variants_.empty() && assignments_.empty() && material_graphs_.empty() &&
        material_graph_bindings_.empty();
}

core::Result<render::StandardMaterial> MaterialCatalog::resolve_material(
    render::MaterialId material,
    std::optional<MaterialVariantId> variant) const {
    const auto material_it = materials_.find(material);
    if (material_it == materials_.end()) {
        return core::Result<render::StandardMaterial>::failure(
            validation("material reference does not resolve in the source catalog"));
    }
    render::StandardMaterial resolved = material_it->second.definition;
    if (variant.has_value()) {
        const auto variant_it = variants_.find(variant.value());
        if (variant_it == variants_.end() || variant_it->second.base_material != material) {
            return core::Result<render::StandardMaterial>::failure(
                validation("material variant does not resolve to the requested base material"));
        }
        apply_overrides(resolved, variant_it->second.overrides);
    }
    if (auto result = resolved.validate(); !result) {
        return core::Result<render::StandardMaterial>::failure(
            result.error().with_context("resolved material variant"));
    }
    return core::Result<render::StandardMaterial>::success(std::move(resolved));
}

core::Result<void> MaterialCatalog::validate() const {
    if (textures_.size() > kMaxRecordsPerKind || samplers_.size() > kMaxRecordsPerKind ||
        materials_.size() > kMaxRecordsPerKind || variants_.size() > kMaxRecordsPerKind ||
        assignments_.size() > kMaxRecordsPerKind ||
        material_graphs_.size() > kMaxRecordsPerKind ||
        material_graph_bindings_.size() > kMaxRecordsPerKind) {
        return core::Result<void>::failure(validation(
            "material catalog exceeds a bounded collection size"));
    }
    for (const auto& [identity, texture] : textures_) {
        if (identity != texture.id) {
            return core::Result<void>::failure(validation(
                "texture source map identity does not match its record"));
        }
        if (auto result = texture.validate(); !result) return result;
    }
    for (const auto& [identity, sampler] : samplers_) {
        if (identity != sampler.id) {
            return core::Result<void>::failure(validation(
                "sampler map identity does not match its record"));
        }
        if (auto result = sampler.validate(); !result) return result;
    }
    const auto validate_bindings = [this](const render::StandardMaterial& material) {
        return for_each_texture_binding(material, [this](const render::TextureRef& binding) {
            if (!textures_.contains(binding.asset)) {
                return core::Result<void>::failure(validation(
                    "material texture binding references a missing texture source"));
            }
            if (binding.sampler != 0U && !samplers_.contains(binding.sampler)) {
                return core::Result<void>::failure(validation(
                    "material texture binding references a missing sampler intent"));
            }
            return core::Result<void>::success();
        });
    };
    for (const auto& [identity, material] : materials_) {
        if (identity != material.id) {
            return core::Result<void>::failure(validation(
                "material map identity does not match its record"));
        }
        if (auto result = material.validate(); !result) return result;
        if (!safe_text(material.name, kMaxNameBytes) || material.revision.exhausted()) {
            return core::Result<void>::failure(validation(
                "material source name or revision is invalid"));
        }
        if (auto result = validate_bindings(material.definition); !result) return result;
    }
    for (const auto& [identity, variant] : variants_) {
        if (identity != variant.id) {
            return core::Result<void>::failure(validation(
                "material variant map identity does not match its record"));
        }
        if (auto result = variant.validate(); !result) return result;
        const auto resolved = resolve_material(variant.base_material, variant.id);
        if (!resolved) return core::Result<void>::failure(resolved.error());
        if (auto result = validate_bindings(resolved.value()); !result) return result;
    }
    for (const auto& [identity, assignment] : assignments_) {
        if (identity != assignment.key) {
            return core::Result<void>::failure(validation(
                "material-region assignment map identity does not match its record"));
        }
        if (auto result = assignment.validate(); !result) return result;
        if (!materials_.contains(assignment.material)) {
            return core::Result<void>::failure(validation(
                "material-region assignment references a missing material"));
        }
        if (assignment.variant.has_value()) {
            const auto variant = variants_.find(assignment.variant.value());
            if (variant == variants_.end() ||
                variant->second.base_material != assignment.material) {
                return core::Result<void>::failure(validation(
                    "material-region assignment variant does not match its base material"));
            }
            if (!variant->second.permitted_mesh_assets.empty() &&
                !std::binary_search(
                    variant->second.permitted_mesh_assets.begin(),
                    variant->second.permitted_mesh_assets.end(),
                    assignment.key.mesh_asset)) {
                return core::Result<void>::failure(validation(
                    "material-region assignment uses a variant outside its permitted mesh scope"));
            }
        }
    }
    for (const auto& [identity, graph] : material_graphs_) {
        if (identity != graph.identity) {
            return core::Result<void>::failure(validation(
                "material graph map identity does not match its record"));
        }
        if (auto result = graph.validate(); !result) return result;
        for (const auto& node : graph.nodes) {
            if (node.kind == MaterialGraphNodeKind::texture_sample &&
                !textures_.contains(node.texture_asset)) {
                return core::Result<void>::failure(validation(
                    "material graph texture sample references a missing texture source"));
            }
        }
    }
    std::size_t material_graph_binding_input_count = 0U;
    for (const auto& [material, binding] : material_graph_bindings_) {
        if (!materials_.contains(material) ||
            !material_graphs_.contains(binding.graph_identity) ||
            !safe_text(binding.graph_identity, MaterialGraph::kMaxIdentityBytes) ||
            binding.source_revision.exhausted() || binding.source_digest.is_zero()) {
            return core::Result<void>::failure(validation(
                "material graph binding identity, revision, digest, or source is invalid"));
        }
        if (auto result = binding.inputs.validate(); !result) return result;
        const std::size_t input_count = binding.inputs.parameters.size() +
            binding.inputs.surface_inputs.size();
        if (input_count > kMaxMaterialGraphBindingInputValues -
                material_graph_binding_input_count) {
            return core::Result<void>::failure(validation(
                "material graph binding inputs exceed their aggregate catalog bound"));
        }
        material_graph_binding_input_count += input_count;
    }
    return core::Result<void>::success();
}

std::uint32_t MaterialCatalog::serialized_schema_version() const noexcept {
    if (std::any_of(materials_.begin(), materials_.end(), [](const auto& entry) {
            return entry.second.definition.anisotropy_tangent_uv_set != 0U;
        }) || std::any_of(variants_.begin(), variants_.end(), [](const auto& entry) {
            return entry.second.overrides.anisotropy_tangent_uv_set.has_value();
        })) return kSchemaVersion;
    const bool disabled_mip = std::any_of(samplers_.begin(), samplers_.end(),
        [](const auto& entry) { return entry.second.mip == SamplerFilter::none; });
    if (disabled_mip) return 8U;
    const bool coat_material = std::any_of(materials_.begin(), materials_.end(),
        [](const auto& entry) { return clearcoat_authored(entry.second.definition); });
    const bool coat_variant = std::any_of(variants_.begin(), variants_.end(),
        [](const auto& entry) { return clearcoat_overridden(entry.second.overrides); });
    return coat_material || coat_variant ? 8U : 5U;
}

std::string MaterialCatalog::serialize() const {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::setprecision(std::numeric_limits<double>::max_digits10);
    const auto coat_materials = std::count_if(materials_.begin(), materials_.end(),
        [](const auto& entry) { return clearcoat_authored(entry.second.definition); });
    const auto coat_variants = std::count_if(variants_.begin(), variants_.end(),
        [](const auto& entry) { return clearcoat_overridden(entry.second.overrides); });
    const auto version = serialized_schema_version();
    // Preserve legacy encodings when the newer fields are unused.
    output << kMagic << ' ' << version << '\n';
    output << "TEXTURES " << textures_.size() << '\n';
    for (const auto& [identity, texture] : textures_) {
        static_cast<void>(identity);
        output << "TEXTURE " << texture.id << ' ' << texture.revision.value() << ' '
               << static_cast<unsigned>(texture.format) << ' ' << texture.width << ' '
               << texture.height << ' ' << texture.content_digest.hex() << ' '
               << std::quoted(texture.name) << ' ' << std::quoted(texture.relative_locator)
               << ' ' << std::quoted(texture.provenance) << '\n';
    }
    output << "SAMPLERS " << samplers_.size() << '\n';
    for (const auto& [identity, sampler] : samplers_) {
        static_cast<void>(identity);
        output << "SAMPLER " << sampler.id << ' ' << sampler.revision.value() << ' '
               << static_cast<unsigned>(sampler.address_u) << ' '
               << static_cast<unsigned>(sampler.address_v) << ' '
               << static_cast<unsigned>(sampler.address_w) << ' '
               << static_cast<unsigned>(sampler.minification) << ' '
               << static_cast<unsigned>(sampler.magnification) << ' '
               << static_cast<unsigned>(sampler.mip) << ' '
               << std::quoted(sampler.name) << '\n';
    }
    output << "MATERIALS " << materials_.size() << '\n';
    for (const auto& [identity, material] : materials_) {
        static_cast<void>(identity);
        output << "MATERIAL " << material.id << ' ' << material.revision.value() << ' '
               << std::quoted(material.name) << ' ';
        write_standard_material(output, material.definition);
        output << '\n';
    }
    output << "VARIANTS " << variants_.size() << '\n';
    for (const auto& [identity, variant] : variants_) {
        static_cast<void>(identity);
        output << "VARIANT " << variant.id << ' ' << variant.revision.value() << ' '
               << variant.base_material << ' ' << std::quoted(variant.name) << ' '
               << variant.permitted_mesh_assets.size();
        for (const std::uint64_t mesh : variant.permitted_mesh_assets) {
            output << ' ' << mesh;
        }
        output << '\n' << "OVERRIDES ";
        write_overrides(output, variant.overrides);
        output << '\n';
    }
    output << "ASSIGNMENTS " << assignments_.size() << '\n';
    for (const auto& [identity, assignment] : assignments_) {
        static_cast<void>(identity);
        output << "ASSIGNMENT " << assignment.key.mesh_asset << ' '
               << assignment.key.region_id << ' ' << assignment.material << ' '
               << assignment.variant.value_or(0U) << '\n';
    }
    output << "MATERIAL_GRAPHS " << material_graphs_.size() << '\n';
    for (const auto& [identity, graph] : material_graphs_) {
        static_cast<void>(identity);
        const auto encoded = graph.serialize();
        output << "MATERIAL_GRAPH " << std::quoted(encoded ? encoded.value() : std::string{})
               << '\n';
    }
    output << "MATERIAL_GRAPH_BINDINGS " << material_graph_bindings_.size() << '\n';
    for (const auto& [material, binding] : material_graph_bindings_) {
        output << "MATERIAL_GRAPH_BINDING " << material << ' '
               << binding.source_revision.value() << ' '
               << binding.source_digest.hex() << ' '
               << std::quoted(binding.graph_identity) << '\n';
        output << "MATERIAL_GRAPH_PARAMETERS " << binding.inputs.parameters.size() << '\n';
        for (const auto& [name, value] : binding.inputs.parameters) {
            output << "MATERIAL_GRAPH_PARAMETER " << std::quoted(name) << ' ';
            write_material_graph_value(output, value);
            output << '\n';
        }
        output << "MATERIAL_GRAPH_SURFACES " << binding.inputs.surface_inputs.size() << '\n';
        for (const auto& [surface, value] : binding.inputs.surface_inputs) {
            output << "MATERIAL_GRAPH_SURFACE " << static_cast<unsigned>(surface) << ' ';
            write_material_graph_value(output, value);
            output << '\n';
        }
    }
    const auto volume_materials = std::count_if(materials_.begin(), materials_.end(),
        [](const auto& entry) { return volume_authored(entry.second.definition); });
    output << "MATERIAL_EXTENSIONS " << volume_materials << '\n';
    for (const auto& [id, material] : materials_) {
        if (!volume_authored(material.definition)) continue;
        output << "MATERIAL_EXTENSION " << id << ' ';
        write_volume(output, material.definition);
        output << '\n';
    }
    const auto volume_variants = std::count_if(variants_.begin(), variants_.end(),
        [](const auto& entry) { return volume_overridden(entry.second.overrides); });
    output << "VARIANT_EXTENSIONS " << volume_variants << '\n';
    for (const auto& [id, variant] : variants_) {
        if (!volume_overridden(variant.overrides)) continue;
        output << "VARIANT_EXTENSION " << id << ' ';
        write_volume_overrides(output, variant.overrides);
        output << '\n';
    }
    if (version >= 8U) {
        output << "MATERIAL_CLEARCOATS " << coat_materials << '\n';
        for (const auto& [id, material] : materials_) {
            if (!clearcoat_authored(material.definition)) continue;
            output << "MATERIAL_CLEARCOAT " << id << ' ';
            write_clearcoat(output, material.definition);
            output << '\n';
        }
        output << "VARIANT_CLEARCOATS " << coat_variants << '\n';
        for (const auto& [id, variant] : variants_) {
            if (!clearcoat_overridden(variant.overrides)) continue;
            output << "VARIANT_CLEARCOAT " << id << ' ';
            write_clearcoat_overrides(output, variant.overrides);
            output << '\n';
        }
    }
    if (version >= 9U) {
        const auto material_count = std::count_if(materials_.begin(), materials_.end(), [](const auto& entry) {
            return entry.second.definition.anisotropy_tangent_uv_set != 0U;
        });
        const auto variant_count = std::count_if(variants_.begin(), variants_.end(), [](const auto& entry) {
            return entry.second.overrides.anisotropy_tangent_uv_set.has_value();
        });
        output << "MATERIAL_ANISOTROPY_FRAMES " << material_count << '\n';
        for (const auto& [id, material] : materials_) {
            if (const auto uv = material.definition.anisotropy_tangent_uv_set)
                output << "MATERIAL_ANISOTROPY_FRAME " << id << ' ' << uv << '\n';
        }
        output << "VARIANT_ANISOTROPY_FRAMES " << variant_count << '\n';
        for (const auto& [id, variant] : variants_) {
            if (const auto uv = variant.overrides.anisotropy_tangent_uv_set)
                output << "VARIANT_ANISOTROPY_FRAME " << id << ' ' << *uv << '\n';
        }
    }
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> MaterialCatalog::canonical_digest() const {
    if (auto result = validate(); !result) {
        return core::Result<assets::Sha256Digest>::failure(result.error());
    }
    const std::string encoded = serialize();
    return core::Result<assets::Sha256Digest>::success(assets::sha256(
        std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(encoded.data()), encoded.size()}));
}

core::Result<MaterialCatalog> MaterialCatalog::deserialize(std::string_view text) {
    if (text.size() > kMaxSerializedBytes) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog exceeds its serialized size limit"));
    }
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    std::uint32_t version = 0U;
    if (!require_token(input, kMagic) || !read_unsigned(input, version)) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog header is invalid"));
    }
    if (version < 1U || version > kSchemaVersion) {
        return core::Result<MaterialCatalog>::failure(core::Diagnostic(
            core::ErrorCode::version_mismatch,
            "material catalog schema version is unsupported"));
    }

    MaterialCatalog catalog;
    std::size_t count = 0U;
    if (!require_token(input, "TEXTURES") || !read_count(input, kMaxRecordsPerKind, count)) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog texture count is invalid"));
    }
    for (std::size_t index = 0U; index < count; ++index) {
        TextureSourceRecord texture;
        unsigned format = 0U;
        std::uint64_t revision = 0U;
        std::string digest;
        if (!require_token(input, "TEXTURE") || !read_unsigned(input, texture.id) ||
            !read_unsigned(input, revision) || !read_unsigned(input, format) ||
            format > static_cast<unsigned>(assets::TextureSourceFormat::pfm) ||
            !read_unsigned(input, texture.width) || !read_unsigned(input, texture.height) ||
            !(input >> digest >> std::quoted(texture.name) >>
              std::quoted(texture.relative_locator) >> std::quoted(texture.provenance))) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material catalog texture record is invalid"));
        }
        const auto parsed_digest = assets::Sha256Digest::from_hex(digest);
        if (!parsed_digest) {
            return core::Result<MaterialCatalog>::failure(
                parsed_digest.error().with_context("material catalog texture digest"));
        }
        texture.content_digest = parsed_digest.value();
        texture.format = static_cast<assets::TextureSourceFormat>(format);
        texture.revision = core::Revision{revision};
        if (auto result = catalog.insert_texture(std::move(texture)); !result) {
            return core::Result<MaterialCatalog>::failure(result.error());
        }
    }

    if (!require_token(input, "SAMPLERS") || !read_count(input, kMaxRecordsPerKind, count)) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog sampler count is invalid"));
    }
    for (std::size_t index = 0U; index < count; ++index) {
        SamplerIntent sampler;
        std::uint64_t revision = 0U;
        if (!require_token(input, "SAMPLER") || !read_unsigned(input, sampler.id) ||
            !read_unsigned(input, revision) ||
            !read_enum(input, static_cast<unsigned>(SamplerAddressMode::clamp_to_edge),
                sampler.address_u) ||
            !read_enum(input, static_cast<unsigned>(SamplerAddressMode::clamp_to_edge),
                sampler.address_v) ||
            !read_enum(input, static_cast<unsigned>(SamplerAddressMode::clamp_to_edge),
                sampler.address_w) ||
            !read_enum(input, static_cast<unsigned>(SamplerFilter::linear),
                sampler.minification) ||
            !read_enum(input, static_cast<unsigned>(SamplerFilter::linear),
                sampler.magnification) ||
            !read_enum(input, static_cast<unsigned>(version >= 6U ? SamplerFilter::none : SamplerFilter::linear), sampler.mip) ||
            !(input >> std::quoted(sampler.name))) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material catalog sampler record is invalid"));
        }
        sampler.revision = core::Revision{revision};
        if (auto result = catalog.insert_sampler(std::move(sampler)); !result) {
            return core::Result<MaterialCatalog>::failure(result.error());
        }
    }

    if (!require_token(input, "MATERIALS") || !read_count(input, kMaxRecordsPerKind, count)) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog material count is invalid"));
    }
    for (std::size_t index = 0U; index < count; ++index) {
        render::MaterialAsset material;
        std::uint64_t revision = 0U;
        if (!require_token(input, "MATERIAL") || !read_unsigned(input, material.id) ||
            !read_unsigned(input, revision) || !(input >> std::quoted(material.name)) ||
            !read_standard_material(input, material.definition)) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material catalog material record is invalid"));
        }
        material.revision = core::Revision{revision};
        if (auto result = catalog.insert_material(std::move(material)); !result) {
            return core::Result<MaterialCatalog>::failure(result.error());
        }
    }

    if (!require_token(input, "VARIANTS") || !read_count(input, kMaxRecordsPerKind, count)) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog variant count is invalid"));
    }
    for (std::size_t index = 0U; index < count; ++index) {
        MaterialVariant variant;
        std::uint64_t revision = 0U;
        std::size_t mesh_count = 0U;
        if (!require_token(input, "VARIANT") || !read_unsigned(input, variant.id) ||
            !read_unsigned(input, revision) || !read_unsigned(input, variant.base_material) ||
            !(input >> std::quoted(variant.name)) ||
            !read_count(input, kMaxVariantMeshScope, mesh_count)) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material catalog variant record is invalid"));
        }
        variant.revision = core::Revision{revision};
        variant.permitted_mesh_assets.reserve(mesh_count);
        for (std::size_t mesh_index = 0U; mesh_index < mesh_count; ++mesh_index) {
            std::uint64_t mesh = 0U;
            if (!read_unsigned(input, mesh)) {
                return core::Result<MaterialCatalog>::failure(parse_error(
                    "material variant mesh scope is invalid"));
            }
            variant.permitted_mesh_assets.push_back(mesh);
        }
        if (!require_token(input, "OVERRIDES") || !read_overrides(input, variant.overrides)) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material variant override payload is invalid"));
        }
        if (version >= 5U && variant.overrides.empty()) {
            // V5+ optical overrides arrive in the trailing extension section.
            // Stage a potentially incomplete variant locally and validate the
            // whole catalog after all sections have been read.
            const auto identity = variant.id;
            if (auto result = insert_unique(catalog.variants_, identity, std::move(variant),
                                            "material variant"); !result)
                return core::Result<MaterialCatalog>::failure(result.error());
        } else if (auto result = catalog.insert_variant(std::move(variant)); !result) {
            return core::Result<MaterialCatalog>::failure(result.error());
        }
    }

    if (!require_token(input, "ASSIGNMENTS") || !read_count(input, kMaxRecordsPerKind, count)) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog assignment count is invalid"));
    }
    for (std::size_t index = 0U; index < count; ++index) {
        MaterialRegionAssignment assignment;
        MaterialVariantId variant = 0U;
        if (!require_token(input, "ASSIGNMENT") ||
            !read_unsigned(input, assignment.key.mesh_asset) ||
            !read_unsigned(input, assignment.key.region_id) ||
            !read_unsigned(input, assignment.material) || !read_unsigned(input, variant)) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material catalog assignment record is invalid"));
        }
        if (variant != 0U) assignment.variant = variant;
        if (auto result = catalog.insert_assignment(std::move(assignment)); !result) {
            return core::Result<MaterialCatalog>::failure(result.error());
        }
    }
    if (version >= 2U) {
        if (!require_token(input, "MATERIAL_GRAPHS") ||
            !read_count(input, kMaxRecordsPerKind, count)) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material catalog graph count is invalid"));
        }
        for (std::size_t index = 0U; index < count; ++index) {
            std::string encoded;
            if (!require_token(input, "MATERIAL_GRAPH") ||
                !(input >> std::quoted(encoded))) {
                return core::Result<MaterialCatalog>::failure(parse_error(
                    "material catalog graph record is invalid"));
            }
            auto graph = MaterialGraph::deserialize(encoded);
            if (!graph) return core::Result<MaterialCatalog>::failure(graph.error());
            if (auto result = catalog.insert_material_graph(std::move(graph).value()); !result) {
                return core::Result<MaterialCatalog>::failure(result.error());
            }
        }
    }
    if (version >= 3U) {
        if (!require_token(input, "MATERIAL_GRAPH_BINDINGS") ||
            !read_count(input, kMaxRecordsPerKind, count)) {
            return core::Result<MaterialCatalog>::failure(parse_error(
                "material graph binding count is invalid"));
        }
        for (std::size_t index = 0U; index < count; ++index) {
            render::MaterialId material = 0U;
            std::uint64_t graph_revision = 0U;
            std::string graph_digest_text;
            std::string graph_identity;
            if (!require_token(input, "MATERIAL_GRAPH_BINDING") ||
                !read_unsigned(input, material) || !read_unsigned(input, graph_revision) ||
                !(input >> graph_digest_text >> std::quoted(graph_identity))) {
                return core::Result<MaterialCatalog>::failure(parse_error(
                    "material graph binding record is invalid"));
            }
            const auto graph_digest = assets::Sha256Digest::from_hex(graph_digest_text);
            if (!graph_digest) {
                return core::Result<MaterialCatalog>::failure(
                    graph_digest.error().with_context("material graph binding digest"));
            }
            if (auto result = catalog.bind_material_graph(
                    material, std::move(graph_identity)); !result) {
                return core::Result<MaterialCatalog>::failure(result.error());
            }
            auto& binding = catalog.material_graph_bindings_.at(material);
            binding.source_revision = core::Revision{graph_revision};
            binding.source_digest = graph_digest.value();
            if (version >= 4U) {
                MaterialGraphEvaluationInputs graph_inputs;
                std::size_t parameter_count = 0U;
                if (!require_token(input, "MATERIAL_GRAPH_PARAMETERS") ||
                    !read_count(input, MaterialGraph::kMaxNodes, parameter_count)) {
                    return core::Result<MaterialCatalog>::failure(parse_error(
                        "material graph parameter binding count is invalid"));
                }
                for (std::size_t parameter_index = 0U;
                     parameter_index < parameter_count; ++parameter_index) {
                    std::string name;
                    MaterialGraphValue value;
                    if (!require_token(input, "MATERIAL_GRAPH_PARAMETER") ||
                        !(input >> std::quoted(name)) ||
                        !read_material_graph_value(input, value) ||
                        !graph_inputs.parameters.emplace(std::move(name), value).second) {
                        return core::Result<MaterialCatalog>::failure(parse_error(
                            "material graph parameter binding is malformed or duplicated"));
                    }
                }
                std::size_t surface_count = 0U;
                if (!require_token(input, "MATERIAL_GRAPH_SURFACES") ||
                    !read_count(input,
                        static_cast<std::size_t>(MaterialSurfaceInput::authored_mask),
                        surface_count)) {
                    return core::Result<MaterialCatalog>::failure(parse_error(
                        "material graph surface binding count is invalid"));
                }
                for (std::size_t surface_index = 0U;
                     surface_index < surface_count; ++surface_index) {
                    MaterialSurfaceInput surface = MaterialSurfaceInput::unknown;
                    MaterialGraphValue value;
                    if (!require_token(input, "MATERIAL_GRAPH_SURFACE") ||
                        !read_enum(input,
                            static_cast<unsigned>(MaterialSurfaceInput::authored_mask),
                            surface) ||
                        !read_material_graph_value(input, value) ||
                        !graph_inputs.surface_inputs.emplace(surface, value).second) {
                        return core::Result<MaterialCatalog>::failure(parse_error(
                            "material graph surface binding is malformed or duplicated"));
                    }
                }
                if (auto valid = graph_inputs.validate(); !valid) {
                    return core::Result<MaterialCatalog>::failure(
                        valid.error().with_context("material graph input binding"));
                }
                binding.inputs = std::move(graph_inputs);
            }
        }
    }
    if (version >= 5U) {
        if (!require_token(input, "MATERIAL_EXTENSIONS") || !read_count(input, kMaxRecordsPerKind, count)) {
            return core::Result<MaterialCatalog>::failure(parse_error("material volume count is invalid"));
        }
        std::set<render::MaterialId> material_extensions;
        for (std::size_t index = 0U; index < count; ++index) {
            render::MaterialId id = 0U;
            if (!require_token(input, "MATERIAL_EXTENSION") || !read_unsigned(input, id) ||
                !catalog.materials_.contains(id) || !material_extensions.insert(id).second) {
                return core::Result<MaterialCatalog>::failure(parse_error("material volume record is invalid"));
            }
            auto& definition = catalog.materials_.at(id).definition;
            if (!read_volume(input, definition) || !volume_authored(definition)) {
                return core::Result<MaterialCatalog>::failure(parse_error("material volume payload is invalid"));
            }
            if (auto valid = definition.validate(); !valid) return core::Result<MaterialCatalog>::failure(valid.error());
        }
        if (!require_token(input, "VARIANT_EXTENSIONS") || !read_count(input, kMaxRecordsPerKind, count)) {
            return core::Result<MaterialCatalog>::failure(parse_error("material variant volume count is invalid"));
        }
        std::set<MaterialVariantId> variant_extensions;
        for (std::size_t index = 0U; index < count; ++index) {
            MaterialVariantId id = 0U;
            if (!require_token(input, "VARIANT_EXTENSION") || !read_unsigned(input, id) ||
                !catalog.variants_.contains(id) || !variant_extensions.insert(id).second) {
                return core::Result<MaterialCatalog>::failure(parse_error("material variant volume record is invalid"));
            }
            auto& overrides = catalog.variants_.at(id).overrides;
            if (!read_volume_overrides(input, overrides) || !volume_overridden(overrides)) {
                return core::Result<MaterialCatalog>::failure(parse_error("material variant volume payload is invalid"));
            }
            if (auto valid = overrides.validate(); !valid) return core::Result<MaterialCatalog>::failure(valid.error());
        }
    }
    std::string coating_section;
    if (version >= 6U) {
        const auto section_position = input.tellg();
        if (!(input >> coating_section))
            return core::Result<MaterialCatalog>::failure(parse_error("material catalog coating section is missing"));
        input.seekg(section_position);
        if ((version >= 7U && coating_section == "END") ||
            (version >= 8U && coating_section != "MATERIAL_CLEARCOATS"))
            return core::Result<MaterialCatalog>::failure(parse_error("material catalog coating section is invalid"));
    }
    if (version == 7U && coating_section == "CLEARCOAT_MATERIALS") {
        if (!require_token(input, "CLEARCOAT_MATERIALS") || !read_count(input, kMaxRecordsPerKind, count))
            return core::Result<MaterialCatalog>::failure(parse_error("clearcoat material count is invalid"));
        std::set<render::MaterialId> seen_materials;
        for (std::size_t index = 0U; index < count; ++index) {
            render::MaterialId id = 0U;
            if (!require_token(input, "CLEARCOAT_MATERIAL") || !read_unsigned(input, id) ||
                !catalog.materials_.contains(id) || !seen_materials.insert(id).second)
                return core::Result<MaterialCatalog>::failure(parse_error("clearcoat material record is invalid"));
            auto& material = catalog.materials_.at(id).definition;
            if (!read_texture_ref(input, material.clearcoat_map) ||
                !read_texture_ref(input, material.clearcoat_roughness_map) ||
                (!material.clearcoat_map && !material.clearcoat_roughness_map))
                return core::Result<MaterialCatalog>::failure(parse_error("clearcoat material payload is invalid"));
        }
        if (!require_token(input, "CLEARCOAT_VARIANTS") || !read_count(input, kMaxRecordsPerKind, count))
            return core::Result<MaterialCatalog>::failure(parse_error("clearcoat variant count is invalid"));
        std::set<MaterialVariantId> seen_variants;
        for (std::size_t index = 0U; index < count; ++index) {
            MaterialVariantId id = 0U;
            if (!require_token(input, "CLEARCOAT_VARIANT") || !read_unsigned(input, id) ||
                !catalog.variants_.contains(id) || !seen_variants.insert(id).second)
                return core::Result<MaterialCatalog>::failure(parse_error("clearcoat variant record is invalid"));
            auto& overrides = catalog.variants_.at(id).overrides;
            if (!read_optional_texture(input, overrides.clearcoat_map) ||
                !read_optional_texture(input, overrides.clearcoat_roughness_map) ||
                (!overrides.clearcoat_map && !overrides.clearcoat_roughness_map))
                return core::Result<MaterialCatalog>::failure(parse_error("clearcoat variant payload is invalid"));
        }
    }
    else if (version >= 6U && coating_section == "MATERIAL_CLEARCOATS") {
        std::set<render::MaterialId> seen_materials;
        if (!require_token(input, "MATERIAL_CLEARCOATS") || !read_count(input, kMaxRecordsPerKind, count))
            return core::Result<MaterialCatalog>::failure(parse_error("material clearcoat count is invalid"));
        for (std::size_t index = 0; index < count; ++index) {
            render::MaterialId id = 0U;
            if (!require_token(input, "MATERIAL_CLEARCOAT") || !read_unsigned(input, id) ||
                !catalog.materials_.contains(id) || !seen_materials.insert(id).second)
                return core::Result<MaterialCatalog>::failure(parse_error("material clearcoat record is invalid or duplicated"));
            auto& definition = catalog.materials_.at(id).definition;
            if (!read_clearcoat(input, definition) || !clearcoat_authored(definition))
                return core::Result<MaterialCatalog>::failure(parse_error("material clearcoat payload is invalid"));
        }
        std::set<MaterialVariantId> seen_variants;
        if (!require_token(input, "VARIANT_CLEARCOATS") || !read_count(input, kMaxRecordsPerKind, count))
            return core::Result<MaterialCatalog>::failure(parse_error("variant clearcoat count is invalid"));
        for (std::size_t index = 0; index < count; ++index) {
            MaterialVariantId id = 0U;
            if (!require_token(input, "VARIANT_CLEARCOAT") || !read_unsigned(input, id) ||
                !catalog.variants_.contains(id) || !seen_variants.insert(id).second)
                return core::Result<MaterialCatalog>::failure(parse_error("variant clearcoat record is invalid or duplicated"));
            auto& overrides = catalog.variants_.at(id).overrides;
            if (!read_clearcoat_overrides(input, overrides) || !clearcoat_overridden(overrides))
                return core::Result<MaterialCatalog>::failure(parse_error("variant clearcoat payload is invalid"));
        }
    }
    if (version >= 9U) {
        std::set<render::MaterialId> seen_materials;
        if (!require_token(input, "MATERIAL_ANISOTROPY_FRAMES") || !read_count(input, kMaxRecordsPerKind, count))
            return core::Result<MaterialCatalog>::failure(parse_error("material anisotropy frame count is invalid"));
        for (std::size_t index = 0; index < count; ++index) {
            render::MaterialId id = 0U;
            render::UvSetId uv = 0U;
            if (!require_token(input, "MATERIAL_ANISOTROPY_FRAME") || !read_unsigned(input, id) ||
                !read_unsigned(input, uv) || uv == 0U || !catalog.materials_.contains(id) ||
                !seen_materials.insert(id).second)
                return core::Result<MaterialCatalog>::failure(parse_error("material anisotropy frame record is invalid"));
            catalog.materials_.at(id).definition.anisotropy_tangent_uv_set = uv;
        }
        std::set<MaterialVariantId> seen_variants;
        if (!require_token(input, "VARIANT_ANISOTROPY_FRAMES") || !read_count(input, kMaxRecordsPerKind, count) ||
            (seen_materials.empty() && count == 0U))
            return core::Result<MaterialCatalog>::failure(parse_error("variant anisotropy frame count is invalid"));
        for (std::size_t index = 0; index < count; ++index) {
            MaterialVariantId id = 0U;
            render::UvSetId uv = 0U;
            if (!require_token(input, "VARIANT_ANISOTROPY_FRAME") || !read_unsigned(input, id) ||
                !read_unsigned(input, uv) || !catalog.variants_.contains(id) || !seen_variants.insert(id).second)
                return core::Result<MaterialCatalog>::failure(parse_error("variant anisotropy frame record is invalid"));
            catalog.variants_.at(id).overrides.anisotropy_tangent_uv_set = uv;
        }
    }
    if (!require_token(input, "END")) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog is missing its terminal record"));
    }
    std::string trailing;
    if (input >> trailing) {
        return core::Result<MaterialCatalog>::failure(parse_error(
            "material catalog contains trailing data"));
    }
    if (auto result = catalog.validate(); !result) {
        return core::Result<MaterialCatalog>::failure(result.error());
    }
    return core::Result<MaterialCatalog>::success(std::move(catalog));
}

} // namespace carto::project
