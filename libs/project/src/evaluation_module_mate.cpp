#include <carto/project/evaluation_module_mate.hpp>

#include <algorithm>
#include <array>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>

namespace carto::project {
namespace {

const eval::NodeTypeId kType{"carto.geometry.module_mate.v1"};
const eval::PortId kPort{"recipe"};

bool compatible(const eval::NodeTypeDefinition* type) {
    if (!type || type->ports.size() != 1U) return false;
    const auto* port = type->find_port(kPort);
    return port && port->direction == eval::PortDirection::output && port->value_kind == eval::ValueKind::scalar;
}

std::string encode(const ModuleMateRecipe& recipe) {
    const auto anchor = [](const ModuleMateAnchor& value) {
        return std::to_string(value.object.value) + ':' + std::to_string(value.mesh_asset) + ':' +
            std::to_string(value.face.value) + ':' + std::to_string(value.edge.value) + ':' + value.boundary_digest.hex();
    };
    return "mate-v1:" + anchor(recipe.moving) + ':' + anchor(recipe.target);
}

core::Result<ModuleMateRecipe> decode(eval::NodeId node, std::string_view reference) {
    using Result = core::Result<ModuleMateRecipe>;
    const auto invalid = [] {
        return Result::failure({core::ErrorCode::validation_failed, "The module mate recipe is malformed or noncanonical."});
    };
    if (reference.size() > 384U) return invalid();
    std::string readable{reference};
    std::replace(readable.begin(), readable.end(), ':', ' ');
    std::istringstream in(std::move(readable));
    in.imbue(std::locale::classic());
    ModuleMateRecipe recipe{node, {}, {}};
    const auto read_anchor = [&](ModuleMateAnchor& anchor) {
        std::string digest;
        if (!(in >> anchor.object.value >> anchor.mesh_asset >> anchor.face.value >> anchor.edge.value >> digest) ||
            !anchor.object || anchor.mesh_asset == 0U || !anchor.face || !anchor.edge) return false;
        const auto parsed = assets::Sha256Digest::from_hex(digest);
        if (!parsed || parsed.value().is_zero()) return false;
        anchor.boundary_digest = parsed.value();
        return true;
    };
    std::string version;
    if (!(in >> version) || version != "mate-v1" || !read_anchor(recipe.moving) || !read_anchor(recipe.target) ||
        recipe.moving.object == recipe.target.object || encode(recipe) != reference) return invalid();
    return Result::success(std::move(recipe));
}

assets::Sha256Digest digest_text(std::string_view text) {
    return assets::sha256(std::span{reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

} // namespace

core::Result<assets::Sha256Digest> module_mate_boundary_digest(
    const geometry::EditableMesh& mesh, geometry::FaceId face_id, geometry::EdgeId edge_id) {
    using Result = core::Result<assets::Sha256Digest>;
    const auto* face = mesh.find_face(face_id);
    const auto* edge = mesh.find_edge(edge_id);
    if (!face || !edge || face->vertices.size() < 3U || face->vertices.size() > 1'024U) {
        return Result::failure({core::ErrorCode::stale_data, "The saved mate face or edge is missing or outside its topology bound."});
    }
    const auto& vertices = face->vertices;
    for (std::size_t i = 0U; i < vertices.size(); ++i) {
        const auto first = vertices[i];
        const auto second = vertices[(i + 1U) % vertices.size()];
        if (!((edge->first == first && edge->second == second) ||
              (edge->first == second && edge->second == first))) continue;
        std::string boundary = "carto.module-mate.face-boundary.v1:" + std::to_string(edge->first.value) +
            ':' + std::to_string(edge->second.value);
        for (std::size_t j = 0U; j < vertices.size(); ++j) {
            boundary += ':' + std::to_string(vertices[(i + j) % vertices.size()].value);
        }
        return Result::success(digest_text(boundary));
    }
    return Result::failure({core::ErrorCode::stale_data, "The mate edge is no longer on its recorded face boundary."});
}

core::Result<std::optional<ModuleMateRecipe>> find_module_mate_recipe(
    const eval::EvaluationGraph& graph, scene::ObjectId moving) {
    using Result = core::Result<std::optional<ModuleMateRecipe>>;
    if (!moving) return Result::failure({core::ErrorCode::invalid_argument, "Select a moving module."});
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto prefix = "mate-v1:" + std::to_string(moving.value) + ':';
    std::optional<ModuleMateRecipe> recipe;
    for (const auto& node : snapshot.value().nodes) {
        if (node.type != kType || !node.parameters_digest.starts_with(prefix)) continue;
        if (recipe || !compatible(graph.find_type(node.type)) ||
            std::any_of(snapshot.value().connections.begin(), snapshot.value().connections.end(),
                [&](const auto& edge) { return edge.input_node == node.id || edge.output_node == node.id; }))
            return Result::failure({core::ErrorCode::validation_failed, "The module requires one unconnected mate recipe."});
        auto decoded = decode(node.id, node.parameters_digest);
        if (!decoded) return Result::failure(decoded.error());
        recipe = std::move(decoded).value();
    }
    return Result::success(std::move(recipe));
}

core::Result<std::vector<ModuleMateRecipe>> find_module_mates_for_target(
    const eval::EvaluationGraph& graph, scene::ObjectId target, bool include_descendants) {
    using Result = core::Result<std::vector<ModuleMateRecipe>>;
    if (!target) return Result::failure({core::ErrorCode::invalid_argument, "Select a mate target."});
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());

    std::set<eval::NodeId> connected;
    for (const auto& edge : snapshot.value().connections) {
        connected.insert(edge.input_node);
        connected.insert(edge.output_node);
    }
    std::set<scene::ObjectId> moving;
    std::map<scene::ObjectId, std::vector<ModuleMateRecipe>> children;
    for (const auto& node : snapshot.value().nodes) {
        if (node.type != kType) continue;
        if (!compatible(graph.find_type(node.type)) || connected.contains(node.id))
            return Result::failure({core::ErrorCode::validation_failed, "Each saved mate must be an unconnected recipe."});
        auto decoded = decode(node.id, node.parameters_digest);
        if (!decoded) return Result::failure(decoded.error());
        if (!moving.insert(decoded.value().moving.object).second)
            return Result::failure({core::ErrorCode::validation_failed, "A module has more than one saved mate."});
        if (include_descendants || decoded.value().target.object == target) {
            auto& siblings = children[decoded.value().target.object];
            siblings.push_back(std::move(decoded).value());
        }
    }

    constexpr std::size_t kMaxTargetMates = 64U;
    std::vector<ModuleMateRecipe> recipes;
    std::vector<scene::ObjectId> parents{target};
    std::set<scene::ObjectId> visited{target};
    for (std::size_t i = 0U; i < parents.size(); ++i) {
        const auto found = children.find(parents[i]);
        if (found == children.end()) continue;
        auto& siblings = found->second;
        if (siblings.size() > kMaxTargetMates - recipes.size())
            return Result::failure({core::ErrorCode::unsupported, "Review at most 64 saved mates as a group."});
        std::sort(siblings.begin(), siblings.end(), [](const auto& left, const auto& right) {
            return left.moving.object < right.moving.object;
        });
        for (auto& recipe : siblings) {
            const auto child = recipe.moving.object;
            if (!visited.insert(child).second)
                return Result::failure({core::ErrorCode::validation_failed, "The saved mate hierarchy contains a cycle."});
            if (include_descendants) parents.push_back(child);
            recipes.push_back(std::move(recipe));
        }
    }
    return Result::success(std::move(recipes));
}

core::Result<eval::NodeId> set_module_mate_recipe(eval::EvaluationGraph& graph, const ModuleMateRecipe& recipe) {
    using Result = core::Result<eval::NodeId>;
    const auto prior = find_module_mate_recipe(graph, recipe.moving.object);
    if (!prior) return Result::failure(prior.error());
    if ((prior.value() ? prior.value()->node : eval::NodeId{}) != recipe.node)
        return Result::failure({core::ErrorCode::stale_data, "The saved mate recipe identity changed."});
    const auto reference = encode(recipe);
    if (const auto canonical = decode(recipe.node, reference); !canonical) return Result::failure(canonical.error());
    if (!recipe.node) {
        if (!graph.find_type(kType)) {
            if (auto registered = graph.register_type({kType, {{kPort, eval::PortDirection::output, eval::ValueKind::scalar}}});
                !registered) return Result::failure(registered.error());
        } else if (!compatible(graph.find_type(kType))) {
            return Result::failure({core::ErrorCode::validation_failed, "The project has an incompatible module mate type."});
        }
        return graph.create_node(kType, reference);
    }
    if (encode(*prior.value()) == reference) return Result::success(recipe.node);
    const auto bytes = graph.serialize();
    if (!bytes) return Result::failure(bytes.error());
    const std::array edits{eval::GraphParameterEdit{recipe.node, reference}};
    if (auto changed = graph.replace_node_parameters(digest_text(bytes.value()).hex(), edits); !changed)
        return Result::failure(changed.error());
    return Result::success(recipe.node);
}

} // namespace carto::project
