#pragma once

#include <carto/assets/texture_source.hpp>
#include <carto/procedural/recipe.hpp>
#include <carto/procedural/surface.hpp>

#include <string>

namespace carto::procedural {

struct GeneratedSurfaceReceipt {
    std::string provider_id;
    std::string generator;
    std::uint32_t version = 1U;
    // Digest of the canonical recipe (every parameter set explicitly).
    assets::Sha256Digest recipe_digest;
    // Digest of the three maps and their material factors, bound to the
    // recipe digest.
    assets::Sha256Digest output_digest;
    SurfaceMapMeasurement measurement;
};

struct GeneratedSurface {
    GeneratedSurfaceMaps maps;
    GeneratedSurfaceReceipt receipt;
};

// Digest of generated surface maps, bound to their recipe.
[[nodiscard]] assets::Sha256Digest generated_surface_digest(
    const assets::Sha256Digest& recipe_digest,
    const GeneratedSurfaceMaps& maps);

// Checked generation. Finds the provider's descriptor for the recipe,
// validates and resolves the recipe, runs the provider, checks and measures
// the maps, and returns them with a receipt. Fails closed at every step.
[[nodiscard]] core::Result<GeneratedSurface> generate_surface(
    ProceduralSurfaceProvider& provider,
    const AssetRecipe& recipe,
    const SurfaceMapLimits& limits = {});

// Admits a receipt only when its digests match the canonical recipe and the
// maps it claims to describe.
[[nodiscard]] core::Result<void> validate_generated_surface(
    const GeneratedSurface& surface,
    const AssetRecipe& canonical);

// Hands one map to the texture pipeline as a digest-bound decoded texture
// (an uncompressed top-left TGA source), ready for generate_rgba8_mips with
// the map's semantic: base_color (sRGB), normal, or metallic_roughness.
[[nodiscard]] core::Result<assets::DecodedRgba8Texture> surface_map_texture(
    const SurfaceMapImage& image,
    const assets::TextureSourceLimits& limits = {});

} // namespace carto::procedural
