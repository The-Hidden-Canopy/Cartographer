#include <carto/production/prepared_scene.hpp>

#include <carto/navgraph/envelope.hpp>
#include <carto/production/bake_graph.hpp>
#include <carto/project/project.hpp>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <string_view>
#include <set>
#include <span>
#include <sstream>
#include <tuple>
#include <type_traits>
#include <utility>

namespace carto::production {
namespace {

constexpr std::string_view kMagic = "CARTOGRAPHER_PREPARED_SCENE";
constexpr std::size_t kMaxIdentityBytes = 192U;
constexpr std::size_t kMaxNameBytes = 512U;
constexpr std::size_t kMaxPathBytes = 1'024U;
constexpr std::size_t kMaxDetailBytes = 2'048U;

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic validation(std::string message) {
    return core::Diagnostic(core::ErrorCode::validation_failed, std::move(message));
}

bool safe_text(std::string_view value, std::size_t maximum, bool allow_empty = false) {
    if ((!allow_empty && value.empty()) || value.size() > maximum) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
        return byte >= 0x20U && byte != 0x7fU && byte != '\t' &&
            byte != '\r' && byte != '\n';
    });
}

bool safe_identity(std::string_view value) {
    return !value.empty() && value.size() <= kMaxIdentityBytes &&
        std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return (byte >= 'a' && byte <= 'z') ||
                (byte >= 'A' && byte <= 'Z') ||
                (byte >= '0' && byte <= '9') || byte == '.' || byte == '_' ||
                byte == '-' || byte == ':' || byte == '/';
        });
}

bool safe_relative_path(std::string_view value) {
    if (!safe_text(value, kMaxPathBytes) || value.find("://") != std::string_view::npos ||
        value.find('\\') != std::string_view::npos || value.find(':') != std::string_view::npos) {
        return false;
    }
    const std::filesystem::path path(value);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) return false;
    for (const auto& component : path) {
        if (component == "." || component == ".." || component.empty()) return false;
    }
    return true;
}

std::string case_fold(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char byte) {
        return static_cast<char>(std::tolower(byte));
    });
    return value;
}

bool valid_handedness(PreparedHandedness value) {
    return value == PreparedHandedness::right_handed ||
        value == PreparedHandedness::left_handed;
}

bool valid_axis(PreparedAxis value) {
    return static_cast<unsigned>(value) <=
        static_cast<unsigned>(PreparedAxis::negative_z);
}

unsigned axis_dimension(PreparedAxis value) {
    return static_cast<unsigned>(value) % 3U;
}

bool valid_product_kind(PreparedProductKind value) {
    return static_cast<unsigned>(value) <=
        static_cast<unsigned>(PreparedProductKind::character_manifest);
}

bool valid_dependency_disposition(PreparedDependencyDisposition value) {
    return static_cast<unsigned>(value) <=
        static_cast<unsigned>(PreparedDependencyDisposition::unresolved);
}

bool valid_capability_evidence(PreparedCapabilityEvidence value) {
    return static_cast<unsigned>(value) <=
        static_cast<unsigned>(PreparedCapabilityEvidence::unsupported);
}

bool valid_source_kind(PreparedSourceEntityKind value) {
    return static_cast<unsigned>(value) <=
        static_cast<unsigned>(PreparedSourceEntityKind::instance_field);
}

bool valid_prepared_kind(PreparedEntityKind value) {
    return static_cast<unsigned>(value) <=
        static_cast<unsigned>(PreparedEntityKind::instance_field);
}

// World-model primitives preserve their stable source identity inside the
// prepared world-model product, so source and prepared world kinds share one
// ordinal layout and map onto each other one-to-one.
bool is_world_source_kind(PreparedSourceEntityKind value) {
    return value == PreparedSourceEntityKind::semantic_area ||
        value == PreparedSourceEntityKind::semantic_path ||
        value == PreparedSourceEntityKind::structure_graph ||
        value == PreparedSourceEntityKind::instance_field;
}

bool is_world_prepared_kind(PreparedEntityKind value) {
    return value == PreparedEntityKind::semantic_area ||
        value == PreparedEntityKind::semantic_path ||
        value == PreparedEntityKind::structure_graph ||
        value == PreparedEntityKind::instance_field;
}

PreparedEntityKind world_prepared_kind(PreparedSourceEntityKind kind) {
    return static_cast<PreparedEntityKind>(static_cast<unsigned>(kind));
}

template <typename T, typename Projection>
bool strictly_sorted_unique(const std::vector<T>& values, Projection projection) {
    for (std::size_t index = 1U; index < values.size(); ++index) {
        if (!(projection(values[index - 1U]) < projection(values[index]))) return false;
    }
    return true;
}

template <typename T>
bool read_unsigned(std::istream& input, T& value) {
    static_assert(std::is_integral_v<T> && std::is_unsigned_v<T>);
    std::string token;
    if (!(input >> token)) return false;
    T parsed = 0U;
    const auto result = std::from_chars(
        token.data(), token.data() + token.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) {
        return false;
    }
    value = parsed;
    return true;
}

bool read_count(std::istream& input, std::size_t& value) {
    std::uint64_t encoded = 0U;
    if (!read_unsigned(input, encoded) || encoded > kMaxPreparedSceneRecords ||
        encoded > std::numeric_limits<std::size_t>::max()) {
        return false;
    }
    value = static_cast<std::size_t>(encoded);
    return true;
}

bool read_bool(std::istream& input, bool& value) {
    unsigned encoded = 0U;
    if (!read_unsigned(input, encoded) || encoded > 1U) return false;
    value = encoded != 0U;
    return true;
}

template <typename Enum>
bool read_enum(std::istream& input, unsigned maximum, Enum& value) {
    unsigned encoded = 0U;
    if (!read_unsigned(input, encoded) || encoded > maximum) return false;
    value = static_cast<Enum>(encoded);
    return true;
}

bool require_token(std::istream& input, std::string_view expected) {
    std::string token;
    return static_cast<bool>(input >> token) && token == expected;
}

core::Result<assets::Sha256Digest> parse_digest(std::string_view encoded) {
    const auto digest = assets::Sha256Digest::from_hex(encoded);
    if (!digest || digest.value().is_zero()) {
        return core::Result<assets::Sha256Digest>::failure(
            validation("prepared-scene digest is invalid"));
    }
    return digest;
}

assets::Sha256Digest digest_bytes(std::span<const std::uint8_t> bytes) {
    return assets::sha256(bytes);
}

assets::Sha256Digest digest_text(std::string_view text) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

std::uint32_t infer_channel_mask(const RenderMeshArtifact& mesh) {
    std::uint32_t channels = prepared_positions | prepared_normals |
        prepared_source_correspondence;
    const auto every = [&mesh](auto member) {
        return !mesh.vertices.empty() &&
            std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                [member](const RenderMeshVertex& vertex) {
                    return (vertex.*member).has_value();
                });
    };
    if (every(&RenderMeshVertex::uv)) channels |= prepared_uv0;
    if (every(&RenderMeshVertex::uv1)) channels |= prepared_uv1;
    if (every(&RenderMeshVertex::color)) channels |= prepared_colors;
    if (every(&RenderMeshVertex::tangent)) channels |= prepared_tangents;
    if (std::any_of(mesh.submeshes.begin(), mesh.submeshes.end(),
            [](const RenderMeshSubmesh& submesh) {
                return submesh.material_slot.has_value();
            })) {
        channels |= prepared_material_regions;
    }
    return channels;
}

std::vector<std::uint32_t> infer_material_regions(const RenderMeshArtifact& mesh) {
    std::vector<std::uint32_t> regions;
    for (const auto& submesh : mesh.submeshes) {
        if (submesh.material_slot.has_value()) {
            regions.push_back(submesh.material_slot.value());
        }
    }
    std::sort(regions.begin(), regions.end());
    regions.erase(std::unique(regions.begin(), regions.end()), regions.end());
    return regions;
}

void collect_texture_binding(
    const render::TextureRef& binding,
    std::set<assets::TextureAssetId>& textures,
    std::set<render::SamplerId>& samplers) {
    if (!binding) return;
    textures.insert(binding.asset);
    if (binding.sampler != 0U) samplers.insert(binding.sampler);
}

void collect_material_dependencies(
    const render::StandardMaterial& material,
    std::set<assets::TextureAssetId>& textures,
    std::set<render::SamplerId>& samplers) {
    collect_texture_binding(material.base_color, textures, samplers);
    collect_texture_binding(material.metallic_roughness, textures, samplers);
    collect_texture_binding(material.normal, textures, samplers);
    collect_texture_binding(material.occlusion, textures, samplers);
    collect_texture_binding(material.emissive, textures, samplers);
    collect_texture_binding(material.transmission_map, textures, samplers);
    collect_texture_binding(material.thickness_map, textures, samplers);
    collect_texture_binding(material.anisotropy_map, textures, samplers);
    collect_texture_binding(material.clearcoat_map, textures, samplers);
    collect_texture_binding(material.clearcoat_roughness_map, textures, samplers);
    collect_texture_binding(material.clearcoat_normal_map, textures, samplers);
}

std::string texture_extension(assets::TextureSourceFormat format) {
    switch (format) {
    case assets::TextureSourceFormat::png: return "png";
    case assets::TextureSourceFormat::jpeg: return "jpg";
    case assets::TextureSourceFormat::tga: return "tga";
    case assets::TextureSourceFormat::dds: return "dds";
    case assets::TextureSourceFormat::exr: return "exr";
    case assets::TextureSourceFormat::pfm: return "pfm";
    }
    return "bin";
}

} // namespace

