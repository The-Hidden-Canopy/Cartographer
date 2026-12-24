#include <carto/procedural/surface_asset.hpp>

#include <bit>
#include <string_view>
#include <utility>
#include <vector>

namespace carto::procedural {
namespace {

constexpr std::string_view kSurfaceDigestDomain = "carto.procedural.surface.v1";

void put_u64(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void put_double(std::vector<std::uint8_t>& bytes, double value) {
    put_u64(bytes, std::bit_cast<std::uint64_t>(value == 0.0 ? 0.0 : value));
}

void put_image(std::vector<std::uint8_t>& bytes, const SurfaceMapImage& image) {
    put_u64(bytes, image.width);
    put_u64(bytes, image.height);
    put_u64(bytes, image.rgba.size());
    bytes.insert(bytes.end(), image.rgba.begin(), image.rgba.end());
}

const GeneratorDescriptor* find_descriptor(
    const std::vector<GeneratorDescriptor>& descriptors,
    const AssetRecipe& recipe) {
    for (const auto& descriptor : descriptors) {
        if (descriptor.id == recipe.generator && descriptor.version == recipe.version) {
            return &descriptor;
        }
    }
    return nullptr;
}

} // namespace

assets::Sha256Digest generated_surface_digest(
    const assets::Sha256Digest& recipe_digest,
    const GeneratedSurfaceMaps& maps) {
    std::vector<std::uint8_t> bytes(kSurfaceDigestDomain.begin(), kSurfaceDigestDomain.end());
    bytes.insert(bytes.end(), recipe_digest.bytes.begin(), recipe_digest.bytes.end());
    put_image(bytes, maps.base_color);
    put_image(bytes, maps.normal);
    put_image(bytes, maps.occlusion_roughness_metallic);
    bytes.push_back(static_cast<std::uint8_t>(maps.normal_convention));
    put_double(bytes, maps.roughness);
    put_double(bytes, maps.metallic);
    put_double(bytes, maps.tile_length);
    put_double(bytes, maps.transmission);
    put_double(bytes, maps.ior);
    put_double(bytes, maps.clearcoat);
    // Appended only when used, so digests of plain tiling maps never change.
    if (maps.anisotropy != 0.0 || maps.anisotropy_rotation != 0.0 ||
        maps.coverage != SurfaceCoverage::opaque || !maps.wraps_u || !maps.wraps_v) {
        put_double(bytes, maps.anisotropy);
        put_double(bytes, maps.anisotropy_rotation);
        bytes.push_back(static_cast<std::uint8_t>(maps.coverage));
        bytes.push_back(maps.wraps_u ? 1U : 0U);
        bytes.push_back(maps.wraps_v ? 1U : 0U);
    }
    return assets::sha256(bytes);
}

core::Result<GeneratedSurface> generate_surface(
    ProceduralSurfaceProvider& provider,
    const AssetRecipe& recipe,
    const SurfaceMapLimits& limits) {
    using R = core::Result<GeneratedSurface>;
    if (auto result = recipe.validate(); !result) return R::failure(result.error());
    const auto descriptors = provider.descriptors();
    const auto* descriptor = find_descriptor(descriptors, recipe);
    if (descriptor == nullptr) {
        return R::failure(core::Diagnostic(core::ErrorCode::not_found,
                                           "provider has no surface generator for this recipe")
                              .with_context(recipe.generator + " v" +
                                            std::to_string(recipe.version)));
    }
    auto canonical = canonical_recipe(*descriptor, recipe);
    if (!canonical) return R::failure(canonical.error());
    auto resolved = resolve_recipe(*descriptor, canonical.value());
    if (!resolved) return R::failure(resolved.error());
    auto recipe_digest = canonical.value().digest();
    if (!recipe_digest) return R::failure(recipe_digest.error());

    auto generated = provider.generate(*descriptor, resolved.value());
    if (!generated) {
        return R::failure(core::Diagnostic(core::ErrorCode::validation_failed,
                                           "generator failed: " + generated.error().message)
                              .with_context(std::string(provider.provider_id())));
    }
    auto measurement = measure_surface_maps(generated.value(), limits);
    if (!measurement) {
        return R::failure(measurement.error().with_context(std::string(provider.provider_id())));
    }

    GeneratedSurface surface;
    surface.maps = std::move(generated.value());
    surface.receipt.provider_id = std::string(provider.provider_id());
    surface.receipt.generator = descriptor->id;
    surface.receipt.version = descriptor->version;
    surface.receipt.recipe_digest = recipe_digest.value();
    surface.receipt.output_digest =
        generated_surface_digest(recipe_digest.value(), surface.maps);
    surface.receipt.measurement = measurement.value();
    return R::success(std::move(surface));
}

core::Result<void> validate_generated_surface(
    const GeneratedSurface& surface,
    const AssetRecipe& canonical) {
    auto digest = canonical.digest();
    if (!digest) return core::Result<void>::failure(digest.error());
    if (surface.receipt.generator != canonical.generator ||
        surface.receipt.version != canonical.version ||
        surface.receipt.recipe_digest != digest.value()) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::stale_data, "generated surface was made from another recipe"));
    }
    if (surface.receipt.output_digest != generated_surface_digest(digest.value(), surface.maps)) {
        return core::Result<void>::failure(core::Diagnostic(
            core::ErrorCode::validation_failed,
            "generated surface maps do not match their receipt"));
    }
    return core::Result<void>::success();
}

core::Result<assets::DecodedRgba8Texture> surface_map_texture(
    const SurfaceMapImage& image,
    const assets::TextureSourceLimits& limits) {
    using R = core::Result<assets::DecodedRgba8Texture>;
    if (image.width == 0U || image.height == 0U || image.width > 0xFFFFU ||
        image.height > 0xFFFFU ||
        image.rgba.size() != std::size_t{image.width} * image.height * 4U) {
        return R::failure(core::Diagnostic(core::ErrorCode::invalid_argument,
                                           "surface map image has an invalid extent"));
    }
    std::vector<std::uint8_t> tga(18U, 0U);
    tga[2] = 2U;  // uncompressed true colour
    tga[12] = static_cast<std::uint8_t>(image.width & 0xFFU);
    tga[13] = static_cast<std::uint8_t>(image.width >> 8U);
    tga[14] = static_cast<std::uint8_t>(image.height & 0xFFU);
    tga[15] = static_cast<std::uint8_t>(image.height >> 8U);
    tga[16] = 32U;
    tga[17] = 0x28U;  // 8 alpha bits, top-left origin
    tga.reserve(tga.size() + image.rgba.size());
    for (std::size_t i = 0; i < image.rgba.size(); i += 4U) {
        tga.push_back(image.rgba[i + 2U]);
        tga.push_back(image.rgba[i + 1U]);
        tga.push_back(image.rgba[i]);
        tga.push_back(image.rgba[i + 3U]);
    }
    return assets::decode_tga_rgba8(tga, limits);
}

} // namespace carto::procedural
