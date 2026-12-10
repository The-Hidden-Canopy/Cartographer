#include <carto/assets/blob_store.hpp>
#include <carto/attributes/layer.hpp>
#include <carto/attributes/set.hpp>
#include <carto/attributes/uv.hpp>
#include <carto/geometry/mesh.hpp>
#include <carto/journal/journal.hpp>
#include <carto/project/material_catalog.hpp>
#include <carto/project/project.hpp>
#include <carto/project/transaction.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

carto::assets::Sha256Digest digest(std::string_view value) {
    return carto::assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
}

class TempDirectory final {
public:
    TempDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::current_path() /
            ("cartographer-material-catalog-tests-" + std::to_string(stamp));
        std::filesystem::create_directories(path_);
    }

    ~TempDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

carto::geometry::EditableMesh make_two_region_mesh(
    std::uint32_t first_region = 3U,
    std::uint32_t second_region = 9U) {
    using namespace carto;
    geometry::EditableMesh mesh;
    require(static_cast<bool>(mesh.insert_bulk(
                {{geometry::VertexId{1U}, {0.0, 0.0, 0.0}},
                 {geometry::VertexId{2U}, {1.0, 0.0, 0.0}},
                 {geometry::VertexId{3U}, {1.0, 1.0, 0.0}},
                 {geometry::VertexId{4U}, {0.0, 1.0, 0.0}}},
                {{geometry::FaceId{1U},
                  {geometry::VertexId{1U}, geometry::VertexId{2U},
                   geometry::VertexId{3U}}},
                 {geometry::FaceId{2U},
                  {geometry::VertexId{1U}, geometry::VertexId{3U},
                   geometry::VertexId{4U}}}})),
        "two-region mesh topology is valid");

    attributes::AttributeSet attributes({
        {attributes::AttributeDomain::corner, 6U},
        {attributes::AttributeDomain::face, 2U},
    });
    require(static_cast<bool>(attributes.add_layer(attributes::AttributeLayer{
                {"uv0.corners", attributes::AttributeDomain::corner,
                 attributes::AttributeType::vec2},
                {core::Vec2d{0.0, 0.0}, core::Vec2d{1.0, 0.0},
                 core::Vec2d{1.0, 1.0}, core::Vec2d{0.0, 0.0},
                 core::Vec2d{1.0, 1.0}, core::Vec2d{0.0, 1.0}}})),
        "two-region mesh owns explicit UV0 corners");
    require(static_cast<bool>(attributes.add_layer(attributes::AttributeLayer{
                {"condition.material_region", attributes::AttributeDomain::face,
                 attributes::AttributeType::uint32},
                {first_region, second_region}})),
        "two-region mesh owns stable authored material-region identities");
    attributes::UvSetTable uv_sets;
    require(static_cast<bool>(uv_sets.add(attributes::UvSetDescriptor{
                1U, "UV0", "uv0.corners", true, true, false, 1U})),
        "two-region mesh declares the UV set used by material bindings");
    require(static_cast<bool>(mesh.set_attribute_payload(
                std::move(attributes), std::move(uv_sets))),
        "two-region mesh accepts its source attributes");
    require(static_cast<bool>(mesh.validate()), "two-region mesh validates");
    return mesh;
}

carto::render::MaterialAsset material_fixture(
    carto::render::MaterialId id,
    std::string name,
    bool bind_shared_texture) {
    using namespace carto;
    render::MaterialAsset material;
    material.id = id;
    material.name = std::move(name);
    material.revision = core::Revision{1U};
    material.definition.roughness = id == 71U ? 0.42 : 0.76;
    if (bind_shared_texture) {
        material.definition.base_color.asset = 501U;
        material.definition.base_color.uv_set = 1U;
        material.definition.base_color.sampler = 31U;
        material.definition.base_color.interpretation =
            render::TextureInterpretation::srgb;
        material.definition.metallic_roughness.asset = 501U;
        material.definition.metallic_roughness.uv_set = 1U;
        material.definition.metallic_roughness.sampler = 31U;
        material.definition.metallic_roughness.interpretation =
            render::TextureInterpretation::linear;
        material.definition.metallic_roughness.channels.rgba = {
            render::TextureChannel::blue,
            render::TextureChannel::green,
            render::TextureChannel::constant_zero,
            render::TextureChannel::constant_one,
        };
    }
    return material;
}

carto::project::MaterialGraph material_graph_fixture() {
    using namespace carto;
    project::MaterialGraph graph;
    graph.identity = "materials/workshop/paint";
    graph.revision = core::Revision{3U};
    const auto scalar = [](std::uint64_t id, double value) {
        project::MaterialGraphNode node;
        node.id = id;
        node.kind = project::MaterialGraphNodeKind::constant_scalar;
        node.value_type = project::MaterialGraphValueType::scalar;
        node.constants[0] = value;
        return node;
    };
    project::MaterialGraphNode texture_sample;
    texture_sample.id = 3U;
    texture_sample.kind = project::MaterialGraphNodeKind::texture_sample;
    texture_sample.value_type = project::MaterialGraphValueType::color;
    texture_sample.texture_asset = 501U;
    texture_sample.inputs = {1U, 2U};
    project::MaterialGraphNode unknown;
    unknown.id = 7U;
    unknown.kind = project::MaterialGraphNodeKind::unsupported;
    unknown.value_type = project::MaterialGraphValueType::scalar;
    unknown.unsupported_identity = "unmapped-noise";
    graph.nodes = {
        std::move(unknown), scalar(6U, 0.15), scalar(5U, 0.45), scalar(4U, 1.0),
        std::move(texture_sample), scalar(2U, 0.25), scalar(1U, 0.75),
    };
    graph.outputs.base_color = 3U;
    graph.outputs.alpha = 4U;
    graph.outputs.roughness = 5U;
    graph.outputs.metallic = 6U;
    return graph;
}