core::Result<project::MaterialCatalog> compose_prepared_material_catalog(
    const project::ProjectDocument& document,
    const ResolvedPreparationScope& scope) {
    if (auto result = document.validate(); !result) {
        return core::Result<project::MaterialCatalog>::failure(
            result.error().with_context("prepared material source document"));
    }
    if (auto result = scope.validate(document); !result) {
        return core::Result<project::MaterialCatalog>::failure(
            result.error().with_context("prepared material scope"));
    }

    const auto& source = document.material_catalog();
    std::vector<project::MaterialRegionAssignment> assignments;
    std::set<render::MaterialId> material_ids;
    std::set<project::MaterialVariantId> variant_ids;
    for (const auto& [key, assignment] : source.assignments()) {
        if (!std::binary_search(
                scope.asset_ids.begin(), scope.asset_ids.end(), key.mesh_asset)) {
            continue;
        }
        assignments.push_back(assignment);
        material_ids.insert(assignment.material);
        if (assignment.variant.has_value()) variant_ids.insert(assignment.variant.value());
    }

    std::set<assets::TextureAssetId> texture_ids;
    std::set<render::SamplerId> sampler_ids;
    std::set<std::string> graph_ids;
    for (const auto material_id : material_ids) {
        const auto material = source.materials().find(material_id);
        if (material == source.materials().end()) {
            return core::Result<project::MaterialCatalog>::failure(validation(
                "prepared material assignment references a missing source material"));
        }
        collect_material_dependencies(
            material->second.definition, texture_ids, sampler_ids);
        const auto binding = source.material_graph_bindings().find(material_id);
        if (binding != source.material_graph_bindings().end()) {
            const auto graph = source.material_graphs().find(binding->second.graph_identity);
            if (graph == source.material_graphs().end()) {
                return core::Result<project::MaterialCatalog>::failure(validation(
                    "prepared material graph binding references a missing graph"));
            }
            const auto digest = graph->second.canonical_digest();
            if (!digest) return core::Result<project::MaterialCatalog>::failure(digest.error());
            if (binding->second.source_revision != graph->second.revision ||
                binding->second.source_digest != digest.value()) {
                return core::Result<project::MaterialCatalog>::failure(core::Diagnostic(
                    core::ErrorCode::stale_data,
                    "prepared material graph binding does not match its pinned source"));
            }
            graph_ids.insert(graph->first);
            // Retain all graph nodes, including disconnected nodes; the
            // source catalog requires every texture reference to resolve.
            for (const auto& node : graph->second.nodes) {
                if (node.kind == project::MaterialGraphNodeKind::texture_sample)
                    texture_ids.insert(node.texture_asset);
            }
        }
    }
    for (const auto variant_id : variant_ids) {
        const auto variant = source.variants().find(variant_id);
        if (variant == source.variants().end()) {
            return core::Result<project::MaterialCatalog>::failure(validation(
                "prepared material assignment references a missing source variant"));
        }
        const auto resolved = source.resolve_material(
            variant->second.base_material, variant_id);
        if (!resolved) {
            return core::Result<project::MaterialCatalog>::failure(resolved.error());
        }
        collect_material_dependencies(resolved.value(), texture_ids, sampler_ids);
    }

    project::MaterialCatalog prepared;
    for (const auto texture_id : texture_ids) {
        const auto texture = source.textures().find(texture_id);
        if (texture == source.textures().end() ||
            !prepared.insert_texture(texture->second)) {
            return core::Result<project::MaterialCatalog>::failure(validation(
                "prepared material closure is missing a source texture"));
        }
    }
    for (const auto sampler_id : sampler_ids) {
        const auto sampler = source.samplers().find(sampler_id);
        if (sampler == source.samplers().end() ||
            !prepared.insert_sampler(sampler->second)) {
            return core::Result<project::MaterialCatalog>::failure(validation(
                "prepared material closure is missing a sampler intent"));
        }
    }
    for (const auto material_id : material_ids) {
        if (auto result = prepared.insert_material(source.materials().at(material_id));
            !result) {
            return core::Result<project::MaterialCatalog>::failure(result.error());
        }
    }
    for (const auto& graph_id : graph_ids) {
        if (auto result = prepared.insert_material_graph(source.material_graphs().at(graph_id)); !result)
            return core::Result<project::MaterialCatalog>::failure(result.error());
    }
    for (const auto material_id : material_ids) {
        const auto binding = source.material_graph_bindings().find(material_id);
        if (binding == source.material_graph_bindings().end()) continue;
        if (auto result = prepared.bind_material_graph(material_id, binding->second.graph_identity); !result)
            return core::Result<project::MaterialCatalog>::failure(result.error());
        if (!binding->second.inputs.parameters.empty() || !binding->second.inputs.surface_inputs.empty()) {
            if (auto result = prepared.set_material_graph_inputs(
                    material_id, binding->second.graph_identity, binding->second.source_revision,
                    binding->second.source_digest, binding->second.inputs); !result)
                return core::Result<project::MaterialCatalog>::failure(result.error());
        }
    }
    for (const auto variant_id : variant_ids) {
        project::MaterialVariant variant = source.variants().at(variant_id);
        if (!variant.permitted_mesh_assets.empty()) {
            std::vector<std::uint64_t> scoped;
            std::set_intersection(
                variant.permitted_mesh_assets.begin(),
                variant.permitted_mesh_assets.end(),
                scope.asset_ids.begin(), scope.asset_ids.end(),
                std::back_inserter(scoped));
            variant.permitted_mesh_assets = std::move(scoped);
        }
        if (auto result = prepared.insert_variant(std::move(variant)); !result) {
            return core::Result<project::MaterialCatalog>::failure(result.error());
        }
    }
    for (auto assignment : assignments) {
        if (auto result = prepared.insert_assignment(std::move(assignment)); !result) {
            return core::Result<project::MaterialCatalog>::failure(result.error());
        }
    }
    if (auto result = prepared.validate(); !result) {
        return core::Result<project::MaterialCatalog>::failure(result.error());
    }
    return core::Result<project::MaterialCatalog>::success(std::move(prepared));
}

