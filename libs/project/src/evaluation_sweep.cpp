#include <carto/project/evaluation_sweep.hpp>

#include <carto/project/project.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <span>
#include <sstream>
#include <utility>

namespace carto::project {
namespace {

const eval::PortId kCurvePort{"curve"};
const eval::PortId kMeshPort{"mesh"};

eval::NodeTypeDefinition curve_type() {
    return {{std::string(kEvaluationCurveType)},
        {{kCurvePort, eval::PortDirection::output, eval::ValueKind::curve_set}}};
}

eval::NodeTypeDefinition sweep_type() {
    return {{std::string(kEvaluationSweepType)},
        {{kCurvePort, eval::PortDirection::input, eval::ValueKind::curve_set},
         {kMeshPort, eval::PortDirection::output, eval::ValueKind::evaluated_mesh}}};
}

eval::NodeTypeDefinition sweep_material_type() {
    return {{std::string(kEvaluationSweepMaterialType)},
        {{kMeshPort, eval::PortDirection::input, eval::ValueKind::evaluated_mesh},
         {{"material_mesh"}, eval::PortDirection::output, eval::ValueKind::evaluated_mesh}}};
}

eval::NodeTypeDefinition railing_type() {
    return {{std::string(kEvaluationRailingType)}, {{{"recipe"}, eval::PortDirection::output, eval::ValueKind::scalar}}};
}

bool matches_type(const eval::NodeTypeDefinition* actual, const eval::NodeTypeDefinition& expected) {
    if (actual == nullptr || actual->id != expected.id || actual->ports.size() != expected.ports.size()) return false;
    return std::all_of(expected.ports.begin(), expected.ports.end(), [actual](const auto& port) {
        const auto* other = actual->find_port(port.id);
        return other != nullptr && other->direction == port.direction && other->value_kind == port.value_kind;
    });
}

core::Result<void> ensure_type(eval::EvaluationGraph& graph, eval::NodeTypeDefinition expected) {
    const auto* actual = graph.find_type(expected.id);
    if (actual == nullptr) return graph.register_type(std::move(expected));
    if (!matches_type(actual, expected)) {
        return core::Result<void>::failure({core::ErrorCode::validation_failed,
            "The existing graph uses an incompatible definition for a typed sweep port."});
    }
    return core::Result<void>::success();
}

assets::Sha256Digest authored_digest(std::string_view bytes) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

bool railing_identity(std::string_view value) {
    return !value.empty() && value.size() <= geometry::CurvePath::kMaxIdentityBytes &&
        value.front() != '.' && value.front() != '-' && value.front() != '_' &&
        std::all_of(value.begin(), value.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '.' || c == '_' || c == '-';
        });
}

std::string encode_railing_recipe(const RailingEvaluationRecipe& recipe) {
    const auto& p = recipe.parameters;
    const bool custom_sampling = p.rail_samples_per_segment != geometry::RailingParameters::kDefaultRailSamples;
    const bool rounded_profile = p.rail_corner_radius != 0.0 || p.post_corner_radius != 0.0;
    const bool continuous_posts = p.continuous_post_spacing;
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::setprecision(std::numeric_limits<double>::max_digits10)
           << (continuous_posts ? "railing-v4:" : rounded_profile ? "railing-v3:" :
               custom_sampling ? "railing-v2:" : "railing-v1:")
           << p.source_identity << ':' << recipe.base_curve << ':'
           << p.top_height << ':' << p.bottom_height << ':' << p.max_post_spacing << ':'
           << p.rail_width << ':' << p.rail_depth << ':' << p.post_width << ':'
           << recipe.base_digest.hex() << ':' << recipe.member_digest.hex() << ':' << recipe.members.size();
    if (custom_sampling || rounded_profile || continuous_posts) output << ':' << p.rail_samples_per_segment;
    if (rounded_profile || continuous_posts) output << ':' << p.rail_corner_radius << ':' << p.post_corner_radius;
    for (const auto& member : recipe.members) {
        output << ':' << member.output.value << ':' << member.curve_revision.value() << ':' << member.sweep_revision.value();
    }
    return output.str();
}

template<class T>
bool parse_railing_value(std::string_view text, T& value) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

core::Result<RailingEvaluationRecipe> decode_railing_recipe(eval::NodeId node, std::string_view text) {
    using Result = core::Result<RailingEvaluationRecipe>;
    const auto invalid = [] {
        return Result::failure({core::ErrorCode::validation_failed, "The saved railing evaluation recipe is invalid."});
    };
    if (text.size() > 8U * 1024U) return invalid();
    const auto original = text;
    std::vector<std::string_view> parts;
    while (true) {
        const auto separator = text.find(':');
        parts.push_back(text.substr(0U, separator));
        if (separator == std::string_view::npos) break;
        text.remove_prefix(separator + 1U);
    }
    if (parts.size() < 12U || (parts[0] != "railing-v1" && parts[0] != "railing-v2" &&
        parts[0] != "railing-v3" && parts[0] != "railing-v4") ||
        !railing_identity(parts[1]) || !railing_identity(parts[2])) {
        return invalid();
    }
    const bool continuous_posts = parts[0] == "railing-v4";
    const bool rounded_profile = parts[0] == "railing-v3" || continuous_posts;
    const bool custom_sampling = parts[0] == "railing-v2" || rounded_profile;
    const std::size_t header_size = rounded_profile ? 15U : custom_sampling ? 13U : 12U;
    RailingEvaluationRecipe recipe;
    recipe.node = node;
    recipe.parameters.source_identity = parts[1];
    recipe.base_curve = parts[2];
    auto& p = recipe.parameters;
    p.continuous_post_spacing = continuous_posts;
    const std::array values{&p.top_height, &p.bottom_height, &p.max_post_spacing, &p.rail_width, &p.rail_depth, &p.post_width};
    for (std::size_t index = 0U; index < values.size(); ++index) {
        if (!parse_railing_value(parts[index + 3U], *values[index]) || !std::isfinite(*values[index]) || *values[index] <= 0.0) {
            return invalid();
        }
    }
    const auto base = assets::Sha256Digest::from_hex(parts[9]);
    const auto members = assets::Sha256Digest::from_hex(parts[10]);
    std::size_t count = 0U;
    if (!base || !members || base.value().is_zero() || members.value().is_zero() ||
        !parse_railing_value(parts[11], count) || count < 4U || count > geometry::RailingParameters::kMaxMembers ||
        parts.size() != header_size + 3U * count) return invalid();
    if (custom_sampling && (!parse_railing_value(parts[12], p.rail_samples_per_segment) ||
        p.rail_samples_per_segment == 0U || p.rail_samples_per_segment > geometry::CurvePath::kMaxSamplesPerSegment))
        return invalid();
    if (rounded_profile && (!parse_railing_value(parts[13], p.rail_corner_radius) ||
        !parse_railing_value(parts[14], p.post_corner_radius) ||
        !geometry::build_railing_member_profile(p.rail_width, p.rail_depth, p.rail_corner_radius) ||
        !geometry::build_railing_member_profile(p.post_width, p.post_width, p.post_corner_radius))) return invalid();
    recipe.base_digest = base.value();
    recipe.member_digest = members.value();
    std::set<eval::NodeId> output_ids;
    bool retired = false;
    for (std::size_t index = 0U; index < count; ++index) {
        const auto offset = header_size + 3U * index;
        std::uint64_t output = 0U, curve = 0U, sweep = 0U;
        if (!parse_railing_value(parts[offset], output) || !parse_railing_value(parts[offset + 1U], curve) ||
            !parse_railing_value(parts[offset + 2U], sweep) || curve == 0U || sweep == 0U) return invalid();
        if (output == 0U) {
            if (index < 4U) return invalid();
            retired = true;
        } else if (retired || !output_ids.insert(eval::NodeId{output}).second) {
            return invalid();
        }
        recipe.members.push_back({eval::NodeId{output}, core::Revision{curve}, core::Revision{sweep}});
    }
    if (encode_railing_recipe(recipe) != original) return invalid();
    return Result::success(std::move(recipe));
}

core::Result<eval::Connection> sweep_input(
    const eval::EvaluationGraph& graph, const eval::GraphSnapshot& snapshot, eval::NodeId output) {
    using Result = core::Result<eval::Connection>;
    const auto* sweep = graph.find_node(output);
    if (sweep == nullptr || !matches_type(graph.find_type(sweep->type), sweep_type())) {
        return Result::failure({core::ErrorCode::unsupported, "The selected output is not a supported typed sweep node."});
    }
    const auto input = std::find_if(snapshot.connections.begin(), snapshot.connections.end(), [output](const auto& edge) {
        return edge.input_node == output && edge.input_port == kCurvePort;
    });
    const auto* curve = input == snapshot.connections.end() ? nullptr : graph.find_node(input->output_node);
    if (curve == nullptr || !matches_type(graph.find_type(curve->type), curve_type()) || input->output_port != kCurvePort) {
        return Result::failure({core::ErrorCode::validation_failed, "A typed curve output must drive the sweep's curve input."});
    }
    return Result::success(*input);
}

core::Result<eval::NodeId> material_sweep_input(
    const eval::EvaluationGraph& graph, const eval::GraphSnapshot& snapshot, eval::NodeId output) {
    using Result = core::Result<eval::NodeId>;
    const auto* node = graph.find_node(output);
    if (!node || !matches_type(graph.find_type(node->type), sweep_material_type())) {
        return Result::failure({core::ErrorCode::unsupported, "The material output does not have the expected sweep material ports."});
    }
    const auto input = std::find_if(snapshot.connections.begin(), snapshot.connections.end(), [output](const auto& edge) {
        return edge.input_node == output && edge.input_port == kMeshPort && edge.output_port == kMeshPort;
    });
    const auto* sweep = input == snapshot.connections.end() ? nullptr : graph.find_node(input->output_node);
    if (!sweep || !matches_type(graph.find_type(sweep->type), sweep_type())) {
        return Result::failure({core::ErrorCode::validation_failed, "A typed sweep mesh must drive the material output."});
    }
    return Result::success(input->output_node);
}

core::Result<std::string> sweep_material_reference(const MaterialCatalog& catalog, render::MaterialId material) {
    using Result = core::Result<std::string>;
    const auto found = catalog.materials().find(material);
    if (found == catalog.materials().end()) {
        return Result::failure({core::ErrorCode::not_found, "The sweep material is missing from the project catalog."});
    }
    // Use the existing catalog serialization for the selected material and
    // its dependencies. Unrelated assignments and records cannot stale it.
    MaterialCatalog scope;
    if (auto added = scope.insert_material(found->second); !added) return Result::failure(added.error());
    const auto& m = found->second.definition;
    std::set<assets::TextureAssetId> textures;
    std::set<render::SamplerId> samplers;
    for (const auto* ref : {&m.base_color, &m.metallic_roughness, &m.normal, &m.occlusion, &m.emissive,
            &m.transmission_map, &m.thickness_map, &m.anisotropy_map, &m.clearcoat_map, &m.clearcoat_roughness_map}) {
        if (!*ref) continue;
        textures.insert(ref->asset);
        if (ref->sampler != 0U) samplers.insert(ref->sampler);
    }
    for (const auto id : textures) {
        const auto texture = catalog.textures().find(id);
        if (texture == catalog.textures().end()) {
            return Result::failure({core::ErrorCode::stale_data, "A sweep material texture source is missing."});
        }
        if (auto added = scope.insert_texture(texture->second); !added) return Result::failure(added.error());
    }
    for (const auto id : samplers) {
        const auto sampler = catalog.samplers().find(id);
        if (sampler == catalog.samplers().end()) {
            return Result::failure({core::ErrorCode::stale_data, "A sweep material sampler is missing."});
        }
        if (auto added = scope.insert_sampler(sampler->second); !added) return Result::failure(added.error());
    }
    const auto binding = catalog.material_graph_bindings().find(material);
    if (binding != catalog.material_graph_bindings().end()) {
        const auto& data = binding->second;
        const auto graph = catalog.material_graphs().find(data.graph_identity);
        if (graph == catalog.material_graphs().end()) {
            return Result::failure({core::ErrorCode::stale_data, "The sweep material's bound graph is missing."});
        }
        if (auto added = scope.insert_material_graph(graph->second); !added) return Result::failure(added.error());
        if (auto bound = scope.bind_material_graph(material, data.graph_identity); !bound) return Result::failure(bound.error());
        const auto& scoped = scope.material_graph_bindings().at(material);
        if (scoped.source_revision != data.source_revision || scoped.source_digest != data.source_digest) {
            return Result::failure({core::ErrorCode::stale_data, "The sweep material's graph binding is stale."});
        }
        if (!data.inputs.parameters.empty() || !data.inputs.surface_inputs.empty()) {
            if (auto inputs = scope.set_material_graph_inputs(material, data.graph_identity, data.source_revision,
                    data.source_digest, data.inputs); !inputs) return Result::failure(inputs.error());
        }
    }
    if (auto valid = scope.validate(); !valid) return Result::failure(valid.error());
    return Result::success(std::to_string(material) + ":" + authored_digest(scope.serialize()).hex());
}

} // namespace