carto::project::MaterialCatalog catalog_fixture(std::uint64_t mesh_asset) {
    using namespace carto;
    project::MaterialCatalog catalog;
    require(static_cast<bool>(catalog.insert_texture(project::TextureSourceRecord{
                .id = 501U,
                .name = "Shared workshop surface",
                .relative_locator = "textures/workshop-shared.png",
                .content_digest = digest("workshop-shared-image"),
                .format = assets::TextureSourceFormat::png,
                .width = 1024U,
                .height = 1024U,
                .provenance = "workshop-fixture/source-v1",
                .revision = core::Revision{1U},
            })),
        "texture source enters catalog");
    require(static_cast<bool>(catalog.insert_sampler(project::SamplerIntent{
                .id = 31U,
                .name = "Workshop repeat linear",
                .address_u = project::SamplerAddressMode::repeat,
                .address_v = project::SamplerAddressMode::repeat,
                .address_w = project::SamplerAddressMode::clamp_to_edge,
                .minification = project::SamplerFilter::linear,
                .magnification = project::SamplerFilter::linear,
                .mip = project::SamplerFilter::linear,
                .revision = core::Revision{1U},
            })),
        "sampler intent enters catalog");
    require(static_cast<bool>(catalog.insert_material(
                material_fixture(71U, "Painted shell", true))),
        "painted material enters catalog");
    require(static_cast<bool>(catalog.insert_material(
                material_fixture(72U, "Rubber grip", false))),
        "rubber material enters catalog");

    project::MaterialVariant variant;
    variant.id = 901U;
    variant.name = "Worn paint";
    variant.base_material = 71U;
    variant.overrides.roughness = 0.84;
    variant.permitted_mesh_assets = {mesh_asset};
    variant.revision = core::Revision{1U};
    require(static_cast<bool>(catalog.insert_variant(std::move(variant))),
        "explicit material variant enters catalog");
    require(static_cast<bool>(catalog.insert_assignment({
                .key = {mesh_asset, 3U},
                .material = 71U,
                .variant = 901U,
            })),
        "painted region assignment enters catalog");
    require(static_cast<bool>(catalog.insert_assignment({
                .key = {mesh_asset, 9U},
                .material = 72U,
                .variant = std::nullopt,
            })),
        "rubber region assignment enters catalog");
    require(static_cast<bool>(catalog.insert_material_graph(material_graph_fixture())),
        "provider-neutral material graph enters the authoring catalog");
    require(static_cast<bool>(catalog.validate()), "complete source catalog validates");
    return catalog;
}

