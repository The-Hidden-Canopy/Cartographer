#include <cmath>
#include "gltf_test_payload.hpp"
#include "scene_import_test_support.hpp"
#include <carto/io/generated_mesh.hpp>
#include <carto/production/authoring_material.hpp>
#include <carto/production/sculpt_stack.hpp>
#include <carto/production/authoring_material_bake.hpp>
#include <carto/io/gltf_material_import.hpp>
#include <carto/io/gltf_scene_import.hpp>
#include <limits>
#include <optional>
#include "application_access.hpp"
#include "../apps/desktop/interchange_export_options.hpp"
namespace {
static_assert(production::authoring_material_bake_fits_budget(4));
static_assert(production::authoring_material_bake_fits_budget(256));
static_assert(production::authoring_material_bake_fits_budget(512, 786432));
static_assert(production::authoring_material_bake_fits_budget(1024));
static_assert(!production::authoring_material_bake_fits_budget(0));
static_assert(!production::authoring_material_bake_fits_budget(3));
static_assert(!production::authoring_material_bake_fits_budget(257));
static_assert(!production::authoring_material_bake_fits_budget(2048));
static_assert(!production::authoring_material_bake_fits_budget(
    std::numeric_limits<std::uint32_t>::max()));
static_assert(!production::authoring_material_bake_fits_budget(1024, 1));
static_assert(!production::authoring_material_bake_fits_budget(512, 786433));
static_assert(!production::authoring_material_bake_fits_budget(
    4, std::numeric_limits<std::uint64_t>::max()));
void near(double a, double b, const char *s) {
    check(std::isfinite(a) && std::abs(a - b) < 2e-6, s);
}

double scalar(std::string_view o, std::string_view key) {
    return std::stod(std::string(member(o, key)));
}
std::vector<std::uint8_t> source_tga(unsigned width = 2, unsigned height = 2) {
    std::vector<std::uint8_t> v(18);
    v[2] = 2;
    v[12] = std::uint8_t(width);
    v[13] = std::uint8_t(width >> 8);
    v[14] = std::uint8_t(height);
    v[15] = std::uint8_t(height >> 8);
    v[16] = 32;
    v[17] = 0x28;
    for (unsigned i = 0; i < width * height; ++i)
        v.insert(v.end(), {std::uint8_t(71 + i % 109), std::uint8_t(103 + i % 67),
                           std::uint8_t(17 + i % 191), std::uint8_t(55 + i % 173)});
    return v;
}
geometry::EditableMesh mesh_fixture(bool material_regions = true,
                                    std::optional<double> tangent_u_offset = std::nullopt,
                                    double first_u_offset = 0.0) {
    geometry::EditableMesh m;
    okay(m.insert_bulk({{{1}, {0, 0, 0}}, {{2}, {1, 0, 0}}, {{3}, {1, 1, 0}}, {{4}, {0, 1, 0}}},
                       {{{1}, {{1}, {2}, {3}}}, {{2}, {{1}, {3}, {4}}}}));
    attributes::AttributeSet a(
        {{attributes::AttributeDomain::corner, 6}, {attributes::AttributeDomain::face, 2}});
    if (material_regions)
        okay(a.add_layer({{"cartographer.material_slot", attributes::AttributeDomain::face,
                           attributes::AttributeType::uint32},
                          {std::uint32_t(1), std::uint32_t(2)}}));
    std::vector<attributes::AttributeValue> uv{core::Vec2d{0, 0}, core::Vec2d{1, 0},
                                               core::Vec2d{1, 1}, core::Vec2d{0, 0},
                                               core::Vec2d{1, 1}, core::Vec2d{0, 1}};
    attributes::UvSetTable sets;
    if (tangent_u_offset) {
        auto tangent_uv = uv;
        for (auto &value : tangent_uv) std::get<core::Vec2d>(value).x += *tangent_u_offset;
        okay(a.add_layer({{"uv.tangent", attributes::AttributeDomain::corner,
                           attributes::AttributeType::vec2}, std::move(tangent_uv)}));
        okay(sets.add({render::kUv0, "Tangent", "uv.tangent", false, false, false, 1}));
    }
    for (auto &value : uv) std::get<core::Vec2d>(value).x += first_u_offset;
    okay(a.add_layer(
        {{"uv.first", attributes::AttributeDomain::corner, attributes::AttributeType::vec2}, uv}));
    if (material_regions) {
        for (auto &v : uv) {
            auto p = std::get<core::Vec2d>(v);
            v = core::Vec2d{.2 + p.x * .3, .4 + p.y * .2};
        }
        okay(a.add_layer(
            {{"uv.second", attributes::AttributeDomain::corner, attributes::AttributeType::vec2}, uv}));
    }
    okay(sets.add({7, "First", "uv.first", true, true, false, 1}));
    if (material_regions)
        okay(sets.add({8, "Second", "uv.second", false, false, false, 1}));
    okay(m.set_attribute_payload(std::move(a), std::move(sets)));
    return m;
}
project::ProjectDocument material_scene(project::MaterialCatalog catalog,
                                        const std::filesystem::path &path,
                                        geometry::EditableMesh mesh) {
    auto d =
        take(project::ProjectDocument::create("Independent public-safe material export fixture"));
    journal::Journal j(path.string() + ".journal");
    const auto text = d.serialize();
    static_cast<void>(
        take(j.append({{},
                       d.revision(),
                       "material.fixture.create",
                       {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()},
                       std::nullopt})));
    auto tx = take(project::ProjectTransaction::begin(d, j, "material.export.fixture"));
    const auto id = take(tx.add_mesh(std::move(mesh)));
    check(id == 1, "fixture mesh id");
    auto object = take(tx.create_object("Two material regions"));
    okay(tx.attach_mesh(object, id));
    okay(tx.set_material_catalog(std::move(catalog)));
    static_cast<void>(take(tx.commit()));
    static_cast<void>(take(d.save_atomic(path)));
    return d;
}
project::ProjectDocument material_scene(project::MaterialCatalog catalog,
                                        const std::filesystem::path &path,
                                        bool material_regions = true) {
    return material_scene(std::move(catalog), path, mesh_fixture(material_regions));
}
project::MaterialCatalog catalog(const project::TextureSourceRecord &record) {
    project::MaterialCatalog c;
    okay(c.insert_texture(record));
    project::SamplerIntent sampler;
    sampler.id = 4;
    sampler.name = "Synthetic nearest mirror";
    sampler.address_u = project::SamplerAddressMode::mirrored_repeat;
    sampler.address_v = project::SamplerAddressMode::clamp_to_edge;
    sampler.minification = project::SamplerFilter::nearest;
    sampler.magnification = project::SamplerFilter::nearest;
    sampler.mip = project::SamplerFilter::linear;
    okay(c.insert_sampler(sampler));
    render::StandardMaterial m;
    m.base_color_factor = {.2, .4, .7, .6};
    m.metallic = .8;
    m.roughness = .27;
    m.normal_scale = .6;
    m.occlusion_strength = .3;
    m.emissive_factor = {4, 2, 1};
    m.emissive_strength = 3;
    m.dielectric_f0 = .09;
    m.clearcoat = .35;
    m.clearcoat_roughness = .18;
    m.alpha_mode = render::AlphaMode::masked;
    m.alpha_cutoff = .42;
    render::TextureRef ref;
    ref.asset = record.id;
    ref.uv_set = 7;
    ref.sampler = 4;
    m.base_color = m.metallic_roughness = m.normal = m.occlusion = m.emissive = ref;
    m.base_color.transform = {{.13, -.2}, {.7, 1.3}, .4, {.2, .8}};
    m.metallic_roughness.channels.rgba = {
        render::TextureChannel::constant_one, render::TextureChannel::one_minus_red,
        render::TextureChannel::alpha, render::TextureChannel::constant_one};
    m.occlusion.channels.rgba[0] = render::TextureChannel::blue;
    okay(c.insert_material({10, "All supported channels", m, {}}));
    project::MaterialVariant v;
    v.id = 20;
    v.name = "Second UV variant";
    v.base_material = 10;
    v.overrides.roughness = .66;
    for (auto *binding : {&v.overrides.base_color, &v.overrides.metallic_roughness,
                          &v.overrides.normal, &v.overrides.occlusion, &v.overrides.emissive}) {
        auto r = ref;
        r.uv_set = 8;
        *binding = r;
    }
    okay(c.insert_variant(v));
    okay(c.insert_assignment({{1, 1}, 10, {}}));
    okay(c.insert_assignment({{1, 2}, 10, 20}));
    return c;
}
std::vector<std::uint8_t> pixels(const Payload &p, std::string_view info,
                               unsigned expected_resolution = 0) {
    const auto texture = array(member(p.json, "textures")).at(number(member(info, "index")));
    const auto image = array(member(p.json, "images")).at(number(member(texture, "source")));
    const auto uri = take(core::json::decode_string(member(image, "uri")));
    constexpr std::string_view prefix = "data:image/png;base64,";
    check(uri.starts_with(prefix), "embedded image PNG MIME");
    auto encoded = unbase64(std::string_view(uri).substr(prefix.size()));
    auto decoded = take(assets::decode_png_rgba8(encoded, production::authoring_texture_limits()));
    if (expected_resolution)
        check(decoded.admission.width == expected_resolution &&
                  decoded.admission.height == expected_resolution,
              "baked PNG retains requested dimensions");
    return decoded.pixels;
}
std::vector<std::uint16_t> pixels16(const Payload &p, std::string_view info) {
    const auto texture = array(member(p.json, "textures")).at(number(member(info, "index")));
    const auto image = array(member(p.json, "images")).at(number(member(texture, "source")));
    const auto uri = take(core::json::decode_string(member(image, "uri")));
    constexpr std::string_view prefix = "data:image/png;base64,";
    check(uri.starts_with(prefix), "embedded image PNG MIME");
    const auto encoded = unbase64(std::string_view(uri).substr(prefix.size()));
    return take(assets::decode_png_rgba16(encoded, production::authoring_texture_limits())).pixels;
}
void inspect(const Payload &p, const std::vector<std::uint8_t> &src) {
    auto prim = array(member(array(member(p.json, "meshes"))[0], "primitives"));
    check(prim.size() == 2, "one primitive for each actual visual material slot");
    auto mats = array(member(p.json, "materials"));
    check(mats.size() == 2, "base and variant material emitted");
    for (unsigned i = 0; i < 2; ++i) {
        check(number(member(prim[i], "material")) == i, "primitive resolves matching material");
        check(p.accessor(number(member(prim[i], "indices"))).size() == 3,
              "each triangle exported once");
        auto uv = p.accessor(number(member(member(prim[i], "attributes"), "TEXCOORD_0")));
        const auto primitive_indices=p.accessor(number(member(prim[i],"indices")));
        const auto first=static_cast<std::size_t>(primitive_indices.front())*2;
        check(first+1<uv.size(),"region index selects a valid UV element");
        near(uv[first], i == 0 ? 0 : .2, "region UV identity selected");
        near(uv[first+1], i == 0 ? 0 : .4, "region UV v selected");
        auto mat = mats[i];
        check(member(mat, "doubleSided") == "true", "viewport no-cull visibility preserved");
        check(take(core::json::decode_string(member(
                  member(mat, "extras"), "cartographer_uv_set"))) == std::to_string(i == 0 ? 7 : 8),
              "source UV identity retained");
        auto pbr = member(mat, "pbrMetallicRoughness");
        near(scalar(pbr, "roughnessFactor"), i == 0 ? .27 : .66, "variant roughness");
        near(scalar(pbr, "metallicFactor"), .8, "metallic factor");
        auto color = array(member(pbr, "baseColorFactor"));
        near(std::stod(std::string(color[0])), .2, "linear base factor");
        near(std::stod(std::string(color[3])), .6, "linear alpha factor");
        check(take(core::json::decode_string(member(mat, "alphaMode"))) == "MASK",
              "masked alpha mode");
        near(scalar(mat, "alphaCutoff"), .42, "alpha cutoff");
        near(scalar(member(mat, "normalTexture"), "scale"), .6, "normal scale");
        near(scalar(member(mat, "occlusionTexture"), "strength"), .3, "AO strength");
        auto ext = member(mat, "extensions");
        near(scalar(member(ext, "KHR_materials_ior"), "ior"), 1.3 / .7, "F0 IOR invertible");
        near(scalar(member(ext, "KHR_materials_clearcoat"), "clearcoatFactor"), .35, "clearcoat");
        near(scalar(member(ext, "KHR_materials_clearcoat"), "clearcoatRoughnessFactor"), .18,
             "clearcoat roughness");
        auto emission = array(member(mat, "emissiveFactor"));
        auto strength = scalar(member(ext, "KHR_materials_emissive_strength"), "emissiveStrength");
        near(std::stod(std::string(emission[0])) * strength, 12, "HDR emission red product");
        near(std::stod(std::string(emission[2])) * strength, 3, "HDR emission blue product");
        const auto base = pixels(p, member(pbr, "baseColorTexture"));
        check(base == src, "sRGB color sample bytes and straight alpha preserved");
        check(pixels(p, member(mat, "emissiveTexture")) == src, "emissive sRGB bytes preserved");
        auto normal = src;
        for (std::size_t k = 1; k < normal.size(); k += 4)
            normal[k] = std::uint8_t(255 - normal[k]);
        check(pixels(p, member(mat, "normalTexture")) == normal,
              "DX Y-minus normal converted to glTF Y-plus");
        auto mr = src;
        if (i == 0)
            for (std::size_t k = 0; k < mr.size(); k += 4) {
                mr[k] = 255;
                mr[k + 1] = std::uint8_t(255 - src[k]);
                mr[k + 2] = src[k + 3];
                mr[k + 3] = 255;
            }
        check(pixels(p, member(pbr, "metallicRoughnessTexture")) == mr,
              "linear MR channel projection");
        auto ao = src;
        if (i == 0)
            for (std::size_t k = 0; k < ao.size(); k += 4)
                ao[k] = src[k + 2];
        check(pixels(p, member(mat, "occlusionTexture")) == ao, "linear AO red projection");
    }
    auto sampler = array(member(p.json, "samplers"))[0];
    check(number(member(sampler, "wrapS")) == 33648 && number(member(sampler, "wrapT")) == 33071,
          "sampler address intent");
    check(number(member(sampler, "minFilter")) == 9986 &&
              number(member(sampler, "magFilter")) == 9728,
          "sampler filter intent");
    auto transform = member(
        member(member(member(mats[0], "pbrMetallicRoughness"), "baseColorTexture"), "extensions"),
        "KHR_texture_transform");
    auto offset = array(member(transform, "offset"));
    auto scale = array(member(transform, "scale"));
    auto angle = scalar(transform, "rotation");
    for (const auto uv : std::array<core::Vec2d, 3>{{{0, 0}, {.3, .8}, {1, 1}}}) {
        auto x = (uv.x - .2) * .7, y = (uv.y - .8) * 1.3;
        auto expected_x = std::cos(.4) * x - std::sin(.4) * y + .2 + .13;
        auto expected_y = std::sin(.4) * x + std::cos(.4) * y + .8 - .2;
        const auto actual_x = std::stod(std::string(offset[0])) +
                              std::cos(angle) * std::stod(std::string(scale[0])) * uv.x -
                              std::sin(angle) * std::stod(std::string(scale[1])) * uv.y;
        const auto actual_y = std::stod(std::string(offset[1])) +
                              std::sin(angle) * std::stod(std::string(scale[0])) * uv.x +
                              std::cos(angle) * std::stod(std::string(scale[1])) * uv.y;
        near(actual_x, expected_x, "pivot transform x semantics");
        near(actual_y, expected_y, "pivot transform y semantics");
    }
    auto required = array(member(p.json, "extensionsRequired"));
    check(required.size() == 4, "appearance extensions explicitly required");
    check(p.json.find("relative_locator") == std::string::npos &&
              p.json.find("source-blobs") == std::string::npos,
          "no source locator/path embedded");
}
void rejected(project::MaterialCatalog c, const std::filesystem::path &root, std::string label,
              const io::GltfExportOptions &options, std::string_view reason) {
    auto path = root / (label + ".carto");
    auto d = material_scene(std::move(c), path);
    for (auto extension : {".gltf", ".glb"}) {
        auto out = root / (label + extension);
        {
            std::ofstream f(out, std::ios::binary);
            f << "prior-good-asset";
        }
        auto result = extension == std::string_view(".gltf") ? io::export_gltf(d, out, options)
                                                             : io::export_glb(d, out, options);
        check(!result, "unsupported appearance must fail export");
        if (result.error().message.find(reason) == std::string::npos)
            throw std::runtime_error("unsupported export " + label + ": expected '" + std::string(reason) +
                                     "', got '" + result.error().message + "'");
        check(read(out) == "prior-good-asset", "failed export preserves prior good asset");
    }
}
project::MaterialGraph constant_graph() {
    project::MaterialGraph g;
    g.identity = "public.synthetic.constant.material";
    using K = project::MaterialGraphNodeKind;
    using T = project::MaterialGraphValueType;
    for (unsigned i = 0; i < 4; ++i) {
        project::MaterialGraphNode n;
        n.id = i + 1;
        n.kind = i == 0 ? K::constant_color : K::constant_scalar;
        n.value_type = i == 0 ? T::color : T::scalar;
        n.constants = i == 0 ? std::array<double, 4>{.11, .22, .33, 1}
                             : std::array<double, 4>{i == 1   ? .8
                                                     : i == 2 ? .31
                                                              : .72,
                                                     0, 0, 0};
        g.nodes.push_back(n);
    }
    g.outputs.base_color = 1;
    g.outputs.alpha = 2;
    g.outputs.roughness = 3;
    g.outputs.metallic = 4;
    return g;
}
} // namespace
// Material V5 through glTF: amber glass and brushed steel export with
// KHR_materials_ior/_transmission/_volume/_anisotropy and reimport exactly;
// an unrepresentable optional clearcoat normal imports with an explicit loss.
void material_v5_round_trips_through_gltf(const std::filesystem::path &root) {
    project::MaterialCatalog c;
    render::StandardMaterial glass;
    glass.base_color_factor = {1, 1, 1, 1};
    glass.metallic = 0;
    glass.roughness = .04;
    glass.ior = 1.52;
    glass.dielectric_f0 = std::pow((1.52 - 1) / (1.52 + 1), 2);
    glass.transmission = 1;
    glass.thickness = .003;
    glass.attenuation_color = {.55, .25, .05};
    glass.attenuation_distance = .004;
    okay(c.insert_material({31, "Amber bottle glass", glass, {}}));
    render::StandardMaterial steel;
    steel.base_color_factor = {.92, .92, .9, 1};
    steel.metallic = 1;
    steel.roughness = .3;
    steel.anisotropy = .7;
    steel.anisotropy_rotation = 1.5707963267948966;
    okay(c.insert_material({32, "Brushed fork steel", steel, {}}));
    okay(c.insert_assignment({{1, 1}, 31, {}}));
    okay(c.insert_assignment({{1, 2}, 32, {}}));
    auto d = material_scene(c, root / "v5.carto", mesh_fixture(true, 0.0));
    take(io::export_gltf(d, root / "v5.gltf", {}));
    const auto text = read(root / "v5.gltf");
    for (const char *extension : {"KHR_materials_ior", "KHR_materials_transmission", "KHR_materials_volume",
                                  "KHR_materials_anisotropy"})
        check(text.find(extension) != std::string::npos, "V5 glTF names its material extensions");
    const auto bytes = std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
    const auto imported = take(io::import_gltf_materials(bytes));
    check(imported.losses.empty(), "a Cartographer V5 export reimports without loss");
    const render::StandardMaterial *glass_back = nullptr, *steel_back = nullptr;
    for (const auto &[id, asset] : imported.catalog.materials()) {
        static_cast<void>(id);
        if (asset.definition.transmission > 0) glass_back = &asset.definition;
        if (asset.definition.anisotropy > 0) steel_back = &asset.definition;
    }
    check(glass_back && steel_back, "glass and steel both reimport");
    near(glass_back->ior, 1.52, "glass IOR round trip");
    near(glass_back->transmission, 1, "glass transmission round trip");
    near(glass_back->thickness, .003, "glass thickness round trip");
    near(glass_back->attenuation_color.y, .25, "glass attenuation colour round trip");
    near(glass_back->attenuation_distance, .004, "glass attenuation distance round trip");
    near(glass_back->dielectric_f0, glass.dielectric_f0, "glass reflectance round trip");
    near(steel_back->anisotropy, .7, "steel anisotropy round trip");
    near(steel_back->anisotropy_rotation, 1.5707963267948966, "steel anisotropy rotation round trip");
    near(steel_back->ior, 1.5, "unauthored IOR stays at the default");

    auto foreign = text;
    const auto marker = foreign.find("\"KHR_materials_transmission\"");
    check(marker != std::string::npos, "foreign mutation target exists");
    foreign.insert(marker, "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":0.5,\"clearcoatNormalTexture\":{\"index\":0}},");
    const auto foreign_bytes = std::span(reinterpret_cast<const std::uint8_t *>(foreign.data()), foreign.size());
    auto with_texture = io::import_gltf_materials(foreign_bytes);
    check(static_cast<bool>(with_texture), "an optional unsupported clearcoat normal does not fail the whole import");
    {
        check(!with_texture.value().losses.empty() &&
                  with_texture.value().losses.front().find("unsupported clearcoat normal descriptor") != std::string::npos &&
                  with_texture.value().unrepresented_clearcoat_normals.size() == 1U,
              "an unsupported clearcoat normal retains explicit loss evidence");
    }
    {
        application::ApplicationSession session;
        take(application::testing::dispatch(session, application::SaveProjectAction{root / "loss-report.carto"}));
        const auto snap = session.snapshot();
        std::vector<std::uint8_t> source(foreign.begin(), foreign.end());
        const auto receipt = take(application::testing::dispatch(session,
            application::ImportGltfMaterialLibraryAction{snap.project_generation, snap.project_revision, source, true}));
        check(std::any_of(receipt.warnings.begin(), receipt.warnings.end(), [](const auto& warning) {
            return warning.message.find("unsupported clearcoat normal descriptor") != std::string::npos;
        }), "material-library import surfaces clearcoat loss in its receipt");
        const auto scene = take(io::import_gltf_scene(foreign_bytes));
        check(std::any_of(scene.warnings.begin(), scene.warnings.end(), [](const auto& warning) {
            return warning.find("unsupported clearcoat normal descriptor") != std::string::npos;
        }), "scene import propagates material losses into its warnings");
        const auto scene_path = root / "loss-scene.gltf";
        std::ofstream output(scene_path, std::ios::binary);
        output.write(foreign.data(), static_cast<std::streamsize>(foreign.size()));
        output.close();
        check(static_cast<bool>(output), "lossy scene fixture is saved");
        application::ApplicationSession scene_session;
        take(application::testing::dispatch(scene_session,
            application::SaveProjectAction{root / "loss-scene.carto"}));
        const auto scene_receipt = take(carto::testing::import_gltf_scene_file(scene_session, scene_path, true));
        check(std::any_of(scene_receipt.warnings.begin(), scene_receipt.warnings.end(), [](const auto& warning) {
            return warning.message.find("unsupported clearcoat normal descriptor") != std::string::npos;
        }), "scene application receipt surfaces clearcoat loss");
    }
}

