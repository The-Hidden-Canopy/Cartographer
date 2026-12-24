#include <carto/procedural/surface_asset.hpp>

#include <carto/assets/texture.hpp>
#include <carto/assets/texture_mip.hpp>
#include <carto/core/diagnostic.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <string>
#include <utility>

namespace {

using namespace carto;
using namespace carto::procedural;
using core::ErrorCode;

template <typename Condition>
void require(const Condition& condition, const char* message) {
    if (!static_cast<bool>(condition)) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

template <typename Result>
void require_code(const Result& result, ErrorCode code, const char* message) {
    if (result) {
        std::cerr << "FAIL (unexpected success): " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
    if (result.error().code != code) {
        std::cerr << "FAIL (" << core::error_code_name(result.error().code) << ": "
                  << result.error().message << "): " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

enum class Fault {
    none,
    seam,
    non_unit_normal,
    inward_normal,
    transparent,
    mismatched_extent,
    short_pixels,
    bad_roughness,
    bad_ior,
    odd_extent,
    provider_error,
};

std::uint8_t byte(double unit) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(unit, 0.0, 1.0) * 255.0));
}

// A tiling ripple: integer frequencies wrap exactly across the image.
GeneratedSurfaceMaps ripple(std::uint32_t size, double relief, double frequency, Fault fault) {
    GeneratedSurfaceMaps maps;
    const std::uint32_t height = fault == Fault::odd_extent ? size + 1U : size;
    for (auto* image : {&maps.base_color, &maps.normal, &maps.occlusion_roughness_metallic}) {
        image->width = size;
        image->height = height;
        image->rgba.reserve(std::size_t{size} * height * 4U);
    }
    const double tau = 2.0 * std::numbers::pi;
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const double u = static_cast<double>(x) / size;
            const double v = static_cast<double>(y) / size;
            double h = 0.5 + 0.25 * std::sin(tau * frequency * u) * std::cos(tau * frequency * v);
            if (fault == Fault::seam) h += 0.4 * u;  // a ramp breaks the wrap
            const double dx = relief * 0.25 * tau * frequency * std::cos(tau * frequency * u) *
                              std::cos(tau * frequency * v) / size;
            const double dy = -relief * 0.25 * tau * frequency * std::sin(tau * frequency * u) *
                              std::sin(tau * frequency * v) / size;
            const double n = std::sqrt(dx * dx + dy * dy + 1.0);
            double nz = 1.0 / n;
            double scale = 1.0;
            if (fault == Fault::non_unit_normal) scale = 0.6;
            if (fault == Fault::inward_normal) nz = -nz;
            const std::uint8_t alpha = fault == Fault::transparent && x == 1U && y == 2U ? 200U : 255U;
            maps.base_color.rgba.insert(maps.base_color.rgba.end(),
                                        {byte(0.3 + 0.4 * h), byte(0.25 + 0.3 * h), byte(0.2 + 0.2 * h), alpha});
            maps.normal.rgba.insert(maps.normal.rgba.end(),
                                    {byte(0.5 - 0.5 * scale * dx / n), byte(0.5 + 0.5 * scale * dy / n),
                                     byte(0.5 + 0.5 * scale * nz), 255U});
            maps.occlusion_roughness_metallic.rgba.insert(maps.occlusion_roughness_metallic.rgba.end(),
                                                          {255U, byte(0.9 + 0.1 * h), 255U, 255U});
        }
    }
    maps.roughness = 0.7;
    maps.metallic = 0.0;
    maps.tile_length = 0.25;
    if (fault == Fault::mismatched_extent) {
        maps.normal.width = size / 2U;
        maps.normal.rgba.resize(maps.normal.rgba.size() / 2U);
    }
    if (fault == Fault::short_pixels) maps.occlusion_roughness_metallic.rgba.pop_back();
    if (fault == Fault::bad_roughness) maps.roughness = 1.5;
    if (fault == Fault::bad_ior) maps.ior = 0.5;
    return maps;
}

class RippleProvider final : public ProceduralSurfaceProvider {
public:
    explicit RippleProvider(Fault fault = Fault::none) : fault_(fault) {}

    [[nodiscard]] std::string_view provider_id() const noexcept override { return "test.surfaces"; }

    [[nodiscard]] std::vector<GeneratorDescriptor> descriptors() const override {
        GeneratorDescriptor descriptor;
        descriptor.id = "test.ripple";
        descriptor.version = 1U;
        descriptor.family = "surface";
        ParameterDeclaration relief;
        relief.name = "relief";
        relief.kind = ParameterKind::real;
        relief.minimum = 0.0;
        relief.maximum = 8.0;
        relief.default_number = 1.0;
        ParameterDeclaration frequency = relief;
        frequency.name = "frequency";
        frequency.kind = ParameterKind::integer;
        frequency.minimum = 1.0;
        frequency.maximum = 16.0;
        frequency.default_number = 3.0;
        ParameterDeclaration size;
        size.name = "size";
        size.kind = ParameterKind::choice;
        size.choices = {"16", "32", "64"};
        size.default_choice = "32";
        descriptor.parameters = {relief, frequency, size};
        return {descriptor};
    }