void catalog_round_trips_and_resolves_variants_deterministically() {
    using namespace carto;
    const auto catalog = catalog_fixture(1U);
    const std::string encoded = catalog.serialize();
    const auto reopened = project::MaterialCatalog::deserialize(encoded);
    require(reopened && reopened.value().serialize() == encoded,
        "material catalog survives deterministic save and reopen");
    const auto first_digest = catalog.canonical_digest();
    const auto reopened_digest = reopened.value().canonical_digest();
    require(first_digest && reopened_digest && first_digest.value() == reopened_digest.value(),
        "material catalog canonical digest survives reopen");
    const auto resolved = reopened.value().resolve_material(71U, 901U);
    require(resolved && resolved.value().roughness == 0.84 &&
            resolved.value().base_color.asset == 501U,
        "variant changes only its explicit field and preserves base texture intent");
    require(reopened.value().material_graphs().size() == 1U &&
            reopened.value().material_graphs().at("materials/workshop/paint").revision ==
                core::Revision{3U},
        "graph authoring identity and revision persist with material truth");

    auto bound = catalog;
    require(static_cast<bool>(bound.bind_material_graph(
                71U, "materials/workshop/paint")),
        "material source can bind an existing graph source");
    const auto bound_encoded = bound.serialize();
    const auto reopened_bound = project::MaterialCatalog::deserialize(bound_encoded);
    require(reopened_bound && reopened_bound.value().serialize() == bound_encoded &&
            reopened_bound.value().material_graph_bindings().at(71U).graph_identity ==
                "materials/workshop/paint" &&
            reopened_bound.value().material_graph_bindings().at(71U).source_revision ==
                core::Revision{3U} &&
            reopened_bound.value().material_graph_bindings().at(71U).source_digest ==
                catalog.material_graphs().at("materials/workshop/paint").canonical_digest().value(),
        "material-to-graph association pins and persists an exact source revision and digest");
    const auto pinned_binding = bound.material_graph_bindings().at(71U);
    auto edited_graph = bound.material_graphs().at("materials/workshop/paint");
    edited_graph.revision = edited_graph.revision.next();
    const auto source_node = std::find_if(edited_graph.nodes.begin(), edited_graph.nodes.end(),
        [](const auto& node) { return node.id == 1U; });
    require(source_node != edited_graph.nodes.end(), "graph fixture has its scalar source node");
    source_node->constants[0] += 0.01;
    require(static_cast<bool>(bound.replace_material_graph(edited_graph)),
        "graph source can advance without silently retargeting its material binding");
    const auto stale_reopened = project::MaterialCatalog::deserialize(bound.serialize());
    require(stale_reopened &&
            stale_reopened.value().material_graph_bindings().at(71U).source_revision ==
                pinned_binding.source_revision &&
            stale_reopened.value().material_graph_bindings().at(71U).source_digest ==
                pinned_binding.source_digest &&
            stale_reopened.value().material_graphs().at("materials/workshop/paint")
                .revision != pinned_binding.source_revision,
        "stale graph binding preserves its original pinned evidence across save and reopen");

    auto input_catalog = catalog;
    auto parameter_graph = input_catalog.material_graphs().at("materials/workshop/paint");
    auto alpha_input = std::find_if(parameter_graph.nodes.begin(), parameter_graph.nodes.end(),
        [](const auto& node) { return node.id == 4U; });
    require(alpha_input != parameter_graph.nodes.end(),
        "graph fixture has its reachable alpha node");
    alpha_input->kind = project::MaterialGraphNodeKind::parameter_scalar;
    alpha_input->constants = {};
    alpha_input->parameter_name = "opacity";
    auto surface_input_node = std::find_if(
        parameter_graph.nodes.begin(), parameter_graph.nodes.end(),
        [](const auto& node) { return node.id == 5U; });
    require(surface_input_node != parameter_graph.nodes.end(),
        "graph fixture has its reachable roughness node");
    surface_input_node->kind = project::MaterialGraphNodeKind::surface_input;
    surface_input_node->surface_input = project::MaterialSurfaceInput::authored_mask;
    surface_input_node->constants = {};
    parameter_graph.revision = parameter_graph.revision.next();
    require(static_cast<bool>(input_catalog.replace_material_graph(parameter_graph)) &&
            static_cast<bool>(input_catalog.bind_material_graph(71U, parameter_graph.identity)),
        "parameter graph can be explicitly bound before saving its values");
    project::MaterialGraphEvaluationInputs saved_inputs;
    project::MaterialGraphValue opacity;
    opacity.type = project::MaterialGraphValueType::scalar;
    opacity.components[0] = 0.73;
    saved_inputs.parameters.emplace("opacity", opacity);
    saved_inputs.surface_inputs.emplace(
        project::MaterialSurfaceInput::authored_mask, opacity);
    const auto parameter_digest = parameter_graph.canonical_digest();
    require(static_cast<bool>(parameter_digest),
        "parameterized graph source has an exact digest");
    auto foreign_inputs = saved_inputs;
    foreign_inputs.parameters.emplace("unreachable", opacity);
    require(!input_catalog.set_material_graph_inputs(71U, parameter_graph.identity,
                parameter_graph.revision, parameter_digest.value(), foreign_inputs) &&
            input_catalog.material_graph_bindings().at(71U).inputs.parameters.empty(),
        "unreachable persistent input values fail without mutating the binding");
    require(static_cast<bool>(input_catalog.set_material_graph_inputs(71U,
                parameter_graph.identity, parameter_graph.revision,
                parameter_digest.value(), saved_inputs)),
        "typed reachable graph input can be persisted against its exact source");
    const auto input_reopened = project::MaterialCatalog::deserialize(
        input_catalog.serialize());
    require(input_reopened &&
            input_reopened.value().material_graph_bindings().at(71U).inputs == saved_inputs,
        "typed parameter and surface inputs survive catalog save and reopen");
    auto different_graph_catalog = input_catalog;
    auto different_graph = parameter_graph;
    different_graph.identity = "materials/workshop/alternate-paint";
    different_graph.revision = core::Revision{1U};
    require(static_cast<bool>(different_graph_catalog.insert_material_graph(different_graph)) &&
            static_cast<bool>(different_graph_catalog.bind_material_graph(
                71U, different_graph.identity)) &&
            different_graph_catalog.material_graph_bindings().at(71U).inputs.parameters.empty() &&
            different_graph_catalog.material_graph_bindings().at(71U).inputs.surface_inputs.empty(),
        "binding a different graph does not carry values across by matching input names");
    auto stale_input_catalog = input_catalog;
    auto changed_parameter_graph = stale_input_catalog.material_graphs().at(
        parameter_graph.identity);
    changed_parameter_graph.revision = changed_parameter_graph.revision.next();
    const auto changed_input_graph_node = std::find_if(
        changed_parameter_graph.nodes.begin(), changed_parameter_graph.nodes.end(),
        [](const auto& node) { return node.id == 1U; });
    require(changed_input_graph_node != changed_parameter_graph.nodes.end(),
        "parameter graph has a constant node for its source revision edit");
    changed_input_graph_node->constants[0U] += 0.01;
    require(static_cast<bool>(stale_input_catalog.replace_material_graph(
                changed_parameter_graph)),
        "graph source can advance while the saved input binding remains pinned");
    const auto stale_input_reopened = project::MaterialCatalog::deserialize(
        stale_input_catalog.serialize());
    require(stale_input_reopened &&
            stale_input_reopened.value().material_graph_bindings().at(71U).inputs ==
                saved_inputs &&
            stale_input_reopened.value().material_graph_bindings().at(71U).source_revision ==
                parameter_graph.revision,
        "stale binding values retain their old source evidence across save and reopen");
    require(static_cast<bool>(stale_input_catalog.bind_material_graph(
                71U, parameter_graph.identity)) &&
            stale_input_catalog.material_graph_bindings().at(71U).inputs == saved_inputs &&
            stale_input_catalog.material_graph_bindings().at(71U).source_revision ==
                changed_parameter_graph.revision,
        "explicit rebind preserves authored values while adopting the current graph pin");
    auto v3_catalog = bound.serialize();
    v3_catalog.replace(0U, std::string("CARTOGRAPHER_MATERIAL_CATALOG 4").size(),
        "CARTOGRAPHER_MATERIAL_CATALOG 3");
    const auto v3_input_section = v3_catalog.find("MATERIAL_GRAPH_PARAMETERS ");
    const auto v3_end = v3_catalog.find("END\n", v3_input_section);
    require(v3_input_section != std::string::npos && v3_end != std::string::npos,
        "v4 catalog frames persistent graph inputs after each binding");
    v3_catalog.erase(v3_input_section, v3_end - v3_input_section);
    const auto reopened_v3 = project::MaterialCatalog::deserialize(v3_catalog);
    require(reopened_v3 &&
            reopened_v3.value().material_graph_bindings().at(71U).inputs.parameters.empty() &&
            reopened_v3.value().material_graph_bindings().at(71U).inputs.surface_inputs.empty(),
        "v3 graph bindings migrate with an explicit empty input set");
    require(static_cast<bool>(bound.unbind_material_graph(71U)) &&
            bound.material_graph_bindings().empty(),
        "material graph association can be removed without deleting either source");
}