void lossless_2k_images_fit_default_budget(const std::filesystem::path& root) {
    std::filesystem::create_directories(root);
    const auto source = [](unsigned index) {
        auto bytes = source_tga(2048, 2048);
        for (unsigned y = 0; y < 2048; ++y)
            for (unsigned x = 0; x < 2048; ++x) {
                const auto p = 18 + (std::size_t(y) * 2048 + x) * 4;
                // Distinct, structured RGBA/normal-like images with long runs,
                // repeated scanlines, and varied values. No private art inputs.
                bytes[p] = std::uint8_t(128 + ((x / 8 + y / 8 + index * 17) % 128));
                bytes[p + 1] = std::uint8_t((y / 8 + index * 29) % 256);
                bytes[p + 2] = std::uint8_t((x / 8 + index * 43) % 256);
                bytes[p + 3] = 255;
            }
        return bytes;
    };
    auto textures = std::make_shared<production::AuthoringTextureLibrary>();
    project::MaterialCatalog materials;
    for (unsigned i = 0; i < 4; ++i) {
        const auto bytes = source(i);
        project::TextureSourceRecord record{100 + i, "Independent 2K pixels",
            "unused/independent.tga", assets::sha256(bytes),
            assets::TextureSourceFormat::tga, 2048, 2048,
            "Synthetic lossless compression regression", {}};
        okay(textures->admit(record, bytes));
        okay(materials.insert_texture(record));
    }
    for (unsigned i = 0; i < 2; ++i) {
        render::StandardMaterial material;
        material.base_color = {100 + 2 * i, 7, 0};
        material.normal = {101 + 2 * i, 7, 0};
        material.normal.normal_convention = render::NormalConvention::opengl_y_plus;
        material.roughness = .7;
        okay(materials.insert_material({10 + i, "Independent 2K pair", material, {}}));
        okay(materials.insert_assignment({{1, 1 + i}, 10 + i, {}}));
    }
    auto doc = material_scene(std::move(materials), root / "source.carto");
    const auto unchanged = doc.serialize();
    io::GltfExportOptions options;
    options.textures = textures;
    check(options.embedded_image_byte_limit == 64ULL * 1024 * 1024,
          "lossless compression must not raise the default encoded-image bound");
    const auto gltf = root / "four-2k.gltf", glb = root / "four-2k.glb";
    const auto exported = take(io::export_gltf(doc, gltf, options));
    const auto binary = take(io::export_glb(doc, glb, options));
    check(exported.images == 4 && binary.images == 4 &&
          exported.embedded_image_bytes == binary.embedded_image_bytes &&
          exported.embedded_image_bytes < options.embedded_image_byte_limit,
          "four distinct full-resolution 2K RGBA images fit the unchanged encoded-image budget");
    Payload p(gltf), b(glb);
    const auto mats = array(member(p.json, "materials"));
    const auto binary_mats = array(member(b.json, "materials"));
    check(mats.size() == 2 && binary_mats.size() == 2, "both explicit materials survive export");
    for (unsigned i = 0; i < 2; ++i) {
        for (unsigned channel = 0; channel < 2; ++channel) {
            const auto expected = take(assets::decode_tga_rgba8(source(2 * i + channel))).pixels;
            const auto info = channel == 0 ? member(member(mats[i], "pbrMetallicRoughness"), "baseColorTexture")
                                           : member(mats[i], "normalTexture");
            const auto bin_info = channel == 0 ? member(member(binary_mats[i], "pbrMetallicRoughness"), "baseColorTexture")
                                               : member(binary_mats[i], "normalTexture");
            check(pixels(p, info, 2048) == expected && pixels(b, bin_info, 2048) == expected,
                  "lossless fixed-Huffman PNG preserves every RGBA byte in glTF and GLB");
            const auto texture_key = [](std::string_view binding) {
                return take(core::json::decode_string(
                    member(member(binding, "extras"), "cartographer_texture_key")));
            };
            const auto identity = texture_key(info);
            check(identity.starts_with("direct-" + std::to_string(100 + 2 * i + channel) + "-") &&
                      texture_key(bin_info) == identity,
                  "glTF and GLB texture bindings retain their authoring texture identity");
        }
    }
    const auto before_gltf = read(gltf), before_glb = read(glb);
    for (unsigned boundary = 0; boundary < 2; ++boundary) {
        auto limited = options;
        if (boundary == 0) limited.embedded_image_byte_limit = exported.embedded_image_bytes - 1;
        else limited.embedded_image_limit = 3;
        check(!io::export_gltf(doc, gltf, limited) && !io::export_glb(doc, glb, limited),
              "actual encoded byte/count boundaries still reject overflow");
        check(read(gltf) == before_gltf && read(glb) == before_glb && doc.serialize() == unchanged,
              "budget rejection preserves the previous good artifacts and audited source");
    }
    static_cast<void>(take(io::export_gltf(doc, gltf, options)));
    static_cast<void>(take(io::export_glb(doc, glb, options)));
    check(read(gltf) == before_gltf && read(glb) == before_glb && doc.serialize() == unchanged,
          "valid export recovers after rejection with deterministic bytes and no source mutation");
}