core::Result<std::optional<RailingEvaluationRecipe>> find_railing_recipe(
    const eval::EvaluationGraph& graph, std::string_view identity) {
    using Result = core::Result<std::optional<RailingEvaluationRecipe>>;
    if (!railing_identity(identity)) {
        return Result::failure({core::ErrorCode::invalid_argument, "Enter a valid railing identity."});
    }
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const std::string identity_suffix = std::string(identity) + ':';
    const std::string old_prefix = "railing-v1:" + identity_suffix;
    const std::string sampling_prefix = "railing-v2:" + identity_suffix;
    const std::string rounded_prefix = "railing-v3:" + identity_suffix;
    const std::string continuous_prefix = "railing-v4:" + identity_suffix;
    std::optional<RailingEvaluationRecipe> recipe;
    for (const auto& node : snapshot.value().nodes) {
        if (node.type.value != kEvaluationRailingType ||
            (!node.parameters_digest.starts_with(old_prefix) && !node.parameters_digest.starts_with(sampling_prefix) &&
             !node.parameters_digest.starts_with(rounded_prefix) &&
             !node.parameters_digest.starts_with(continuous_prefix))) continue;
        if (recipe || !matches_type(graph.find_type(node.type), railing_type())) {
            return Result::failure({core::ErrorCode::validation_failed, "The saved railing graph contains an ambiguous recipe."});
        }
        auto decoded = read_railing_recipe(graph, node.id);
        if (!decoded) return Result::failure(decoded.error());
        recipe = std::move(decoded).value();
    }
    return Result::success(std::move(recipe));
}