void texture_source_replacement_advances_revision_and_rejects_stale_edits() {
    using namespace carto;
    auto catalog = catalog_fixture(1U);
    const auto original = catalog.textures().at(501U);

    auto replacement = original;
    replacement.content_digest = digest("replacement-workshop-image");
    replacement.format = assets::TextureSourceFormat::tga;
    replacement.width = 256U;
    replacement.height = 128U;
    replacement.relative_locator = "textures/replacement-workshop-image.tga";
    replacement.revision = original.revision.next();
    require(static_cast<bool>(catalog.replace_texture(replacement)),
        "existing texture source can be replaced at an advanced revision");
    require(catalog.textures().at(501U).content_digest == replacement.content_digest &&
            catalog.textures().at(501U).revision == original.revision.next() &&
            catalog.materials().at(71U).definition.base_color.asset == 501U,
        "texture replacement preserves stable identity and existing material bindings");

    auto stale = replacement;
    stale.content_digest = digest("stale-workshop-image");
    stale.revision = original.revision;
    require(!catalog.replace_texture(stale),
        "texture replacement cannot reuse an old source revision");
    require(catalog.textures().at(501U).content_digest == replacement.content_digest &&
            catalog.textures().at(501U).revision == replacement.revision,
        "stale texture replacement leaves the catalog unchanged");

    auto missing = replacement;
    missing.id = 999U;
    missing.revision = core::Revision{1U};
    require(!catalog.replace_texture(missing),
        "texture replacement cannot create an unregistered identity");
    const auto reopened = project::MaterialCatalog::deserialize(catalog.serialize());
    require(reopened && reopened.value().textures().at(501U).content_digest ==
                replacement.content_digest &&
            reopened.value().materials().at(71U).definition.base_color.asset == 501U,
        "replacement texture source and stable references survive catalog reopen");
    auto later = replacement;
    later.revision = replacement.revision.next().next();
    require(static_cast<bool>(catalog.replace_texture(later)),
        "existing catalog contract permits any advancing texture revision");
}