std::vector<std::uint8_t> budget_source_tga(unsigned index) {
    // Budget fixtures must remain incompressible when the PNG encoder improves.
    auto bytes = source_tga(1024, 1024);
    std::uint32_t state = 0x9e3779b9U ^ (index * 0x85ebca6bU);
    for (std::size_t p = 18; p < bytes.size(); ++p) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        bytes[p] = static_cast<std::uint8_t>(state);
    }
    return bytes;
}

void transmissive_ior_and_f0_are_not_conflated(const std::filesystem::path &root) {
    project::MaterialCatalog c;
    render::StandardMaterial glass;
    glass.ior = 1.5;
    glass.dielectric_f0 = .02;
    glass.transmission = 1.0;
    glass.thickness = .003;
    okay(c.insert_material({31, "Default IOR with independent F0", glass, {}}));
    auto impossible = glass;
    impossible.ior = 1.0;
    impossible.dielectric_f0 = .04;
    okay(c.insert_material({32, "Unity IOR with nonzero F0", impossible, {}}));
    okay(c.insert_assignment({{1, 1}, 31, {}}));
    okay(c.insert_assignment({{1, 2}, 32, {}}));
    const auto doc = material_scene(c, root / "independent-f0.carto");
    const auto original = doc.serialize();
    for (const auto extension : {std::string_view{".gltf"}, std::string_view{".glb"}}) {
        const auto output = root / (std::string("independent-f0") + std::string(extension));
        const auto report = extension == ".gltf" ? take(io::export_gltf(doc, output, {}))
                                                   : take(io::export_glb(doc, output, {}));
        const Payload payload(output);
        const auto materials = array(member(payload.json, "materials"));
        check(materials.size() == 2, "both optical materials export");
        const auto first = member(materials[0], "extensions");
        near(scalar(member(first, "KHR_materials_ior"), "ior"), 1.5,
             "transmission preserves the authored default IOR");
        near(scalar(member(first, "KHR_materials_specular"), "specularFactor"), .5,
             "independent reflectance uses the glTF specular factor");
        near(scalar(member(member(materials[1], "extensions"), "KHR_materials_ior"), "ior"), 1.0,
             "unity optical IOR is preserved in standard glTF");
        check(std::any_of(report.warnings.begin(), report.warnings.end(), [](const auto &warning) {
                  return warning.find("dielectric reflectance") != std::string::npos &&
                         warning.find("clamped") != std::string::npos;
              }), "unity IOR with nonzero reflectance must be reported as a lossy projection");
        const auto raw = read(output);
        const auto bytes = std::span(reinterpret_cast<const std::uint8_t *>(raw.data()), raw.size());
        const auto imported = take(io::import_gltf_materials(bytes));
        auto material = imported.catalog.materials().begin();
        near(material->second.definition.ior, 1.5, "transmission IOR survives reimport");
        near(material->second.definition.dielectric_f0, .02, "representable independent F0 survives reimport");
        ++material;
        check(material != imported.catalog.materials().end(), "unity IOR material survives reimport");
        near(material->second.definition.ior, 1.0, "unity IOR survives reimport");
        near(material->second.definition.dielectric_f0, 0.0, "reported F0 clamp matches standard glTF reimport");
        const auto scene = take(io::import_gltf_scene(bytes));
        check(!scene.meshes.empty() && scene.materials.catalog.materials().size() == 2,
              "complete optical scene and materials reimport");
        const auto &scene_glass = scene.materials.catalog.materials().begin()->second.definition;
        near(scene_glass.ior, 1.5, "scene reimport preserves optical IOR");
        near(scene_glass.dielectric_f0, .02, "scene reimport preserves representable F0");
    }
    check(doc.serialize() == original, "optical export does not mutate its authoring source");
}