    [[nodiscard]] core::Result<GeneratedSurfaceMaps> generate(
        const GeneratorDescriptor&, const ResolvedParameters& parameters) override {
        if (fault_ == Fault::provider_error) {
            return core::Result<GeneratedSurfaceMaps>::failure(
                core::Diagnostic(ErrorCode::invalid_argument, "ripple refused"));
        }
        const auto size = static_cast<std::uint32_t>(std::stoul(std::string(parameters.choice("size"))));
        return core::Result<GeneratedSurfaceMaps>::success(
            ripple(size, parameters.number("relief"), parameters.number("frequency"), fault_));
    }

private:
    Fault fault_;
};

AssetRecipe recipe() {
    AssetRecipe r;
    r.generator = "test.ripple";
    r.version = 1U;
    return r;
}

void test_measure() {
    const auto maps = ripple(32U, 1.0, 3.0, Fault::none);
    auto measured = measure_surface_maps(maps);
    require(measured, "a tiling ripple is admitted");
    require(measured.value().width == 32U && measured.value().height == 32U, "extent is measured");
    require(measured.value().max_normal_length_error < 0.02, "8-bit normals are near unit length");
    require(measured.value().min_normal_z > 0.9, "gentle relief keeps normals facing out");
    require(std::abs(measured.value().mean_roughness - 0.7 * 0.95) < 0.02, "mean roughness folds the factor in");
    require(measured.value().mean_metallic == 0.0, "metallic factor zero gives zero mean metallic");
    require(measured.value().worst_seam_step <= 1.5 * measured.value().interior_step_at_worst_seam + 1.0,
            "the reported seam is within the limit");

    // Flat maps tile trivially.
    auto flat = measure_surface_maps(ripple(4U, 0.0, 1.0, Fault::none));
    require(flat, "the smallest extent is admitted");

    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::seam)), ErrorCode::validation_failed,
                 "a map that steps at its wrap is refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::non_unit_normal)),
                 ErrorCode::validation_failed, "short normals are refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::inward_normal)),
                 ErrorCode::validation_failed, "inward normals are refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::transparent)),
                 ErrorCode::validation_failed, "transparent pixels are refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::mismatched_extent)),
                 ErrorCode::validation_failed, "mismatched extents are refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::short_pixels)),
                 ErrorCode::validation_failed, "short pixel arrays are refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::bad_roughness)),
                 ErrorCode::validation_failed, "roughness above one is refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::bad_ior)),
                 ErrorCode::validation_failed, "an index of refraction below one is refused");
    require_code(measure_surface_maps(ripple(32U, 1.0, 3.0, Fault::odd_extent)),
                 ErrorCode::validation_failed, "a non-power-of-two extent is refused");
    require_code(measure_surface_maps(ripple(2U, 0.0, 1.0, Fault::none)), ErrorCode::validation_failed,
                 "an extent below the limit is refused");
    SurfaceMapLimits small;
    small.max_extent = 16U;
    require_code(measure_surface_maps(maps, small), ErrorCode::validation_failed,
                 "an extent above the limit is refused");
    SurfaceMapLimits invalid;
    invalid.max_seam_ratio = 0.5;
    require_code(measure_surface_maps(maps, invalid), ErrorCode::validation_failed,
                 "invalid limits are refused");
}

void test_cards() {
    auto card = ripple(32U, 1.0, 3.0, Fault::seam);
    card.wraps_u = false;
    require(measure_surface_maps(card), "a card may step at an edge it does not wrap");
    card.wraps_u = true;
    card.wraps_v = false;
    require_code(measure_surface_maps(card), ErrorCode::validation_failed, "the other edge is still checked");

    auto cutout = ripple(32U, 1.0, 3.0, Fault::transparent);
    cutout.coverage = SurfaceCoverage::cutout;
    require(measure_surface_maps(cutout), "declared coverage admits transparent base colour");
    cutout.normal.rgba[3] = 0U;
    require_code(measure_surface_maps(cutout), ErrorCode::validation_failed, "only base colour carries coverage");

    const auto plain = ripple(32U, 1.0, 3.0, Fault::none);
    const assets::Sha256Digest recipe_digest{};
    const auto digest = generated_surface_digest(recipe_digest, plain);
    auto changed = plain;
    changed.anisotropy = 0.5;
    require(measure_surface_maps(changed), "a stretched highlight is admitted");
    require(generated_surface_digest(recipe_digest, changed) != digest, "anisotropy is part of the digest");
    changed.anisotropy = 1.5;
    require_code(measure_surface_maps(changed), ErrorCode::validation_failed, "anisotropy above one is refused");
    changed = plain;
    changed.wraps_v = false;
    require(generated_surface_digest(recipe_digest, changed) != digest, "wrapping is part of the digest");
}