void hostile_catalog_inputs_fail_closed() {
    using namespace carto;
    auto valid = catalog_fixture(1U);

    auto duplicate = project::TextureSourceRecord{
        .id = 501U,
        .name = "Duplicate",
        .relative_locator = "textures/duplicate.png",
        .content_digest = digest("duplicate"),
        .format = assets::TextureSourceFormat::png,
        .width = 1U,
        .height = 1U,
        .provenance = "fixture",
    };
    require(!valid.insert_texture(std::move(duplicate)),
        "duplicate texture source identity is rejected");

    auto traversal = project::TextureSourceRecord{
        .id = 900U,
        .name = "Traversal",
        .relative_locator = "../private/secret.png",
        .content_digest = digest("secret"),
        .format = assets::TextureSourceFormat::png,
        .width = 1U,
        .height = 1U,
        .provenance = "fixture",
    };
    require(!traversal.validate(),
        "texture source traversal cannot escape the project root");
    traversal.relative_locator = "C:\\private\\secret.png";
    require(!traversal.validate(), "absolute workstation texture paths are rejected");

    traversal.relative_locator = "textures/exhausted.png";
    traversal.revision = core::Revision{core::Revision::max_value()};
    require(!traversal.validate(), "exhausted texture revisions are rejected");
    project::SamplerIntent exhausted_sampler;
    exhausted_sampler.id = 901U;
    exhausted_sampler.name = "Exhausted sampler";
    exhausted_sampler.revision = core::Revision{core::Revision::max_value()};
    require(!exhausted_sampler.validate(), "exhausted sampler revisions are rejected");
    auto exhausted_material = material_fixture(902U, "Exhausted material", false);
    exhausted_material.revision = core::Revision{core::Revision::max_value()};
    project::MaterialCatalog exhausted_material_catalog;
    require(!exhausted_material_catalog.insert_material(std::move(exhausted_material)),
        "exhausted material revisions are rejected");

    project::MaterialCatalog missing_texture;
    require(static_cast<bool>(missing_texture.insert_material(
                material_fixture(71U, "Missing texture", true))),
        "locally valid material can be staged before aggregate reference validation");
    require(!missing_texture.validate(),
        "material binding to a missing texture and sampler fails aggregate validation");

    project::MaterialCatalog missing_material;
    require(static_cast<bool>(missing_material.insert_assignment({
                .key = {1U, 3U}, .material = 999U, .variant = std::nullopt})),
        "locally valid assignment can be staged before aggregate validation");
    require(!missing_material.validate(),
        "assignment to a missing material fails aggregate validation");

    project::MaterialCatalog missing_graph_texture;
    require(static_cast<bool>(missing_graph_texture.insert_material_graph(
                material_graph_fixture())),
        "locally valid graph can be staged before aggregate validation");
    require(!missing_graph_texture.validate(),
        "graph texture samples cannot resolve to absent source texture records");

    auto bad_material_binding = catalog_fixture(1U);
    require(!bad_material_binding.bind_material_graph(
                999U, "materials/workshop/paint"),
        "graph binding cannot target a missing material");
    require(!bad_material_binding.bind_material_graph(71U, "missing/graph"),
        "graph binding cannot target a missing graph source");
    require(static_cast<bool>(bad_material_binding.bind_material_graph(
                71U, "materials/workshop/paint")),
        "valid graph binding is accepted");
    require(!bad_material_binding.bind_material_graph(
                71U, "materials/workshop/paint"),
        "duplicate graph binding is rejected as a no-op");
    auto dangling_binding = bad_material_binding.serialize();
    const auto binding_record = dangling_binding.find("MATERIAL_GRAPH_BINDING 71 ");
    require(binding_record != std::string::npos,
        "serialized graph binding has an explicit material identity");
    dangling_binding.replace(binding_record, std::string("MATERIAL_GRAPH_BINDING 71 ").size(),
        "MATERIAL_GRAPH_BINDING 999 ");
    require(!project::MaterialCatalog::deserialize(dangling_binding),
        "serialized graph binding to an absent material fails closed");

    const auto legacy_catalog = catalog_fixture(1U);
    auto v2 = legacy_catalog.serialize();
    const auto bindings_section = v2.find("MATERIAL_GRAPH_BINDINGS ");
    require(bindings_section != std::string::npos,
        "current material catalog explicitly frames graph bindings");
    v2.erase(bindings_section, v2.find("END\n", bindings_section) - bindings_section);
    v2.replace(0U, std::string("CARTOGRAPHER_MATERIAL_CATALOG 3").size(),
        "CARTOGRAPHER_MATERIAL_CATALOG 2");
    const auto reopened_v2 = project::MaterialCatalog::deserialize(v2);
    require(reopened_v2 &&
            reopened_v2.value().materials().size() == legacy_catalog.materials().size() &&
            reopened_v2.value().material_graphs().size() == 1U &&
            reopened_v2.value().material_graph_bindings().empty(),
        "v2 catalogs preserve materials and graph sources with an empty binding collection");
    const auto graph_section = v2.find("MATERIAL_GRAPHS ");
    require(graph_section != std::string::npos,
        "legacy v2 catalog preserves its graph collection");
    auto legacy_v1 = v2;
    legacy_v1.replace(0U, std::string("CARTOGRAPHER_MATERIAL_CATALOG 2").size(),
        "CARTOGRAPHER_MATERIAL_CATALOG 1");
    const auto terminal_record = legacy_v1.rfind("END\n");
    require(terminal_record != std::string::npos && terminal_record > graph_section,
        "legacy v2 fixture has an outer terminal record after embedded graph data");
    legacy_v1.erase(graph_section, terminal_record - graph_section);
    const auto reopened_v1 = project::MaterialCatalog::deserialize(legacy_v1);
    if (!reopened_v1) {
        std::cerr << "legacy v1 catalog diagnostic: "
                  << reopened_v1.error().message << '\n';
    }
    require(reopened_v1 &&
            reopened_v1.value().materials().size() == legacy_catalog.materials().size() &&
            reopened_v1.value().material_graphs().empty() &&
            reopened_v1.value().material_graph_bindings().empty(),
        "v1 catalogs preserve material records and migrate without graph records");

    project::MaterialVariant unsorted;
    unsorted.id = 1001U;
    unsorted.name = "Bad scope";
    unsorted.base_material = 71U;
    unsorted.overrides.roughness = 0.5;
    unsorted.permitted_mesh_assets = {9U, 2U};
    require(!unsorted.validate(), "unsorted material-variant scope is rejected");
    unsorted.permitted_mesh_assets = {};
    unsorted.revision = core::Revision{core::Revision::max_value()};
    require(!unsorted.validate(), "exhausted material-variant revisions are rejected");

    const std::string serialized = catalog_fixture(1U).serialize();
    require(!project::MaterialCatalog::deserialize(serialized + "trailing"),
        "material catalog rejects trailing unbound data");
    require(!project::MaterialCatalog::deserialize(
                "CARTOGRAPHER_MATERIAL_CATALOG 1\nTEXTURES 65537\n"),
        "hostile collection counts are rejected before allocation");
}