void check_legacy_condition_slots(const std::filesystem::path& root,
                                  const project::MaterialCatalog& materials,
                                  const io::GltfExportOptions& options,
                                  const std::vector<std::uint8_t>& pixels) {
    const auto with_legacy = [](geometry::EditableMesh mesh, attributes::AttributeType type,
                                 std::vector<attributes::AttributeValue> slots) {
        auto attributes = mesh.attributes();
        okay(attributes.add_layer({{"condition.native.material_slot", attributes::AttributeDomain::face, type},
                                   std::move(slots)}));
        okay(mesh.set_attribute_payload(std::move(attributes), mesh.uv_sets()));
        return mesh;
    };
    const auto plain = material_scene({}, root / "legacy-plain.carto", false);
    const auto zero = material_scene({}, root / "legacy-zero.carto", with_legacy(
        mesh_fixture(false), attributes::AttributeType::uint32, {std::uint32_t{0}, std::uint32_t{0}}));
    const auto zero_original = zero.serialize();
    const auto plain_path = root / "legacy-plain.glb";
    const auto zero_path = root / "legacy-zero.glb";
    const auto plain_result = take(io::export_glb(plain, plain_path));
    const auto zero_result = take(io::export_glb(zero, zero_path));
    const Payload plain_payload(plain_path);
    const Payload zero_payload(zero_path);
    check(zero_result.triangles == 2 && zero_result.materials == plain_result.materials &&
          zero_result.images == 0 && zero_payload.bytes == plain_payload.bytes &&
          member(zero_payload.json, "materials") == member(plain_payload.json, "materials"),
          "all-zero legacy face markers preserve geometry without a material assignment");
    const auto zero_digest = assets::sha256({
        reinterpret_cast<const std::uint8_t*>(zero_original.data()), zero_original.size()});
    const auto receipt = member(member(zero_payload.json, "extras"), "cartographer");
    check(take(core::json::decode_string(member(receipt, "canonical_project_sha256"))) == zero_digest.hex(),
          "legacy-only geometry export binds its exact project digest for preview pairing");
    check(zero.serialize() == zero_original, "legacy source remains unchanged after export");

    const auto textured = material_scene(materials, root / "legacy-bound.carto", with_legacy(
        mesh_fixture(), attributes::AttributeType::uint32, {std::uint32_t{1}, std::uint32_t{2}}));
    const auto textured_original = textured.serialize();
    const auto output = root / "legacy-bound.glb";
    take(io::export_glb(textured, output, options));
    inspect(Payload(output), pixels);
    check(textured.serialize() == textured_original, "bound legacy source remains unchanged after export");
    const auto previous = read(output);

    const auto unresolved = material_scene({}, root / "legacy-unresolved.carto", with_legacy(
        mesh_fixture(false), attributes::AttributeType::uint32, {std::uint32_t{1}, std::uint32_t{2}}));
    const auto missing = io::export_glb(unresolved, output, options);
    check(!missing && missing.error().message.find("need matching canonical") != std::string::npos &&
          read(output) == previous, "unresolved nonzero legacy material slots preserve the existing output");

    const auto conflict = material_scene(materials, root / "legacy-conflict.carto", with_legacy(
        mesh_fixture(), attributes::AttributeType::uint32, {std::uint32_t{2}, std::uint32_t{1}}));
    const auto different = io::export_glb(conflict, output, options);
    check(!different && different.error().message.find("differ from the canonical") != std::string::npos &&
          read(output) == previous, "conflicting legacy slots preserve the existing output");

    const auto malformed = material_scene({}, root / "legacy-malformed.carto", with_legacy(
        mesh_fixture(false), attributes::AttributeType::boolean, {false, false}));
    const auto mistyped = io::export_glb(malformed, output, options);
    check(!mistyped && mistyped.error().message.find("need one uint32 per face") != std::string::npos &&
          read(output) == previous, "mistyped legacy slots preserve the existing output");
}

