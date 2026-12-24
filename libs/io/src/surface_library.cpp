#include <carto/io/surface_library.hpp>

#include <carto/io/texture_png.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <string>

namespace carto::io {

core::Result<std::vector<std::uint8_t>> encode_surface_glb(
    const procedural::GeneratedSurfaceMaps& maps, std::string_view name, double repeats) {
    using Output = core::Result<std::vector<std::uint8_t>>;
    if (!std::isfinite(repeats) || repeats < 0.01 || repeats > 1000.0)
        return Output::failure({core::ErrorCode::invalid_argument, "surface repeats must be from 0.01 to 1000"});
    if (name.empty() || name.size() > 128U || !std::ranges::all_of(name, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == ' ' || c == '_' || c == '.' || c == '-';
        }))
        return Output::failure({core::ErrorCode::invalid_argument, "surface material name is invalid"});
    if (const auto measured = procedural::measure_surface_maps(maps); !measured)
        return Output::failure(measured.error());

    auto normal = maps.normal.rgba;
    if (maps.normal_convention == procedural::NormalConvention::directx)
        for (std::size_t i = 1U; i < normal.size(); i += 4U) normal[i] = static_cast<std::uint8_t>(255U - normal[i]);
    const auto width = maps.base_color.width, height = maps.base_color.height;
    const std::array<core::Result<std::vector<std::uint8_t>>, 3U> images{
        encode_rgba8_png(width, height, maps.base_color.rgba),
        encode_rgba8_png(width, height, maps.occlusion_roughness_metallic.rgba),
        encode_rgba8_png(width, height, normal)};
    std::vector<std::uint8_t> binary;
    std::ostringstream views;
    views.imbue(std::locale::classic());
    for (std::size_t i = 0U; i < images.size(); ++i) {
        if (!images[i]) return Output::failure(images[i].error());
        views << (i ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << binary.size()
              << ",\"byteLength\":" << images[i].value().size() << '}';
        binary.insert(binary.end(), images[i].value().begin(), images[i].value().end());
        binary.resize((binary.size() + 3U) & ~std::size_t{3U});
    }

    std::ostringstream text;
    text.imbue(std::locale::classic());
    text.precision(std::numeric_limits<double>::max_digits10);
    const bool repeated = repeats != 1.0 && (maps.wraps_u || maps.wraps_v);
    const auto texture = [&](int index) {
        text << "{\"index\":" << index;
        if (repeated)
            text << ",\"extensions\":{\"KHR_texture_transform\":{\"scale\":[" << (maps.wraps_u ? repeats : 1.0) << ','
                 << (maps.wraps_v ? repeats : 1.0) << "]}}";
        text << '}';
    };
    std::ostringstream extensions;
    extensions.imbue(std::locale::classic());
    extensions.precision(std::numeric_limits<double>::max_digits10);
    std::string used = repeated ? "\"KHR_texture_transform\"" : "";
    const auto extension = [&](const char* id) -> std::ostringstream& {
        if (extensions.tellp() > 0) extensions << ',';
        used += (used.empty() ? "\"" : ",\"") + std::string(id) + '"';
        extensions << '"' << id << "\":";
        return extensions;
    };
    if (maps.anisotropy > 0.0)
        extension("KHR_materials_anisotropy") << "{\"anisotropyStrength\":" << maps.anisotropy
            << ",\"anisotropyRotation\":" << maps.anisotropy_rotation << '}';
    if (maps.clearcoat > 0.0)
        extension("KHR_materials_clearcoat") << "{\"clearcoatFactor\":" << maps.clearcoat
            << ",\"clearcoatRoughnessFactor\":0.08}";
    if (maps.transmission > 0.0)
        extension("KHR_materials_transmission") << "{\"transmissionFactor\":" << maps.transmission << '}';
    if (maps.ior != 1.5) extension("KHR_materials_ior") << "{\"ior\":" << maps.ior << '}';

    text << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Cartographer generated surface\"},"
            "\"extras\":{\"cartographer\":{\"profile\":\"cartographer-gltf\",\"profile_version\":1}},";
    if (!used.empty()) text << "\"extensionsUsed\":[" << used << "],";
    text << "\"buffers\":[{\"byteLength\":" << binary.size() << "}],\"bufferViews\":[" << views.str() << "],"
            "\"images\":[{\"bufferView\":0,\"mimeType\":\"image/png\"},{\"bufferView\":1,\"mimeType\":\"image/png\"},"
            "{\"bufferView\":2,\"mimeType\":\"image/png\"}],"
            "\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":" << (maps.wraps_u ? 10497 : 33071)
         << ",\"wrapT\":" << (maps.wraps_v ? 10497 : 33071) << "}],"
            "\"textures\":[{\"sampler\":0,\"source\":0},{\"sampler\":0,\"source\":1},{\"sampler\":0,\"source\":2}],"
            "\"materials\":[{\"name\":\"" << name << "\",\"doubleSided\":true,";
    if (maps.coverage == procedural::SurfaceCoverage::cutout) text << "\"alphaMode\":\"MASK\",\"alphaCutoff\":0.5,";
    if (maps.coverage == procedural::SurfaceCoverage::blended) text << "\"alphaMode\":\"BLEND\",";
    text << "\"pbrMetallicRoughness\":{\"metallicFactor\":" << maps.metallic << ",\"roughnessFactor\":" << maps.roughness
         << ",\"baseColorTexture\":";
    texture(0);
    text << ",\"metallicRoughnessTexture\":";
    texture(1);
    text << "},\"occlusionTexture\":";
    texture(1);
    text << ",\"normalTexture\":";
    texture(2);
    if (extensions.tellp() > 0) text << ",\"extensions\":{" << extensions.str() << '}';
    text << "}]}";
    std::string json = text.str();
    json.resize((json.size() + 3U) & ~std::size_t{3U}, ' ');

    std::vector<std::uint8_t> glb;
    glb.reserve(28U + json.size() + binary.size());
    const auto word = [&](std::size_t value) {
        for (unsigned shift = 0U; shift < 32U; shift += 8U) glb.push_back(static_cast<std::uint8_t>(value >> shift));
    };
    word(0x46546C67U); word(2U); word(28U + json.size() + binary.size());
    word(json.size()); word(0x4E4F534AU);
    glb.insert(glb.end(), json.begin(), json.end());
    word(binary.size()); word(0x004E4942U);
    glb.insert(glb.end(), binary.begin(), binary.end());
    return Output::success(std::move(glb));
}

} // namespace carto::io