core::Result<RailingEvaluationRecipe> read_railing_recipe(
    const eval::EvaluationGraph& graph, eval::NodeId id) {
    const auto* node = graph.find_node(id);
    if (!node || !matches_type(graph.find_type(node->type), railing_type())) {
        return core::Result<RailingEvaluationRecipe>::failure({core::ErrorCode::validation_failed,
            "The selected railing recipe node has incompatible ports."});
    }
    return decode_railing_recipe(id, node->parameters_digest);
}

core::Result<eval::NodeId> set_railing_recipe(eval::EvaluationGraph& graph, const RailingEvaluationRecipe& recipe) {
    using Result = core::Result<eval::NodeId>;
    const auto reference = encode_railing_recipe(recipe);
    const auto canonical = decode_railing_recipe(recipe.node, reference);
    if (!canonical) return Result::failure(canonical.error());
    for (const auto& member : recipe.members) {
        if (!member.output) continue;
        const auto* node = graph.find_node(member.output);
        if (!node || !matches_type(graph.find_type(node->type), sweep_type())) {
            return Result::failure({core::ErrorCode::validation_failed, "The railing recipe must reference typed sweep outputs."});
        }
    }
    const auto old = find_railing_recipe(graph, recipe.parameters.source_identity);
    if (!old) return Result::failure(old.error());
    if ((old.value() ? old.value()->node : eval::NodeId{}) != recipe.node) {
        return Result::failure({core::ErrorCode::stale_data, "The selected railing recipe has changed."});
    }
    if (!recipe.node) {
        const auto definition = railing_type();
        if (auto registered = ensure_type(graph, definition); !registered) return Result::failure(registered.error());
        return graph.create_node(definition.id, reference);
    }
    const auto bytes = graph.serialize();
    if (!bytes) return Result::failure(bytes.error());
    const std::array edits{eval::GraphParameterEdit{recipe.node, reference}};
    const auto edited = graph.replace_node_parameters(authored_digest(bytes.value()).hex(), edits);
    if (!edited) return Result::failure(edited.error());
    return Result::success(recipe.node);
}