int main(int argc, char **argv) {
    try {
        auto root = std::filesystem::temp_directory_path() /
                    ("gltf-material-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (argc == 3 && (std::string_view(argv[1]) == "--fixture" || std::string_view(argv[1]) == "--bake-fixture" ||
            std::string_view(argv[1]) == "--output"))
            root = argv[2];
        std::filesystem::create_directories(root);
        auto tga = source_tga();
        auto decoded = take(assets::decode_tga_rgba8(tga));
        project::TextureSourceRecord record{1,
                                            "Synthetic RGBA",
                                            "unused/synthetic.tga",
                                            assets::sha256(tga),
                                            assets::TextureSourceFormat::tga,
                                            2,
                                            2,
                                            "Independent nonproprietary fixture",
                                            {}};
        auto library = std::make_shared<production::AuthoringTextureLibrary>();
        okay(library->admit(record, tga));
        auto c = catalog(record);
        auto path = root / "source.carto";
        auto d = material_scene(c, path);
        auto before = d.serialize();
        io::GltfExportOptions options;
        options.textures = library;
        auto a = take(io::export_gltf(d, root / "material.gltf", options));
        auto b = take(io::export_glb(d, root / "material.glb", options));
        check(a.materials == 2 && a.textures >= 4 && a.images >= 4 && a.embedded_image_bytes > 0,
              "material/image accounting");
        check(a.warnings == b.warnings && a.embedded_image_bytes == b.embedded_image_bytes,
              "container reports agree");
        {
            auto desktop_options = carto::desktop::interchange_export_options(path, false, 256U);
            const auto desktop_baked = carto::desktop::interchange_export_options(path, true, 256U);
            check(desktop_options.project_path == path && desktop_options.graph_bake_resolution == 0U &&
                  desktop_baked.graph_bake_resolution == 256U &&
                  desktop_options.embedded_image_limit == io::GltfExportOptions{}.embedded_image_limit &&
                  desktop_options.embedded_image_byte_limit == io::GltfExportOptions{}.embedded_image_byte_limit,
                  "desktop export preserves source, bake choice and default image budgets");
            desktop_options.textures = library;
            const auto desktop_gltf = take(io::export_gltf(d, root / "desktop-options.gltf", desktop_options));
            const auto desktop_glb = take(io::export_glb(d, root / "desktop-options.glb", desktop_options));
            check(desktop_gltf.images == a.images && desktop_glb.images == b.images,
                  "desktop options preserve the textured glTF and GLB exports");
            inspect(Payload(root / "desktop-options.gltf"), decoded.pixels);
            inspect(Payload(root / "desktop-options.glb"), decoded.pixels);
            check(d.serialize() == before, "desktop export options leave the source unchanged");
        }
        check(std::any_of(a.warnings.begin(), a.warnings.end(), [](const auto& warning) {
            return warning.find("opaque material IOR is projected") != std::string::npos;
        }), "legacy opaque IOR projection must be disclosed");
        if (argc == 3 && std::string_view(argv[1]) == "--fixture") {
            assets::BlobStore store(root / ".carto-assets" / "source-blobs");
            take(store.put(tga, "image/x-tga"));
            std::cout << "material fixture ready\n";
            return 0;
        }
        lossless_2k_images_fit_default_budget(root / "lossless-2k");
        {
            auto sculpt_doc = material_scene(c, root / "sculpt-material.carto");
            auto stack = take(production::make_sculpt_stack(sculpt_doc, 1));
            auto stack_digest = take(stack.digest());
            journal::Journal sculpt_journal((root / "sculpt-material.carto").string() + ".journal");
            auto sculpt_tx = take(project::ProjectTransaction::begin(sculpt_doc, sculpt_journal, "sculpt.material.test"));
            okay(production::stage_sculpt_stack(sculpt_tx, stack));
            static_cast<void>(take(sculpt_tx.commit()));
            auto identity = sculpt_doc.serialize();
            auto digest = assets::sha256({reinterpret_cast<const std::uint8_t*>(identity.data()), identity.size()});
            const auto& source_mesh = sculpt_doc.meshes().at(1);
            geometry::MeshPatch patch; patch.expected_revision = source_mesh.revision();
            for (const auto& v : source_mesh.vertices_sorted()) {
                auto translated = v.position; translated.z += .25;
                patch.vertex_changes.push_back({v.id, v.position, translated});
            }
            auto sculpt_options = options;
            sculpt_options.evaluated_sculpt.emplace(1, io::GltfEvaluatedSculpt{digest, stack_digest, patch});
            for (const auto* suffix : {".gltf", ".glb"}) {
                auto out = root / (std::string("sculpt-material") + suffix);
                auto report = std::string_view(suffix) == ".gltf" ? take(io::export_gltf(sculpt_doc, out, sculpt_options)) : take(io::export_glb(sculpt_doc, out, sculpt_options));
                check(report.materials == 2 && report.textures >= 4 && report.images >= 4, "sculpt preserves multi-material accounting");
                auto raw = read(out);
                auto imported = take(io::import_gltf_scene({reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size()}));
                check(imported.materials.catalog.materials().size() == 2, "sculpt preserves imported materials");
                check(!imported.meshes.empty(), "sculpt imports geometry");
                for (const auto& mesh : imported.meshes) for (const auto& v : mesh.vertices_sorted())
                    near(v.position.z, .25, "sculpt material geometry");
            }
            check(sculpt_doc.serialize() == identity, "sculpt export leaves source document unchanged");
        }
        Payload gltf(root / "material.gltf"), glb(root / "material.glb");
        inspect(gltf, decoded.pixels);
        inspect(glb, decoded.pixels);
        check_legacy_condition_slots(root, c, options, decoded.pixels);
        material_v5_round_trips_through_gltf(root);
        transmissive_ior_and_f0_are_not_conflated(root);
        {
            auto invalid = read(root / "material.gltf");
            const auto begin = invalid.find("\"emissiveFactor\":[");
            check(begin != std::string::npos, "emissive mutation target exists");
            const auto values = begin + std::string_view("\"emissiveFactor\":[").size();
            const auto end = invalid.find(']', values);
            check(end != std::string::npos, "emissive mutation end exists");
            invalid.replace(values, end - values, "1.01,0,0");
            check(!io::import_gltf_materials({reinterpret_cast<const std::uint8_t*>(invalid.data()), invalid.size()}),
                  "out-of-range glTF emissive factors are rejected");
        }
        {
            auto invalid = read(root / "material.gltf");
            check(array(member(gltf.json, "samplers")).size() == 1U, "sampler mutation fixture has one source sampler");
            const auto start = invalid.find("\"textures\":[");
            check(start != std::string::npos, "texture mutation target exists");
            const auto end = invalid.find(']', start);
            check(end != std::string::npos, "texture mutation end exists");
            invalid.insert(end, ",{\"source\":0}");
            const auto sampler = invalid.find("\"sampler\":0", start);
            check(sampler != std::string::npos && sampler < end, "sampler mutation target exists");
            invalid.replace(sampler, std::string_view("\"sampler\":0").size(), "\"sampler\":1");
            check(!io::import_gltf_materials({reinterpret_cast<const std::uint8_t*>(invalid.data()), invalid.size()}),
                  "explicit out-of-range sampler cannot alias synthesized default sampler");
        }
        {
            // Non-mipmapped samplers are represented exactly, including
            // through the application material-library path.
            auto no_mips = read(root / "material.gltf");
            const auto at = no_mips.find("\"minFilter\":9986");
            check(at != std::string::npos, "sampler minFilter mutation target exists");
            no_mips.replace(at, std::string_view("\"minFilter\":9986").size(), "\"minFilter\":9728");
            const auto imported = io::import_gltf_materials(
                {reinterpret_cast<const std::uint8_t*>(no_mips.data()), no_mips.size()});
            check(static_cast<bool>(imported) && std::any_of(imported.value().catalog.samplers().begin(),
                      imported.value().catalog.samplers().end(), [](const auto& sampler) {
                          return sampler.second.mip == project::SamplerFilter::none;
                      }), "a non-mipmapped sampler retains its filter");
            application::ApplicationSession session;
            take(application::testing::dispatch(session,
                application::SaveProjectAction{root / "non-mip-loss.carto"}));
            const auto snap = session.snapshot();
            const std::vector<std::uint8_t> source(no_mips.begin(), no_mips.end());
            take(application::testing::dispatch(session,
                application::ImportGltfMaterialLibraryAction{snap.project_generation, snap.project_revision, source, true}));
            const auto imported_document = take(session.authoring_viewport_source(session.snapshot().project_revision));
            const auto& samplers = imported_document.material_catalog().samplers();
            check(std::any_of(samplers.begin(), samplers.end(), [](const auto& sampler) {
                return sampler.second.mip == project::SamplerFilter::none;
            }), "application import retains the non-mip sampler");
            const auto scene = take(io::import_gltf_scene(
                {reinterpret_cast<const std::uint8_t*>(no_mips.data()), no_mips.size()}));
            check(std::any_of(scene.materials.catalog.samplers().begin(), scene.materials.catalog.samplers().end(),
                [](const auto& sampler) { return sampler.second.mip == project::SamplerFilter::none; }),
                "scene import retains the non-mip sampler");
        }
        for(const auto& file:{root/"material.gltf",root/"material.glb"}) {
            const auto encoded=read(file);const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size());
            const auto imported=take(io::import_gltf_materials(bytes));
            const auto scene_import=take(io::import_gltf_scene(bytes));
            check(scene_import.meshes.size()==1&&scene_import.nodes.size()==1&&scene_import.materials.catalog.assignments().size()==2,"textured geometry and both material regions are actually imported");
            auto imported_pixels=std::make_shared<production::AuthoringTextureLibrary>();
            for(const auto& [id,image]:imported.catalog.textures())okay(imported_pixels->admit(image,imported.encoded_images.at(static_cast<std::size_t>(id-1))));
            check(imported.artifact_digest==assets::sha256(bytes)&&imported.catalog.materials().size()==2,"material-only import preserves artifact identity and both resolved materials");
            for(unsigned variant=0;variant<2;++variant) {
                const auto original=take(production::compile_authoring_material(c,10,variant?std::optional<project::MaterialVariantId>{20}:std::nullopt,library.get()));
                const auto restored=take(production::compile_authoring_material(imported.catalog,variant+1,std::nullopt,imported_pixels.get()));
                check(original.uv_set()==restored.uv_set(),"reimport retains explicit UV identity");
                for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x) {
                    production::AuthoringSurfaceSample sample{{(x+.5)/8,(y+.5)/8},{1./32,0},{0,1./32}};
                    const auto reference_sample=take(original.evaluate(sample)),after=take(restored.evaluate(sample));
                    near(reference_sample.material.base_color_factor.x,after.material.base_color_factor.x,"reimport color/sampler/transform semantics");
                    near(reference_sample.material.base_color_factor.w,after.material.base_color_factor.w,"reimport alpha semantics");
                    near(reference_sample.material.metallic,after.material.metallic,"reimport metallic channel");near(reference_sample.material.roughness,after.material.roughness,"reimport roughness channel");
                    near(reference_sample.ambient_occlusion,after.ambient_occlusion,"reimport AO strength");
                    near(reference_sample.material.emissive_factor.x*reference_sample.material.emissive_strength,after.material.emissive_factor.x*after.material.emissive_strength,"reimport HDR emissive strength");
                    check((reference_sample.tangent_normal-after.tangent_normal).length()<.02,"reimport normal Y convention within one-byte filtering precision");
                }
            }
        }
        {
            application::ApplicationSession session;
            take(application::testing::dispatch(session,application::SaveProjectAction{root/"textured-scene-import.carto"}));
            auto snap=session.snapshot();
            take(carto::testing::import_gltf_scene_file(session,root/"material.glb",true));
            take(application::testing::dispatch(session,application::SaveProjectAction{std::nullopt}));
            const auto imported=take(project::ProjectDocument::load(root/"textured-scene-import.carto"));
            check(imported.meshes().size()==1&&imported.material_catalog().assignments().size()==2,"textured import save/reopen retains both material slots");
            io::GltfExportOptions stored;stored.project_path=root/"textured-scene-import.carto";
            take(io::export_glb(imported,root/"textured-scene-roundtrip.glb",stored));
            Payload restored(root/"textured-scene-roundtrip.glb");inspect(restored,decoded.pixels);
            snap=session.snapshot();const auto before_failure=take(session.authoring_viewport_source(snap.project_revision)).serialize();
            check(!carto::testing::import_gltf_scene_file(session,root/"material.glb",true),"duplicate scene import refuses rather than duplicating source identity");
            check(take(session.authoring_viewport_source(snap.project_revision)).serialize()==before_failure,"duplicate scene source leaves good imported project intact");
        }
        {
            application::ApplicationSession session;
            take(application::testing::dispatch(session,application::SaveProjectAction{root/"reimport.carto"}));
            auto snap=session.snapshot();const auto encoded=read(root/"material.glb");std::vector<std::uint8_t> bytes(encoded.begin(),encoded.end());
            check(!application::testing::dispatch(session,application::ImportGltfMaterialLibraryAction{snap.project_generation,snap.project_revision,bytes,false}),"material reuse requires explicit rights confirmation");
            take(application::testing::dispatch(session,application::ImportGltfMaterialLibraryAction{snap.project_generation,snap.project_revision,bytes,true}));
            auto imported=take(session.authoring_viewport_source(session.snapshot().project_revision));
            check(imported.material_catalog().materials().size()==2&&imported.source_asset_registry().records().size()==1,"human import commits materials and digest-bound provenance together");
            take(application::testing::dispatch(session,application::UndoAction{}));check(session.snapshot().materials.empty(),"material library import undoes atomically");
            take(application::testing::dispatch(session,application::RedoAction{}));take(application::testing::dispatch(session,application::SaveProjectAction{std::nullopt}));
            const auto reopened=take(project::ProjectDocument::load(root/"reimport.carto"));check(reopened.material_catalog().serialize()==imported.material_catalog().serialize(),"reimported materials survive save/reopen");
            const auto source_before_failure=take(session.authoring_viewport_source(session.snapshot().project_revision)).serialize();
            auto external=read(root/"material.gltf");const auto first=external.find("data:image/png;base64,");const auto end=external.find('"',first);external.replace(first,end-first,"https://invalid.example/never-fetched.png");
            snap=session.snapshot();std::vector<std::uint8_t> unsafe(external.begin(),external.end());
            check(!application::testing::dispatch(session,application::ImportGltfMaterialLibraryAction{snap.project_generation,snap.project_revision,unsafe,true}),"external texture URI refused without fetching");
            check(take(session.authoring_viewport_source(session.snapshot().project_revision)).serialize()==source_before_failure,"failed material reimport preserves prior catalog and source registry");
        }
        for (auto key : {"materials", "images", "textures", "samplers", "extensionsRequired"})
            check(member(gltf.json, key) == member(glb.json, key),
                  "complete material payload GLB/glTF parity");
        // This is the bounded outward appearance profile, not a new authoring
        // importer. The existing botanical-only importer must reject it rather than
        // drop appearance.
        for (auto ext : {".gltf", ".glb"}) {
            auto file = read(root / (std::string("material") + ext));
            auto bytes =
                std::span(reinterpret_cast<const std::uint8_t *>(file.data()), file.size());
            auto imported =
                ext == std::string_view(".gltf")
                    ? io::import_generated_botanical_gltf(bytes, "unsupported.export.profile", {},
                                                          assets::sha256(bytes))
                    : io::import_generated_botanical_glb(bytes, "unsupported.export.profile", {},
                                                         assets::sha256(bytes));
            check(!imported, "outward material profile rejected by geometry-only "
                             "botanical importer");
        }
        check(d.serialize() == before, "export does not mutate authored material truth");
        auto reopened = take(project::ProjectDocument::load(path));
        check(reopened.serialize() == before, "saved material source round-trip exact");
        take(io::export_gltf(reopened, root / "reopened.gltf", options));
        check(read(root / "reopened.gltf") == read(root / "material.gltf"),
              "reopened material export deterministic");
        assets::BlobStore store(root / ".carto-assets" / "source-blobs");
        take(store.put(tga, "image/x-tga"));
        io::GltfExportOptions stored{};
        stored.project_path = path;
        take(io::export_gltf(reopened, root / "store.gltf", stored));
        check(read(root / "store.gltf") == read(root / "material.gltf"),
              "digest-addressed reopen pixel hydration");
        auto changed = [&](auto mutate) {
            auto out = c;
            auto m = out.materials().at(10);
            mutate(m.definition);
            m.revision = m.revision.next();
            okay(out.replace_material(m));
            return out;
        };
        rejected(c, root, "missing-pixels", {}, "pixels unavailable");
        auto stale = record;
        stale.revision = stale.revision.next();
        rejected(catalog(stale), root, "stale-decoded-pixels", options, "stale");
        rejected(changed([](auto &m) { m.base_color_factor.x = 2; }), root, "hdr-base", options,
                 "HDR base-color");
        rejected(changed([](auto &m) { m.dielectric_f0 = 1; }), root, "singular-ior", options,
                 "finite IOR");
        rejected(changed([](auto &m) {
                     m.base_color.interpretation = render::TextureInterpretation::linear;
                 }),
                 root, "linear-color", options, "color-space override");
        rejected(changed([](auto &m) {
                     m.occlusion.interpretation = render::TextureInterpretation::srgb;
                 }),
                 root, "srgb-data", options, "color-space override");
        rejected(changed([](auto &m) {
                     m.base_color.channels.rgba[0] = render::TextureChannel::one_minus_red;
                 }),
                 root, "nonlinear-swizzle", options, "sRGB filtering");
        rejected(changed([](auto &m) { m.normal.transform.rotation = .2; }), root, "rotated-normal",
                 options, "tangent-frame bake");
        rejected(changed([](auto &m) { m.normal.channels.rgba[0] = render::TextureChannel::blue; }),
                 root, "normal-swizzle", options, "tangent-space bake");
        rejected(changed([](auto &m) { m.emissive.uv_set = 8; }), root, "mixed-uv", options,
                 "mixed one- and two-UV primitives");
        rejected(changed([](auto &m) {
                     for (auto *r : {&m.base_color, &m.metallic_roughness, &m.normal, &m.occlusion,
                                     &m.emissive})
                         r->uv_set = 99;
                 }),
                 root, "missing-uv", options, "UV");
        auto alternate = changed([](auto &m) {
            m.base_color.channels.rgba = {render::TextureChannel::blue, render::TextureChannel::red,
                                          render::TextureChannel::constant_one,
                                          render::TextureChannel::one_minus_alpha};
            m.normal.normal_convention = render::NormalConvention::opengl_y_plus;
            m.alpha_mode = render::AlphaMode::blended;
        });
        auto alternate_doc = material_scene(alternate, root / "alternate.carto");
        const auto alternate_report =
            take(io::export_gltf(alternate_doc, root / "alternate.gltf", options));
        Payload ap(root / "alternate.gltf");
        auto am = array(member(ap.json, "materials"))[0];
        auto expected = decoded.pixels;
        for (std::size_t k = 0; k < expected.size(); k += 4) {
            expected[k] = decoded.pixels[k + 2];
            expected[k + 1] = decoded.pixels[k];
            expected[k + 2] = 255;
            expected[k + 3] = std::uint8_t(255 - decoded.pixels[k + 3]);
        }
        check(pixels(ap, member(member(am, "pbrMetallicRoughness"), "baseColorTexture")) ==
                  expected,
              "sRGB permutation/constants and linear alpha inversion preserve bytes");
        check(pixels(ap, member(am, "normalTexture")) == decoded.pixels, "OpenGL normals retain Y");
        check(take(core::json::decode_string(member(am, "alphaMode"))) == "BLEND",
              "authored BLEND exported");
        check(std::any_of(alternate_report.warnings.begin(), alternate_report.warnings.end(),
                          [](const auto &w) { return w.find("BLEND") != w.npos; }),
              "unsupported native blended appearance diagnosed");
        // Re-admit the exported PNG as source and compare the full derived artifact.
        auto image = array(member(gltf.json, "images"))[0];
        auto uri = take(core::json::decode_string(member(image, "uri")));
        auto pngbytes = unbase64(
            std::string_view(uri).substr(std::string_view("data:image/png;base64,").size()));
        auto pngrecord = record;
        pngrecord.format = assets::TextureSourceFormat::png;
        pngrecord.content_digest = assets::sha256(pngbytes);
        auto pnglibrary = std::make_shared<production::AuthoringTextureLibrary>();
        okay(pnglibrary->admit(pngrecord, pngbytes));
        auto pngdoc = material_scene(catalog(pngrecord), root / "png-source.carto");
        io::GltfExportOptions pngoptions;
        pngoptions.textures = pnglibrary;
        take(io::export_gltf(pngdoc, root / "png-source.gltf", pngoptions));
        Payload pp(root / "png-source.gltf");
        inspect(pp, decoded.pixels);
        // A default material is valid when no authored regions or omitted UV streams exist.
        auto defaultdoc = material_scene({}, root / "default.carto", false);
        const auto default_report = take(io::export_gltf(defaultdoc, root / "default.gltf"));
        Payload dp(root / "default.gltf");
        const auto default_root = take(core::json::parse_object(dp.json));
        check(core::json::find_member(default_root, "extensionsRequired") != nullptr,
              "export currently marks its preserved dormant-value extension required");
        const auto default_extensions = member(array(member(dp.json, "materials"))[0], "extensions");
        near(scalar(member(default_extensions, "KHR_materials_emissive_strength"), "emissiveStrength"), 0,
             "default dormant emissive strength remains editable");
        const auto default_import = take(io::import_gltf_materials({
            reinterpret_cast<const std::uint8_t*>(dp.json.data()), dp.json.size()}));
        near(default_import.catalog.materials().begin()->second.definition.emissive_strength, 0,
             "default dormant emissive strength survives reimport");
        check(std::none_of(default_report.warnings.begin(), default_report.warnings.end(),
                           [](const auto& warning) { return warning.find("Inactive clearcoat roughness") != std::string::npos; }),
              "unchanged default clearcoat roughness needs no loss warning");
        auto defaultpbr = member(array(member(dp.json, "materials"))[0], "pbrMetallicRoughness");
        near(scalar(defaultpbr, "metallicFactor"), 0,
             "unassigned material retains Cartographer default metallic");
        near(scalar(defaultpbr, "roughnessFactor"), .5,
             "unassigned material retains Cartographer default roughness");
        auto g = constant_graph();
        auto constant = c;
        okay(constant.insert_material_graph(g));
        okay(constant.bind_material_graph(10, g.identity));
        auto graphdoc = material_scene(constant, root / "constant.carto");
        take(io::export_gltf(graphdoc, root / "constant.gltf", options));
        Payload gp(root / "constant.gltf");
        auto graphpbr = member(array(member(gp.json, "materials"))[0], "pbrMetallicRoughness");
        near(scalar(graphpbr, "roughnessFactor"), .31, "constant graph executes roughness output");
        near(std::stod(std::string(array(member(graphpbr, "baseColorFactor"))[0])), .11,
             "constant graph executes color output");
        auto dynamic = g;
        dynamic.nodes[2].kind = project::MaterialGraphNodeKind::parameter_scalar;
        dynamic.nodes[2].parameter_name = "uv.u";
        dynamic.nodes[2].constants = {};
        auto dynamiccat = c;
        okay(dynamiccat.insert_material_graph(dynamic));
        okay(dynamiccat.bind_material_graph(10, dynamic.identity));
        rejected(dynamiccat, root, "dynamic-graph", options, "baking");
        auto baked_options=options;baked_options.graph_bake_resolution=16;
        {
            project::MaterialCatalog optical_catalog;
            okay(optical_catalog.insert_texture(record));
            render::StandardMaterial m;
            m.base_color.asset=record.id; m.base_color.uv_set=7;
            m.base_color.interpretation=render::TextureInterpretation::linear;
            okay(optical_catalog.insert_material({31, "Textured optical graph", m, {}}));
            okay(optical_catalog.insert_assignment({{1,1},31,{}}));
            okay(optical_catalog.insert_assignment({{1,2},31,{}}));
            auto optical_graph=constant_graph();
            project::MaterialGraphNode u;u.id=5;u.kind=project::MaterialGraphNodeKind::parameter_scalar;u.parameter_name="uv.u";
            auto v=u;v.id=6;v.parameter_name="uv.v";
            project::MaterialGraphNode texture;texture.id=7;texture.kind=project::MaterialGraphNodeKind::texture_sample;
            texture.value_type=project::MaterialGraphValueType::color;texture.texture_asset=record.id;texture.uv_set=7;texture.inputs={5,6};
            project::MaterialGraphNode channel;channel.id=8;channel.kind=project::MaterialGraphNodeKind::color_channel;channel.inputs={7};channel.constants[0]=1;
            auto other=channel;other.id=9;other.constants[0]=2;
            optical_graph.nodes.insert(optical_graph.nodes.end(),{u,v,texture,channel,other});
            optical_graph.outputs.transmission=8;optical_graph.outputs.anisotropy=9;
            okay(optical_catalog.insert_material_graph(optical_graph));
            okay(optical_catalog.bind_material_graph(31,optical_graph.identity));
            const auto program=take(production::compile_authoring_material(optical_catalog,31,{},library.get()));
            check(!production::bake_authoring_material(program,16),
                  "8-bit bake refuses graph-varying optical maps");
            const auto bake=take(production::bake_authoring_material16(program,16));
            check(bake.optical_maps[0] && bake.optical_maps[2] && bake.factors.transmission==1 && bake.factors.anisotropy==1,
                  "varying optical outputs become maps instead of center factors");
            auto doc=material_scene(optical_catalog,root/"optical-graph.carto",mesh_fixture(true, 2.0));
            auto receipt=take(io::export_gltf(doc,root/"optical-graph.gltf",baked_options));
            take(io::export_glb(doc,root/"optical-graph.glb",baked_options));
            Payload out(root/"optical-graph.gltf"), out_glb(root/"optical-graph.glb");
            for(auto key:{"materials","images","textures","samplers"})
                check(member(out.json,key)==member(out_glb.json,key),"optical graph GLTF/GLB parity");
            const auto mat=array(member(out.json,"materials"))[0];
            const auto extensions=member(mat,"extensions");
            const auto transmission=member(extensions,"KHR_materials_transmission");
            const auto anisotropy=member(extensions,"KHR_materials_anisotropy");
            near(scalar(transmission,"transmissionFactor"),1,"baked transmission factor");
            near(scalar(anisotropy,"anisotropyStrength"),1,"baked anisotropy factor");
            near(scalar(member(anisotropy,"anisotropyTexture"),"texCoord"),1,
                 "the bake samples TEXCOORD_1 while TEXCOORD_0 carries the tangent domain");
            check(take(core::json::decode_string(member(member(member(anisotropy, "anisotropyTexture"),
                          "extras"), "cartographer_texture_key"))) == "baked-31-0-anisotropy",
                  "baked anisotropy keeps a material-slot identity independent of its encoded PNG");
            const auto mesh = array(member(out.json,"meshes"))[0];
            const auto primitive = array(member(mesh,"primitives"))[0];
            check(!member(member(primitive,"attributes"),"TANGENT").empty(),
                  "the separate bake stream retains the authored tangent domain");
            const auto tr=pixels16(out,member(transmission,"transmissionTexture"));
            const auto an=pixels16(out,member(anisotropy,"anisotropyTexture"));
            for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
                const auto sample=take(program.evaluate({{(x+.5)/16,(y+.5)/16},{1./16,0},{0,1./16}}));
                const auto p=(y*16+x)*4;
                if (std::abs(double(tr[p])/65535-sample.material.transmission) >= 1.0/65535)
                    throw std::runtime_error("baked transmission mismatch at " + std::to_string(x) + "," +
                        std::to_string(y) + ": encoded " + std::to_string(tr[p]) + " expected " +
                        std::to_string(sample.material.transmission));
                check(an[p]==65535 && an[p+1]==32768 && std::abs(double(an[p+2])/65535-sample.material.anisotropy)<1.0/65535,
                      "baked anisotropy direction and strength survive export");
            }
            check(std::any_of(receipt.warnings.begin(),receipt.warnings.end(),[](const auto& warning){return warning.find("RGBA16")!=std::string::npos && warning.find("channel quantization")!=std::string::npos;}),
                  "16-bit material and anisotropy channel quantization is disclosed");
            const auto data=read(root/"optical-graph.gltf");
            const auto imported=take(io::import_gltf_scene({reinterpret_cast<const std::uint8_t*>(data.data()),data.size()}));
            const auto reopened_catalog=take(project::MaterialCatalog::deserialize(imported.materials.catalog.serialize()));
            const auto& imported_material=reopened_catalog.materials().begin()->second.definition;
            check(imported_material.transmission_map && imported_material.anisotropy_map,
                  "reimport retains both optical texture bindings");
            check(reopened_catalog.serialized_schema_version()==9 &&
                  imported_material.anisotropy_tangent_uv()==render::kUv0 &&
                  imported_material.anisotropy_map.uv_set==7,
                  "reopening the catalog keeps the anisotropy tangent frame independent of the map UV");
            production::AuthoringTextureLibrary imported_pixels;
            for(const auto& [id,texture_image]:reopened_catalog.textures())
                okay(imported_pixels.admit(texture_image,imported.materials.encoded_images.at(static_cast<std::size_t>(id-1))));
            const auto restored=take(production::compile_authoring_material(
                reopened_catalog,reopened_catalog.materials().begin()->first,std::nullopt,&imported_pixels));
            check(restored.uv_set()==render::kUv0 && restored.secondary_uv_set()==7,
                  "the reopened material compiles with both authored UV streams");
            const auto outside=material_scene(optical_catalog,root/"optical-graph-outside.carto",
                                              mesh_fixture(true, 0.0, 2.0));
            const auto outside_path=root/"optical-graph-outside.glb";
            const auto outside_bake=io::export_glb(outside,outside_path,baked_options);
            check(!outside_bake && outside_bake.error().message.find("unit tile")!=std::string::npos &&
                  !std::filesystem::exists(outside_path),
                  "the bake rejects out-of-tile TEXCOORD_1 before writing a GLB");
        }
        auto baked_doc=material_scene(dynamiccat,root/"baked.carto");
        const auto source_before_bake=baked_doc.serialize();
        auto baked_report=take(io::export_gltf(baked_doc,root/"baked.gltf",baked_options));
        take(io::export_glb(baked_doc,root/"baked.glb",baked_options));
        check(baked_doc.serialize()==source_before_bake,"graph bake is derived and leaves authoring source intact");
        Payload baked_payload(root/"baked.gltf"),baked_glb(root/"baked.glb");
        for(auto key:{"materials","images","textures","samplers"})
            check(member(baked_payload.json,key)==member(baked_glb.json,key),"baked GLTF/GLB payload agreement");
        check(std::any_of(baked_report.warnings.begin(),baked_report.warnings.end(),[](const auto& w){return w.find("finite-resolution")!=std::string::npos;}),"lossy bake is explicit in export receipt");
        {
            const auto data = read(root/"baked.gltf");
            const auto imported = io::import_gltf_materials({reinterpret_cast<const std::uint8_t*>(data.data()), data.size()});
            // The current importer retains clearcoat and non-mip samplers;
            // it still names the 16-bit legacy-consumer limitation.
            check(static_cast<bool>(imported) && !imported.value().losses.empty(),
                  "16-bit baked material reimports with its precision limitation disclosed");
            const auto& losses = imported.value().losses;
            check(std::any_of(losses.begin(), losses.end(), [](const auto& l) { return l.find("16-bit PNG source is retained") != std::string::npos; }),
                  "the legacy 8-bit consumer limitation is named");
            check(std::any_of(imported.value().catalog.materials().begin(), imported.value().catalog.materials().end(),
                [](const auto& entry) { return bool(entry.second.definition.clearcoat_map); }),
                "the baked clearcoat map survives material reimport");
            check(std::any_of(imported.value().catalog.samplers().begin(), imported.value().catalog.samplers().end(),
                [](const auto& entry) { return entry.second.mip == project::SamplerFilter::none; }),
                "the baked non-mip sampler survives material reimport");
        }
        const auto linear=[](std::uint16_t v){const double s=double(v)/65535;return s<=.04045?s/12.92:std::pow((s+.055)/1.055,2.4);};
        for(unsigned v=0;v<2;++v) {
            auto program=take(production::compile_authoring_material(dynamiccat,10,v?std::optional<project::MaterialVariantId>{20}:std::nullopt,library.get()));
            const auto mat=array(member(baked_payload.json,"materials"))[v];
            const auto pbr=member(mat,"pbrMetallicRoughness");
            const auto color=pixels16(baked_payload,member(pbr,"baseColorTexture"));
            const auto mr=pixels16(baked_payload,member(pbr,"metallicRoughnessTexture"));
            const auto normal=pixels16(baked_payload,member(mat,"normalTexture"));
            const auto ao=pixels16(baked_payload,member(mat,"occlusionTexture"));
            const auto emission=pixels16(baked_payload,member(mat,"emissiveTexture"));
            const auto coat_extension=member(member(mat,"extensions"),"KHR_materials_clearcoat");
            const auto coat=pixels16(baked_payload,member(coat_extension,"clearcoatTexture"));
            const auto coat_factor=scalar(coat_extension,"clearcoatFactor");
            const auto material_extensions = take(core::json::parse_object(member(mat,"extensions")));
            const auto* strength_extension = core::json::find_member(material_extensions,"KHR_materials_emissive_strength");
            const auto strength = strength_extension ? scalar(strength_extension->raw_value,"emissiveStrength") : 1.0;
            for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
                const auto sample=take(program.evaluate({{(x+.5)/16,(y+.5)/16},{1./16,0},{0,1./16}}));const auto at=(y*16+x)*4;
                check(std::abs(linear(color[at])-sample.material.base_color_factor.x)<.005,"baked sRGB color agrees with executable graph");
                check(std::abs(double(color[at+3])/65535-sample.material.base_color_factor.w)<.002,"baked alpha remains linear");
                check(std::abs(double(mr[at+1])/65535-sample.material.roughness)<.002,"UV-varying roughness survives export");
                check(std::abs(double(mr[at+2])/65535-sample.material.metallic)<.002,"baked metallic channel placement");
                check(std::abs(double(normal[at+1])/65535*2-1-sample.tangent_normal.y)<.004,"baked normal handedness agrees with executable normal");
                check(std::abs(double(ao[at])/65535-sample.ambient_occlusion)<.002,"baked AO strength applied once");
                check(std::abs(linear(emission[at])*strength-sample.material.emissive_factor.x*sample.material.emissive_strength)<strength*.005,"baked HDR emission factor applied once");
                check(std::abs(double(coat[at])/65535*coat_factor-sample.material.clearcoat)<.002,"baked clearcoat retained");
            }
        }
        auto invalid_bake=options;invalid_bake.graph_bake_resolution=3;
        rejected(dynamiccat,root,"invalid-bake-budget",invalid_bake,"power of two from 4 through 4096");
        invalid_bake.graph_bake_resolution=2048;
        rejected(dynamiccat,root,"oversized-bake-budget",invalid_bake,"texel or working-memory budget");
        // Both regions share one projection. This exercises the maximum bake
        // without charging duplicate uses against the aggregate texel budget.
        auto single_bake_cat=dynamiccat;
        okay(single_bake_cat.replace_assignment({{1,2},10,std::nullopt}));
        auto high_doc=material_scene(single_bake_cat,root/"high-resolution.carto");
        const auto high_source=high_doc.serialize();
        auto high_options=options;
        high_options.graph_bake_resolution=512;
        const auto high_path=root/"high-resolution.gltf";
        take(io::export_gltf(high_doc,high_path,high_options));
        {
            const auto first=read(high_path);
            take(io::export_gltf(high_doc,high_path,high_options));
            check(read(high_path)==first,"512 graph baking is byte deterministic");
            Payload high_payload(high_path);
            const auto mat=array(member(high_payload.json,"materials"))[0];
            const auto mr=pixels(high_payload,
                member(member(mat,"pbrMetallicRoughness"),"metallicRoughnessTexture"),512);
            check(mr.size()==std::size_t(512)*512*4,"512 bake pixel count");
        }
        high_options.graph_bake_resolution=1024;
        const auto high_report=take(io::export_gltf(high_doc,high_path,high_options));
        check(high_report.materials==1,"shared regions reuse the same 1024 graph bake");
        check(std::count_if(high_report.warnings.begin(),high_report.warnings.end(),
                  [](const auto& w){return w.starts_with("Explicit material graph bake:");})==1,
              "one receipt for one unique material bake");
        check(high_report.embedded_image_bytes<=64ULL*1024*1024,
              "higher-resolution graph bake retains embedded-image budget");
        {
            Payload high_payload(high_path);
            const auto mat=array(member(high_payload.json,"materials"))[0];
            const auto mr=pixels16(high_payload,
                member(member(mat,"pbrMetallicRoughness"),"metallicRoughnessTexture"));
            check(mr.size()==std::size_t(1024)*1024*4,"1024 bake pixel count");
            auto program=take(production::compile_authoring_material(
                single_bake_cat,10,std::nullopt,library.get()));
            check(!production::bake_authoring_material(program,2048),
                  "direct production baker rejects excessive resolution");
            for(const auto point:std::array<std::array<unsigned,2>,5>{{
                    {0,0},{511,511},{512,512},{1023,1023},{137,701}}}) {
                const auto x=point[0],y=point[1];
                const auto sample=take(program.evaluate(
                    {{(x+.5)/1024,(y+.5)/1024},{1./1024,0},{0,1./1024}}));
                const auto at=(std::size_t(y)*1024+x)*4;
                check(std::abs(double(mr[at+1])/65535-sample.material.roughness)<1.0/65535,
                      "1024 roughness samples retain executable graph semantics");
                check(std::abs(double(mr[at+2])/65535-sample.material.metallic)<1.0/65535,
                      "1024 metallic samples retain channel placement");
            }
        }
        check(high_doc.serialize()==high_source,"higher-resolution baking preserves source");
        // A second unique variant cannot consume another 1024 tile. Keep the
        // successful high-resolution artifact when the aggregate budget fails.
        const auto good_high_artifact=read(high_path);
        const auto overflow=io::export_gltf(baked_doc,high_path,high_options);
        check(!overflow&&overflow.error().message.find("texel or working-memory budget")!=std::string::npos,
              "1024 material variants respect aggregate texel budget");
        check(read(high_path)==good_high_artifact,
              "aggregate budget failure preserves the prior good high-resolution export");
        check(baked_doc.serialize()==source_before_bake,
              "aggregate budget failure preserves source document");
        if(argc==3&&std::string_view(argv[1])=="--bake-fixture")return 0;
        auto badbytes = tga;
        badbytes.back() ^= 1;
        okay(library->admit(record, tga));
        check(!library->admit(record, badbytes), "corrupt replacement rejected");
        take(io::export_gltf(d, root / "after-failed-admission.gltf", options));
        check(read(root / "after-failed-admission.gltf") == read(root / "material.gltf"),
              "prior admitted pixels preserved after failed replacement");
        {
            std::ofstream f(store.path_for(record.content_digest),
                            std::ios::binary | std::ios::trunc);
            f << "corrupt";
        }
        auto failed = io::export_gltf(d, root / "store.gltf", stored);
        check(!failed, "corrupt stored blob rejected");
        check(read(root / "store.gltf") == read(root / "material.gltf"),
              "corrupt blob leaves good export unchanged");
        // Exercise multi-block stored DEFLATE with a nonuniform image and
        // independent system PNG decoder.
        auto large = source_tga(129, 129);
        auto lr = record;
        lr.content_digest = assets::sha256(large);
        lr.width = lr.height = 129;
        auto ll = std::make_shared<production::AuthoringTextureLibrary>();
        okay(ll->admit(lr, large));
        auto ld = material_scene(catalog(lr), root / "large.carto");
        io::GltfExportOptions lo;
        lo.textures = ll;
        take(io::export_gltf(ld, root / "large.gltf", lo));
        Payload lp(root / "large.gltf");
        inspect(lp, take(assets::decode_tga_rgba8(large)).pixels);
        {
            project::MaterialCatalog rich_catalog;
            auto rich = take(project::ProjectDocument::create("Whole-scene material budget fixture"));
            const auto rich_path = root / "whole-scene.carto";
            journal::Journal rich_journal(rich_path.string() + ".journal");
            const auto created = rich.serialize();
            static_cast<void>(take(rich_journal.append({{}, rich.revision(), "whole.scene.create",
                {reinterpret_cast<const std::uint8_t *>(created.data()), created.size()}, std::nullopt})));
            auto tx = take(project::ProjectTransaction::begin(rich, rich_journal, "whole.scene.fixture"));
            assets::BlobStore blobs(root / ".carto-assets" / "source-blobs");
            for (unsigned index = 0; index < 17; ++index) {
                auto bytes = budget_source_tga(index);
                auto source = record;
                source.id = 1000 + index;
                source.name = "Whole-scene texture " + std::to_string(index);
                source.content_digest = assets::sha256(bytes);
                source.width = source.height = 1024;
                source.relative_locator = blobs.path_for(source.content_digest)
                    .lexically_relative(blobs.root()).generic_string();
                source.provenance = "Independent synthetic budget fixture";
                static_cast<void>(take(blobs.put(bytes, "image/x-tga")));
                okay(rich_catalog.insert_texture(source));
                render::StandardMaterial material;
                material.base_color.asset = source.id;
                material.base_color.uv_set = 7;
                material.roughness = .5;
                okay(rich_catalog.insert_material({source.id, source.name, material, {}}));
                const auto mesh = take(tx.add_mesh(mesh_fixture(true)));
                const auto object = take(tx.create_object(source.name));
                okay(tx.attach_mesh(object, mesh));
                okay(rich_catalog.insert_assignment({{mesh, 1}, source.id, {}}));
                okay(rich_catalog.insert_assignment({{mesh, 2}, source.id, {}}));
            }
            okay(tx.set_material_catalog(std::move(rich_catalog)));
            static_cast<void>(take(tx.commit("whole.scene.materials")));
            static_cast<void>(take(rich.save_atomic(rich_path)));
            const auto unchanged = rich.serialize();
            io::GltfExportOptions budget{};
            budget.project_path = rich_path;
            auto refused = io::export_gltf(rich, root / "whole-scene-default.gltf", budget);
            std::cerr << "default whole-scene result: " << (refused ? "exported" : refused.error().message) << '\n';
            check(!refused && refused.error().message.find("embedded images exceed 64-image/64-MiB bound") !=
                std::string::npos, "default embedded-image budget must remain explicit");
            budget.embedded_image_limit = 256;
            budget.embedded_image_byte_limit = 512ULL * 1024ULL * 1024ULL;
            const auto report = take(io::export_gltf(rich, root / "whole-scene.gltf", budget));
            check(report.images == 17 && report.embedded_image_bytes > 64ULL * 1024ULL * 1024ULL,
                  "whole-scene mode must preserve all 17 full-resolution source images");
            Payload whole(root / "whole-scene.gltf");
            check(array(member(whole.json, "images")).size() == 17, "whole-scene glTF image count");
            const auto materials = array(member(whole.json, "materials"));
            const auto textured = std::find_if(materials.begin(), materials.end(), [](const auto& candidate) {
                return candidate.find("\"baseColorTexture\"") != std::string_view::npos;
            });
            check(textured != materials.end(), "whole-scene glTF must contain a textured material");
            auto expected_tga = budget_source_tga(0);
            check(pixels(whole, member(member(*textured, "pbrMetallicRoughness"), "baseColorTexture")) ==
                take(assets::decode_tga_rgba8(expected_tga)).pixels,
                  "per-material cache release must preserve exact source pixels");
            check(rich.serialize() == unchanged, "export must not mutate the editable source");
            budget.source_z_up = true;
            static_cast<void>(take(io::export_gltf(rich, root / "whole-scene-z-up.gltf", budget)));
            Payload converted(root / "whole-scene-z-up.gltf");
            check(converted.json.find("\"source_frame\":\"right_handed_z_up\"") != std::string_view::npos &&
                converted.json.find("\"matrix\":[1,0,0,0,0,0,-1,0,0,1,0,0,0,0,0,1]") != std::string_view::npos,
                "explicit source frame preserves local transforms beneath a world-level Y-up conversion");
            check(converted.json.find("\"cartographer_object_id\"") != std::string_view::npos &&
                rich.serialize() == unchanged, "source hierarchy identities and editable source survive frame conversion");
            budget.embedded_image_limit = 0;
            check(!io::export_gltf(rich, root / "whole-scene-invalid.gltf", budget),
                  "zero embedded-image budget must fail closed");
        }
        std::cout << "PASS material channels, regions/variants/UV, embedded "
                     "PNG/system decode, transforms/samplers, constant graphs, "
                     "reopen and failure-atomic diagnostics\nartifacts="
                  << root.string() << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