void project_save_reopen_and_journal_preserve_authoring_truth() {
    using namespace carto;
    TempDirectory temp;
    project::ProjectDocument document;
    journal::Journal journal(temp.path() / "catalog-journal.log");

    auto transaction = project::ProjectTransaction::begin(
        document, journal, "material-authoring-test");
    require(static_cast<bool>(transaction), "material authoring transaction begins");
    const auto mesh = transaction.value().add_mesh(make_two_region_mesh());
    require(static_cast<bool>(mesh), "two-region mesh enters project transaction");
    const auto catalog = catalog_fixture(mesh.value());
    require(static_cast<bool>(transaction.value().set_material_catalog(catalog)),
        "material source catalog enters governed project transaction");
    const auto receipt = transaction.value().commit("material.catalog.persist");
    require(receipt && receipt.value().revision_before == core::Revision{} &&
            receipt.value().revision_after == core::Revision{2U},
        "mesh and catalog publish through one durable journal event");

    const auto events = journal.read_all();
    require(events && events.value().size() == 1U &&
            events.value().front().event_type == "material.catalog.persist",
        "catalog mutation emits exactly one approved audit event");

    const auto path = temp.path() / "workshop.carto";
    const auto saved = document.save_atomic(path);
    if (!saved) {
        std::cerr << "project save diagnostic: " << saved.error().message << '\n';
    }
    require(static_cast<bool>(saved),
        "schema-v16 project saves durable material authoring truth");
    const auto cache = temp.path() / "derived-cache";
    std::filesystem::create_directories(cache);
    std::ofstream(cache / "compiled-material.bin", std::ios::binary) << "derived";
    std::error_code ignored;
    std::filesystem::remove_all(cache, ignored);
    const auto reopened = project::ProjectDocument::load(path);
    require(reopened && reopened.value().material_catalog().serialize() == catalog.serialize(),
        "catalog survives close, derived-cache removal, and project reopen");

    auto removal = project::ProjectTransaction::begin(
        document, journal, "material-authoring-test");
    require(removal && !removal.value().remove_mesh(mesh.value()),
        "mesh removal cannot orphan durable material assignments");
    require(static_cast<bool>(removal.value().rollback()),
        "rejected mesh removal rolls back without mutation");

    auto replacement = project::ProjectTransaction::begin(
        document, journal, "material-authoring-test");
    require(replacement &&
            !replacement.value().replace_mesh(mesh.value(), make_two_region_mesh(3U, 3U)),
        "mesh replacement cannot silently remove an assigned stable region");
    require(static_cast<bool>(replacement.value().rollback()),
        "rejected region-breaking replacement rolls back");
    const auto events_after_rejection = journal.read_all();
    require(events_after_rejection && events_after_rejection.value().size() == 1U,
        "failed background mutations append no false domain event");
}

void project_schema_v8_migration_is_explicit() {
    using namespace carto;
    TempDirectory temp;
    project::ProjectDocument document;
    journal::Journal journal(temp.path() / "schema-journal.log");
    auto transaction = project::ProjectTransaction::begin(document, journal, "schema-test");
    require(static_cast<bool>(transaction), "schema transaction begins");
    const auto mesh = transaction.value().add_mesh(make_two_region_mesh());
    require(mesh && transaction.value().set_material_catalog(catalog_fixture(mesh.value())) &&
            transaction.value().commit("material.schema.fixture"),
        "schema-v9 fixture commits through the journal boundary");

    const std::string current = document.serialize();
    const auto catalog_start = current.find("MATERIAL_CATALOG ");
    const auto project_end = current.rfind("\nEND\n");
    require(catalog_start != std::string::npos && project_end != std::string::npos &&
            project_end > catalog_start,
        "schema-v9 fixture contains its mandatory catalog record");

    std::string missing = current;
    missing.erase(catalog_start, project_end - catalog_start + 1U);
    require(!project::ProjectDocument::deserialize(missing),
        "schema-v9 projects cannot omit their material catalog");

    std::string legacy = missing;
    const auto mesh_patches = legacy.find("MESH_PATCHES 0\n");
    require(mesh_patches != std::string::npos,
        "schema v7 fixture removes the v29 persistent patch table");
    legacy.erase(mesh_patches, std::string("MESH_PATCHES 0\n").size());
    const std::string current_header = "CARTOGRAPHER_PROJECT " +
        std::to_string(project::ProjectDocument::kSchemaVersion);
    require(legacy.starts_with(current_header), "legacy fixture finds current project header");
    legacy.replace(0U, current_header.size(), "CARTOGRAPHER_PROJECT 7");
    const auto namespace_start = legacy.find("SOURCE_NAMESPACE ");
    const auto namespace_end = legacy.find('\n', namespace_start);
    require(namespace_start != std::string::npos && namespace_end != std::string::npos,
        "legacy fixture finds the current source namespace record");
    legacy.erase(namespace_start, namespace_end - namespace_start + 1U);
    const auto reopened_legacy = project::ProjectDocument::deserialize(legacy);
    if (!reopened_legacy) {
        std::cerr << "schema-v7 reopen diagnostic: "
                  << reopened_legacy.error().message << '\n';
    }
    require(reopened_legacy && reopened_legacy.value().material_catalog().empty(),
        "schema-v7 projects remain readable with an explicit empty source catalog");
    const auto reopened_again = project::ProjectDocument::deserialize(legacy);
    require(reopened_again &&
            reopened_legacy.value().source_namespace().starts_with(
                "cartographer.project.migrated.") &&
            reopened_again.value().source_namespace() ==
                reopened_legacy.value().source_namespace(),
        "legacy migration assigns one deterministic persistent source namespace");
}