core::Result<SweepEvaluationGraph> make_sweep_evaluation_graph(
    const ProjectDocument& project, std::string_view sweep_identity) {
    return append_sweep_evaluation_graph(project, {}, sweep_identity);
}

core::Result<SweepEvaluationGraph> append_sweep_evaluation_graph(
    const ProjectDocument& project, eval::EvaluationGraph graph, std::string_view sweep_identity) {
    using Result = core::Result<SweepEvaluationGraph>;
    const auto sweep = project.sweep_sources().find(std::string(sweep_identity));
    if (sweep == project.sweep_sources().end()) {
        return Result::failure({core::ErrorCode::not_found, "The project does not contain that authored sweep."});
    }
    const auto curve = project.curve_paths().find(sweep->second.centerline_identity);
    if (curve == project.curve_paths().end() || curve->second.source_revision != sweep->second.centerline_revision) {
        return Result::failure({core::ErrorCode::stale_data, "The sweep centerline revision is unavailable."});
    }
    const auto curve_definition = curve_type();
    const auto sweep_definition = sweep_type();
    if (auto registered = ensure_type(graph, curve_definition); !registered) return Result::failure(registered.error());
    if (auto registered = ensure_type(graph, sweep_definition); !registered) return Result::failure(registered.error());
    const auto curve_digest = authored_digest(curve->second.serialize());
    const auto sweep_digest = authored_digest(sweep->second.serialize());
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    eval::NodeId curve_node{};
    for (const auto& node : snapshot.value().nodes) {
        if (node.type != curve_definition.id && node.type != sweep_definition.id) continue;
        const auto digest = assets::Sha256Digest::from_hex(node.parameters_digest);
        if (!digest) continue;
        if (node.type == sweep_definition.id && digest.value() == sweep_digest) {
            return Result::failure({core::ErrorCode::invalid_state, "This exact sweep source already has a node in the graph."});
        }
        if (!curve_node && node.type == curve_definition.id && digest.value() == curve_digest) curve_node = node.id;
    }
    if (!curve_node) {
        const auto created = graph.create_node(curve_definition.id, curve_digest.hex());
        if (!created) return Result::failure(created.error());
        curve_node = created.value();
    }
    const auto sweep_node = graph.create_node(sweep_definition.id, sweep_digest.hex());
    if (!sweep_node) return Result::failure(sweep_node.error());
    if (auto linked = graph.connect({curve_node, kCurvePort, sweep_node.value(), kCurvePort}); !linked) {
        return Result::failure(linked.error());
    }
    return Result::success({std::move(graph), sweep_node.value(), curve_node});
}