void test_generate() {
    RippleProvider provider;
    auto surface = generate_surface(provider, recipe());
    require(surface, "the ripple provider generates");
    require(surface.value().receipt.provider_id == "test.surfaces", "receipt names the provider");
    require(surface.value().receipt.generator == "test.ripple", "receipt names the generator");
    require(surface.value().maps.base_color.width == 32U, "defaults resolve the size");

    auto canonical = canonical_recipe(provider.descriptors().front(), recipe());
    require(canonical, "the recipe canonicalizes");
    require(validate_generated_surface(surface.value(), canonical.value()), "a fresh receipt validates");

    auto again = generate_surface(provider, recipe());
    require(again && again.value().receipt.output_digest == surface.value().receipt.output_digest,
            "generation is deterministic");

    auto edited = recipe();
    edited.numbers["frequency"] = 5.0;
    edited.choices["size"] = "64";
    auto other = generate_surface(provider, edited);
    require(other, "an edited recipe generates");
    require(other.value().maps.base_color.width == 64U, "the size choice reaches the provider");
    require(other.value().receipt.recipe_digest != surface.value().receipt.recipe_digest,
            "editing changes the recipe digest");
    require_code(validate_generated_surface(other.value(), canonical.value()), ErrorCode::stale_data,
                 "a receipt from another recipe is stale");

    auto tampered = surface.value();
    tampered.maps.base_color.rgba[0] ^= 1U;
    require_code(validate_generated_surface(tampered, canonical.value()), ErrorCode::validation_failed,
                 "changed pixels no longer match the receipt");
    tampered = surface.value();
    tampered.maps.roughness = 0.2;
    require_code(validate_generated_surface(tampered, canonical.value()), ErrorCode::validation_failed,
                 "a changed factor no longer matches the receipt");

    auto unknown = recipe();
    unknown.generator = "test.unknown";
    require_code(generate_surface(provider, unknown), ErrorCode::not_found, "an unknown generator is not found");
    auto out_of_range = recipe();
    out_of_range.numbers["relief"] = 40.0;
    require(!generate_surface(provider, out_of_range), "an out-of-range value is refused");
    auto bad_choice = recipe();
    bad_choice.choices["size"] = "48";
    require(!generate_surface(provider, bad_choice), "an undeclared choice is refused");

    RippleProvider failing(Fault::provider_error);
    require_code(generate_surface(failing, recipe()), ErrorCode::validation_failed,
                 "a provider failure fails closed");
    RippleProvider seamed(Fault::seam);
    require_code(generate_surface(seamed, recipe()), ErrorCode::validation_failed,
                 "a provider's non-tiling maps are refused");
    RippleProvider inward(Fault::inward_normal);
    require_code(generate_surface(inward, recipe()), ErrorCode::validation_failed,
                 "a provider's inward normals are refused");
}

void test_texture_bridge() {
    RippleProvider provider;
    auto surface = generate_surface(provider, recipe());
    require(surface, "the ripple provider generates");
    const auto& maps = surface.value().maps;

    auto base = surface_map_texture(maps.base_color);
    require(base, "the base colour map decodes");
    require(base.value().pixels == maps.base_color.rgba, "decoding keeps RGBA order and top-left origin");
    require(base.value().admission.width == 32U && base.value().admission.height == 32U,
            "admission records the extent");

    const std::pair<const SurfaceMapImage*, assets::TextureSemantic> maps_and_semantics[] = {
        {&maps.base_color, assets::TextureSemantic::base_color},
        {&maps.normal, assets::TextureSemantic::normal},
        {&maps.occlusion_roughness_metallic, assets::TextureSemantic::metallic_roughness},
    };
    for (const auto& [image, semantic] : maps_and_semantics) {
        auto decoded = surface_map_texture(*image);
        require(decoded, "every map decodes");
        assets::Rgba8MipOptions options;
        options.semantic = semantic;
        options.color_space = assets::expected_color_space(semantic);
        auto mips = assets::generate_rgba8_mips(decoded.value(), options);
        require(mips, "every map builds a mip chain with its semantic");
        require(mips.value().levels.size() == 6U, "a 32 pixel map has six levels");
    }

    SurfaceMapImage broken = maps.normal;
    broken.rgba.pop_back();
    require_code(surface_map_texture(broken), ErrorCode::invalid_argument, "a short image is refused");
}

} // namespace

int main() {
    test_measure();
    test_cards();
    test_generate();
    test_texture_bridge();
    std::cout << "procedural surface tests passed\n";
    return EXIT_SUCCESS;
}
