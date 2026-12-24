#include "application_access.hpp"
#include "gltf_test_payload.hpp"

#include <carto/application/application.hpp>
#include <carto/io/gltf_material_import.hpp>
#include <carto/io/surface_library.hpp>
#include <carto/procedural/recipe.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

using procedural::GeneratedSurfaceMaps;

GeneratedSurfaceMaps flat(std::uint8_t green, std::uint8_t normal_green) {
    GeneratedSurfaceMaps maps;
    const auto fill = [](procedural::SurfaceMapImage& image, std::array<std::uint8_t, 4U> texel) {
        image.width = image.height = 8U;
        for (int i = 0; i < 64; ++i) image.rgba.insert(image.rgba.end(), texel.begin(), texel.end());
    };
    fill(maps.base_color, {90U, green, 40U, 255U});
    fill(maps.normal, {128U, normal_green, 253U, 255U});
    fill(maps.occlusion_roughness_metallic, {255U, 200U, 255U, 255U});
    maps.normal_convention = procedural::NormalConvention::opengl;
    maps.roughness = 0.75;
    return maps;
}

} // namespace

int main() {
    try {
        auto maps = flat(120U, 140U);
        maps.anisotropy = 0.5;
        maps.anisotropy_rotation = 1.25;
        maps.clearcoat = 0.35;
        const auto imported = take(io::import_gltf_materials(take(io::encode_surface_glb(maps, "Test Weave", 3.0))));
        check(imported.catalog.materials().size() == 1U && imported.encoded_images.size() == 3U, "one material, three maps");
        const auto& material = imported.catalog.materials().begin()->second.definition;
        check(material.base_color && material.normal && material.metallic_roughness && material.occlusion, "every map is bound");
        check(material.normal.normal_convention == render::NormalConvention::opengl_y_plus, "normal direction is declared");
        check(material.roughness == 0.75 && material.metallic == 0.0, "factors survive packing");
        check(std::abs(material.anisotropy - 0.5) < 1e-12 && std::abs(material.clearcoat - 0.35) < 1e-12,
              "highlight controls survive packing");
        check(material.base_color.transform.scale.x == 3.0 && material.base_color.transform.scale.y == 3.0, "repeats apply");

        // The same slope in either convention packs to the same normal map.
        auto directx = flat(120U, 115U);
        directx.normal_convention = procedural::NormalConvention::directx;
        check(take(io::encode_surface_glb(directx, "Same")) == take(io::encode_surface_glb(flat(120U, 140U), "Same")),
              "DirectX normals are converted");

        auto card = flat(120U, 128U);
        card.coverage = procedural::SurfaceCoverage::cutout;
        card.wraps_v = false;
        for (std::size_t i = 3U; i < 32U; i += 4U) card.base_color.rgba[i] = 0U;
        const auto leaf = take(io::import_gltf_materials(take(io::encode_surface_glb(card, "Card", 2.0))));
        const auto& cut = leaf.catalog.materials().begin()->second.definition;
        check(cut.base_color.transform.scale.x == 2.0 && cut.base_color.transform.scale.y == 1.0, "cards repeat only where they wrap");

        check(!io::encode_surface_glb(maps, "Test Weave", 0.0), "a zero repeat is refused");
        check(!io::encode_surface_glb(maps, "quote\"") && !io::encode_surface_glb(maps, ""), "unsafe names are refused");
        card.coverage = procedural::SurfaceCoverage::opaque;
        check(!io::encode_surface_glb(card, "Card"), "maps the surface contract refuses are not packed");

        const auto root = std::filesystem::temp_directory_path() /
            ("surface-library-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root);
        application::ApplicationSession session;
        application::SaveProjectAction save_as{};
        save_as.path = root / "surfaces.carto";
        take(application::testing::dispatch(session, save_as));
        for (const auto green : {std::uint8_t{80U}, std::uint8_t{160U}}) {
            const auto snapshot = session.snapshot();
            take(application::testing::dispatch(session, application::ImportGltfMaterialLibraryAction{
                snapshot.project_generation, snapshot.project_revision,
                take(io::encode_surface_glb(flat(green, 128U), "Surface")), true}));
        }
        // A generated surface keeps its recipe as the source, not the library.
        procedural::AssetRecipe recipe;
        recipe.generator = "fixture.surface";
        recipe.numbers["height"] = 1.5;
        const auto recipe_text = take(recipe.serialize());
        const auto library = take(io::encode_surface_glb(flat(200U, 128U), "Made"));
        const auto bytes_of = [](const std::string& text) {
            return std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
        };
        const auto add = [&](std::string text) {
            const auto snapshot = session.snapshot();
            return application::testing::dispatch(session, application::ImportGltfMaterialLibraryAction{
                snapshot.project_generation, snapshot.project_revision, library, true, std::move(text)});
        };
        check(!add("not a recipe") && !add(recipe_text + "\n"), "only a canonical recipe is kept");
        take(add(recipe_text));
        check(!add(recipe_text), "the same surface is added once");
        assets::BlobStore store(root / ".carto-assets" / "source-blobs");
        check(!std::filesystem::exists(store.path_for(assets::sha256(library))), "the packed library is not stored twice");
        const auto kept = take(store.read(assets::sha256(bytes_of(recipe_text))));
        check(std::string(kept.begin(), kept.end()) == recipe_text, "the recipe is stored as the source");
        take(application::testing::dispatch(session, application::SaveProjectAction{}));
        const auto reopened = take(project::ProjectDocument::load(root / "surfaces.carto"));
        check(reopened.material_catalog().materials().size() == 3U, "generated surfaces survive save and reopen");
        std::filesystem::remove_all(root);
        std::cout << "PASS generated surface packing, import and project round trip\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