core::Result<SweepEvaluationGraph> rebind_sweep_evaluation_graph(
    const ProjectDocument& project, eval::EvaluationGraph graph, eval::NodeId output,
    std::string_view sweep_identity) {
    using Result = core::Result<SweepEvaluationGraph>;
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto input = sweep_input(graph, snapshot.value(), output);
    if (!input) return Result::failure(input.error());
    const auto sweep = project.sweep_sources().find(std::string(sweep_identity));
    if (sweep == project.sweep_sources().end()) {
        return Result::failure({core::ErrorCode::not_found, "The project does not contain that authored sweep."});
    }
    const auto curve = project.curve_paths().find(sweep->second.centerline_identity);
    if (curve == project.curve_paths().end() || curve->second.source_revision != sweep->second.centerline_revision) {
        return Result::failure({core::ErrorCode::stale_data, "The selected sweep's centerline revision is unavailable."});
    }
    const auto sweep_hash = authored_digest(sweep->second.serialize());
    const auto curve_hash = authored_digest(curve->second.serialize());
    const auto old_curve = input.value().output_node;
    const auto current_curve_hash = assets::Sha256Digest::from_hex(graph.find_node(old_curve)->parameters_digest);
    const auto current_sweep_hash = assets::Sha256Digest::from_hex(graph.find_node(output)->parameters_digest);
    const bool same_curve = current_curve_hash && current_curve_hash.value() == curve_hash;
    const bool same_sweep = current_sweep_hash && current_sweep_hash.value() == sweep_hash;
    if (same_curve && same_sweep) {
        return Result::failure({core::ErrorCode::invalid_state, "This sweep node already binds the selected authored sources."});
    }
    eval::NodeId matching_curve{};
    for (const auto& node : snapshot.value().nodes) {
        if (node.type.value != kEvaluationSweepType && node.type.value != kEvaluationCurveType) continue;
        const auto digest = assets::Sha256Digest::from_hex(node.parameters_digest);
        if (!digest) continue;
        if (node.id != output && node.type.value == kEvaluationSweepType && digest.value() == sweep_hash) {
            return Result::failure({core::ErrorCode::invalid_state, "The selected authored sweep already has another output node."});
        }
        if (!matching_curve && node.type.value == kEvaluationCurveType && digest.value() == curve_hash) {
            matching_curve = node.id;
        }
    }
    const auto consumers = std::count_if(snapshot.value().connections.begin(), snapshot.value().connections.end(),
        [old_curve](const auto& connection) { return connection.output_node == old_curve; });
    const bool retarget_curve = !same_curve && consumers == 1;
    std::array<eval::GraphParameterEdit, 2U> edits;
    std::size_t count = 0U;
    if (!same_sweep) edits[count++] = {output, sweep_hash.hex()};
    if (retarget_curve) edits[count++] = {old_curve, curve_hash.hex()};
    if (count != 0U) {
        const auto serialized = graph.serialize();
        if (!serialized) return Result::failure(serialized.error());
        const auto edited = graph.replace_node_parameters(authored_digest(serialized.value()).hex(),
            std::span<const eval::GraphParameterEdit>{edits}.first(count));
        if (!edited) return Result::failure(edited.error());
    }
    auto bound_curve = old_curve;
    if (!same_curve && !retarget_curve) {
        if (!matching_curve) {
            const auto created = graph.create_node({std::string(kEvaluationCurveType)}, curve_hash.hex());
            if (!created) return Result::failure(created.error());
            matching_curve = created.value();
        }
        if (auto removed = graph.disconnect(input.value()); !removed) return Result::failure(removed.error());
        if (auto connected = graph.connect({matching_curve, kCurvePort, output, kCurvePort}); !connected)
            return Result::failure(connected.error());
        bound_curve = matching_curve;
    }
    const auto resolved = resolve_sweep_evaluation_graph(project, graph, output);
    if (!resolved) return Result::failure(resolved.error());
    return Result::success({std::move(graph), output, bound_curve});
}

