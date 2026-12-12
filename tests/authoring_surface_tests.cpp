#include "authoring_surface_fixture.hpp"
#include <algorithm>
#include <carto/attributes/uv.hpp>
#include <carto/core/filesystem.hpp>
#include <carto/io/texture_png.hpp>
#include <carto/production/authoring_material_bake.hpp>
#include <carto/ui/ui.hpp>
#ifdef CARTO_AUTHORING_MASKED_FUR_GPU
#include <carto/d3d12/authoring_viewport.hpp>
#endif
#include <cmath>
#include <iostream>
#include <limits>
#include <source_location>

namespace {
using Kind = project::MaterialGraphNodeKind;
using Type = project::MaterialGraphValueType;
using Program = production::AuthoringMaterialProgram;
void near(double actual, double expected, double tolerance = 1e-10,
          std::source_location location = std::source_location::current()) {
    if (std::abs(actual - expected) > tolerance)
        throw std::runtime_error("surface sample mismatch: " + std::to_string(actual) +
                                 " expected " + std::to_string(expected) + " at line " +
                                 std::to_string(location.line()));
}
project::MaterialCatalog mapped_catalog(const Pixels &p, render::TextureRef ref = {}) {
    auto catalog = fixture().document.material_catalog();
    okay(catalog.insert_texture(p.record));
    auto material = catalog.materials().at(1);
    material.definition.base_color_factor = {1, 1, 1, 1};
    ref.asset = p.record.id;
    material.definition.base_color = ref;
    material.revision = material.revision.next();
    okay(catalog.replace_material(material));
    return catalog;
}
void replace(project::MaterialCatalog &c, const render::StandardMaterial &m) {
    auto asset = c.materials().at(1);
    asset.definition = m;
    asset.revision = asset.revision.next();
    okay(c.replace_material(asset));
}
Program compile(const project::MaterialCatalog &c, const production::AuthoringTextureLibrary &l) {
    return take(production::compile_authoring_material(c, 1, {}, &l));
}
production::AuthoringMaterialSample at(const Program &p, double u, double v = 0.5,
                                       core::Vec2d dx = {}, core::Vec2d dy = {}) {
    return take(p.evaluate({{u, v}, dx, dy}));
}
void sampling_and_failure_atomicity() {
    auto p = pixels(1, 2, 1, {{0, 0, 0, 255}, {255, 255, 255, 255}});
    production::AuthoringTextureLibrary l;
    okay(l.admit(p.record, p.encoded));
    auto c = mapped_catalog(p);
    auto program = compile(c, l);
    near(at(program, .5).material.base_color_factor.x,
         .5); // linear-light bilinear, not sRGB .5 decoded
    auto mip = at(program, .23, .5, {2, 0}, {0, 2});
    near(mip.material.base_color_factor.x, std::pow((188.0 / 255 + .055) / 1.055, 2.4));
    check(program.texture_bytes() == 12 && l.resident_bytes() == 20,
          "decoded and mip budgets counted separately");
    auto malformed = p.encoded;
    malformed.pop_back();
    check(!l.admit(p.record, malformed), "truncated replacement fails");
    auto wrong = p.record;
    wrong.width = 3;
    check(!l.admit(wrong, p.encoded), "wrong extent fails");
    wrong = p.record;
    wrong.content_digest = assets::sha256(malformed);
    check(!l.admit(wrong, p.encoded), "wrong digest fails");
    near(at(compile(c, l), .5).material.base_color_factor.x, .5);
    auto changed = pixels(1, 2, 1, {{255, 0, 0, 255}, {255, 0, 0, 255}});
    changed.record.revision = p.record.revision.next();
    okay(l.admit(changed.record, changed.encoded));
    check(!production::compile_authoring_material(c, 1, {}, &l),
          "old authored source cannot silently use replacement");
    near(at(program, .5).material.base_color_factor.x,
         .5); // old immutable program remains safe
    c = mapped_catalog(changed);
    near(at(compile(c, l), .5).material.base_color_factor.x, 1);
    check(!program.evaluate({{std::numeric_limits<double>::infinity(), 0}, {}, {}}),
          "nonfinite UV rejected");
    check(!program.evaluate({{1e7, 0}, {}, {}}), "coordinate bound enforced");
}
void fur_base_occlusion_uses_the_authored_binding() {
    const auto p = pixels(32U, 2U, 1U, {{255, 63, 0, 255}, {0, 127, 0, 255}});
    production::AuthoringTextureLibrary library;
    okay(library.admit(p.record, p.encoded));
    auto catalog = mapped_catalog(p);
    auto material = catalog.materials().at(1).definition;
    material.occlusion = material.base_color;
    material.occlusion.interpretation = render::TextureInterpretation::linear;
    material.occlusion.channels.rgba[0] = render::TextureChannel::green;
    material.occlusion.transform.scale.x = -1.0;
    material.occlusion_strength = 0.5;
    replace(catalog, material);
    const auto sampled = take(production::rasterize_authoring_occlusion(catalog, material, 2U, 1U, library));
    const std::vector<std::uint8_t> expected{191, 191, 191, 255, 159, 159, 159, 255};
    check(sampled == expected, "fur skin AO raster follows the transform, remapped channel and strength");
    const auto program = compile(catalog, library);
    near(at(program, .25, .5, {.5, 0}, {0, 1}).ambient_occlusion, 191.0 / 255.0);
    production::AuthoringTextureLibrary missing;
    check(!production::rasterize_authoring_occlusion(catalog, material, 2U, 1U, missing),
          "a missing source cannot silently contribute unoccluded skin");
}

void anisotropic_minification_preserves_magnification() {
    auto p = pixels(30, 8, 1, {{0, 0, 0, 255}, {255, 255, 255, 255},
        {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255},
        {255, 255, 255, 255}, {0, 0, 0, 255}});
    production::AuthoringTextureLibrary library;
    okay(library.admit(p.record, p.encoded));
    auto catalog = mapped_catalog(p);
    project::SamplerIntent sampler;
    sampler.id = 30;
    sampler.name = "Nearest footprint test";
    sampler.minification = sampler.magnification = sampler.mip = project::SamplerFilter::nearest;
    okay(catalog.insert_sampler(sampler));
    auto material = catalog.materials().at(1).definition;
    material.base_color.sampler = sampler.id;
    replace(catalog, material);
    const auto program = compile(catalog, library);
    near(at(program, .5, .5, {.5, 0}, {0, .01}).material.base_color_factor.x, 0);
    near(at(program, .125, .5, {.1, 0}, {}).material.base_color_factor.x, 1);
    check(!program.evaluate({{.5, .5}, {1e8, 0}, {}}),
          "oversized anisotropic tap coordinates fail before texel conversion");

    auto wide = pixels(31, 1, 1, {{0, 0, 0, 255}});
    wide.encoded.resize(18 + 4096 * 4, 0);
    wide.encoded[12] = 0;
    wide.encoded[13] = 16;
    wide.record.width = 4096;
    wide.record.content_digest = assets::sha256(wide.encoded);
    production::AuthoringTextureLibrary wide_library;
    okay(wide_library.admit(wide.record, wide.encoded));
    const auto wide_program = compile(mapped_catalog(wide), wide_library);
    check(!wide_program.evaluate({{300000, .5}, {}, {}}),
          "4K texture coordinates cannot overflow GPU signed texel addressing");
}
void masked_fur_mips_retain_coverage_and_exclude_matte_color() {
    // One red fiber over invisible white pixels. An ordinary box filter
    // makes the fiber disappear and leaks the hidden white into its color.
    auto p = pixels(101, 4, 1, {{255,0,0,255}, {255,255,255,0},
                               {255,255,255,0}, {255,255,255,0}});
    production::AuthoringTextureLibrary library;
    okay(library.admit(p.record,p.encoded));
    auto catalog = mapped_catalog(p);
    const auto opaque = compile(catalog,library);
    const auto original = take(opaque.gpu_packet()).maps[0];
    const auto original_digest = original->artifact_digest;
    auto material = catalog.materials().at(1).definition;
    material.alpha_mode = render::AlphaMode::masked;
    material.alpha_cutoff = .63;
    replace(catalog,material);
    const auto encoded_catalog = catalog.serialize();
    const auto masked = compile(catalog,library);
    check(catalog.serialize() == encoded_catalog,"masked mip compilation mutated the catalog");
    // Equal four-texel derivatives select the coarse coverage-preserving mip.
    // A one-axis footprint instead uses the newer bounded anisotropic path.
    const auto sample = at(masked,.25,.5,{1,0},{0,4}).material;
    near(at(masked,.25,.5,{1,0}).material.base_color_factor.w,.25);
    near(at(masked,.125,.5,{.01,0},{0,.01}).material.base_color_factor.w,1);
    check(sample.base_color_factor.w >= material.alpha_cutoff,
        "minified masked fur lost all coverage");
    near(sample.base_color_factor.x,1);
    near(sample.base_color_factor.y,0);
    near(sample.base_color_factor.z,0);
    const auto masked_chain = take(masked.gpu_packet()).maps[0];
    check(masked_chain->algorithm == assets::kRgba8MaskedColorMipAlgorithm,
        "masked products did not declare their actual filter algorithm");
    const auto restored = take(assets::deserialize_rgba8_mip_chain(
        take(assets::serialize_rgba8_mip_chain(*masked_chain))));
    check(restored.artifact_digest == masked_chain->artifact_digest &&
        restored.levels.back().pixels == masked_chain->levels.back().pixels,
        "masked derived mip pixels/provenance did not round-trip");
    check(masked_chain->source.digest == p.record.content_digest &&
        masked_chain->levels[0].pixels == original->levels[0].pixels,
        "mask preparation changed level-zero source pixels or provenance");
    check(masked_chain->artifact_digest != original_digest &&
        original->artifact_digest == original_digest,
        "masked and opaque derivations aliased a cache product");
    check(at(opaque,.25,.5,{1,0},{0,4}).material.base_color_factor.y > .7,
        "masked preparation changed an existing opaque program");
#ifdef CARTO_AUTHORING_MASKED_FUR_GPU
    auto f = fixture();
    mutate(f.document,[&](auto& tx){okay(tx.replace_mesh(f.front_mesh,uv_triangle(9)));});
    auto native_catalog = catalog;
    auto native_material = material;
    // Isolate matte color from the BRDF's otherwise white specular lobe.
    native_material.dielectric_f0 = 0;
    native_material.base_color.uv_set = 9;
    native_material.base_color.transform.scale = {256,256};
    replace(native_catalog,native_material);
    auto native_opaque_catalog = native_catalog;
    auto native_opaque_material = native_material;
    native_opaque_material.alpha_mode = render::AlphaMode::opaque;
    replace(native_opaque_catalog,native_opaque_material);
    set_materials(f.document,native_opaque_catalog);
    auto view = request(f);
    view.textures = take(library.snapshot());
    auto gpu = take(d3d12::AuthoringViewport::create());
    const auto native_opaque = take(gpu->render(f.document,view)).image;
    set_materials(f.document,native_catalog);
    const auto cpu = take(production::render_authoring_viewport(f.document,view));
    const auto native = take(gpu->render(f.document,view)).image;
    const auto pixel = center(cpu);
    check(cpu.objects[pixel] == f.front && native.objects[pixel] == f.front,
        "minified fiber coverage/depth identity differs on CPU/native GPU");
    check(cpu.linear_hdr[pixel].x > 5*cpu.linear_hdr[pixel].y &&
        native.linear_hdr[pixel].x > 5*native.linear_hdr[pixel].y,
        "invisible white matte contaminated the minified native fiber color");
    for (std::size_t channel=0;channel<3;++channel)
        check(std::abs(int(cpu.display_rgba8[pixel*4+channel])-
                       int(native.display_rgba8[pixel*4+channel])) <= 2,
            "CPU/native GPU masked-fiber shading disagree");
    set_materials(f.document,std::move(native_opaque_catalog));
    const auto native_opaque_again = take(gpu->render(f.document,view)).image;
    check(native_opaque_again.display_rgba8 == native_opaque.display_rgba8,
        "masked preparation polluted native texture-cache reuse by an opaque material");
#endif
    material.alpha_cutoff=.25;
    replace(catalog,material);
    const auto lower = take(compile(catalog,library).gpu_packet()).maps[0];
    check(lower->artifact_digest != masked_chain->artifact_digest,
        "different alpha cutoffs reused the wrong mip derivation");
    material.alpha_cutoff=0;
    replace(catalog,material);
    check(take(compile(catalog,library).gpu_packet()).maps[0]->artifact_digest == original_digest,
        "zero cutoff must preserve the unmasked source path");
    material.alpha_cutoff=.63;
    material.base_color_factor.w=.5;
    replace(catalog,material);
    check(at(compile(catalog,library),.25,.5,{1,0},{0,4}).material.base_color_factor.w < .63,
        "mip preparation invented coverage for an entirely rejected material");
    material.alpha_cutoff=.25;
    replace(catalog,material);
    check(at(compile(catalog,library),.25,.5,{1,0},{0,4}).material.base_color_factor.w >= .25,
        "coverage derivation ignored the material alpha factor");
    check(catalog.serialize() != encoded_catalog,
        "test did not exercise authored alpha-factor changes");
    const auto graph = authoring_graph_fixture();
    okay(catalog.insert_material_graph(graph));
    okay(catalog.bind_material_graph(1,graph.identity));
    check(take(compile(catalog,library).gpu_packet()).maps[0]->artifact_digest == original_digest,
        "a graph-bound alpha path was silently reclassified as a direct mask");
    const auto transparent = pixels(102,2,1,{{255,255,255,100},{255,0,255,0}});
    okay(library.admit(transparent.record,transparent.encoded));
    auto invisible_catalog = mapped_catalog(transparent);
    auto invisible_material = invisible_catalog.materials().at(1).definition;
    invisible_material.alpha_mode = render::AlphaMode::masked;
    invisible_material.alpha_cutoff = .63;
    replace(invisible_catalog,invisible_material);
    const auto invisible_program = compile(invisible_catalog,library);
    const auto invisible = at(invisible_program,.5,.5,{1,0},{0,2}).material;
    near(invisible.base_color_factor.w,0);
    near(at(invisible_program,.5,.5,{1,0}).material.base_color_factor.w,50.0/255.0);
    const auto decoded = take(assets::decode_texture_rgba8(p.encoded));
    check(!assets::generate_rgba8_mips(decoded,
        {assets::TextureSemantic::base_color,assets::ColorSpace::srgb,false,161,true}),
        "masked color filtering without declared coverage was admitted");
    check(!assets::generate_rgba8_mips(decoded,
        {assets::TextureSemantic::normal,assets::ColorSpace::linear,true,161,true}),
        "masked color filtering was allowed to corrupt normal-map vectors");
    check(!library.prepare(p.record,assets::TextureSemantic::base_color,assets::ColorSpace::srgb,std::uint8_t{0}),
        "invalid zero coverage cutoff was cached");
    check(original->artifact_digest == original_digest,
        "failed mask preparation changed an existing immutable product");
}
void sampler_identity_transform_and_data() {
    auto p = pixels(2, 2, 1, {{128, 64, 32, 255}, {255, 128, 64, 255}});
    production::AuthoringTextureLibrary l;
    okay(l.admit(p.record, p.encoded));
    auto c = mapped_catalog(p);
    project::SamplerIntent sampler;
    sampler.id = 7;
    sampler.name = "Independent nearest";
    sampler.minification = sampler.magnification = sampler.mip = project::SamplerFilter::nearest;
    okay(c.insert_sampler(sampler));
    auto m = c.materials().at(1).definition;
    m.base_color.sampler = 7;
    m.base_color.uv_set = 9;
    replace(c, m);
    auto program = compile(c, l);
    check(program.uv_set() == 9, "UV identity retained rather than first layer");
    near(at(program, 1.25).material.base_color_factor.x,
         std::pow((128.0 / 255 + .055) / 1.055, 2.4));
    sampler.id = 8;
    sampler.address_u = project::SamplerAddressMode::clamp_to_edge;
    okay(c.insert_sampler(sampler));
    m.base_color.sampler = 8;
    replace(c, m);
    near(at(compile(c, l), 1.25).material.base_color_factor.x, 1);
    sampler.id = 9;
    sampler.address_u = project::SamplerAddressMode::mirrored_repeat;
    okay(c.insert_sampler(sampler));
    m.base_color.sampler = 9;
    replace(c, m);
    near(at(compile(c, l), 1.25).material.base_color_factor.x, 1);
    m.base_color.interpretation = render::TextureInterpretation::linear;
    m.base_color.transform.offset = {.5, 0};
    replace(c, m);
    near(at(compile(c, l), .25).material.base_color_factor.x, 1);
    m.base_color.transform = {};
    m.base_color.channels.rgba[0] = render::TextureChannel::one_minus_green;
    replace(c, m);
    near(at(compile(c, l), .25).material.base_color_factor.x, 1 - 64.0 / 255);
    m.metallic_roughness = m.base_color;
    m.metallic_roughness.interpretation = render::TextureInterpretation::srgb;
    replace(c, m);
    check(!production::compile_authoring_material(c, 1, {}, &l), "data sRGB binding rejected");
    m.metallic_roughness.interpretation = render::TextureInterpretation::linear;
    m.metallic_roughness.channels = {};
    m.roughness = .8;
    m.metallic = .5;
    replace(c, m);
    auto data = at(compile(c, l), .25).material;
    near(data.roughness, .8 * 64 / 255);
    near(data.metallic, .5 * 32 / 255);
    m.metallic_roughness.uv_set = 1;
    replace(c, m);
    const auto two_uv = compile(c, l);
    check(two_uv.uv_set() == 9 && two_uv.secondary_uv_set() == 1,
          "two UV identities remain distinct");
    m.occlusion = m.metallic_roughness;
    m.occlusion.uv_set = 3;
    replace(c, m);
    check(!production::compile_authoring_material(c, 1, {}, &l), "a third UV set fails explicitly");
}
project::MaterialGraph surface_graph(std::uint64_t texture = 0, std::uint64_t uv = 1) {
    auto g = authoring_graph_fixture();
    g.identity = "materials/surface/reference";
    project::MaterialGraphNode u;
    u.id = 15;
    u.kind = Kind::parameter_scalar;
    u.parameter_name = "uv.u";
    auto v = u;
    v.id = 16;
    v.parameter_name = "uv.v";
    g.nodes.push_back(u);
    g.nodes.push_back(v);
    g.outputs.roughness = 15;
    if (texture) {
        project::MaterialGraphNode t;
        t.id = 17;
        t.kind = Kind::texture_sample;
        t.value_type = Type::color;
        t.texture_asset = texture;
        t.uv_set = uv;
        t.inputs = {15, 16};
        g.nodes.push_back(t);
        g.outputs.base_color = 17;
    }
    return g;
}
void executable_uv_graphs() {
    auto p = pixels(3, 1, 1, {{128, 64, 32, 255}});
    production::AuthoringTextureLibrary l;
    okay(l.admit(p.record, p.encoded));
    auto c = mapped_catalog(p);
    auto g = surface_graph(3);
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    auto program = compile(c, l);
    auto sampled = at(program, .35).material;
    near(sampled.roughness, .35);
    near(sampled.base_color_factor.x, std::pow((128.0 / 255 + .055) / 1.055, 2.4));
    check(!production::resolve_authoring_material(c, 1),
          "constant GPU compatibility resolver rejects surface graph");
    g.nodes[1].constants[0] = .8;
    okay(c.replace_material_graph(g));
    auto stale = production::compile_authoring_material(c, 1, {}, &l);
    check(!stale && stale.error().code == core::ErrorCode::stale_data,
          "surface graph requires explicit digest rebind");
    okay(c.bind_material_graph(1, g.identity));
    auto roundtrip = take(project::MaterialCatalog::deserialize(c.serialize()));
    near(at(compile(roundtrip, l), .35).material.roughness, .35);
    auto m = c.materials().at(1).definition;
    m.emissive = m.base_color;
    replace(c, m);
    check(!production::compile_authoring_material(c, 1, {}, &l),
          "ambiguous color/emission semantic binding fails");
    m.emissive = {};
    m.base_color.uv_set = 9;
    replace(c, m);
    check(!production::compile_authoring_material(c, 1, {}, &l),
          "graph UV binding cannot silently follow another set");
    c = fixture().document.material_catalog();
    g = surface_graph();
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    auto uv = take(production::compile_authoring_material(c, 1));
    near(at(uv, .2).material.roughness, .2);
    near(at(uv, .8).material.roughness, .8);
    check(uv.uv_set() == render::kUv0, "untextured UV builtins explicitly select UV0");
}
void varying_optical_graphs() {
    auto c = fixture().document.material_catalog();
    auto g = surface_graph();
    g.outputs.roughness = 8;
    g.outputs.transmission = 15;
    g.outputs.anisotropy = 16;
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    auto program = take(production::compile_authoring_material(c, 1));
    auto sample = at(program, .2, .7).material;
    near(sample.transmission, .2);
    near(sample.anisotropy, .7);
    const auto packet = take(program.gpu_packet());
    check(packet.words[0][0] == 9 && packet.words[27][0] >= 0 &&
              packet.words[27][1] >= 0 && packet.words[27][2] == 0 &&
              packet.words[27][3] == 0,
          "varying optical outputs use bounded v9 registers");
    auto reopened = take(project::MaterialCatalog::deserialize(c.serialize()));
    const auto restored = take(production::compile_authoring_material(reopened, 1));
    sample = at(restored, .8, .3).material;
    near(sample.transmission, .8);
    near(sample.anisotropy, .3);
    check(!restored.evaluate({{1.2, .3}, {}, {}}),
          "out-of-range optical graph output is rejected");
}
void texture_driven_optical_graphs() {
    auto p = pixels(83, 1, 1, {{51, 102, 153, 204}});
    production::AuthoringTextureLibrary library;
    okay(library.admit(p.record, p.encoded));
    auto c = mapped_catalog(p);
    auto material = c.materials().at(1).definition;
    material.base_color.interpretation = render::TextureInterpretation::linear;
    replace(c, material);
    auto g = surface_graph(83);
    project::MaterialGraphNode channel;
    channel.id = 18; channel.kind = Kind::color_channel;
    channel.value_type = Type::scalar; channel.inputs = {17}; channel.constants[0] = 1;
    g.nodes.push_back(channel); g.outputs.transmission = 18;
    channel.id = 19; channel.constants[0] = 2;
    g.nodes.push_back(channel); g.outputs.anisotropy = 19;
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    auto program = compile(c, library);
    auto sample = at(program, .5).material;
    near(sample.transmission, 102.0 / 255);
    near(sample.anisotropy, 153.0 / 255);
    const auto packet = take(program.gpu_packet());
    check(packet.words[0][0] == 9, "channel graph requires GPU packet v9");
    auto reopened = take(project::MaterialCatalog::deserialize(c.serialize()));
    sample = at(compile(reopened, library), .5).material;
    near(sample.transmission, 102.0 / 255);
    near(sample.anisotropy, 153.0 / 255);
    g.revision = g.revision.next();
    g.nodes.back().constants[0] = 3;
    okay(c.replace_material_graph(g));
    const auto stale = production::compile_authoring_material(c, 1, {}, &library);
    check(!stale && stale.error().code == core::ErrorCode::stale_data,
          "channel edit requires explicit graph digest rebind");
    okay(c.bind_material_graph(1, g.identity));
    sample = at(compile(c, library), .5).material;
    near(sample.transmission, 102.0 / 255);
    near(sample.anisotropy, 204.0 / 255);
}
void masked_raster_normal_and_reopen() {
    auto f = fixture();
    mutate(f.document, [&](auto &tx) { okay(tx.replace_mesh(f.front_mesh, uv_triangle())); });
    auto p = pixels(4, 2, 1, {{255, 0, 0, 0}, {255, 0, 0, 255}});
    auto library = std::make_shared<production::AuthoringTextureLibrary>();
    okay(library->admit(p.record, p.encoded));
    auto c = f.document.material_catalog();
    okay(c.insert_texture(p.record));
    auto m = c.materials().at(1).definition;
    m.base_color = {4, 9};
    m.alpha_mode = render::AlphaMode::masked;
    replace(c, m);
    set_materials(f.document, c);
    auto r = request(f);
    r.textures = library;
    auto image = take(production::render_authoring_viewport(f.document, r));
    const std::size_t left = 40 * 64 + 26, right = 40 * 64 + 38;
    check(image.objects[left] == f.back && image.objects[right] == f.front,
          "masked texels preserve rear depth and picking identities");
    auto loaded = take(project::ProjectDocument::deserialize(f.document.serialize()));
    check(take(production::render_authoring_viewport(loaded, r)).display_rgba8 ==
              image.display_rgba8,
          "reopen preserves textured raster");
    check(!production::render_authoring_viewport(f.document, request(f)),
          "missing decoded pixels fail visibly");
    const auto root = std::filesystem::temp_directory_path() /
                      ("cartographer-surface-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    const auto path = root / "textured.carto";
    assets::BlobStore store(root / ".carto-assets" / "source-blobs");
    static_cast<void>(take(store.put(p.encoded, "image/x-tga")));
    static_cast<void>(take(f.document.save_atomic(path)));
    application::ApplicationSession session;
    ui::UiController controller(session);
    static_cast<void>(take(controller.dispatch(application::OpenProjectAction{path})));
    const auto live_request = request(f); // application must load verified source bytes itself
    const auto native_request = take(session.prepare_authoring_viewport_request(
        live_request, session.snapshot().project_revision));
    check(bool(native_request.textures),
          "native request receives the same digest-verified source library");
    check(!session.prepare_authoring_viewport_request(live_request,
                                                      session.snapshot().project_revision.next()),
          "native texture admission rejects stale project revision");
    auto live =
        take(session.render_authoring_viewport(live_request, session.snapshot().project_revision));
    check(live.display_rgba8 == image.display_rgba8,
          "session loads digest-addressed texture pixels on reopen");
    auto snapshot = session.snapshot();
    auto edited = m;
    edited.base_color.transform.offset = {.5, 0};
    static_cast<void>(take(controller.dispatch(application::UpdateMaterialAction{
        snapshot.project_revision, 1, snapshot.materials.front().revision, edited})));
    const auto changed =
        take(session.render_authoring_viewport(live_request, session.snapshot().project_revision));
    check(changed.objects[left] == f.front && changed.objects[right] == f.back,
          "texture-transform edit updates mask and picking");
    static_cast<void>(take(controller.dispatch(application::UndoAction{})));
    check(take(session.render_authoring_viewport(live_request, session.snapshot().project_revision))
                  .display_rgba8 == image.display_rgba8,
          "textured undo restores appearance");
    static_cast<void>(take(controller.dispatch(application::RedoAction{})));
    static_cast<void>(take(controller.dispatch(application::SaveProjectAction{std::nullopt})));
    application::ApplicationSession reopened;
    ui::UiController reopened_ui(reopened);
    static_cast<void>(take(reopened_ui.dispatch(application::OpenProjectAction{path})));
    check(
        take(reopened.render_authoring_viewport(live_request, reopened.snapshot().project_revision))
                .display_rgba8 == changed.display_rgba8,
        "textured edit/redo/save/reopen preserves appearance");
    auto n = pixels(5, 1, 1, {{128, 220, 220, 255}});
    okay(library->admit(n.record, n.encoded));
    okay(c.insert_texture(n.record));
    m.base_color = {};
    m.alpha_mode = render::AlphaMode::opaque;
    m.normal = {5, 9};
    replace(c, m);
    set_materials(f.document, c);
    const auto dx = at(compile(c, *library), .5);
    check(dx.normal_mapped && dx.tangent_normal.y < 0, "DirectX green points negative tangent Y");
    m.normal.normal_convention = render::NormalConvention::opengl_y_plus;
    replace(c, m);
    set_materials(f.document, c);
    const auto gl = at(compile(c, *library), .5);
    near(gl.tangent_normal.y, -dx.tangent_normal.y);
    near(gl.tangent_normal.z, dx.tangent_normal.z);
    for (const core::Vec3d scale : {core::Vec3d{2, .5, 1}, core::Vec3d{-2, .5, 1}}) {
        r.transform_overrides[f.front] = {{}, {}, scale};
        const auto transformed = take(production::render_authoring_viewport(f.document, r));
        check(transformed.objects[center(transformed)] == f.front,
              "nonuniform/mirrored normal mapped raster retains hit");
        check(transformed.linear_hdr[center(transformed)].finite(),
              "transformed normal-map radiance remains finite");
        const auto tangent_normal = gl.tangent_normal;
        const core::Vec3d expected_normal{scale.x < 0 ? -tangent_normal.x : tangent_normal.x,
                                          -tangent_normal.y, tangent_normal.z};
        const auto expected = take(render::evaluate_pbr_reference(
            gl.material, {expected_normal, {0, 0, 1}}, {{0, 0, 1}, {8, 8, 8}}));
        near(transformed.linear_hdr[center(transformed)].x, expected.hdr_color.x);
        near(transformed.linear_hdr[center(transformed)].y, expected.hdr_color.y);
    }
}
void perspective_uv_raster() {
    auto f = fixture();
    mutate(f.document,
           [&](auto &tx) { okay(tx.replace_mesh(f.front_mesh, uv_triangle(1, true))); });
    auto c = f.document.material_catalog();
    auto g = authoring_graph_fixture();
    g.nodes[0].kind = Kind::constant_color;
    g.nodes[0].parameter_name.clear();
    g.nodes[0].constants = {0, 0, 0, 1};
    g.nodes[1].constants = {1, 0, 0, 1};
    g.nodes[2].kind = Kind::parameter_scalar;
    g.nodes[2].parameter_name = "uv.u";
    g.nodes[2].constants = {};
    g.outputs.emissive = 4;
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    set_materials(f.document, c);
    project::PresentationCatalog presentation;
    auto camera = f.document.presentation_catalog().cameras().at(f.camera);
    camera.projection = project::CameraProjection::perspective;
    okay(presentation.insert_camera(camera));
    mutate(f.document, [&](auto &tx) { okay(tx.set_presentation_catalog(presentation)); });
    auto r = request(f);
    auto image = take(production::render_authoring_viewport(f.document, r));
    const std::array<core::Vec3d, 3> projected{take(image.view.project({-1, -1, 0}, 64, 64)),
                                               take(image.view.project({1, -1, -1}, 64, 64)),
                                               take(image.view.project({0, 1, 0}, 64, 64))};
    unsigned compared = 0;
    double max_affine_error = 0;
    for (unsigned y = 0; y < 64; ++y)
        for (unsigned x = 0; x < 64; ++x) {
            const auto index = y * 64 + x;
            if (image.objects[index] != f.front)
                continue;
            // Independent area-coordinate formula, followed by homogeneous division.
            const auto &a = projected[0];
            const auto &b = projected[1];
            const auto &d = projected[2];
            const auto denominator = (b.y - d.y) * (a.x - d.x) + (d.x - b.x) * (a.y - d.y);
            const double wa =
                ((b.y - d.y) * (x + .5 - d.x) + (d.x - b.x) * (y + .5 - d.y)) / denominator;
            const double wb =
                ((d.y - a.y) * (x + .5 - d.x) + (a.x - d.x) * (y + .5 - d.y)) / denominator;
            const double wc = 1 - wa - wb;
            const double u = (wb / 4 + .5 * wc / 3) / (wa / 3 + wb / 4 + wc / 3);
            near(image.linear_hdr[index].x, u, 2e-12);
            near(image.linear_hdr[index].y, 0);
            max_affine_error = std::max(max_affine_error, std::abs(u - (wb + .5 * wc)));
            ++compared;
        }
    check(compared > 100 && max_affine_error > .02,
          "perspective test distinguishes rational UV interpolation from affine "
          "shortcut");
}
void gpu_packet_contract() {
    auto c = fixture().document.material_catalog();
    auto glass = c.materials().at(1).definition;
    glass.transmission = .8;
    glass.ior = 1.52;
    glass.thickness = .003;
    glass.attenuation_distance = .01;
    glass.attenuation_color = {.7, .4, .2};
    glass.anisotropy = .6;
    glass.anisotropy_rotation = .7;
    replace(c, glass);
    auto g = surface_graph();
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    const auto program = take(production::compile_authoring_material(c, 1));
    const auto packet = take(program.gpu_packet());
    check(packet.words.size() % 32 == 0 && packet.words[0][0] == 9 && packet.words[0][3] <= 32,
          "native packet version, row alignment and register bound");
    check(packet.words.size() * 16 <= 7168, "bounded native packet payload");
    near(packet.words[24][0], .8, 1e-6);
    near(packet.words[24][1], 1.52, 1e-6);
    near(packet.words[24][2], .003, 1e-6);
    near(packet.words[24][3], .01, 1e-6);
    near(packet.words[25][0], .7, 1e-6);
    near(packet.words[25][1], .4, 1e-6);
    near(packet.words[25][2], .2, 1e-6);
    near(packet.words[25][3], .6, 1e-6);
    near(packet.words[26][0], .7, 1e-6);
    // Decode the packed register machine independently of the CPU graph's
    // node-ID evaluator. This catches last-use reuse and output-register bugs.
    for (float u : {.1F, .3F, .7F, .9F}) {
        std::array<std::array<float, 4>, 32> regs{};
        for (unsigned i = 0; i < unsigned(packet.words[0][1]); ++i) {
            const auto code = packet.words[56 + i * 3], slots = packet.words[57 + i * 3];
            std::array<float, 4> value{};
            const unsigned op = unsigned(code[0]), dest = unsigned(slots[0]);
            if (op < 2)
                value = packet.words[58 + i * 3];
            else if (op == 2 || op == 3) {
                const auto &m = packet.material;
                switch (unsigned(code[2])) {
                case 0:
                    value = {float(m.base_color_factor.x), float(m.base_color_factor.y),
                             float(m.base_color_factor.z), float(m.base_color_factor.w)};
                    break;
                case 1:
                    value = {float(m.emissive_factor.x * m.emissive_strength),
                             float(m.emissive_factor.y * m.emissive_strength),
                             float(m.emissive_factor.z * m.emissive_strength), 1};
                    break;
                case 2:
                    value[0] = float(m.base_color_factor.w);
                    break;
                case 3:
                    value[0] = float(m.roughness);
                    break;
                case 4:
                    value[0] = float(m.metallic);
                    break;
                case 5:
                    value[0] = float(m.dielectric_f0);
                    break;
                case 6:
                    value[0] = float(m.clearcoat);
                    break;
                case 7:
                    value[0] = float(m.clearcoat_roughness);
                    break;
                case 8:
                    value[0] = u;
                    break;
                case 9:
                    value[0] = .5F;
                    break;
                }
            } else {
                const auto a = regs[unsigned(slots[1])], b = regs[unsigned(slots[2])];
                const float weight = op == 8 ? regs[unsigned(slots[3])][0] : 0;
                for (unsigned j = 0; j < (code[1] == 0 ? 1U : 4U); ++j)
                    value[j] = op == 6   ? a[j] + b[j]
                               : op == 7 ? a[j] * b[j]
                                         : a[j] * (1 - weight) + b[j] * weight;
            }
            regs[dest] = value;
        }
        const auto result = at(program, u).material;
        const auto outputs = packet.words[1];
        near(regs[unsigned(outputs[0])][0], result.base_color_factor.x, 1e-6);
        near(regs[unsigned(outputs[1])][0], result.base_color_factor.w, 1e-6);
        near(regs[unsigned(outputs[2])][0], result.roughness, 1e-6);
        near(regs[unsigned(outputs[3])][0], result.metallic, 1e-6);
    }
    std::reverse(g.nodes.begin(), g.nodes.end());
    okay(c.replace_material_graph(g));
    check(take(take(production::compile_authoring_material(c, 1)).gpu_packet()).digest ==
              packet.digest,
          "source vector order does not perturb GPU packet");
    const auto pressure = [](unsigned constants) {
        auto graph = surface_graph();
        graph.nodes.clear();
        graph.outputs = {};
        project::MaterialGraphNode color;
        color.id = 1;
        color.kind = Kind::constant_color;
        color.value_type = Type::color;
        color.constants = {.5, .5, .5, 1};
        graph.nodes.push_back(color);
        const auto scalar = [&](unsigned id, double v) {
            project::MaterialGraphNode n;
            n.id = id;
            n.constants[0] = v;
            graph.nodes.push_back(n);
        };
        scalar(2, 1);
        scalar(3, 0);
        scalar(6, .01);
        project::MaterialGraphNode uv;
        uv.id = 5;
        uv.kind = Kind::parameter_scalar;
        uv.parameter_name = "uv.u";
        graph.nodes.push_back(uv);
        for (unsigned i = 0; i < constants; ++i)
            scalar(10 + i, 1);
        std::uint64_t previous = 10;
        for (unsigned i = 1; i < constants; ++i) {
            project::MaterialGraphNode n;
            n.id = 100 + i;
            n.kind = Kind::add;
            n.inputs = {previous, 10U + i};
            graph.nodes.push_back(n);
            previous = n.id;
        }
        project::MaterialGraphNode output;
        output.id = 200;
        output.kind = Kind::multiply;
        output.inputs = {previous, 6};
        graph.nodes.push_back(output);
        graph.outputs.base_color = 1;
        graph.outputs.alpha = 2;
        graph.outputs.metallic = 3;
        graph.outputs.roughness = 200;
        return graph;
    };
    for (unsigned count : {26U, 34U}) {
        auto catalog = fixture().document.material_catalog();
        auto graph = pressure(count);
        okay(catalog.insert_material_graph(graph));
        okay(catalog.bind_material_graph(1, graph.identity));
        const auto compiled = take(production::compile_authoring_material(catalog, 1));
        near(at(compiled, .5).material.roughness, count * .01);
        const auto packed = compiled.gpu_packet();
        check(bool(packed) == (count == 26),
              "GPU register pressure accepted/rejected independently of CPU execution");
    }
    auto p = pixels(81, 1, 1, {{128, 64, 32, 255}});
    production::AuthoringTextureLibrary library;
    okay(library.admit(p.record, p.encoded));
    c = mapped_catalog(p);
    g = surface_graph(81);
    okay(c.insert_material_graph(g));
    okay(c.bind_material_graph(1, g.identity));
    const auto textured = take(compile(c, library).gpu_packet());
    check(textured.maps[0] && textured.maps[0]->color_space == assets::ColorSpace::srgb &&
              textured.words[4][0] == 1,
          "native packet retains typed sRGB mip source");
    check((unsigned(textured.words[0][2]) & 1) != 0,
          "explicit graph sample suppresses double base-color multiplication");
    auto snapshot = c.serialize();
    auto bad = p.encoded;
    bad.pop_back();
    check(!library.admit(p.record, bad), "packet source failed replacement rejects");
    check(c.serialize() == snapshot &&
              take(compile(c, library).gpu_packet()).digest == textured.digest,
          "failed admission retains prior good GPU packet and authored source");
}
void authored_anisotropy_map_controls_the_review_highlight() {
    auto f = fixture();
    mutate(f.document, [&](auto& tx) { okay(tx.replace_mesh(f.front_mesh, uv_triangle(9U))); });
    const auto along_u = pixels(83U, 1U, 1U, {{255, 128, 200, 255}});
    const auto along_v = pixels(84U, 1U, 1U, {{128, 255, 200, 255}});
    const auto neutral = pixels(85U, 1U, 1U, {{128, 128, 255, 255}});
    auto catalog = f.document.material_catalog();
    auto library = std::make_shared<production::AuthoringTextureLibrary>();
    for (const auto* source : {&along_u, &along_v, &neutral}) {
        okay(catalog.insert_texture(source->record));
        okay(library->admit(source->record, source->encoded));
    }
    auto material = catalog.materials().at(1U).definition;
    material.base_color_factor = {0.6, 0.6, 0.6, 1.0};
    material.metallic = 1.0;
    material.roughness = .35;
    material.anisotropy = .9;
    material.anisotropy_rotation = .1;
    material.anisotropy_map = {along_u.record.id, 9U};
    material.anisotropy_map.interpretation = render::TextureInterpretation::linear;
    replace(catalog, material);
    const auto program = compile(catalog, *library);
    const auto sample = at(program, .5);
    near(sample.material.anisotropy, .9 * 200.0 / 255.0);
    near(sample.material.anisotropy_rotation, .1 + std::atan2(1.0 / 255.0, 1.0));
    check(!sample.material.anisotropy_map && program.anisotropy_mapping() && program.uv_set() == 9U,
          "anisotropy sampler resolves strength, direction and the exact tangent UV identity");
    const auto packet = take(program.gpu_packet());
    check(packet.words[0][0] == 9 && packet.words[36][0] == 1 &&
              packet.maps[production::kAuthoringAnisotropyMapSlot] &&
              packet.maps[production::kAuthoringAnisotropyMapSlot]->color_space == assets::ColorSpace::linear,
          "the directional map uses the v9 linear data binding");
    check(!production::bake_authoring_material(program, 4U),
          "a six-map bake must refuse to flatten direction to one sample");
    check(!production::compile_authoring_material(catalog, 1U),
          "missing decoded anisotropy data refuses viewport compilation");
    const auto skin = take(production::rasterize_authoring_anisotropy(catalog, material, 1U, 1U, library.get()));
    check(skin.size() == 4U && skin[0] == 254U && skin[1] == 141U && skin[2] == 180U && skin[3] == 255U,
          "the fur source resolves the existing angle and strength before adding a new layer");

    auto graph_catalog = catalog;
    const auto graph = surface_graph();
    okay(graph_catalog.insert_material_graph(graph));
    okay(graph_catalog.bind_material_graph(1U, graph.identity));
    const auto mapped_graph = take(compile(graph_catalog, *library).gpu_packet());
    auto plain_material = material;
    plain_material.anisotropy_map = {};
    replace(graph_catalog, plain_material);
    const auto plain_graph = take(compile(graph_catalog, *library).gpu_packet());
    const auto instruction_words = std::size_t(plain_graph.words[0][1]) * 3U;
    check(instruction_words != 0 && plain_graph.words[0][0] == 9 && mapped_graph.words[0][0] == 9 &&
              mapped_graph.words[0][1] == plain_graph.words[0][1] &&
              mapped_graph.words.size() >= 56U + instruction_words &&
              plain_graph.words.size() >= 56U + instruction_words &&
              std::equal(plain_graph.words.begin() + 56U, plain_graph.words.begin() + static_cast<std::ptrdiff_t>(56U + instruction_words),
                         mapped_graph.words.begin() + 56U),
          "v9 keeps the program instructions intact with an anisotropy map");

    auto view = request(f);
    view.textures = library;
    constexpr double half_light_angle = .28;
    view.transform_overrides[f.light].rotation = {0.0, std::sin(half_light_angle), 0.0, std::cos(half_light_angle)};
    set_materials(f.document, catalog);
    const auto cpu_u = take(production::render_authoring_viewport(f.document, view));
#ifdef CARTO_AUTHORING_MASKED_FUR_GPU
    auto gpu = take(d3d12::AuthoringViewport::create());
    const auto native_u = take(gpu->render(f.document, view)).image;
#endif
    material.anisotropy_map.asset = along_v.record.id;
    replace(catalog, material);
    const auto other = at(compile(catalog, *library), .5);
    near(other.material.anisotropy, sample.material.anisotropy);
    near(other.material.anisotropy_rotation, .1 + std::atan2(1.0, 1.0 / 255.0));
    set_materials(f.document, catalog);
    const auto cpu_v = take(production::render_authoring_viewport(f.document, view));
    const auto pixel = center(cpu_u);
    check(cpu_u.objects[pixel] == f.front && cpu_v.objects[pixel] == f.front &&
              cpu_u.linear_hdr[pixel].x > cpu_v.linear_hdr[pixel].x,
          "rotating the same lobe by its authored texture changes the CPU review highlight");
#ifdef CARTO_AUTHORING_MASKED_FUR_GPU
    const auto native_v = take(gpu->render(f.document, view)).image;
    check(native_u.objects[pixel] == f.front && native_v.objects[pixel] == f.front &&
              native_u.linear_hdr[pixel].x > native_v.linear_hdr[pixel].x,
          "native review samples the same orientation through the non-UV0 tangent frame");
#endif
    material.anisotropy_map.asset = neutral.record.id;
    replace(catalog, material);
    near(at(compile(catalog, *library), .5).material.anisotropy, 0.0);
}

void strand_axes_filter_before_interpolation() {
    auto catalog = fixture().document.material_catalog();
    const auto reversed = pixels(91U, 2U, 1U, {{255, 128, 200, 255}, {0, 127, 200, 255}});
    const auto crossed = pixels(92U, 2U, 1U, {{255, 128, 200, 255}, {127, 255, 200, 255}});
    const auto sparse = pixels(93U, 2U, 1U, {{255, 128, 200, 255}, {127, 255, 0, 255}});
    production::AuthoringTextureLibrary library;
    for (const auto* source : {&reversed, &crossed, &sparse}) {
        okay(catalog.insert_texture(source->record));
        okay(library.admit(source->record, source->encoded));
    }
    auto material = catalog.materials().at(1U).definition;
    material.anisotropy = 0.9;
    material.anisotropy_rotation = 0.1;
    material.anisotropy_map = {reversed.record.id, 9U};
    replace(catalog, material);

    const double strength = 0.9 * 200.0 / 255.0;
    auto program = compile(catalog, library);
    const auto midpoint = at(program, 0.5);
    near(midpoint.material.anisotropy, strength);
    near(midpoint.material.anisotropy_rotation, 0.1 + std::atan2(1.0 / 255.0, 1.0));
    near(at(program, 0.5, 0.5, {0.75, 0}, {0, 1.5}).material.anisotropy, strength);

    material.anisotropy_map.asset = crossed.record.id;
    replace(catalog, material);
    near(at(compile(catalog, library), 0.5).material.anisotropy, 0.0);

    material.anisotropy_map.asset = sparse.record.id;
    replace(catalog, material);
    const auto half_covered = at(compile(catalog, library), 0.5);
    near(half_covered.material.anisotropy, strength * 0.5);
    near(half_covered.material.anisotropy_rotation, midpoint.material.anisotropy_rotation);
}

void fur_material_raster_accepts_a_full_2k_canvas() {
    const auto catalog = fixture().document.material_catalog();
    const auto& material = catalog.materials().at(1U).definition;
    constexpr auto size = biological::FurCoatTexture::kMaxExtent;
    const auto skin = take(production::rasterize_authoring_base_color16(catalog, material, size, size, nullptr));
    check(skin.size() == std::size_t{size} * size * 4U && skin.back() == 65535U,
          "a full 2K canvas samples opaque skin at publication precision");
    check(!production::rasterize_authoring_fur_data16(catalog, material, size + 1U, size,
              assets::TextureSemantic::metallic_roughness, nullptr) &&
          !production::rasterize_authoring_base_color(catalog, material, size, size, nullptr),
          "oversize fur data and the legacy 8-bit raster bounds still refuse");
}

#ifdef _WIN32
void fur_coat_review_and_apply_preserve_sub_byte_coverage() {
    auto f = fixture();
    mutate(f.document, [&](auto& transaction) { okay(transaction.replace_mesh(f.front_mesh, uv_triangle(9U))); });
    const auto root = std::filesystem::temp_directory_path() / ("cartographer-fur-rgba16-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    struct RemoveFixture {
        std::filesystem::path root;
        ~RemoveFixture() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    const auto path = root / "coat.carto";
    std::vector<std::uint16_t> skin;
    for (std::size_t i = 0U; i < 16U * 16U; ++i) skin.insert(skin.end(), {1U, 100U, 400U, 32767U});
    const auto skin_png = take(io::encode_rgba16_png(16U, 16U, skin));
    assets::BlobStore store(root / ".carto-assets" / "source-blobs");
    const auto skin_blob = take(store.put(skin_png, "image/png"));
    project::TextureSourceRecord skin_source;
    skin_source.id = 700U;
    skin_source.name = "High precision skin";
    skin_source.content_digest = skin_blob.digest;
    skin_source.format = assets::TextureSourceFormat::png;
    skin_source.relative_locator = store.path_for(skin_blob.digest).lexically_relative(root).generic_string();
    skin_source.width = skin_source.height = 16U;
    skin_source.provenance = "fur precision fixture";
    auto catalog = f.document.material_catalog();
    okay(catalog.insert_texture(skin_source));
    auto material = catalog.materials().at(1U).definition;
    material.base_color = {skin_source.id, 9U};
    material.base_color_factor = {1.0, 1.0, 1.0, 1.0};
    material.alpha_mode = render::AlphaMode::masked;
    material.alpha_cutoff = 0.0001;
    replace(catalog, material);
    set_materials(f.document, catalog);
    static_cast<void>(take(f.document.save_atomic(path)));
    application::ApplicationSession session;
    ui::UiController controller(session);
    static_cast<void>(take(controller.dispatch(application::OpenProjectAction{path})));
    const auto snapshot = session.snapshot();
    const auto& mesh = f.document.meshes().at(f.front_mesh);
    const auto surface = project::canonical_mesh_snapshot_digest(mesh);
    const auto guide = take(biological::prepare_artistic_fur_coat_guides(surface, 9U, 16U, 16U));
    biological::FurUvStrand strand;
    strand.id = 1U;
    strand.path = {{0.42, 0.62}, {0.58, 0.62}};
    strand.opacity = 0.0006;
    strand.tip_width_texels = 1.0;
    application::FurCoatMaterialRequest request;
    request.target = {f.front, f.front_mesh, mesh.revision(), snapshot.project_generation, snapshot.project_revision};
    request.mode = biological::FurCoatGuideMode::artistic;
    request.expected_authoring_digest = guide.authoring_digest;
    request.expected_surface_digest = surface;
    request.region = 1U;
    request.uv_set = 9U;
    request.width = request.height = 16U;
    request.material = 1U;
    request.material_revision = catalog.materials().at(1U).revision;
    request.underfur = guide.underfur;
    request.guard_hair = guide.guard_hair;
    request.underfur_strands.push_back(strand);
    request.guard_strands.push_back(strand);
    request.gutter_texels = 1U;
    request.relief_strength = 1.0;
    request.layer_roughness = application::FurLayerRoughness{0.61, 0.43};
    request.layer_occlusion = biological::FurLayerOcclusion{1.0, 1.0};
    request.layer_anisotropy = biological::FurLayerAnisotropy{1.0, 1.0};

    const auto review = take(session.review_fur_coat_material(request));
    const auto composite = take(assets::decode_png_rgba16(review.material_coat_png16));
    bool has_sub_byte_coverage = false;
    for (std::size_t i = 3U; i < composite.pixels.size(); i += 4U) {
        check(review.texture.coat_rgba[i] == 0U, "fixture stays below the first nonzero 8-bit alpha code");
        has_sub_byte_coverage |= composite.pixels[i] > 0U;
    }
    check(has_sub_byte_coverage, "review encodes fine strand coverage in the padded RGBA16 composite");
    const auto normals = take(assets::decode_png_rgba16(review.material_normal_png16));
    const auto roughness = take(assets::decode_png_rgba16(review.material_metallic_roughness_png16));
    const auto occlusion = take(assets::decode_png_rgba16(review.material_occlusion_png16));
    const auto anisotropy = take(assets::decode_png_rgba16(review.material_anisotropy_png16));
    bool relief_visible = false, roughness_precise = false, occlusion_visible = false, axis_visible = false;
    for (std::size_t i = 0U; i < normals.pixels.size(); i += 4U) {
        relief_visible |= normals.pixels[i] != 32768U || normals.pixels[i + 1U] != 32768U;
        roughness_precise |= roughness.pixels[i + 1U] % 257U != 0U;
        occlusion_visible |= occlusion.pixels[i] < 65535U;
        axis_visible |= anisotropy.pixels[i + 2U] > 0U && anisotropy.pixels[i + 2U] < 128U;
    }
    check(relief_visible && roughness_precise && occlusion_visible && axis_visible,
        "the faint layers retain relief, roughness, occlusion and direction beyond 8-bit precision");

    const auto opened_skin = take(application::decode_fur_guide_skin(skin_png, 16U, 16U));
    check(opened_skin.rgba.empty() && opened_skin.rgba16 == skin, "new external skin retains the original 16-bit samples");
    const auto legacy_pixels = take(assets::decode_texture_rgba8(skin_png)).pixels;
    const auto legacy = take(application::decode_fur_guide_skin(skin_png, 16U, 16U, assets::sha256(legacy_pixels)));
    check(legacy.rgba == legacy_pixels && legacy.rgba16.empty() &&
        !application::decode_fur_guide_skin(skin_png, 16U, 16U, assets::sha256(std::span<const std::uint8_t>{})),
        "an old skin digest selects only the original RGBA8 decode and a foreign digest is refused");
    auto derived = request;
    derived.derive_skin_from_material = true;
    const auto derived_review = take(session.review_fur_coat_material(derived));
    check(derived_review.skin_source_texture == skin_source.content_digest && derived_review.skin_png16 == skin_png &&
        std::equal(skin.begin(), skin.begin() + 4U, derived_review.texture.coat_rgba16.begin()),
        "material-derived skin preserves exact dark color and alpha on a texel without strands");

    auto orbit_review = take(session.begin_fur_coat_mesh_review(derived));
    const application::FurCoatPreviewOptions first_angle{0.0, 0.9, true}, second_angle{0.4, 0.9, false};
    const auto first = take(session.render_fur_coat_comparison(orbit_review, first_angle));
    const auto expected_second = take(session.render_fur_coat_comparison(derived, derived_review.review_digest, second_angle));
    check(first.original.visible_region_pixels > 0U && orbit_review.coat().review_digest == derived_review.review_digest,
        "the orbit review starts from the exact baked coat");
    application::ApplicationSession other_session;
    const auto foreign = other_session.render_fur_coat_comparison(orbit_review, second_angle);
    check(!foreign && foreign.error().code == core::ErrorCode::stale_data,
        "a different session cannot render the cached review");

    // Extended-length paths, as the store itself uses: a deep project root
    // puts the blob past MAX_PATH.
    std::error_code io_error;
    const auto skin_path = core::native_io_path(store.path_for(skin_blob.digest), io_error);
    auto hidden_path = skin_path;
    hidden_path += ".fixture-held";
    std::filesystem::rename(skin_path, hidden_path);
    auto cached = session.render_fur_coat_comparison(orbit_review, second_angle);
    const auto fresh = session.render_fur_coat_comparison(derived, derived_review.review_digest, second_angle);
    std::filesystem::rename(hidden_path, skin_path);
    const auto second = take(std::move(cached));
    check(!fresh && second.original.image.display_rgba8 == expected_second.original.image.display_rgba8 &&
        second.coat.image.display_rgba8 == expected_second.coat.image.display_rgba8 &&
        session.snapshot().project_revision == snapshot.project_revision,
        "orbit uses retained admitted pixels, matches the fresh path, and cannot edit the project");

    biological::FurCoatTextureRequest guide_request{guide.authoring_digest, surface, 16U, 16U,
        {guide.underfur, request.underfur_strands}, {guide.guard_hair, request.guard_strands},
        {}, biological::FurCoatGuideMode::artistic, 9U};
    guide_request.skin_rgba16 = skin;
    request.painted_strokes[0U] = {1U};
    request.painted_strokes[1U] = {1U};
    const auto saved_guide = take(biological::encode_fur_coat_guides(guide_request,
        {request.painted_strokes[0U], request.painted_strokes[1U]}));
    const auto reopened_guide = take(biological::decode_fur_coat_guides(saved_guide));
    request.skin_rgba16 = take(application::decode_fur_guide_skin(skin_png, 16U, 16U, reopened_guide.skin_digest)).rgba16;
    request.painted_strokes = reopened_guide.painted_strokes;
    request.expected_strand_input_digest = assets::sha256(saved_guide);
    const auto external_review = take(session.review_fur_coat_material(request));
    check(external_review.texture.strand_source_bytes == saved_guide && external_review.skin_png16 == skin_png,
        "a reopened painted guide reproduces its exact grouped bytes and pinned skin");
    auto missing_group = request;
    missing_group.painted_strokes[0U].clear();
    check(!session.review_fur_coat_material(missing_group), "changing painted grouping invalidates the saved guide digest");

    auto stale = external_review.review_digest;
    stale.bytes.front() ^= 1U;
    check(!controller.dispatch(application::ApplyFurCoatMaterialAction{request, stale, "precision fixture"}) &&
        session.snapshot().project_revision == snapshot.project_revision,
        "a mismatched review digest cannot publish the high-precision maps");
    static_cast<void>(take(controller.dispatch(application::ApplyFurCoatMaterialAction{
        request, external_review.review_digest, "retain fine strand coverage"})));
    const auto stale_orbit = session.render_fur_coat_comparison(orbit_review, second_angle);
    check(!stale_orbit && stale_orbit.error().code == core::ErrorCode::stale_data,
        "applying a material invalidates a comparison at the previous project revision");
    static_cast<void>(take(controller.dispatch(application::SaveProjectAction{std::nullopt})));
    const auto reopened = take(project::ProjectDocument::load(path));
    const auto& published = reopened.material_catalog();
    const auto& assignment = published.assignments().at({f.front_mesh, 1U});
    const auto id = published.materials().at(assignment.material).definition.base_color.asset;
    const auto& source = published.textures().at(id);
    check(published.textures().size() == 8U && source.format == assets::TextureSourceFormat::png &&
        take(store.read(source.content_digest)) == external_review.material_coat_png16 &&
        source.provenance.find(";skin16=" + skin_blob.digest.hex()) != std::string::npos,
        "the reopened material binds the exact reviewed PNG, retains maps and archives the 16-bit skin");
    const auto& saved_material = published.materials().at(assignment.material).definition;
    const auto verify = [&](const render::TextureRef& binding, const std::vector<std::uint8_t>& png) {
        const auto& record = published.textures().at(binding.asset);
        return binding.interpretation == render::TextureInterpretation::linear &&
            record.format == assets::TextureSourceFormat::png && take(store.read(record.content_digest)) == png;
    };
    check(verify(saved_material.normal, external_review.material_normal_png16) &&
        verify(saved_material.metallic_roughness, external_review.material_metallic_roughness_png16) &&
        verify(saved_material.occlusion, external_review.material_occlusion_png16) &&
        verify(saved_material.anisotropy_map, external_review.material_anisotropy_png16),
        "publication binds the exact reviewed 16-bit data bytes with linear interpretation");
    for (const auto& [asset, record] : published.textures()) {
        static_cast<void>(asset);
        check(record.format == assets::TextureSourceFormat::png &&
            take(assets::inspect_texture_source(take(store.read(record.content_digest)))).bit_depth == 16U,
            "each published fur color asset retains 16-bit source precision");
    }
}
#endif

void optical_texture_maps_require_pixels_and_are_evaluated() {
    auto catalog = fixture().document.material_catalog();
    const auto source = pixels(82, 1, 1, {{255, 128, 64, 255}});
    okay(catalog.insert_texture(source.record));
    auto material = catalog.materials().at(1).definition;
    material.transmission = .8;
    material.thickness = .01;
    material.anisotropy = .5;
    replace(catalog, material);
    check(bool(production::compile_authoring_material(catalog, 1)),
          "scalar-only v5 material remains executable");
    production::AuthoringTextureLibrary admitted;
    okay(admitted.admit(source.record, source.encoded));
    // Missing pixels fail closed; admitted maps affect the sampled channels.
    const std::array refs{&render::StandardMaterial::transmission_map,
                          &render::StandardMaterial::thickness_map};
    for (std::size_t i = 0; i < refs.size(); ++i) {
        auto with_map = material;
        (with_map.*refs[i]).asset = source.record.id;
        replace(catalog, with_map);
        const auto missing = production::compile_authoring_material(catalog, 1);
        const auto available = production::compile_authoring_material(catalog, 1, {}, &admitted);
        check(!missing && missing.error().message.find("texture pixels are not admitted") != std::string::npos,
              "missing optical pixels fail explicitly");
        check(bool(available), "admitted optical pixels compile");
        const auto sampled = at(available.value(), .5).material;
        if (i == 0) near(sampled.transmission, .8);
        else near(sampled.thickness, .01 * 128.0 / 255.0);
    }
}
} // namespace
int main() {
    try {
        sampling_and_failure_atomicity();
        fur_base_occlusion_uses_the_authored_binding();
        anisotropic_minification_preserves_magnification();
        masked_fur_mips_retain_coverage_and_exclude_matte_color();
        fur_material_raster_accepts_a_full_2k_canvas();
#ifdef _WIN32
        fur_coat_review_and_apply_preserve_sub_byte_coverage();
#endif
        sampler_identity_transform_and_data();
        executable_uv_graphs();
        varying_optical_graphs();
        texture_driven_optical_graphs();
        masked_raster_normal_and_reopen();
        perspective_uv_raster();
        gpu_packet_contract();
        authored_anisotropy_map_controls_the_review_highlight();
        strand_axes_filter_before_interpolation();
        optical_texture_maps_require_pixels_and_are_evaluated();
        std::cout << "authoring surface CPU: linear sampling/mips, sampler/UV "
                     "identity, failure atomicity, executable UV/texture graphs, "
                     "mask/depth/picking, normal conventions and reopen passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