void failed_catalog_admission_has_no_mutation_or_event() {
    using namespace carto;
    TempDirectory temp;
    project::ProjectDocument document;
    journal::Journal journal(temp.path() / "failed-admission-journal.log");
    auto transaction = project::ProjectTransaction::begin(
        document, journal, "material-authoring-test");
    require(static_cast<bool>(transaction), "failed-admission transaction begins");
    const auto mesh = transaction.value().add_mesh(make_two_region_mesh());
    require(static_cast<bool>(mesh), "failed-admission fixture stages a mesh");
    require(!transaction.value().set_material_catalog(catalog_fixture(mesh.value() + 99U)),
        "catalog assignment to a missing mesh fails closed");
    require(static_cast<bool>(transaction.value().rollback()),
        "failed catalog admission rolls back its staged mesh");
    const auto events = journal.read_all();
    require(events && events.value().empty(),
        "failed catalog admission emits no audit or domain event");
    require(document.meshes().empty() && document.material_catalog().empty(),
        "failed catalog admission leaves authoritative project state unchanged");
}

} // namespace

void material_v5_transmission_volume_survives_the_catalog() {
    using namespace carto;
    auto catalog = catalog_fixture(1U);
    const std::string plain = catalog.serialize();
    require(plain.find("MATERIAL_EXTENSIONS 0\n") != std::string::npos &&
                plain.find("VARIANT_EXTENSIONS 0\n") != std::string::npos,
        "a catalog without transmission writes empty V5 sections");

    render::MaterialAsset glass = material_fixture(73U, "Amber bottle glass", false);
    glass.definition.metallic = 0.0;
    glass.definition.roughness = 0.04;
    glass.definition.ior = 1.52;
    glass.definition.transmission = 1.0;
    glass.definition.thickness = 0.003;
    glass.definition.attenuation_color = {0.55, 0.25, 0.05};
    glass.definition.attenuation_distance = 0.004;
    require(static_cast<bool>(catalog.insert_material(glass)), "amber glass material enters the catalog");

    project::MaterialVariant frosted;
    frosted.id = 902U;
    frosted.name = "Frosted amber";
    frosted.base_material = 73U;
    frosted.overrides.roughness = 0.35;
    frosted.overrides.transmission = 0.8;
    frosted.overrides.attenuation_color = core::Vec3d{0.6, 0.3, 0.08};
    frosted.revision = core::Revision{1U};
    require(static_cast<bool>(catalog.insert_variant(std::move(frosted))), "frosted glass variant enters the catalog");

    const std::string encoded = catalog.serialize();
    const auto reopened = project::MaterialCatalog::deserialize(encoded);
    require(reopened && reopened.value().serialize() == encoded,
        "V5 transmission and volume survive deterministic save and reopen");
    const auto& definition = reopened.value().materials().at(73U).definition;
    require(definition.ior == 1.52 && definition.transmission == 1.0 && definition.thickness == 0.003 &&
                definition.attenuation_color.x == 0.55 && definition.attenuation_color.z == 0.05 &&
                definition.attenuation_distance == 0.004,
        "reopened glass keeps IOR, transmission, thickness and attenuation exactly");
    const auto resolved = reopened.value().resolve_material(73U, 902U);
    require(resolved && resolved.value().transmission == 0.8 && resolved.value().roughness == 0.35 &&
                resolved.value().ior == 1.52 && resolved.value().attenuation_color.x == 0.6,
        "a variant overrides transmission and attenuation and inherits IOR");
    require(reopened.value().materials().at(71U).definition.transmission == 0.0 &&
                reopened.value().materials().at(71U).definition.ior == 1.5,
        "materials without V5 data keep the defaults");

    // A V4 reader's view: same records, no V5 sections.
    auto v4 = encoded;
    v4.replace(0U, std::string("CARTOGRAPHER_MATERIAL_CATALOG 5").size(), "CARTOGRAPHER_MATERIAL_CATALOG 4");
    const auto volumes = v4.find("MATERIAL_EXTENSIONS ");
    v4.erase(volumes, v4.find("END\n", volumes) - volumes);
    const auto reopened_v4 = project::MaterialCatalog::deserialize(v4);
    require(reopened_v4 && reopened_v4.value().materials().at(73U).definition.transmission == 0.0,
        "a V4 catalog reads with transmission defaults");

    render::MaterialAsset steel = material_fixture(75U, "Brushed fork steel", false);
    steel.definition.metallic = 1.0;
    steel.definition.roughness = 0.3;
    steel.definition.anisotropy = 0.7;
    steel.definition.anisotropy_rotation = 1.5707963267948966;
    auto with_steel = catalog;
    require(static_cast<bool>(with_steel.insert_material(steel)), "brushed steel material enters the catalog");
    const auto steel_reopened = project::MaterialCatalog::deserialize(with_steel.serialize());
    require(steel_reopened && steel_reopened.value().materials().at(75U).definition.anisotropy == 0.7 &&
                steel_reopened.value().materials().at(75U).definition.anisotropy_rotation == 1.5707963267948966,
        "anisotropy strength and rotation survive save and reopen");
    auto bad_steel = steel;
    bad_steel.id = 76U;
    bad_steel.definition.anisotropy = 1.5;
    require(!with_steel.insert_material(bad_steel), "anisotropy above one is refused");

    auto unknown = encoded;
    const auto record = unknown.find("MATERIAL_EXTENSION 73 ");
    require(record != std::string::npos, "the glass volume record is written");
    unknown.replace(record, std::string("MATERIAL_EXTENSION 73 ").size(), "MATERIAL_EXTENSION 99 ");
    require(!project::MaterialCatalog::deserialize(unknown), "a volume record for an unknown material is refused");

    auto invalid = glass;
    invalid.id = 74U;
    invalid.definition.ior = 0.5;
    require(!catalog.insert_material(invalid), "IOR below one is refused");
    invalid.definition.ior = 1.5;
    invalid.definition.attenuation_color = {1.5, 0.2, 0.2};
    require(!catalog.insert_material(invalid), "attenuation colour above one is refused");
}