core::Result<std::string> resolve_sweep_evaluation_graph(
    const ProjectDocument& project, const eval::EvaluationGraph& graph, eval::NodeId output) {
    using Result = core::Result<std::string>;
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto input = sweep_input(graph, snapshot.value(), output);
    if (!input) return Result::failure(input.error());
    const auto* sweep_node = graph.find_node(output);
    const auto* curve_node = graph.find_node(input.value().output_node);
    const auto digest = assets::Sha256Digest::from_hex(sweep_node->parameters_digest);
    if (!digest) return Result::failure(digest.error().with_context("sweep node parameter digest"));
    const auto curve_digest = assets::Sha256Digest::from_hex(curve_node->parameters_digest);
    if (!curve_digest) return Result::failure(curve_digest.error().with_context("curve node parameter digest"));
    for (const auto& [identity, source] : project.sweep_sources()) {
        if (authored_digest(source.serialize()) != digest.value()) continue;
        const auto centerline = project.curve_paths().find(source.centerline_identity);
        if (centerline == project.curve_paths().end() ||
            centerline->second.source_revision != source.centerline_revision ||
            authored_digest(centerline->second.serialize()) != curve_digest.value()) {
            return Result::failure({core::ErrorCode::stale_data, "The connected curve does not match the sweep's authored centerline."});
        }
        return Result::success(identity);
    }
    return Result::failure({core::ErrorCode::stale_data, "The sweep node's exact authored source is unavailable."});
}