core::Result<void> PreparedCoordinateConvention::validate() const {
    if (!std::isfinite(meters_per_unit) || meters_per_unit <= 0.0 ||
        !valid_handedness(handedness) || !valid_axis(up) || !valid_axis(forward) ||
        axis_dimension(up) == axis_dimension(forward)) {
        return core::Result<void>::failure(invalid(
            "prepared coordinate convention is incomplete or degenerate"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedProductReference::validate() const {
    if (!safe_identity(identity) || !valid_product_kind(kind) || format_version == 0U ||
        content_digest.is_zero() || !safe_relative_path(relative_path)) {
        return core::Result<void>::failure(invalid(
            "prepared product identity, kind, version, digest, or path is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedAssetDefinition::validate() const {
    if (id == 0U || !safe_text(name, kMaxNameBytes) ||
        !safe_identity(render_mesh_product) ||
        (lookdev_product.has_value() && !safe_identity(lookdev_product.value())) ||
        channel_mask == 0U || (channel_mask & ~kKnownPreparedMeshChannels) != 0U ||
        (channel_mask & prepared_positions) == 0U ||
        (channel_mask & prepared_normals) == 0U ||
        (channel_mask & prepared_source_correspondence) == 0U ||
        material_regions.size() > kMaxPreparedSceneRecords ||
        !std::is_sorted(material_regions.begin(), material_regions.end()) ||
        std::adjacent_find(material_regions.begin(), material_regions.end()) !=
            material_regions.end() ||
        std::any_of(material_regions.begin(), material_regions.end(),
            [](std::uint32_t region) { return region == 0U; }) ||
        (((channel_mask & prepared_material_regions) != 0U) !=
            !material_regions.empty())) {
        return core::Result<void>::failure(invalid(
            "prepared asset identity, products, channels, or material regions are invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedSceneNode::validate() const {
    constexpr double kMinimumScale = 1e-12;
    if (id == 0U || !safe_text(name, kMaxNameBytes) ||
        (parent.has_value() && (parent.value() == 0U || parent.value() == id)) ||
        (asset.has_value() && asset.value() == 0U) || !local_transform.finite() ||
        std::abs(local_transform.scale.x) <= kMinimumScale ||
        std::abs(local_transform.scale.y) <= kMinimumScale ||
        std::abs(local_transform.scale.z) <= kMinimumScale) {
        return core::Result<void>::failure(invalid(
            "prepared scene node identity, relation, or transform is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedMaterialBinding::validate() const {
    if (asset == 0U || region == 0U || material == 0U ||
        (variant.has_value() && variant.value() == 0U)) {
        return core::Result<void>::failure(invalid(
            "prepared material binding identities must be non-zero"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedDependencyReference::validate() const {
    if (!safe_identity(identity) || !valid_dependency_disposition(disposition) ||
        revision.exhausted() ||
        (content_digest.has_value() && content_digest->is_zero()) ||
        (!relative_path.empty() && !safe_relative_path(relative_path)) ||
        ((disposition == PreparedDependencyDisposition::source_input ||
          disposition == PreparedDependencyDisposition::included_product) &&
            (!content_digest.has_value() || relative_path.empty())) ||
        (required && disposition == PreparedDependencyDisposition::unresolved)) {
        return core::Result<void>::failure(invalid(
            "prepared dependency identity, disposition, digest, path, or requirement is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedCapabilityResult::validate() const {
    if (!safe_identity(feature) || !valid_capability_evidence(evidence) ||
        !safe_text(detail, kMaxDetailBytes) ||
        (required && evidence == PreparedCapabilityEvidence::unsupported)) {
        return core::Result<void>::failure(invalid(
            "prepared capability identity, evidence, detail, or requirement is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedSourceCorrespondence::validate() const {
    const bool region_source = source_kind == PreparedSourceEntityKind::material_region;
    const bool world_source = is_world_source_kind(source_kind);
    const bool binding_target = prepared_kind == PreparedEntityKind::material_binding;
    const bool world_target = is_world_prepared_kind(prepared_kind);
    if (!valid_source_kind(source_kind) || !valid_prepared_kind(prepared_kind) ||
        source_primary == 0U || prepared_primary == 0U ||
        (region_source != (source_secondary != 0U)) ||
        (binding_target != (prepared_secondary != 0U)) ||
        (world_source != world_target) ||
        (world_source &&
            (world_prepared_kind(source_kind) != prepared_kind ||
                source_primary != prepared_primary || prepared_secondary != 0U))) {
        return core::Result<void>::failure(invalid(
            "prepared source correspondence is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedExtensionBinding::validate() const {
    if (!safe_identity(extension_identity) || !safe_identity(schema_identity) ||
        payload_digest.is_zero()) {
        return core::Result<void>::failure(invalid(
            "prepared extension identity, schema, or payload digest is invalid"));
    }
    return core::Result<void>::success();
}

core::Result<void> PreparedSceneEnvelope::validate() const {
    if (!safe_identity(source_namespace) || source_revision.exhausted() ||
        source_digest.is_zero() || !safe_identity(profile_identity) ||
        profile_digest.is_zero()) {
        return core::Result<void>::failure(invalid(
            "prepared-scene source or profile identity is invalid"));
    }
    if (auto result = coordinates.validate(); !result) return result;
    if (products.size() > kMaxPreparedSceneRecords ||
        assets.size() > kMaxPreparedSceneRecords ||
        nodes.size() > kMaxPreparedSceneRecords ||
        material_bindings.size() > kMaxPreparedSceneRecords ||
        dependencies.size() > kMaxPreparedSceneRecords ||
        capabilities.size() > kMaxPreparedSceneRecords ||
        correspondences.size() > kMaxPreparedSceneRecords ||
        extension_bindings.size() > kMaxPreparedExtensionBindings) {
        return core::Result<void>::failure(validation(
            "prepared scene exceeds a bounded collection size"));
    }
    if (!strictly_sorted_unique(products,
            [](const auto& value) { return value.identity; }) ||
        !strictly_sorted_unique(assets,
            [](const auto& value) { return value.id; }) ||
        !strictly_sorted_unique(nodes,
            [](const auto& value) { return value.id; }) ||
        !strictly_sorted_unique(material_bindings, [](const auto& value) {
            return std::tuple{value.asset, value.region};
        }) ||
        !strictly_sorted_unique(dependencies,
            [](const auto& value) { return value.identity; }) ||
        !strictly_sorted_unique(capabilities,
            [](const auto& value) { return value.feature; }) ||
        !strictly_sorted_unique(correspondences, [](const auto& value) {
            return std::tuple{
                static_cast<unsigned>(value.source_kind), value.source_primary,
                value.source_secondary, static_cast<unsigned>(value.prepared_kind),
                value.prepared_primary, value.prepared_secondary};
        }) ||
        !strictly_sorted_unique(extension_bindings, [](const auto& value) {
            return value.extension_identity;
        })) {
        return core::Result<void>::failure(validation(
            "prepared-scene records must be canonically sorted and unique"));
    }

    std::map<std::string, const PreparedProductReference*> product_map;
    std::set<std::string> portable_paths;
    std::size_t material_catalog_products = 0U;
    std::size_t world_model_products = 0U;
    for (const auto& product : products) {
        if (auto result = product.validate(); !result) return result;
        product_map.emplace(product.identity, &product);
        if (product.kind == PreparedProductKind::material_catalog) {
            ++material_catalog_products;
        }
        if (product.kind == PreparedProductKind::world_model) {
            ++world_model_products;
        }
        if (!portable_paths.insert(case_fold(product.relative_path)).second) {
            return core::Result<void>::failure(validation(
                "prepared products collide under case-insensitive paths"));
        }
    }

    std::map<std::uint64_t, const PreparedAssetDefinition*> asset_map;
    for (const auto& asset : assets) {
        if (auto result = asset.validate(); !result) return result;
        const auto render_product = product_map.find(asset.render_mesh_product);
        if (render_product == product_map.end() ||
            render_product->second->kind != PreparedProductKind::render_mesh) {
            return core::Result<void>::failure(validation(
                "prepared asset render product is missing or has the wrong kind"));
        }
        if (asset.lookdev_product.has_value()) {
            const auto lookdev = product_map.find(asset.lookdev_product.value());
            if (lookdev == product_map.end() ||
                lookdev->second->kind != PreparedProductKind::lookdev_draw_package) {
                return core::Result<void>::failure(validation(
                    "prepared asset lookdev product is missing or has the wrong kind"));
            }
        }
        asset_map.emplace(asset.id, &asset);
    }
    if (material_catalog_products > 1U ||
        (!material_bindings.empty() && material_catalog_products != 1U)) {
        return core::Result<void>::failure(validation(
            "prepared material bindings require exactly one scoped material catalog"));
    }

    std::map<std::uint64_t, const PreparedSceneNode*> node_map;
    for (const auto& node : nodes) {
        if (auto result = node.validate(); !result) return result;
        node_map.emplace(node.id, &node);
    }
    for (const auto& node : nodes) {
        if (node.parent.has_value() && !node_map.contains(node.parent.value())) {
            return core::Result<void>::failure(validation(
                "prepared scene node parent does not resolve"));
        }
        if (node.asset.has_value() && !asset_map.contains(node.asset.value())) {
            return core::Result<void>::failure(validation(
                "prepared scene node asset does not resolve"));
        }
        std::set<std::uint64_t> ancestry;
        const PreparedSceneNode* cursor = &node;
        while (cursor->parent.has_value()) {
            if (!ancestry.insert(cursor->id).second) {
                return core::Result<void>::failure(validation(
                    "prepared scene hierarchy contains a cycle"));
            }
            cursor = node_map.at(cursor->parent.value());
        }
    }

    std::set<std::pair<std::uint64_t, std::uint32_t>> binding_keys;
    for (const auto& binding : material_bindings) {
        if (auto result = binding.validate(); !result) return result;
        const auto asset = asset_map.find(binding.asset);
        if (asset == asset_map.end() ||
            !std::binary_search(asset->second->material_regions.begin(),
                asset->second->material_regions.end(), binding.region)) {
            return core::Result<void>::failure(validation(
                "prepared material binding does not resolve to an asset region"));
        }
        binding_keys.emplace(binding.asset, binding.region);
    }
    for (const auto& asset : assets) {
        for (const auto region : asset.material_regions) {
            if (!binding_keys.contains({asset.id, region})) {
                return core::Result<void>::failure(validation(
                    "prepared material region has no source binding"));
            }
        }
    }

    for (const auto& dependency : dependencies) {
        if (auto result = dependency.validate(); !result) return result;
        if (dependency.disposition == PreparedDependencyDisposition::included_product) {
            const auto product = product_map.find(dependency.identity);
            if (product == product_map.end() ||
                !dependency.content_digest.has_value() ||
                product->second->content_digest != dependency.content_digest.value() ||
                product->second->relative_path != dependency.relative_path) {
                return core::Result<void>::failure(validation(
                    "included dependency does not match its prepared product"));
            }
        }
    }
    for (const auto& product : products) {
        const auto dependency = std::lower_bound(
            dependencies.begin(), dependencies.end(), product.identity,
            [](const PreparedDependencyReference& candidate, std::string_view identity) {
                return candidate.identity < identity;
            });
        if (dependency == dependencies.end() || dependency->identity != product.identity ||
            dependency->disposition != PreparedDependencyDisposition::included_product) {
            return core::Result<void>::failure(validation(
                "prepared product is absent from dependency closure"));
        }
    }

    for (const auto& capability : capabilities) {
        if (auto result = capability.validate(); !result) return result;
    }

    std::set<std::uint64_t> covered_assets;
    std::set<std::uint64_t> covered_nodes;
    std::set<std::pair<std::uint64_t, std::uint32_t>> covered_bindings;
    for (const auto& correspondence : correspondences) {
        if (auto result = correspondence.validate(); !result) return result;
        switch (correspondence.prepared_kind) {
        case PreparedEntityKind::asset:
            if (!asset_map.contains(correspondence.prepared_primary)) {
                return core::Result<void>::failure(validation(
                    "source correspondence references a missing prepared asset"));
            }
            covered_assets.insert(correspondence.prepared_primary);
            break;
        case PreparedEntityKind::node:
            if (!node_map.contains(correspondence.prepared_primary)) {
                return core::Result<void>::failure(validation(
                    "source correspondence references a missing prepared node"));
            }
            covered_nodes.insert(correspondence.prepared_primary);
            break;
        case PreparedEntityKind::material_binding: {
            const auto key = std::pair{
                correspondence.prepared_primary,
                static_cast<std::uint32_t>(correspondence.prepared_secondary)};
            if (correspondence.prepared_secondary >
                    std::numeric_limits<std::uint32_t>::max() ||
                !binding_keys.contains(key)) {
                return core::Result<void>::failure(validation(
                    "source correspondence references a missing material binding"));
            }
            covered_bindings.insert(key);
            break;
        }
        default:
            // World-model primitives are preserved inside the content-addressed
            // world-model product; the envelope carries their stable identity
            // correspondences but not their bodies.
            if (world_model_products == 0U) {
                return core::Result<void>::failure(validation(
                    "world correspondence requires the prepared world-model product"));
            }
            break;
        }
    }
    if (covered_assets.size() != assets.size() || covered_nodes.size() != nodes.size() ||
        covered_bindings.size() != material_bindings.size()) {
        return core::Result<void>::failure(validation(
            "prepared entities do not all have explicit source correspondence"));
    }
    for (const auto& binding : extension_bindings) {
        if (auto result = binding.validate(); !result) return result;
    }
    return core::Result<void>::success();
}

std::string PreparedSceneEnvelope::serialize() const {
    std::ostringstream output;
    output << std::setprecision(std::numeric_limits<double>::max_digits10);
    output << kMagic << ' ' << kPreparedSceneVersion << '\n';
    output << "SOURCE " << std::quoted(source_namespace) << ' '
           << source_revision.value() << ' ' << source_digest.hex() << '\n';
    output << "PROFILE " << std::quoted(profile_identity) << ' '
           << profile_digest.hex() << '\n';
    output << "COORDINATES " << coordinates.meters_per_unit << ' '
           << static_cast<unsigned>(coordinates.handedness) << ' '
           << static_cast<unsigned>(coordinates.up) << ' '
           << static_cast<unsigned>(coordinates.forward) << '\n';
    output << "PRODUCTS " << products.size() << '\n';
    for (const auto& product : products) {
        output << "PRODUCT " << std::quoted(product.identity) << ' '
               << static_cast<unsigned>(product.kind) << ' ' << product.format_version << ' '
               << product.content_digest.hex() << ' '
               << std::quoted(product.relative_path) << '\n';
    }
    output << "ASSETS " << assets.size() << '\n';
    for (const auto& asset : assets) {
        output << "ASSET " << asset.id << ' ' << std::quoted(asset.name) << ' '
               << std::quoted(asset.render_mesh_product) << ' '
               << std::quoted(asset.lookdev_product.value_or("")) << ' '
               << asset.channel_mask << ' ' << asset.material_regions.size();
        for (const auto region : asset.material_regions) output << ' ' << region;
        output << '\n';
    }
    output << "NODES " << nodes.size() << '\n';
    for (const auto& node : nodes) {
        output << "NODE " << node.id << ' ' << node.parent.value_or(0U) << ' '
               << node.asset.value_or(0U) << ' ' << (node.visible ? 1U : 0U) << ' '
               << std::quoted(node.name) << ' '
               << node.local_transform.translation.x << ' '
               << node.local_transform.translation.y << ' '
               << node.local_transform.translation.z << ' '
               << node.local_transform.rotation.x << ' '
               << node.local_transform.rotation.y << ' '
               << node.local_transform.rotation.z << ' '
               << node.local_transform.rotation.w << ' '
               << node.local_transform.scale.x << ' '
               << node.local_transform.scale.y << ' '
               << node.local_transform.scale.z << '\n';
    }
    output << "MATERIAL_BINDINGS " << material_bindings.size() << '\n';
    for (const auto& binding : material_bindings) {
        output << "MATERIAL_BINDING " << binding.asset << ' ' << binding.region << ' '
               << binding.material << ' ' << binding.variant.value_or(0U) << '\n';
    }
    output << "DEPENDENCIES " << dependencies.size() << '\n';
    for (const auto& dependency : dependencies) {
        output << "DEPENDENCY " << std::quoted(dependency.identity) << ' '
               << static_cast<unsigned>(dependency.disposition) << ' '
               << (dependency.required ? 1U : 0U) << ' ' << dependency.revision.value() << ' '
               << (dependency.content_digest.has_value()
                       ? dependency.content_digest->hex() : std::string{"-"}) << ' '
               << std::quoted(dependency.relative_path) << '\n';
    }
    output << "CAPABILITIES " << capabilities.size() << '\n';
    for (const auto& capability : capabilities) {
        output << "CAPABILITY " << std::quoted(capability.feature) << ' '
               << static_cast<unsigned>(capability.evidence) << ' '
               << (capability.required ? 1U : 0U) << ' '
               << std::quoted(capability.detail) << '\n';
    }
    output << "CORRESPONDENCES " << correspondences.size() << '\n';
    for (const auto& correspondence : correspondences) {
        output << "CORRESPONDENCE "
               << static_cast<unsigned>(correspondence.source_kind) << ' '
               << correspondence.source_primary << ' ' << correspondence.source_secondary << ' '
               << static_cast<unsigned>(correspondence.prepared_kind) << ' '
               << correspondence.prepared_primary << ' '
               << correspondence.prepared_secondary << '\n';
    }
    output << "EXTENSION_BINDINGS " << extension_bindings.size() << '\n';
    for (const auto& binding : extension_bindings) {
        output << "EXTENSION_BINDING " << std::quoted(binding.extension_identity) << ' '
               << std::quoted(binding.schema_identity) << ' '
               << binding.payload_digest.hex() << '\n';
    }
    output << "END\n";
    return output.str();
}

core::Result<assets::Sha256Digest> PreparedSceneEnvelope::canonical_digest() const {
    if (auto result = validate(); !result) {
        return core::Result<assets::Sha256Digest>::failure(result.error());
    }
    const std::string encoded = serialize();
    return core::Result<assets::Sha256Digest>::success(digest_text(encoded));
}

core::Result<PreparedSceneEnvelope> PreparedSceneEnvelope::deserialize(
    std::string_view text) {
    if (text.size() > kMaxPreparedSceneBytes) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared scene exceeds its serialized size limit"));
    }
    std::istringstream input{std::string(text)};
    std::uint32_t version = 0U;
    if (!require_token(input, kMagic) || !read_unsigned(input, version)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene header is invalid"));
    }
    if (version != kPreparedSceneVersion) {
        return core::Result<PreparedSceneEnvelope>::failure(core::Diagnostic(
            core::ErrorCode::version_mismatch,
            "prepared-scene schema version is unsupported"));
    }

    PreparedSceneEnvelope scene;
    std::uint64_t revision = 0U;
    std::string encoded_digest;
    if (!require_token(input, "SOURCE") ||
        !(input >> std::quoted(scene.source_namespace)) ||
        !read_unsigned(input, revision) || !(input >> encoded_digest)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene source record is invalid"));
    }
    scene.source_revision = core::Revision{revision};
    auto digest = parse_digest(encoded_digest);
    if (!digest) return core::Result<PreparedSceneEnvelope>::failure(digest.error());
    scene.source_digest = digest.value();

    if (!require_token(input, "PROFILE") ||
        !(input >> std::quoted(scene.profile_identity) >> encoded_digest)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene profile record is invalid"));
    }
    digest = parse_digest(encoded_digest);
    if (!digest) return core::Result<PreparedSceneEnvelope>::failure(digest.error());
    scene.profile_digest = digest.value();

    if (!require_token(input, "COORDINATES") ||
        !(input >> scene.coordinates.meters_per_unit) ||
        !read_enum(input, static_cast<unsigned>(PreparedHandedness::left_handed),
            scene.coordinates.handedness) ||
        !read_enum(input, static_cast<unsigned>(PreparedAxis::negative_z),
            scene.coordinates.up) ||
        !read_enum(input, static_cast<unsigned>(PreparedAxis::negative_z),
            scene.coordinates.forward)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene coordinate record is invalid"));
    }

    std::size_t count = 0U;
    if (!require_token(input, "PRODUCTS") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene product count is invalid"));
    }
    scene.products.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedProductReference product;
        if (!require_token(input, "PRODUCT") ||
            !(input >> std::quoted(product.identity)) ||
            !read_enum(input, static_cast<unsigned>(PreparedProductKind::character_manifest),
                product.kind) ||
            !read_unsigned(input, product.format_version) ||
            !(input >> encoded_digest >> std::quoted(product.relative_path))) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene product record is invalid"));
        }
        digest = parse_digest(encoded_digest);
        if (!digest) return core::Result<PreparedSceneEnvelope>::failure(digest.error());
        product.content_digest = digest.value();
        scene.products.push_back(std::move(product));
    }

    if (!require_token(input, "ASSETS") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene asset count is invalid"));
    }
    scene.assets.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedAssetDefinition asset;
        std::string lookdev;
        std::size_t region_count = 0U;
        if (!require_token(input, "ASSET") || !read_unsigned(input, asset.id) ||
            !(input >> std::quoted(asset.name) >> std::quoted(asset.render_mesh_product) >>
              std::quoted(lookdev)) || !read_unsigned(input, asset.channel_mask) ||
            !read_count(input, region_count)) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene asset record is invalid"));
        }
        if (!lookdev.empty()) asset.lookdev_product = std::move(lookdev);
        asset.material_regions.reserve(region_count);
        for (std::size_t region_index = 0U; region_index < region_count; ++region_index) {
            std::uint32_t region = 0U;
            if (!read_unsigned(input, region)) {
                return core::Result<PreparedSceneEnvelope>::failure(validation(
                    "prepared-scene material-region list is invalid"));
            }
            asset.material_regions.push_back(region);
        }
        scene.assets.push_back(std::move(asset));
    }

    if (!require_token(input, "NODES") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene node count is invalid"));
    }
    scene.nodes.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedSceneNode node;
        std::uint64_t parent = 0U;
        std::uint64_t asset = 0U;
        if (!require_token(input, "NODE") || !read_unsigned(input, node.id) ||
            !read_unsigned(input, parent) || !read_unsigned(input, asset) ||
            !read_bool(input, node.visible) || !(input >> std::quoted(node.name)) ||
            !(input >> node.local_transform.translation.x >>
              node.local_transform.translation.y >> node.local_transform.translation.z >>
              node.local_transform.rotation.x >> node.local_transform.rotation.y >>
              node.local_transform.rotation.z >> node.local_transform.rotation.w >>
              node.local_transform.scale.x >> node.local_transform.scale.y >>
              node.local_transform.scale.z)) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene node record is invalid"));
        }
        if (parent != 0U) node.parent = parent;
        if (asset != 0U) node.asset = asset;
        scene.nodes.push_back(std::move(node));
    }

    if (!require_token(input, "MATERIAL_BINDINGS") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene material-binding count is invalid"));
    }
    scene.material_bindings.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedMaterialBinding binding;
        std::uint64_t variant = 0U;
        if (!require_token(input, "MATERIAL_BINDING") ||
            !read_unsigned(input, binding.asset) || !read_unsigned(input, binding.region) ||
            !read_unsigned(input, binding.material) || !read_unsigned(input, variant)) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene material-binding record is invalid"));
        }
        if (variant != 0U) binding.variant = variant;
        scene.material_bindings.push_back(std::move(binding));
    }

    if (!require_token(input, "DEPENDENCIES") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene dependency count is invalid"));
    }
    scene.dependencies.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedDependencyReference dependency;
        std::uint64_t dependency_revision = 0U;
        if (!require_token(input, "DEPENDENCY") ||
            !(input >> std::quoted(dependency.identity)) ||
            !read_enum(input,
                static_cast<unsigned>(PreparedDependencyDisposition::unresolved),
                dependency.disposition) || !read_bool(input, dependency.required) ||
            !read_unsigned(input, dependency_revision) ||
            !(input >> encoded_digest >> std::quoted(dependency.relative_path))) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene dependency record is invalid"));
        }
        dependency.revision = core::Revision{dependency_revision};
        if (encoded_digest != "-") {
            digest = parse_digest(encoded_digest);
            if (!digest) return core::Result<PreparedSceneEnvelope>::failure(digest.error());
            dependency.content_digest = digest.value();
        }
        scene.dependencies.push_back(std::move(dependency));
    }

    if (!require_token(input, "CAPABILITIES") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene capability count is invalid"));
    }
    scene.capabilities.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedCapabilityResult capability;
        if (!require_token(input, "CAPABILITY") ||
            !(input >> std::quoted(capability.feature)) ||
            !read_enum(input,
                static_cast<unsigned>(PreparedCapabilityEvidence::unsupported),
                capability.evidence) || !read_bool(input, capability.required) ||
            !(input >> std::quoted(capability.detail))) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene capability record is invalid"));
        }
        scene.capabilities.push_back(std::move(capability));
    }

    if (!require_token(input, "CORRESPONDENCES") || !read_count(input, count)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared-scene correspondence count is invalid"));
    }
    scene.correspondences.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        PreparedSourceCorrespondence correspondence;
        if (!require_token(input, "CORRESPONDENCE") ||
            !read_enum(input,
                static_cast<unsigned>(PreparedSourceEntityKind::instance_field),
                correspondence.source_kind) ||
            !read_unsigned(input, correspondence.source_primary) ||
            !read_unsigned(input, correspondence.source_secondary) ||
            !read_enum(input,
                static_cast<unsigned>(PreparedEntityKind::instance_field),
                correspondence.prepared_kind) ||
            !read_unsigned(input, correspondence.prepared_primary) ||
            !read_unsigned(input, correspondence.prepared_secondary)) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene correspondence record is invalid"));
        }
        scene.correspondences.push_back(std::move(correspondence));
    }

    // Extension bindings were introduced after the first prepared-scene
    // consumers; absent section means an empty binding set so previously
    // serialized envelopes still reopen deterministically.
    std::string section;
    if (!(input >> section)) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared scene is missing its terminal record"));
    }
    if (section == "EXTENSION_BINDINGS") {
        std::uint64_t binding_count = 0U;
        if (!read_unsigned(input, binding_count) ||
            binding_count > kMaxPreparedExtensionBindings) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared-scene extension-binding count is invalid"));
        }
        scene.extension_bindings.reserve(
            static_cast<std::size_t>(binding_count));
        for (std::uint64_t index = 0U; index < binding_count; ++index) {
            PreparedExtensionBinding binding;
            std::string binding_digest_text;
            if (!require_token(input, "EXTENSION_BINDING") ||
                !(input >> std::quoted(binding.extension_identity)) ||
                !(input >> std::quoted(binding.schema_identity)) ||
                !(input >> binding_digest_text)) {
                return core::Result<PreparedSceneEnvelope>::failure(validation(
                    "prepared-scene extension-binding record is invalid"));
            }
            const auto binding_digest = parse_digest(binding_digest_text);
            if (!binding_digest) {
                return core::Result<PreparedSceneEnvelope>::failure(binding_digest.error());
            }
            binding.payload_digest = binding_digest.value();
            scene.extension_bindings.push_back(std::move(binding));
        }
        if (!require_token(input, "END")) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared scene is missing its terminal record"));
        }
    } else if (section != "END") {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared scene is missing its terminal record"));
    }
    std::string trailing;
    if (input >> trailing) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared scene contains trailing data"));
    }
    if (auto result = scene.validate(); !result) {
        return core::Result<PreparedSceneEnvelope>::failure(result.error());
    }
    return core::Result<PreparedSceneEnvelope>::success(std::move(scene));
}

core::Result<PreparedSceneEnvelope> compose_prepared_scene(
    std::string source_namespace,
    const project::ProjectDocument& document,
    std::string profile_identity,
    assets::Sha256Digest profile_digest,
    std::span<const PreparedAssetInput> asset_inputs,
    std::span<const PreparedWorldPositionInput> world_position_inputs) {
    const auto scope = resolve_preparation_scope(document, PreparationScopeRequest{
        PreparationScopeKind::scene, document.revision(), {}, {}});
    if (!scope) {
        return core::Result<PreparedSceneEnvelope>::failure(scope.error());
    }
    return compose_prepared_scene(
        std::move(source_namespace), document, scope.value(),
        std::move(profile_identity), profile_digest, asset_inputs, world_position_inputs);
}

core::Result<PreparedSceneEnvelope> compose_prepared_scene(
    std::string source_namespace,
    const project::ProjectDocument& document,
    const ResolvedPreparationScope& scope,
    std::string profile_identity,
    assets::Sha256Digest profile_digest,
    std::span<const PreparedAssetInput> asset_inputs,
    std::span<const PreparedWorldPositionInput> world_position_inputs) {
    if (auto result = document.validate(); !result) {
        return core::Result<PreparedSceneEnvelope>::failure(
            result.error().with_context("prepared-scene source document"));
    }
    if (auto result = scope.validate(document); !result) {
        return core::Result<PreparedSceneEnvelope>::failure(
            result.error().with_context("prepared-scene resolved scope"));
    }
    const std::string source_text = document.serialize();
    const assets::Sha256Digest source_digest = digest_text(source_text);

    std::map<std::uint64_t, const PreparedAssetInput*> inputs;
    for (const auto& input : asset_inputs) {
        if (input.mesh_asset == 0U || input.render_mesh == nullptr ||
            !inputs.emplace(input.mesh_asset, &input).second) {
            return core::Result<PreparedSceneEnvelope>::failure(invalid(
                "prepared asset input is missing, zero, or duplicated"));
        }
    }
    if (inputs.size() != scope.asset_ids.size() ||
        !std::equal(scope.asset_ids.begin(), scope.asset_ids.end(), inputs.begin(),
            [](std::uint64_t scoped, const auto& input) {
                return scoped == input.first;
            })) {
        return core::Result<PreparedSceneEnvelope>::failure(validation(
            "prepared asset inputs do not exactly match the resolved stable-ID scope"));
    }

    PreparedSceneEnvelope scene;
    scene.source_namespace = std::move(source_namespace);
    scene.source_revision = document.revision();
    scene.source_digest = source_digest;
    scene.profile_identity = std::move(profile_identity);
    scene.profile_digest = profile_digest;

    bool every_materialized_asset_has_lookdev = true;
    std::set<std::string> material_surface_id_identities;
    for (const auto& [mesh_asset, input] : inputs) {
        const auto source_mesh = document.meshes().find(mesh_asset);
        if (source_mesh == document.meshes().end()) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared asset input references a missing project mesh"));
        }
        const auto& render_mesh = *input->render_mesh;
        if (auto result = render_mesh.validate(); !result) {
            return core::Result<PreparedSceneEnvelope>::failure(
                result.error().with_context("prepared render mesh"));
        }
        if (render_mesh.source_revision != document.revision() ||
            render_mesh.source_digest != source_digest ||
            render_mesh.mesh_revision != source_mesh->second.revision()) {
            return core::Result<PreparedSceneEnvelope>::failure(core::Diagnostic(
                core::ErrorCode::stale_data,
                "prepared render mesh does not match the exact project snapshot"));
        }
        const auto render_bytes = render_mesh.serialize();
        if (!render_bytes) {
            return core::Result<PreparedSceneEnvelope>::failure(render_bytes.error());
        }
        const assets::Sha256Digest render_digest = digest_bytes(render_bytes.value());
        const std::string render_identity =
            "mesh." + std::to_string(mesh_asset) + ".render";
        const std::string render_path =
            "products/mesh-" + std::to_string(mesh_asset) + ".render-mesh-v" +
            std::to_string(kRenderMeshArtifactFormatVersion) + ".bin";
        scene.products.push_back(PreparedProductReference{
            render_identity, PreparedProductKind::render_mesh,
            kRenderMeshArtifactFormatVersion, render_digest, render_path});

        if (input->material_surface_ids != nullptr) {
            const MaterialSurfaceIdMapArtifact& artifact = *input->material_surface_ids;
            if (artifact.recipe.target_mesh_asset != mesh_asset) {
                return core::Result<PreparedSceneEnvelope>::failure(validation(
                    "prepared material/surface ID product targets a different mesh asset"));
            }
            if (auto result = validate_material_surface_id_artifact_source(artifact, document);
                !result) {
                return core::Result<PreparedSceneEnvelope>::failure(result.error());
            }
            const std::string identity = "mesh." + std::to_string(mesh_asset) +
                ".material-surface-ids.uv-" +
                std::to_string(artifact.recipe.target_uv_set) + ".tile-" +
                std::to_string(artifact.recipe.tile_u) + "-" +
                std::to_string(artifact.recipe.tile_v);
            if (!material_surface_id_identities.insert(identity).second) {
                return core::Result<PreparedSceneEnvelope>::failure(validation(
                    "prepared material/surface ID products duplicate a mesh UV tile"));
            }
            const auto product_bytes = artifact.serialize();
            if (!product_bytes) {
                return core::Result<PreparedSceneEnvelope>::failure(product_bytes.error());
            }
            scene.products.push_back(PreparedProductReference{
                identity,
                PreparedProductKind::material_surface_id_data,
                kMaterialSurfaceIdArtifactVersion,
                digest_bytes(product_bytes.value()),
                "products/mesh-" + std::to_string(mesh_asset) +
                    ".material-surface-ids-uv-" +
                    std::to_string(artifact.recipe.target_uv_set) + "-tile-" +
                    std::to_string(artifact.recipe.tile_u) + "-" +
                    std::to_string(artifact.recipe.tile_v) + "-v" +
                    std::to_string(kMaterialSurfaceIdArtifactVersion) + ".bin"});
        }

        PreparedAssetDefinition asset;
        asset.id = mesh_asset;
        asset.name = "Mesh " + std::to_string(mesh_asset);
        asset.render_mesh_product = render_identity;
        asset.channel_mask = infer_channel_mask(render_mesh);
        asset.material_regions = infer_material_regions(render_mesh);

        if (input->lookdev != nullptr) {
            const auto& lookdev = *input->lookdev;
            if (auto result = lookdev.validate(); !result) {
                return core::Result<PreparedSceneEnvelope>::failure(
                    result.error().with_context("prepared lookdev package"));
            }
            if (lookdev.mesh_source_revision != document.revision() ||
                lookdev.mesh_revision != render_mesh.mesh_revision ||
                lookdev.mesh_source_digest != source_digest ||
                lookdev.mesh_artifact_digest != render_digest ||
                lookdev.draws.size() != render_mesh.submeshes.size()) {
                return core::Result<PreparedSceneEnvelope>::failure(core::Diagnostic(
                    core::ErrorCode::stale_data,
                    "prepared lookdev package does not match its exact render mesh"));
            }
            for (const auto& draw : lookdev.draws) {
                if (!draw.material_slot.has_value()) continue;
                const project::MaterialRegionKey key{mesh_asset, draw.material_slot.value()};
                const auto assignment = document.material_catalog().assignments().find(key);
                if (assignment == document.material_catalog().assignments().end() ||
                    assignment->second.material != draw.material_id) {
                    return core::Result<PreparedSceneEnvelope>::failure(validation(
                        "lookdev draw material does not match the durable source assignment"));
                }
            }
            const auto lookdev_bytes = serialize_lookdev_draw_package(lookdev);
            if (!lookdev_bytes) {
                return core::Result<PreparedSceneEnvelope>::failure(lookdev_bytes.error());
            }
            const std::string lookdev_identity =
                "mesh." + std::to_string(mesh_asset) + ".lookdev";
            const std::string lookdev_path =
                "products/mesh-" + std::to_string(mesh_asset) + ".lookdev-v" +
                std::to_string(kLookdevDrawPackageVersion) + ".bin";
            scene.products.push_back(PreparedProductReference{
                lookdev_identity, PreparedProductKind::lookdev_draw_package,
                kLookdevDrawPackageVersion, digest_bytes(lookdev_bytes.value()),
                lookdev_path});
            asset.lookdev_product = lookdev_identity;
        } else if (!asset.material_regions.empty()) {
            every_materialized_asset_has_lookdev = false;
        }
        scene.assets.push_back(std::move(asset));
        scene.correspondences.push_back(PreparedSourceCorrespondence{
            PreparedSourceEntityKind::mesh_asset, mesh_asset, 0U,
            PreparedEntityKind::asset, mesh_asset, 0U});
    }

    for (const auto& object : document.scene().objects_sorted()) {
        if (!std::binary_search(
                scope.node_ids.begin(), scope.node_ids.end(), object.id.value)) {
            continue;
        }
        if (object.mesh_asset.has_value() && !inputs.contains(object.mesh_asset.value())) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared scene scope is missing a mesh referenced by a scene node"));
        }
        scene.nodes.push_back(PreparedSceneNode{
            object.id.value,
            object.name,
            object.parent.has_value()
                ? std::optional<std::uint64_t>{object.parent->value} : std::nullopt,
            object.mesh_asset,
            object.local_transform,
            object.visible,
        });
        scene.correspondences.push_back(PreparedSourceCorrespondence{
            PreparedSourceEntityKind::scene_node, object.id.value, 0U,
            PreparedEntityKind::node, object.id.value, 0U});
    }

    std::set<std::string> world_position_identities;
    for (const PreparedWorldPositionInput& input : world_position_inputs) {
        if (input.artifact == nullptr) {
            return core::Result<PreparedSceneEnvelope>::failure(invalid(
                "prepared world-position input is null"));
        }
        const WorldPositionMapArtifact& artifact = *input.artifact;
        if (auto result = artifact.validate(); !result) {
            return core::Result<PreparedSceneEnvelope>::failure(
                result.error().with_context("prepared world-position artifact"));
        }
        if (auto result = validate_world_position_source(artifact.recipe, document); !result) {
            return core::Result<PreparedSceneEnvelope>::failure(result.error());
        }
        if (!std::binary_search(scope.node_ids.begin(), scope.node_ids.end(),
                artifact.recipe.target_scene_node)) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared world-position product targets a node outside the resolved scope"));
        }
        const std::string identity = "node." +
            std::to_string(artifact.recipe.target_scene_node) + ".world-position.uv-" +
            std::to_string(artifact.recipe.target_uv_set) + ".tile-" +
            std::to_string(artifact.recipe.tile_u) + "-" +
            std::to_string(artifact.recipe.tile_v);
        if (!world_position_identities.insert(identity).second) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "prepared world-position products duplicate a scene-node UV tile"));
        }
        const auto product_bytes = artifact.serialize();
        if (!product_bytes) {
            return core::Result<PreparedSceneEnvelope>::failure(product_bytes.error());
        }
        scene.products.push_back(PreparedProductReference{
            identity,
            PreparedProductKind::world_position_data,
            kWorldPositionArtifactVersion,
            digest_bytes(product_bytes.value()),
            "products/nodes/node-" +
                std::to_string(artifact.recipe.target_scene_node) +
                ".world-position-uv-" + std::to_string(artifact.recipe.target_uv_set) +
                "-tile-" + std::to_string(artifact.recipe.tile_u) + "-" +
                std::to_string(artifact.recipe.tile_v) + "-v" +
                std::to_string(kWorldPositionArtifactVersion) + ".bin"});
    }

    for (const auto& [key, assignment] : document.material_catalog().assignments()) {
        if (!inputs.contains(key.mesh_asset)) continue;
        const auto asset = std::find_if(scene.assets.begin(), scene.assets.end(),
            [&key](const PreparedAssetDefinition& candidate) {
                return candidate.id == key.mesh_asset;
            });
        if (asset == scene.assets.end() ||
            !std::binary_search(asset->material_regions.begin(),
                asset->material_regions.end(), key.region_id)) {
            return core::Result<PreparedSceneEnvelope>::failure(validation(
                "durable material assignment is absent from the prepared mesh regions"));
        }
        scene.material_bindings.push_back(PreparedMaterialBinding{
            key.mesh_asset, key.region_id, assignment.material, assignment.variant});
        scene.correspondences.push_back(PreparedSourceCorrespondence{
            PreparedSourceEntityKind::material_region, key.mesh_asset, key.region_id,
            PreparedEntityKind::material_binding, key.mesh_asset, key.region_id});
    }

    const auto prepared_materials = compose_prepared_material_catalog(document, scope);
    if (!prepared_materials) {
        return core::Result<PreparedSceneEnvelope>::failure(
            prepared_materials.error().with_context("prepared material catalog"));
    }
    if (!prepared_materials.value().empty()) {
        const std::string material_catalog_text = prepared_materials.value().serialize();
        const auto catalog_version = prepared_materials.value().serialized_schema_version();
        scene.products.push_back(PreparedProductReference{
            "source.material-catalog",
            PreparedProductKind::material_catalog,
            catalog_version,
            digest_text(material_catalog_text),
            "products/material-catalog-v" +
                std::to_string(catalog_version) + ".txt"});
        for (const auto& [texture_id, texture] : prepared_materials.value().textures()) {
            scene.products.push_back(PreparedProductReference{
                "source.texture." + std::to_string(texture_id),
                PreparedProductKind::texture_source,
                1U,
                texture.content_digest,
                "products/textures/texture-" + std::to_string(texture_id) + "." +
                    texture_extension(texture.format)});
        }
    }

    if (scope.kind == PreparationScopeKind::scene && !document.world_model().empty()) {
        const auto world_digest = document.world_model().canonical_digest();
        if (!world_digest) {
            return core::Result<PreparedSceneEnvelope>::failure(world_digest.error());
        }
        scene.products.push_back(PreparedProductReference{
            "world.model", PreparedProductKind::world_model,
            world::WorldModel::kSchemaVersion, world_digest.value(),
            "products/world-model-v" +
                std::to_string(world::WorldModel::kSchemaVersion) + ".txt"});
        // The world model ships as one content-addressed product; each durable
        // world primitive still receives an explicit stable-identity
        // correspondence so consumers can bind source semantics to the
        // prepared carrier without reverse-engineering it.
        for (const auto& [area_id, area] : document.world_model().areas()) {
            static_cast<void>(area);
            scene.correspondences.push_back(PreparedSourceCorrespondence{
                PreparedSourceEntityKind::semantic_area, area_id.value, 0U,
                PreparedEntityKind::semantic_area, area_id.value, 0U});
        }
        for (const auto& [path_id, path] : document.world_model().paths()) {
            static_cast<void>(path);
            scene.correspondences.push_back(PreparedSourceCorrespondence{
                PreparedSourceEntityKind::semantic_path, path_id.value, 0U,
                PreparedEntityKind::semantic_path, path_id.value, 0U});
        }
        for (const auto& [graph_id, graph] :
            document.world_model().structure_graphs()) {
            static_cast<void>(graph);
            scene.correspondences.push_back(PreparedSourceCorrespondence{
                PreparedSourceEntityKind::structure_graph, graph_id.value, 0U,
                PreparedEntityKind::structure_graph, graph_id.value, 0U});
        }
        for (const auto& [field_id, field] :
            document.world_model().instance_fields()) {
            static_cast<void>(field);
            scene.correspondences.push_back(PreparedSourceCorrespondence{
                PreparedSourceEntityKind::instance_field, field_id.value, 0U,
                PreparedEntityKind::instance_field, field_id.value, 0U});
        }
    }

    for (const auto& product : scene.products) {
        scene.dependencies.push_back(PreparedDependencyReference{
            product.identity,
            PreparedDependencyDisposition::included_product,
            true,
            document.revision(),
            product.content_digest,
            product.relative_path,
        });
    }

    scene.capabilities.push_back(PreparedCapabilityResult{
        "scene.geometry",
        scene.assets.empty() ? PreparedCapabilityEvidence::unsupported
                             : PreparedCapabilityEvidence::derived_product,
        !scene.assets.empty(),
        scene.assets.empty()
            ? "The resolved scope contains no geometry assets."
            : "Validated render-mesh products are bound to the exact source snapshot."});
    scene.capabilities.push_back(PreparedCapabilityResult{
        "scene.hierarchy", PreparedCapabilityEvidence::preserved_source,
        !scene.nodes.empty(),
        "Stable nodes, parents, local transforms, and reusable asset references are preserved."});
    if (!world_position_identities.empty()) {
        scene.capabilities.push_back(PreparedCapabilityResult{
            "scene.world-position", PreparedCapabilityEvidence::derived_product,
            false,
            "World-space texels are bound to exact project revisions, scene nodes, mesh faces, UV tiles, and transforms."});
    }
    if (!material_surface_id_identities.empty()) {
        scene.capabilities.push_back(PreparedCapabilityResult{
            "scene.material-surface-ids", PreparedCapabilityEvidence::derived_product,
            false,
            "Face, material, optional variant, and caller-authored surface-domain IDs are rasterized from exact project, mesh, region, catalog, UV, and tile bindings."});
    }
    if (!scene.material_bindings.empty()) {
        scene.capabilities.push_back(PreparedCapabilityResult{
            "scene.material-authoring", PreparedCapabilityEvidence::preserved_source, true,
            "Stable source materials, texture intent, variants, and region assignments are preserved."});
        scene.capabilities.push_back(PreparedCapabilityResult{
            "scene.material-lookdev",
            every_materialized_asset_has_lookdev
                ? PreparedCapabilityEvidence::derived_product
                : PreparedCapabilityEvidence::unsupported,
            false,
            every_materialized_asset_has_lookdev
                ? "Every prepared material region has an exact lookdev draw product."
                : "Source material meaning is preserved, but one or more scoped assets lack a lookdev product."});
    }
    if (scope.kind == PreparationScopeKind::scene && !document.world_model().empty()) {
        scene.capabilities.push_back(PreparedCapabilityResult{
            "scene.world-semantics", PreparedCapabilityEvidence::preserved_source, false,
            "The provider-neutral world model is content-addressed without claiming native execution."});
    }

    std::sort(scene.products.begin(), scene.products.end(),
        [](const auto& left, const auto& right) { return left.identity < right.identity; });
    std::sort(scene.assets.begin(), scene.assets.end(),
        [](const auto& left, const auto& right) { return left.id < right.id; });
    std::sort(scene.nodes.begin(), scene.nodes.end(),
        [](const auto& left, const auto& right) { return left.id < right.id; });
    std::sort(scene.material_bindings.begin(), scene.material_bindings.end(),
        [](const auto& left, const auto& right) {
            return std::tuple{left.asset, left.region} <
                std::tuple{right.asset, right.region};
        });
    std::sort(scene.dependencies.begin(), scene.dependencies.end(),
        [](const auto& left, const auto& right) { return left.identity < right.identity; });
    std::sort(scene.capabilities.begin(), scene.capabilities.end(),
        [](const auto& left, const auto& right) { return left.feature < right.feature; });
    std::sort(scene.correspondences.begin(), scene.correspondences.end(),
        [](const auto& left, const auto& right) {
            return std::tuple{
                static_cast<unsigned>(left.source_kind), left.source_primary,
                left.source_secondary, static_cast<unsigned>(left.prepared_kind),
                left.prepared_primary, left.prepared_secondary} <
                std::tuple{
                    static_cast<unsigned>(right.source_kind), right.source_primary,
                    right.source_secondary, static_cast<unsigned>(right.prepared_kind),
                    right.prepared_primary, right.prepared_secondary};
        });
    std::sort(scene.extension_bindings.begin(), scene.extension_bindings.end(),
        [](const auto& left, const auto& right) {
            return left.extension_identity < right.extension_identity;
        });
    if (auto result = scene.validate(); !result) {
        return core::Result<PreparedSceneEnvelope>::failure(result.error());
    }
    return core::Result<PreparedSceneEnvelope>::success(std::move(scene));
}

core::Result<PreparedProductReference> compose_prepared_navigation_product(
    const navgraph::PreparedNavigationEnvelope& envelope) {
    if (auto result = envelope.validate(); !result) {
        return core::Result<PreparedProductReference>::failure(
            result.error().with_context("prepared navigation product"));
    }
    const auto digest = envelope.canonical_digest();
    if (!digest) {
        return core::Result<PreparedProductReference>::failure(
            digest.error().with_context("prepared navigation product"));
    }
    PreparedProductReference product;
    product.identity = "world.navigation";
    product.kind = PreparedProductKind::navigation;
    product.format_version = navgraph::PreparedNavigationEnvelope::kSchemaVersion;
    product.content_digest = digest.value();
    product.relative_path =
        "products/navigation-envelope-v" +
        std::to_string(navgraph::PreparedNavigationEnvelope::kSchemaVersion) + ".bin";
    if (auto result = product.validate(); !result) {
        return core::Result<PreparedProductReference>::failure(result.error());
    }
    return core::Result<PreparedProductReference>::success(std::move(product));
}

core::Result<ProductionCookKey> register_prepared_navigation_node(
    ProductionCookGraph& graph,
    const navgraph::PreparedNavigationEnvelope& envelope,
    std::vector<ProductionCookKey> dependencies) {
    if (auto result = envelope.validate(); !result) {
        return core::Result<ProductionCookKey>::failure(
            result.error().with_context("prepared navigation cook node"));
    }
    const auto digest = envelope.canonical_digest();
    if (!digest) {
        return core::Result<ProductionCookKey>::failure(
            digest.error().with_context("prepared navigation cook node"));
    }

    // The invalidation helpers carry the same field shape as SpatialTileRange,
    // so the union footprint maps across without transformation; mixed grids
    // or levels fail closed inside the union instead of assuming non-overlap.
    std::optional<SpatialTileRange> footprint;
    if (!envelope.footprints.empty()) {
        const auto unioned = navgraph::union_footprints(
            envelope.footprints.front().grid_identity,
            envelope.footprints.front().level,
            envelope.footprints);
        if (!unioned) {
            return core::Result<ProductionCookKey>::failure(
                unioned.error().with_context("prepared navigation cook node"));
        }
        SpatialTileRange range;
        range.grid_identity = unioned.value().grid_identity;
        range.level = unioned.value().level;
        range.minimum_x = unioned.value().minimum_x;
        range.minimum_y = unioned.value().minimum_y;
        range.minimum_z = unioned.value().minimum_z;
        range.maximum_x = unioned.value().maximum_x;
        range.maximum_y = unioned.value().maximum_y;
        range.maximum_z = unioned.value().maximum_z;
        footprint = std::move(range);
    }

    ProductionCookKey key;
    key.source = AuthoritativeSource{
        envelope.source_namespace, envelope.source_revision, digest.value()};
    // Navigation ships as a spatially scoped, runtime-residency consumed
    // derived product; the algorithm names the exact derivation.
    key.kind = ArtifactKind::residency_page;
    key.form = ExecutionForm::offline;
    key.algorithm = "navigation-envelope-v1";
    key.settings_digest = digest_text("carto.navgraph/prepared-envelope-v1");
    key.platform_profile = "provider-neutral";
    if (footprint.has_value()) {
        key.spatial_scope = footprint->canonical();
    }

    const auto registered = footprint.has_value()
        ? graph.add_spatial_node(key, footprint.value(), std::move(dependencies))
        : graph.add_node(key, std::move(dependencies));
    if (!registered) {
        return core::Result<ProductionCookKey>::failure(registered.error());
    }
    return core::Result<ProductionCookKey>::success(std::move(key));
}


std::uint32_t prepared_asset_channel_mask(const RenderMeshArtifact& mesh) {
    return infer_channel_mask(mesh);
}

std::vector<std::uint32_t> prepared_asset_material_regions(const RenderMeshArtifact& mesh) {
    return infer_material_regions(mesh);
}

std::string prepared_texture_extension(assets::TextureSourceFormat format) {
    return texture_extension(format);
}

core::Result<PreparedLinkedComposition> append_prepared_linked_parts(
    PreparedSceneEnvelope& scene,
    project::MaterialCatalog catalog,
    const PreparedLinkedSceneInput& input) {
    using Result = core::Result<PreparedLinkedComposition>;
    constexpr std::uint64_t kField = 1ULL << 20U;
    if (input.parts.empty() || input.parts.size() > 4096U) {
        return Result::failure(invalid("linked preparation needs between 1 and 4096 parts"));
    }
    if (input.provenance.empty() || input.provenance.size() > 4U * 1024U * 1024U) {
        return Result::failure(invalid("linked preparation provenance is missing or oversized"));
    }
    PreparedLinkedComposition out;
    std::set<std::uint64_t> parent_assets;
    for (const auto& asset : scene.assets) parent_assets.insert(asset.id);
    std::set<std::uint64_t> created_assets;
    std::set<std::pair<std::uint64_t, std::uint32_t>> bound_regions;
    std::set<std::string> authorities;
    const auto namespaced = [](std::uint64_t source_asset, std::uint64_t local) {
        return kPreparedLinkedIdBase | (source_asset << 20U) | local;
    };
    // Namespaced IDs carry the source asset and local ID only. Each ID is
    // claimed by the one source authority that first produced it; another
    // authority reusing it is refused rather than silently merged.
    std::map<std::uint64_t, std::string> id_authority;
    const auto claim = [&id_authority](std::uint64_t id, const std::string& authority,
            std::string_view what) -> std::optional<core::Diagnostic> {
        const auto [owner, inserted] = id_authority.emplace(id, authority);
        if (inserted || owner->second == authority) return std::nullopt;
        return core::Diagnostic(core::ErrorCode::validation_failed,
            "linked " + std::string(what) + " ID " + std::to_string(id) +
            " is reused by two linked source authorities; their parts cannot share it");
    };
    std::vector<std::pair<std::string, core::Revision>> new_products;

    for (const auto& part : input.parts) {
        if (part.render_mesh == nullptr || !safe_identity(part.source_namespace) ||
            part.source_digest.is_zero() || part.source_revision.value() == 0U ||
            part.source_asset == 0U || part.source_asset >= (1ULL << 28U) ||
            part.source_mesh == 0U || part.source_mesh >= kField ||
            part.material.id == 0U || part.material.id >= kField) {
            return Result::failure(invalid("linked part identity is incomplete or outside the namespaced range"));
        }
        const auto& render_mesh = *part.render_mesh;
        if (auto result = render_mesh.validate(); !result) {
            return Result::failure(result.error().with_context("linked render mesh"));
        }
        // The product must stay bound to its own source authority.
        if (render_mesh.source_digest != part.source_digest ||
            render_mesh.source_revision != part.source_revision) {
            return Result::failure(core::Diagnostic(core::ErrorCode::stale_data,
                "linked render mesh is not bound to its declared source authority"));
        }
        if (part.source_digest == scene.source_digest) {
            return Result::failure(validation(
                "linked part declares the parent document as its separate source authority"));
        }
        auto node = std::find_if(scene.nodes.begin(), scene.nodes.end(),
            [&part](const PreparedSceneNode& candidate) { return candidate.id == part.scene_node; });
        if (node == scene.nodes.end()) {
            return Result::failure(validation("linked part placement node is outside the prepared scene"));
        }
        if (node->asset.has_value()) {
            return Result::failure(validation("linked part placement node already carries parent geometry"));
        }
        authorities.insert(part.source_namespace + " r" + std::to_string(part.source_revision.value()) +
            " sha256:" + part.source_digest.hex());
        const std::string authority = part.source_namespace + " sha256:" + part.source_digest.hex();

        const std::uint64_t prepared_asset = namespaced(part.source_asset, part.source_mesh);
        if (parent_assets.contains(prepared_asset)) {
            return Result::failure(validation("linked prepared asset ID collides with a parent asset"));
        }
        if (auto conflict = claim(prepared_asset, authority, "mesh asset")) {
            return Result::failure(std::move(*conflict));
        }
        const auto regions = infer_material_regions(render_mesh);
        if (created_assets.insert(prepared_asset).second) {
            const auto bytes = render_mesh.serialize();
            if (!bytes) return Result::failure(bytes.error());
            const std::string stem = "linked." + std::to_string(part.source_asset) + ".mesh." +
                std::to_string(part.source_mesh);
            scene.products.push_back(PreparedProductReference{
                stem + ".render", PreparedProductKind::render_mesh, kRenderMeshArtifactFormatVersion,
                digest_bytes(bytes.value()),
                "products/linked/asset-" + std::to_string(part.source_asset) + "-mesh-" +
                    std::to_string(part.source_mesh) + ".render-mesh-v" +
                    std::to_string(kRenderMeshArtifactFormatVersion) + ".bin"});
            new_products.emplace_back(stem + ".render", part.source_revision);
            out.payloads.emplace_back(stem + ".render", bytes.value());
            PreparedAssetDefinition asset;
            asset.id = prepared_asset;
            asset.name = "Linked " + std::to_string(part.source_asset) + " mesh " +
                std::to_string(part.source_mesh);
            asset.render_mesh_product = stem + ".render";
            asset.channel_mask = infer_channel_mask(render_mesh);
            asset.material_regions = regions;
            scene.assets.push_back(std::move(asset));
            // Keyed by the namespaced ID, like the linked material-region
            // records below: it is unique across linked authorities and never
            // collides with parent mesh IDs. linked.provenance keeps the
            // original source asset and mesh IDs.
            scene.correspondences.push_back(PreparedSourceCorrespondence{
                PreparedSourceEntityKind::mesh_asset, prepared_asset, 0U,
                PreparedEntityKind::asset, prepared_asset, 0U});
        }
        node->asset = prepared_asset;

        // Textures and material, namespaced under the linked source asset.
        std::map<assets::TextureAssetId, assets::TextureAssetId> texture_ids;
        for (const auto& texture : part.textures) {
            if (texture.id == 0U || texture.id >= kField) {
                return Result::failure(invalid("linked texture ID is outside the namespaced range"));
            }
            const auto mapped = namespaced(part.source_asset, texture.id);
            if (auto conflict = claim(mapped, authority, "texture")) {
                return Result::failure(std::move(*conflict));
            }
            texture_ids.emplace(texture.id, mapped);
            if (catalog.textures().contains(mapped)) continue;
            project::TextureSourceRecord record = texture;
            record.id = mapped;
            record.name = "linked " + std::to_string(part.source_asset) + " " + texture.name;
            record.provenance = "linked-source " + part.source_namespace + " r" +
                std::to_string(part.source_revision.value()) + " sha256:" + part.source_digest.hex() +
                " texture " + std::to_string(texture.id) +
                (texture.provenance.empty() ? std::string{} : "; " + texture.provenance);
            if (auto result = catalog.insert_texture(record); !result) {
                return Result::failure(result.error().with_context("linked texture"));
            }
            const std::string identity = "source.texture." + std::to_string(mapped);
            scene.products.push_back(PreparedProductReference{
                identity, PreparedProductKind::texture_source, 1U, record.content_digest,
                "products/textures/texture-" + std::to_string(mapped) + "." +
                    texture_extension(record.format)});
            new_products.emplace_back(identity, part.source_revision);
            out.textures_to_capture.emplace_back(identity, record);
        }
        const auto mapped_material = namespaced(part.source_asset, part.material.id);
        if (auto conflict = claim(mapped_material, authority, "material")) {
            return Result::failure(std::move(*conflict));
        }
        if (!catalog.materials().contains(mapped_material)) {
            render::MaterialAsset material = part.material;
            material.id = mapped_material;
            material.name = "linked " + std::to_string(part.source_asset) + " " + part.material.name;
            for (auto* binding : {&material.definition.base_color, &material.definition.metallic_roughness,
                     &material.definition.normal, &material.definition.occlusion,
                     &material.definition.emissive, &material.definition.transmission_map,
                     &material.definition.thickness_map, &material.definition.anisotropy_map,
                     &material.definition.clearcoat_map, &material.definition.clearcoat_roughness_map,
                     &material.definition.clearcoat_normal_map}) {
                if (binding->asset == 0U) continue;
                if (binding->sampler != 0U) {
                    return Result::failure(core::Diagnostic(core::ErrorCode::unsupported,
                        "linked material sampler state is not carried by preparation"));
                }
                const auto mapped = texture_ids.find(binding->asset);
                if (mapped == texture_ids.end()) {
                    return Result::failure(validation(
                        "linked material references a texture outside its verified closure"));
                }
                binding->asset = mapped->second;
            }
            if (auto result = catalog.insert_material(material); !result) {
                return Result::failure(result.error().with_context("linked material"));
            }
        }
        for (const auto region : regions) {
            if (!bound_regions.emplace(prepared_asset, region).second) continue;
            if (auto result = catalog.insert_assignment(project::MaterialRegionAssignment{
                    project::MaterialRegionKey{prepared_asset, region}, mapped_material, std::nullopt});
                !result) {
                return Result::failure(result.error().with_context("linked material assignment"));
            }
            scene.material_bindings.push_back(PreparedMaterialBinding{
                prepared_asset, region, mapped_material, std::nullopt});
            scene.correspondences.push_back(PreparedSourceCorrespondence{
                PreparedSourceEntityKind::material_region, prepared_asset, region,
                PreparedEntityKind::material_binding, prepared_asset, region});
        }
    }

    // Provenance sidecar and extension binding name every authority.
    const assets::Sha256Digest provenance_digest = digest_text(input.provenance);
    scene.products.push_back(PreparedProductReference{
        "linked.provenance", PreparedProductKind::semantic_sidecar, 1U, provenance_digest,
        "products/linked/provenance-v1.txt"});
    new_products.emplace_back("linked.provenance", scene.source_revision);
    out.payloads.emplace_back("linked.provenance",
        std::vector<std::uint8_t>(input.provenance.begin(), input.provenance.end()));
    scene.extension_bindings.push_back(PreparedExtensionBinding{
        "condition.linked-scene", "condition.linked-preparation-input.v1", provenance_digest});
    std::string detail = std::to_string(input.parts.size()) + " linked parts from " +
        std::to_string(authorities.size()) +
        " external source authority; each linked render product is bound to its own source revision and digest (see linked.provenance).";
    scene.capabilities.push_back(PreparedCapabilityResult{
        "scene.linked-sources", PreparedCapabilityEvidence::derived_product, false, std::move(detail)});

    // Replace (or add) the single material catalog with the combined one.
    const std::string catalog_text = catalog.serialize();
    const auto catalog_digest = digest_text(catalog_text);
    const auto catalog_version = catalog.serialized_schema_version();
    const std::string catalog_path = "products/material-catalog-v" + std::to_string(catalog_version) + ".txt";
    auto catalog_product = std::find_if(scene.products.begin(), scene.products.end(),
        [](const PreparedProductReference& product) { return product.identity == "source.material-catalog"; });
    if (catalog_product == scene.products.end()) {
        scene.products.push_back(PreparedProductReference{
            "source.material-catalog", PreparedProductKind::material_catalog,
            catalog_version, catalog_digest, catalog_path});
        new_products.emplace_back("source.material-catalog", scene.source_revision);
    } else {
        catalog_product->content_digest = catalog_digest;
        catalog_product->format_version = catalog_version;
        catalog_product->relative_path = catalog_path;
        for (auto& dependency : scene.dependencies) {
            if (dependency.identity == "source.material-catalog") {
                dependency.content_digest = catalog_digest;
                dependency.relative_path = catalog_path;
            }
        }
    }
    for (const auto& [identity, revision] : new_products) {
        const auto product = std::find_if(scene.products.begin(), scene.products.end(),
            [&identity](const PreparedProductReference& value) { return value.identity == identity; });
        scene.dependencies.push_back(PreparedDependencyReference{
            identity, PreparedDependencyDisposition::included_product, true, revision,
            product->content_digest, product->relative_path});
    }
    out.material_catalog = std::move(catalog);

    std::sort(scene.products.begin(), scene.products.end(),
        [](const auto& a, const auto& b) { return a.identity < b.identity; });
    std::sort(scene.assets.begin(), scene.assets.end(),
        [](const auto& a, const auto& b) { return a.id < b.id; });
    std::sort(scene.material_bindings.begin(), scene.material_bindings.end(),
        [](const auto& a, const auto& b) { return std::tuple{a.asset, a.region} < std::tuple{b.asset, b.region}; });
    std::sort(scene.dependencies.begin(), scene.dependencies.end(),
        [](const auto& a, const auto& b) { return a.identity < b.identity; });
    std::sort(scene.capabilities.begin(), scene.capabilities.end(),
        [](const auto& a, const auto& b) { return a.feature < b.feature; });
    std::sort(scene.extension_bindings.begin(), scene.extension_bindings.end(),
        [](const auto& a, const auto& b) { return a.extension_identity < b.extension_identity; });
    const auto key = [](const PreparedSourceCorrespondence& value) {
        return std::tuple{static_cast<unsigned>(value.source_kind), value.source_primary,
            value.source_secondary, static_cast<unsigned>(value.prepared_kind),
            value.prepared_primary, value.prepared_secondary};
    };
    std::sort(scene.correspondences.begin(), scene.correspondences.end(),
        [&key](const auto& a, const auto& b) { return key(a) < key(b); });
    if (auto result = scene.validate(); !result) {
        return Result::failure(result.error().with_context("linked prepared scene"));
    }
    return Result::success(std::move(out));
}

} // namespace carto::production