void material_catalog_v7_clearcoat_migrates_to_v8_and_v9() {
    using namespace carto;
    auto legacy = catalog_fixture(1U).serialize();
    constexpr std::string_view v5 = "CARTOGRAPHER_MATERIAL_CATALOG 5";
    require(legacy.starts_with(v5), "fixture starts in catalog v5");
    legacy.replace(0U, v5.size(), "CARTOGRAPHER_MATERIAL_CATALOG 7");
    const auto end = legacy.rfind("END\n");
    require(end != std::string::npos, "legacy fixture has a terminal record");
    // V7 encoded the two texture bindings directly and had no coat normal.
    legacy.replace(end, 4U,
        "CLEARCOAT_MATERIALS 1\n"
        "CLEARCOAT_MATERIAL 71 501 1 0 0 0 1 1 0 0.5 0.5 0 1 2 3 0 0 "
        "0 1 0 0 0 1 1 0 0.5 0.5 0 1 2 3 0 0\n"
        "CLEARCOAT_VARIANTS 0\nEND\n");
    auto restored = project::MaterialCatalog::deserialize(legacy);
    require(restored && restored.value().materials().at(71U).definition.clearcoat_map.asset == 501U,
            "v7 clearcoat binding remains readable");
    const auto v8 = restored.value().serialize();
    require(v8.starts_with("CARTOGRAPHER_MATERIAL_CATALOG 8") &&
                project::MaterialCatalog::deserialize(v8),
            "restored clearcoat reserializes as a valid v8 catalog");
    auto updated = restored.value().materials().at(71U);
    updated.definition.anisotropy_tangent_uv_set = 7U;
    updated.revision = updated.revision.next();
    require(static_cast<bool>(restored.value().replace_material(updated)),
            "tangent UV identity is admitted");
    const auto v9 = restored.value().serialize();
    const auto reopened = project::MaterialCatalog::deserialize(v9);
    require(v9.starts_with("CARTOGRAPHER_MATERIAL_CATALOG 9") && reopened &&
                reopened.value().materials().at(71U).definition.anisotropy_tangent_uv_set == 7U &&
                reopened.value().materials().at(71U).definition.clearcoat_map.asset == 501U,
            "v9 preserves both the tangent UV and migrated v7 clearcoat");
    auto invalid = legacy;
    const auto record = invalid.find("CLEARCOAT_MATERIAL 71 ");
    require(record != std::string::npos, "legacy material record exists");
    invalid.replace(record, std::string("CLEARCOAT_MATERIAL 71 ").size(), "CLEARCOAT_MATERIAL 999 ");
    require(!project::MaterialCatalog::deserialize(invalid), "v7 rejects a clearcoat for an unknown material");
}

int main() {
    catalog_round_trips_and_resolves_variants_deterministically();
    material_catalog_v7_clearcoat_migrates_to_v8_and_v9();
    material_v5_transmission_volume_survives_the_catalog();
    texture_source_replacement_advances_revision_and_rejects_stale_edits();
    hostile_catalog_inputs_fail_closed();
    project_save_reopen_and_journal_preserve_authoring_truth();
    project_schema_v8_migration_is_explicit();
    failed_catalog_admission_has_no_mutation_or_event();
    std::cout << "material catalog tests passed\n";
    return EXIT_SUCCESS;
}