core::Result<SweepEvaluationOutput> resolve_sweep_evaluation_output(
    const ProjectDocument& project, const eval::EvaluationGraph& graph, eval::NodeId output) {
    using Result = core::Result<SweepEvaluationOutput>;
    const auto* node = graph.find_node(output);
    if (!node || node->type.value != kEvaluationSweepMaterialType) {
        auto sweep = resolve_sweep_evaluation_graph(project, graph, output);
        if (!sweep) return Result::failure(sweep.error());
        return Result::success({std::move(sweep).value(), std::nullopt});
    }
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto geometry = material_sweep_input(graph, snapshot.value(), output);
    if (!geometry) return Result::failure(geometry.error());
    auto sweep = resolve_sweep_evaluation_graph(project, graph, geometry.value());
    if (!sweep) return Result::failure(sweep.error());

    const auto& reference = node->parameters_digest;
    const auto separator = reference.find(':');
    render::MaterialId material = 0U;
    if (separator == std::string::npos ||
        !assets::Sha256Digest::from_hex(std::string_view{reference}.substr(separator + 1U))) {
        return Result::failure({core::ErrorCode::validation_failed, "The sweep material node's parameter digest is invalid."});
    }
    const auto* end = reference.data() + separator;
    const auto id = std::from_chars(reference.data(), end, material);
    if (id.ec != std::errc{} || id.ptr != end || material == 0U) {
        return Result::failure({core::ErrorCode::validation_failed, "The sweep material node's parameter reference is invalid."});
    }
    const auto expected = sweep_material_reference(project.material_catalog(), material);
    if (!expected) return Result::failure(expected.error());
    if (expected.value() != reference) {
        return Result::failure({core::ErrorCode::stale_data, "The sweep material changed. Review a material rebind."});
    }
    return Result::success({std::move(sweep).value(), material});
}

core::Result<SweepMaterialEvaluationGraph> bind_sweep_evaluation_material(
    const ProjectDocument& project, eval::EvaluationGraph graph, eval::NodeId output, render::MaterialId material) {
    using Result = core::Result<SweepMaterialEvaluationGraph>;
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto* node = graph.find_node(output);
    if (!node) return Result::failure({core::ErrorCode::not_found, "The selected graph output is missing."});
    const bool rebind = node->type.value == kEvaluationSweepMaterialType;
    auto geometry = output;
    if (rebind) {
        const auto input = material_sweep_input(graph, snapshot.value(), output);
        if (!input) return Result::failure(input.error());
        geometry = input.value();
    }
    auto sweep = resolve_sweep_evaluation_graph(project, graph, geometry);
    if (!sweep) return Result::failure(sweep.error());
    const auto reference = sweep_material_reference(project.material_catalog(), material);
    if (!reference) return Result::failure(reference.error());
    for (const auto& edge : snapshot.value().connections) {
        if (edge.output_node != geometry || edge.output_port != kMeshPort || edge.input_port != kMeshPort) continue;
        const auto* other = graph.find_node(edge.input_node);
        if (other && other->type.value == kEvaluationSweepMaterialType && other->parameters_digest == reference.value()) {
            return Result::failure({core::ErrorCode::invalid_state, "This sweep already has an output for the exact material source."});
        }
    }
    const auto definition = sweep_material_type();
    if (auto registered = ensure_type(graph, definition); !registered) return Result::failure(registered.error());
    if (rebind) {
        const auto bytes = graph.serialize();
        if (!bytes) return Result::failure(bytes.error());
        const std::array edits{eval::GraphParameterEdit{output, reference.value()}};
        const auto edited = graph.replace_node_parameters(authored_digest(bytes.value()).hex(), edits);
        if (!edited) return Result::failure(edited.error());
    } else {
        const auto created = graph.create_node(definition.id, reference.value());
        if (!created) return Result::failure(created.error());
        output = created.value();
        if (auto linked = graph.connect({geometry, kMeshPort, output, kMeshPort}); !linked) return Result::failure(linked.error());
    }
    return Result::success({std::move(graph), output, {std::move(sweep).value(), material}});
}

} // namespace carto::project
