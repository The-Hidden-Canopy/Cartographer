#include <carto/application/application.hpp>
#include <carto/assets/texture_image_decoder.hpp>
#include <carto/eval/graph.hpp>
#include <carto/io/texture_png.hpp>
#include <carto/production/authoring_material.hpp>
#include <carto/production/bake_graph.hpp>
#include <carto/production/material_binding.hpp>
#include <carto/project/evaluation_module_mate.hpp>
#include <carto/project/evaluation_sweep.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <stdexcept>

namespace carto::application {
namespace {
template<class T> T need(core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(result.value());
}
void need(core::Result<void> result) {
    if (!result) throw std::runtime_error(result.error().message);
}
bool has_text(std::string_view text) {
    return text.size() <= 1024U && text.find_first_not_of(" \t\r\n") != std::string_view::npos &&
        text.find('\0') == std::string_view::npos;
}

bool valid_graph_justification(std::string_view reason) {
    return has_text(reason) && reason.size() <= 512U &&
        std::none_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 0x20U || c == 0x7fU; });
}

constexpr std::uint32_t kSweepBakeMaterialSlot = 1U;

core::Result<void> set_sweep_bake_material_slot(geometry::EditableMesh& mesh) {
    const auto layer = production::authoring_material_slot_layer(mesh);
    if (!layer) return core::Result<void>::failure(layer.error());
    if (layer.value()) {
        return core::Result<void>::failure({core::ErrorCode::invalid_state,
            "The sweep output already has authored material slots."});
    }
    auto payload = mesh.attributes();
    if (auto count = payload.set_domain_count(attributes::AttributeDomain::face, mesh.face_count()); !count) {
        return count;
    }
    if (auto added = payload.add_layer({
            {"cartographer.material_slot", attributes::AttributeDomain::face, attributes::AttributeType::uint32},
            std::vector<attributes::AttributeValue>(mesh.face_count(), kSweepBakeMaterialSlot)}); !added) {
        return added;
    }
    return mesh.set_attribute_payload(std::move(payload), mesh.uv_sets());
}

} // namespace

core::Result<scene::ObjectId> ApplicationSession::stage_sweep_bake(
    project::ProjectDocument& candidate, project::MaterialCatalog& catalog,
    geometry::SweptMeshProduct product, std::string name, std::optional<render::MaterialId> material) {
    using Result = core::Result<scene::ObjectId>;
    const auto object = candidate.create_object(std::move(name),
        product.owner_world_transform.value_or(core::Transform::identity()));
    if (!object) return Result::failure(object.error());
    const auto mesh = candidate.add_mesh(std::move(product.mesh));
    if (!mesh) return Result::failure(mesh.error());
    if (auto attached = candidate.attach_mesh(object.value(), mesh.value()); !attached) {
        return Result::failure(attached.error());
    }
    if (material) {
        if (auto inserted = catalog.insert_assignment(
                {{mesh.value(), kSweepBakeMaterialSlot}, *material, std::nullopt}); !inserted) {
            return Result::failure(inserted.error());
        }
    }
    return object;
}

namespace {

assets::Sha256Digest graph_bytes_digest(std::string_view bytes) {
    return assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

} // namespace

core::Result<void> ApplicationSession::stage_railing_member(project::ProjectDocument& candidate,
    const geometry::RailingMemberSource& member) {
    const auto curve = candidate.curve_paths().find(member.centerline.source_identity);
    if (curve == candidate.curve_paths().end() || curve->second.source_revision != member.centerline.source_revision) {
        if (auto stored = candidate.set_curve_path(member.centerline); !stored) return stored;
    }
    const auto sweep = candidate.sweep_sources().find(member.sweep.source_identity);
    if (sweep == candidate.sweep_sources().end() || sweep->second.source_revision != member.sweep.source_revision) {
        return candidate.set_sweep_source(member.sweep);
    }
    return core::Result<void>::success();
}

core::Result<void> ApplicationSession::retire_railing_member(project::ProjectDocument& candidate,
    const geometry::RailingMemberSource& member) {
    if (auto removed = candidate.erase_sweep_source_if_revision(member.sweep.source_identity,
            member.sweep.source_revision); !removed) return removed;
    return candidate.erase_curve_path_if_revision(member.centerline.source_identity, member.centerline.source_revision);
}

namespace {

struct VerifiedRailingMember {
    const geometry::CurvePath* centerline;
    const geometry::SweepSource* sweep;
    eval::NodeId curve_node;
    eval::NodeId output;
};

core::Result<std::vector<VerifiedRailingMember>> verify_railing_members(
    const project::ProjectDocument& document, const eval::EvaluationGraph& graph,
    const eval::GraphSnapshot& snapshot, const project::RailingEvaluationRecipe& recipe) {
    using Result = core::Result<std::vector<VerifiedRailingMember>>;
    const auto stale = [] {
        return Result::failure({core::ErrorCode::stale_data, "A saved railing member has been edited or rebound outside its recipe."});
    };
    const auto& p = recipe.parameters;
    const auto rail_profile = geometry::build_railing_member_profile(p.rail_width, p.rail_depth, p.rail_corner_radius);
    const auto post_profile = geometry::build_railing_member_profile(p.post_width, p.post_width, p.post_corner_radius);
    if (!rail_profile || !post_profile) return stale();
    std::vector<VerifiedRailingMember> verified;
    std::string encoded;
    for (std::size_t index = 0U; index < recipe.members.size(); ++index) {
        const auto& pin = recipe.members[index];
        if (!pin.output) break;
        const auto identity = geometry::railing_member_identity(recipe.parameters.source_identity, index);
        const auto sweep = document.sweep_sources().find(identity);
        const auto curve = document.curve_paths().find(identity + ".path");
        const auto expected_samples = index < 2U ? recipe.parameters.rail_samples_per_segment : 1U;
        if (sweep == document.sweep_sources().end() || curve == document.curve_paths().end() ||
            sweep->second.centerline_identity != curve->first || sweep->second.source_revision != pin.sweep_revision ||
            curve->second.source_revision != pin.curve_revision ||
            sweep->second.samples_per_segment != expected_samples) return stale();
        const auto& profile = index < 2U ? rail_profile.value() : post_profile.value();
        const auto& actual_profile = sweep->second.profile;
        if (!std::equal(profile.begin(), profile.end(), actual_profile.begin(), actual_profile.end(),
                [](auto expected, auto actual) { return expected.x == actual.x && expected.y == actual.y; })) return stale();
        const auto resolved = project::resolve_sweep_evaluation_graph(document, graph, pin.output);
        if (!resolved || resolved.value() != identity) return stale();
        const auto input = std::find_if(snapshot.connections.begin(), snapshot.connections.end(), [&](const auto& edge) {
            return edge.input_node == pin.output && edge.input_port.value == "curve";
        });
        if (input == snapshot.connections.end()) return stale();
        verified.push_back({&curve->second, &sweep->second, input->output_node, pin.output});
        encoded.append(curve->second.serialize());
        encoded.append(sweep->second.serialize());
    }
    if (graph_bytes_digest(encoded) != recipe.member_digest) return stale();
    return Result::success(std::move(verified));
}

bool exclusive_railing_curve(const project::ProjectDocument& document, const eval::GraphSnapshot& snapshot,
    const VerifiedRailingMember& member) {
    return std::none_of(snapshot.connections.begin(), snapshot.connections.end(), [&](const auto& edge) {
               return edge.output_node == member.curve_node && edge.input_node != member.output;
           }) &&
           std::none_of(document.road_sources().begin(), document.road_sources().end(), [&](const auto& entry) {
               return entry.second.centerline_identity == member.centerline->source_identity;
           }) &&
           std::none_of(document.sweep_sources().begin(), document.sweep_sources().end(), [&](const auto& entry) {
               return entry.first != member.sweep->source_identity &&
                   entry.second.centerline_identity == member.centerline->source_identity;
           });
}
// All existing viewport/image decoders address row zero at v=0. Preserve the
// bake's UV-row order explicitly, rather than applying a file-origin flip.
std::vector<std::uint8_t> tga(std::uint32_t width, std::uint32_t height,
                            std::span<const std::uint8_t> rgba) {
    if (!width || !height || width > 4096 || height > 4096 ||
        rgba.size() != std::size_t(width) * height * 4U)
        throw std::runtime_error("generated map exceeds the viewport's 4096 extent or pixel bounds");
    std::vector<std::uint8_t> out(18U);
    out[2] = 2; out[12] = static_cast<std::uint8_t>(width);
    out[13] = static_cast<std::uint8_t>(width >> 8U);
    out[14] = static_cast<std::uint8_t>(height);
    out[15] = static_cast<std::uint8_t>(height >> 8U);
    out[16] = 32; out[17] = 0x28;
    out.reserve(18U + rgba.size());
    for (std::size_t i = 0; i < rgba.size(); i += 4U)
        out.insert(out.end(), {rgba[i+2], rgba[i+1], rgba[i], rgba[i+3]});
    return out;
}

void use_fur_composite(render::StandardMaterial& definition, assets::TextureAssetId texture, std::uint32_t uv_set) {
    definition.base_color = {};
    definition.base_color.asset = texture;
    definition.base_color.uv_set = uv_set;
    definition.base_color.interpretation = render::TextureInterpretation::srgb;
    definition.base_color_factor = {1.0, 1.0, 1.0, 1.0};
}
assets::TextureAssetId register_map(project::MaterialCatalog& catalog,
    assets::BlobStore& store, const std::filesystem::path& root,
    const std::vector<std::uint8_t>& bytes, std::string name, std::string provenance,
    std::uint32_t width, std::uint32_t height, assets::TextureSourceFormat format = assets::TextureSourceFormat::tga) {
    const auto digest = assets::sha256(bytes);
    const auto media_type = assets::texture_source_media_type(format);
    // Reuse identical pixels only if the lineage is identical as well.
    for (const auto& [id, record] : catalog.textures())
        if (record.content_digest == digest && record.provenance == provenance) {
            // An explicit regeneration must also restore missing derived bytes.
            // put() verifies an existing blob and refuses corrupt replacements.
            static_cast<void>(need(store.put(bytes, media_type)));
            return id;
        }
    if (catalog.textures().size() >= project::MaterialCatalog::kMaxRecordsPerKind ||
        (!catalog.textures().empty() && catalog.textures().rbegin()->first ==
            std::numeric_limits<assets::TextureAssetId>::max()))
        throw std::runtime_error("generated texture identity budget exhausted");
    const auto blob = need(store.put(bytes, media_type));
    project::TextureSourceRecord record;
    record.id = catalog.textures().empty() ? 1U : catalog.textures().rbegin()->first + 1U;
    record.name = std::move(name);
    record.relative_locator = store.path_for(blob.digest).lexically_relative(root).generic_string();
    record.content_digest = blob.digest;
    record.format = format;
    record.width = width; record.height = height;
    record.provenance = std::move(provenance); record.revision = core::Revision{1U};
    const auto id = record.id;
    need(catalog.insert_texture(std::move(record)));
    return id;
}

void use_fur_relief(render::StandardMaterial& definition, assets::TextureAssetId texture, std::uint32_t uv_set) {
    definition.normal = {};
    definition.normal.asset = texture;
    definition.normal.uv_set = uv_set;
    definition.normal.interpretation = render::TextureInterpretation::linear;
    definition.normal.normal_convention = render::NormalConvention::opengl_y_plus;
    definition.normal_scale = 1.0;
}

void use_fur_roughness(render::StandardMaterial& definition, assets::TextureAssetId texture,
                       std::uint32_t uv_set, render::SamplerId sampler) {
    definition.metallic_roughness = {};
    definition.metallic_roughness.asset = texture;
    definition.metallic_roughness.uv_set = uv_set;
    definition.metallic_roughness.sampler = sampler;
    definition.metallic_roughness.interpretation = render::TextureInterpretation::linear;
    definition.metallic = 1.0;
    definition.roughness = 1.0;
}

void use_fur_occlusion(render::StandardMaterial& definition, assets::TextureAssetId texture,
                       std::uint32_t uv_set, render::SamplerId sampler) {
    definition.occlusion = {};
    definition.occlusion.asset = texture;
    definition.occlusion.uv_set = uv_set;
    definition.occlusion.sampler = sampler;
    definition.occlusion.interpretation = render::TextureInterpretation::linear;
    definition.occlusion_strength = 1.0;
}

void use_fur_anisotropy(render::StandardMaterial& definition, assets::TextureAssetId texture,
                        std::uint32_t uv_set, render::SamplerId sampler) {
    definition.anisotropy_map = {};
    definition.anisotropy_map.asset = texture;
    definition.anisotropy_map.uv_set = uv_set;
    definition.anisotropy_tangent_uv_set = 0U;
    definition.anisotropy_map.sampler = sampler;
    definition.anisotropy_map.interpretation = render::TextureInterpretation::linear;
    definition.anisotropy = 1.0;
    definition.anisotropy_rotation = 0.0;
}

std::vector<std::uint8_t> fur_data_thumbnail(std::span<const std::uint16_t> rgba) {
    std::vector<std::uint8_t> pixels;
    pixels.reserve(rgba.size());
    for (const auto sample : rgba) pixels.push_back(static_cast<std::uint8_t>((sample + 128U) / 257U));
    return pixels;
}

std::vector<std::uint16_t> mix_fur_roughness(std::span<const std::uint16_t> base,
    const biological::FurCoatTexture& coat, std::span<const std::uint8_t> skin,
    std::span<const std::uint16_t> skin16, const FurLayerRoughness& settings) {
    std::vector<std::uint16_t> pixels(base.begin(), base.end());
    const auto code = [](double value) {
        return static_cast<std::uint16_t>(std::lround(std::clamp(value, 0.0, 65535.0)));
    };
    for (std::size_t i = 0U; i < pixels.size(); i += 4U) {
        const double guard = coat.guard_hair_rgba16[i + 3U] / 65535.0;
        const double under = (coat.underfur_rgba16[i + 3U] / 65535.0) * (1.0 - guard);
        if (guard + under == 0.0) continue;
        const double skin_alpha = !skin16.empty() ? skin16[i + 3U] / 65535.0 :
            skin.empty() ? 0.0 : skin[i + 3U] / 255.0;
        const double behind = std::max(0.0, 1.0 - guard - under) * skin_alpha;
        const double visible = guard + under + behind;
        pixels[i + 1U] = code((65535.0 * (settings.guard_hair * guard + settings.underfur * under)
                                + base[i + 1U] * behind) / visible);
        pixels[i + 2U] = code(base[i + 2U] * behind / visible);
    }
    return pixels;
}

render::SamplerId fur_gutter_sampler(project::MaterialCatalog& catalog, std::uint32_t gutter_texels) {
    if (gutter_texels == 0U) return 0U;
    constexpr auto clamp = project::SamplerAddressMode::clamp_to_edge;
    constexpr auto linear = project::SamplerFilter::linear;
    const auto& samplers = catalog.samplers();
    for (const auto& [id, sampler] : samplers) {
        if (sampler.address_u == clamp && sampler.address_v == clamp && sampler.address_w == clamp &&
            sampler.minification == linear && sampler.magnification == linear && sampler.mip == linear)
            return id;
    }
    if (samplers.size() >= project::MaterialCatalog::kMaxRecordsPerKind ||
        (!samplers.empty() && samplers.rbegin()->first == std::numeric_limits<render::SamplerId>::max()))
        throw std::runtime_error("fur gutter sampler identity budget is exhausted");
    const auto id = samplers.empty() ? 1U : samplers.rbegin()->first + 1U;
    need(catalog.insert_sampler({id, "Fur tile sampler", clamp, clamp, clamp, linear, linear, linear, core::Revision{1U}}));
    return id;
}

core::Result<eval::EvaluationGraph> read_evaluation_graph(
    const std::filesystem::path& project_path, const assets::Sha256Digest& digest) {
    using Result = core::Result<eval::EvaluationGraph>;
    const assets::BlobStore store(project_path.parent_path() / "blobs");
    const auto bytes = store.read(digest);
    if (!bytes) return Result::failure(bytes.error().with_context("attached evaluation graph"));
    if (bytes.value().empty()) {
        return Result::failure({core::ErrorCode::validation_failed, "The attached evaluation graph blob is empty."});
    }
    return eval::EvaluationGraph::deserialize(std::string_view{
        reinterpret_cast<const char*>(bytes.value().data()), bytes.value().size()});
}
} // namespace

core::Result<AttachedEvaluationGraph> ApplicationSession::inspect_attached_evaluation_graph() const {
    using Result = core::Result<AttachedEvaluationGraph>;
    const auto& digest = document_.evaluation_graph_digest();
    if (!project_path_ || !digest) {
        return Result::failure({core::ErrorCode::not_found, "This project has no saved evaluation graph."});
    }
    const auto parsed = read_evaluation_graph(*project_path_, *digest);
    if (!parsed) return Result::failure(parsed.error());
    auto graph = parsed.value().snapshot();
    if (!graph) return Result::failure(graph.error());
    return Result::success({project_generation_, document_.revision(), *digest, std::move(graph).value()});
}

core::Result<project::SketchPadRecipe> ApplicationSession::load_sketch_pad_recipe(scene::ObjectId id) const {
    using Result = core::Result<project::SketchPadRecipe>;
    const auto& digest = document_.evaluation_graph_digest();
    if (!project_path_ || !digest) {
        return Result::failure({core::ErrorCode::not_found, "This project has no saved sketch pad recipes."});
    }
    const auto graph = read_evaluation_graph(*project_path_, *digest);
    if (!graph) return Result::failure(graph.error());
    auto found = project::find_sketch_pad_recipe(graph.value(), id);
    if (!found) return Result::failure(found.error());
    if (!found.value()) return Result::failure({core::ErrorCode::not_found, "This object has no sketch pad recipe."});
    const auto& recipe = *found.value();
    const auto* object = document_.scene().find(id);
    const auto mesh = document_.meshes().find(recipe.mesh_asset);
    if (!object || object->mesh_asset != recipe.mesh_asset || mesh == document_.meshes().end()) {
        return Result::failure({core::ErrorCode::stale_data, "The recipe's object or mesh binding is broken."});
    }
    if (project::canonical_mesh_snapshot_digest(mesh->second) != recipe.mesh_digest) {
        return Result::failure({core::ErrorCode::stale_data, "The pad mesh was edited outside its recipe."});
    }
    return Result::success(std::move(*found.value()));
}

namespace {

core::Result<SnapModuleAnchorsAction> resolve_saved_module_mate(const project::ProjectDocument& document,
    const project::ModuleMateRecipe& recipe, std::uint64_t project_generation) {
    using Result = core::Result<SnapModuleAnchorsAction>;
    const auto* moving_object = document.scene().find(recipe.moving.object);
    if (!moving_object || moving_object->parent != recipe.target.object)
        return Result::failure({core::ErrorCode::stale_data, "The module is no longer attached to its saved mate target."});
    const auto load_anchor = [&](const project::ModuleMateAnchor& anchor) -> core::Result<ModuleSnapAnchor> {
        const auto* object = document.scene().find(anchor.object);
        const auto mesh = document.meshes().find(anchor.mesh_asset);
        if (!object || object->mesh_asset != anchor.mesh_asset || mesh == document.meshes().end()) {
            return core::Result<ModuleSnapAnchor>::failure({core::ErrorCode::stale_data, "A saved mate object or its mesh binding changed."});
        }
        const auto boundary = project::module_mate_boundary_digest(mesh->second, anchor.face, anchor.edge);
        if (!boundary) return core::Result<ModuleSnapAnchor>::failure(boundary.error());
        if (boundary.value() != anchor.boundary_digest)
            return core::Result<ModuleSnapAnchor>::failure({core::ErrorCode::stale_data, "The saved mate boundary topology changed."});
        return core::Result<ModuleSnapAnchor>::success({
            anchor.object, anchor.mesh_asset, mesh->second.revision(), anchor.face, anchor.edge});
    };
    const auto from = load_anchor(recipe.moving);
    if (!from) return Result::failure(from.error());
    const auto to = load_anchor(recipe.target);
    if (!to) return Result::failure(to.error());
    return Result::success({from.value(), to.value(), project_generation, document.revision(),
        ModuleSnapMode::mate_face_edges, true});
}

} // namespace

core::Result<SnapModuleAnchorsAction> ApplicationSession::load_saved_module_mate(scene::ObjectId moving) const {
    using Result = core::Result<SnapModuleAnchorsAction>;
    if (opened_condition_link_companions_)
        return Result::failure({core::ErrorCode::unsupported, "Review saved mates in a standalone project."});
    const auto& digest = document_.evaluation_graph_digest();
    if (!project_path_ || !digest) return Result::failure({core::ErrorCode::not_found, "This project has no saved module mates."});
    const auto graph = read_evaluation_graph(*project_path_, *digest);
    if (!graph) return Result::failure(graph.error());
    const auto stored = project::find_module_mate_recipe(graph.value(), moving);
    if (!stored) return Result::failure(stored.error());
    if (!stored.value()) return Result::failure({core::ErrorCode::not_found, "This module has no saved mate."});
    return resolve_saved_module_mate(document_, *stored.value(), project_generation_);
}

core::Result<std::vector<SnapModuleAnchorsAction>> ApplicationSession::load_child_module_mates(
    scene::ObjectId target, bool include_descendants) const {
    using Result = core::Result<std::vector<SnapModuleAnchorsAction>>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_)
        return Result::failure({core::ErrorCode::unsupported, "Review child mates in a saved standalone project."});
    const auto& digest = document_.evaluation_graph_digest();
    if (!digest) return Result::failure({core::ErrorCode::not_found, "This project has no saved module mates."});
    const auto graph = read_evaluation_graph(*project_path_, *digest);
    if (!graph) return Result::failure(graph.error());
    const auto recipes = project::find_module_mates_for_target(graph.value(), target, include_descendants);
    if (!recipes) return Result::failure(recipes.error());
    if (recipes.value().empty())
        return Result::failure({core::ErrorCode::not_found, "This target has no saved child mates."});
    std::vector<SnapModuleAnchorsAction> actions;
    actions.reserve(recipes.value().size());
    for (const auto& recipe : recipes.value()) {
        const auto resolved = resolve_saved_module_mate(document_, recipe, project_generation_);
        if (!resolved) return Result::failure(resolved.error().with_context("child mate " + std::to_string(recipe.moving.object.value)));
        actions.push_back(resolved.value());
    }
    return Result::success(std::move(actions));
}

core::Result<DispatchReceipt> ApplicationSession::save_module_mate(
    const SnapModuleAnchorsAction& action, const ModuleSnapReview& review) {
    eval::EvaluationGraph graph;
    if (const auto& digest = document_.evaluation_graph_digest()) {
        auto loaded = read_evaluation_graph(*project_path_, *digest);
        if (!loaded) return failure(loaded.error());
        graph = std::move(loaded).value();
    }
    const auto prior = project::find_module_mate_recipe(graph, action.moving.object);
    if (!prior) return failure(prior.error());
    const auto make_anchor = [&](const ModuleSnapAnchor& anchor) -> core::Result<project::ModuleMateAnchor> {
        using Result = core::Result<project::ModuleMateAnchor>;
        const auto mesh = document_.meshes().find(anchor.mesh_asset);
        const auto* face = std::get_if<geometry::FaceId>(&anchor.element);
        if (mesh == document_.meshes().end() || !face || !anchor.boundary_edge)
            return Result::failure({core::ErrorCode::stale_data, "The reviewed mate anchor is unavailable."});
        const auto boundary = project::module_mate_boundary_digest(mesh->second, *face, *anchor.boundary_edge);
        if (!boundary) return Result::failure(boundary.error());
        return Result::success({anchor.object, anchor.mesh_asset, *face, *anchor.boundary_edge, boundary.value()});
    };
    const auto moving = make_anchor(action.moving);
    if (!moving) return failure(moving.error());
    const auto target = make_anchor(action.target);
    if (!target) return failure(target.error());
    const project::ModuleMateRecipe recipe{prior.value() ? prior.value()->node : eval::NodeId{}, moving.value(), target.value()};
    if (const auto stored = project::set_module_mate_recipe(graph, recipe); !stored) return failure(stored.error());
    const auto bytes = graph.serialize();
    if (!bytes) return failure(bytes.error());
    const auto digest = graph_bytes_digest(bytes.value());
    project::ProjectDocument candidate = document_;
    const auto* object = document_.scene().find(action.moving.object);
    if (!object) return failure({core::ErrorCode::stale_data, "The reviewed moving module is unavailable."});
    if (object->parent != review.proposed_parent) {
        if (auto parented = candidate.scene_.set_parent(object->id, review.proposed_parent); !parented)
            return failure(parented.error().with_context("attach mated module"));
    }
    if (auto placed = candidate.scene_.set_local_transform(object->id, review.proposed_local); !placed)
        return failure(placed.error().with_context("place mated module"));
    AffectedSet affected{{object->id, action.target.object}, {}, {}, {}};
    if (object->parent && object->parent != review.proposed_parent) affected.objects.push_back(*object->parent);
    ParameterPayload parameters;
    parameters.transform = review.proposed_local;
    parameters.position = review.target_world;
    auto result = commit_evaluation_graph_blob(std::move(candidate), bytes.value(), digest, "Save Module Mate",
        "Save Module Mate: graph=" + digest.hex(), std::move(affected), std::move(parameters));
    if (result && result.value().document_changed) native_operation_trace_.clear();
    return result;
}

core::Result<DispatchReceipt> ApplicationSession::commit_module_detachment(
    project::ProjectDocument candidate, const DetachModuleAction& action, const core::Transform& world_pose) {
    AffectedSet affected{{action.module, action.expected_parent}, {}, {}, {}};
    ParameterPayload parameters;
    parameters.transform = world_pose;
    const auto& existing = document_.evaluation_graph_digest();
    if (project_path_ && existing && !opened_condition_link_companions_) {
        auto graph = read_evaluation_graph(*project_path_, *existing);
        if (!graph) return failure(graph.error());
        const auto recipe = project::find_module_mate_recipe(graph.value(), action.module);
        if (!recipe) return failure(recipe.error());
        if (recipe.value()) {
            if (auto removed = graph.value().remove_node(recipe.value()->node); !removed) return failure(removed.error());
            const auto bytes = graph.value().serialize();
            if (!bytes) return failure(bytes.error());
            const auto digest = graph_bytes_digest(bytes.value());
            return commit_evaluation_graph_blob(std::move(candidate), bytes.value(), digest, "Detach Module",
                "Detach Module: removed saved mate, graph=" + digest.hex(), std::move(affected), std::move(parameters));
        }
    }
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Detach Module"), "Detach Module",
        std::move(affected), std::move(parameters));
}

core::Result<DispatchReceipt> ApplicationSession::create_saved_sketch_pad(
    const CreateSketchPadAction& action, geometry::EditableMesh mesh) {
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return failure({core::ErrorCode::invalid_state, "Keep sketch dimensions in a saved standalone project."});
    }
    eval::EvaluationGraph graph;
    if (const auto& previous = document_.evaluation_graph_digest()) {
        auto loaded = read_evaluation_graph(*project_path_, *previous);
        if (!loaded) return failure(loaded.error());
        graph = std::move(loaded).value();
    }
    project::ProjectDocument candidate = document_;
    const auto object = candidate.create_object(action.object_name);
    if (!object) return failure(object.error());
    const auto mesh_id = candidate.add_mesh(std::move(mesh));
    if (!mesh_id) return failure(mesh_id.error());
    if (auto attached = candidate.attach_mesh(object.value(), mesh_id.value()); !attached) return failure(attached.error());
    const auto mesh_digest = project::canonical_mesh_snapshot_digest(candidate.meshes().at(mesh_id.value()));
    const project::SketchPadRecipe recipe{
        {}, object.value(), mesh_id.value(), mesh_digest, action.sketch,
        action.revolve ? 1.0 : action.depth, action.generate_uv, {}, action.revolve};
    if (auto stored = project::set_sketch_pad_recipe(graph, recipe); !stored) return failure(stored.error());
    const auto bytes = graph.serialize();
    if (!bytes) return failure(bytes.error());
    const auto digest = graph_bytes_digest(bytes.value());
    const std::string label = action.revolve ? "Create Saved Sketch Revolve" : "Create Saved Sketch Pad";
    return commit_evaluation_graph_blob(std::move(candidate), bytes.value(), digest, label,
        label + ": graph=" + digest.hex() + " mesh=" + mesh_digest.hex());
}

core::Result<ApplicationSession::PreparedSketchPadRegeneration> ApplicationSession::prepare_sketch_pad_regeneration(
    const RegenerateSketchPadAction& action, bool for_review) const {
    using Result = core::Result<PreparedSketchPadRegeneration>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_)
        return Result::failure({core::ErrorCode::unsupported, "Review sketch regeneration in a saved standalone project."});
    if (project_generation_ != action.expected_project_generation ||
        document_.revision() != action.expected_project_revision) {
        return Result::failure({core::ErrorCode::stale_data, "Reload the sketch pad parameters from the current project revision."});
    }
    auto loaded_recipe = load_sketch_pad_recipe(action.object);
    if (!loaded_recipe) return Result::failure(loaded_recipe.error());
    auto recipe = std::move(loaded_recipe).value();
    if (recipe.node != action.expected_recipe || recipe.mesh_digest != action.expected_mesh_digest) {
        return Result::failure({core::ErrorCode::stale_data, "The selected sketch pad recipe or mesh changed."});
    }
    const bool outline_changed = action.sketch.corners != recipe.sketch.corners ||
        action.sketch.x_axes.size() != recipe.sketch.x_axes.size() ||
        action.sketch.y_axes.size() != recipe.sketch.y_axes.size();
    if (outline_changed && !for_review && (!action.expected_candidate_digest || !action.expected_recipe_digest))
        return Result::failure({core::ErrorCode::unsupported, "Review the revised sketch outline before applying it."});
    if (action.revolve.has_value() != recipe.revolve.has_value() || (action.revolve && !action.cuts.empty())) {
        return Result::failure({core::ErrorCode::unsupported, "Regeneration requires the original feature type."});
    }
    const double depth = action.revolve ? recipe.depth : action.depth;
    if (action.sketch == recipe.sketch &&
        depth == recipe.depth && action.cuts == recipe.cuts && action.revolve == recipe.revolve) {
        return Result::failure({core::ErrorCode::invalid_argument, "Change a driving dimension or a cut feature."});
    }
    const auto* owner = document_.scene().find(action.object);
    if (!owner) return Result::failure({core::ErrorCode::stale_data, "The saved sketch pad object is missing."});
    if (auto admitted = validate_static_mesh_copy_operand(*owner, recipe.mesh_asset); !admitted) {
        return Result::failure(admitted.error().with_context("regenerate sketch pad"));
    }
    for (const auto& instance : document_.scene().objects_sorted()) {
        if (instance.id != action.object && instance.mesh_asset == recipe.mesh_asset) {
            return Result::failure({core::ErrorCode::unsupported, "Make the pad mesh exclusive before regenerating a shared instance."});
        }
    }
    auto mesh = action.revolve ? geometry::make_sketch_revolve(action.sketch, *action.revolve, recipe.generate_uv)
        : geometry::make_sketch_pad(action.sketch, depth, recipe.generate_uv, action.cuts);
    if (!mesh) return Result::failure(mesh.error().with_context(action.revolve ? "Regenerate Sketch Revolve" : "Regenerate Sketch Pad"));
    const auto digest = project::canonical_mesh_snapshot_digest(mesh.value());
    if (action.expected_candidate_digest && *action.expected_candidate_digest != digest)
        return Result::failure({core::ErrorCode::stale_data, "The regenerated mesh differs from the reviewed candidate."});
    recipe.sketch = action.sketch;
    recipe.depth = depth;
    recipe.cuts = action.cuts;
    recipe.revolve = action.revolve;
    const auto recipe_digest = project::sketch_pad_recipe_digest(recipe);
    if (action.expected_recipe_digest && *action.expected_recipe_digest != recipe_digest)
        return Result::failure({core::ErrorCode::stale_data, "The sketch recipe differs from the reviewed parameters."});
    return Result::success({std::move(recipe), std::move(mesh).value(), digest, recipe_digest});
}

core::Result<SketchPadRegenerationReview> ApplicationSession::review_sketch_pad_regeneration(
    const RegenerateSketchPadAction& action) const {
    using Result = core::Result<SketchPadRegenerationReview>;
    const auto prepared = prepare_sketch_pad_regeneration(action, true);
    if (!prepared) return Result::failure(prepared.error());
    const auto pose = document_.scene().world_transform(action.object);
    if (!pose) return Result::failure(pose.error());
    const auto& mesh = prepared.value().mesh;
    SketchPadRegenerationReview review{prepared.value().candidate_digest, mesh.face_count(), mesh.edge_count(), {},
                                      prepared.value().recipe_digest};
    constexpr std::size_t kPreviewEdgeLimit = 4096U;
    const auto edges = mesh.edges_sorted(kPreviewEdgeLimit);
    review.edges_world.reserve(edges.size());
    const auto world_point = [&](core::Vec3d point) {
        return pose.value().translation + pose.value().rotation.normalized().rotate(core::componentwise_multiply(pose.value().scale, point));
    };
    for (const auto& edge : edges) {
        const auto* first = mesh.find_vertex(edge.first);
        const auto* second = mesh.find_vertex(edge.second);
        if (!first || !second) return Result::failure({core::ErrorCode::validation_failed, "A proposed sketch edge is missing its vertices."});
        const auto a = world_point(first->position);
        const auto b = world_point(second->position);
        if (!a.finite() || !b.finite())
            return Result::failure({core::ErrorCode::validation_failed, "The proposed sketch preview exceeds world-space precision."});
        review.edges_world.push_back({a, b});
    }
    return Result::success(std::move(review));
}

core::Result<DispatchReceipt> ApplicationSession::regenerate_sketch_pad(const RegenerateSketchPadAction& action) {
    if (active_source_ != OperationSource::human || !project_path_ || !journal_ || opened_condition_link_companions_)
        return failure({core::ErrorCode::unsupported, "Sketch pad regeneration requires a human action on a saved standalone project."});
    auto prepared = prepare_sketch_pad_regeneration(action, false);
    if (!prepared) return failure(prepared.error());
    auto candidate_solid = std::move(prepared).value();
    auto& recipe = candidate_solid.recipe;
    const std::string label = action.revolve ? "Regenerate Sketch Revolve" : "Regenerate Sketch Pad";
    const auto previous_graph = *document_.evaluation_graph_digest();
    auto graph = read_evaluation_graph(*project_path_, previous_graph);
    if (!graph) return failure(graph.error());
    project::ProjectDocument candidate = document_;
    if (auto updated = candidate.replace_mesh(recipe.mesh_asset, std::move(candidate_solid.mesh)); !updated) return failure(updated.error());
    const auto old_mesh = recipe.mesh_digest;
    recipe.mesh_digest = project::canonical_mesh_snapshot_digest(candidate.meshes().at(recipe.mesh_asset));
    if (auto stored = project::set_sketch_pad_recipe(graph.value(), recipe); !stored) return failure(stored.error());
    const auto bytes = graph.value().serialize();
    if (!bytes) return failure(bytes.error());
    const auto digest = graph_bytes_digest(bytes.value());
    return commit_evaluation_graph_blob(std::move(candidate), bytes.value(), digest, label,
        label + ": source_graph=" + previous_graph.hex() + " graph=" + digest.hex() +
        " source_mesh=" + old_mesh.hex() + " mesh=" + recipe.mesh_digest.hex() +
        " reviewed_recipe=" + candidate_solid.recipe_digest.hex());
}

core::Result<project::RailingEvaluationRecipe> ApplicationSession::load_railing_recipe(std::string_view identity) const {
    using Result = core::Result<project::RailingEvaluationRecipe>;
    const auto digest = document_.evaluation_graph_digest();
    if (!project_path_ || !digest) {
        return Result::failure({core::ErrorCode::not_found, "The project has no saved railing recipes."});
    }
    const auto graph = read_evaluation_graph(*project_path_, *digest);
    if (!graph) return Result::failure(graph.error());
    auto found = project::find_railing_recipe(graph.value(), identity);
    if (!found) return Result::failure(found.error());
    if (!found.value()) return Result::failure({core::ErrorCode::not_found, "The saved railing identity was not found."});
    return Result::success(std::move(*found.value()));
}

core::Result<RailingBakeGroupSelection> ApplicationSession::select_saved_railing_bake_group(
    std::string_view identity, eval::NodeId expected_recipe) const {
    using Result = core::Result<RailingBakeGroupSelection>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_ || !document_.evaluation_graph_digest())
        return Result::failure({core::ErrorCode::invalid_state, "Select a saved railing in a standalone project."});
    const auto graph = read_evaluation_graph(*project_path_, *document_.evaluation_graph_digest());
    if (!graph) return Result::failure(graph.error());
    const auto saved = project::find_railing_recipe(graph.value(), identity);
    if (!saved) return Result::failure(saved.error());
    if (!saved.value() || saved.value()->node != expected_recipe)
        return Result::failure({core::ErrorCode::stale_data, "Load the current saved railing recipe before selecting its outputs."});
    const auto base = document_.curve_paths().find(saved.value()->base_curve);
    if (base == document_.curve_paths().end() || graph_bytes_digest(base->second.serialize()) != saved.value()->base_digest)
        return Result::failure({core::ErrorCode::stale_data, "Regenerate the railing against its current base curve before selecting its outputs."});
    const auto snapshot = graph.value().snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto members = verify_railing_members(document_, graph.value(), snapshot.value(), *saved.value());
    if (!members) return Result::failure(members.error());
    if (members.value().size() < 2U || members.value().size() > 128U)
        return Result::failure({core::ErrorCode::validation_failed, "A railing group needs two to 128 live sweep members."});

    std::multimap<eval::NodeId, eval::NodeId> material_outputs;
    for (const auto& edge : snapshot.value().connections) {
        const auto* consumer = graph.value().find_node(edge.input_node);
        if (consumer && consumer->type.value == project::kEvaluationSweepMaterialType &&
            edge.output_port.value == "mesh" && edge.input_port.value == "mesh")
            material_outputs.emplace(edge.output_node, edge.input_node);
    }
    RailingBakeGroupSelection result{project_generation_, document_.revision(), *document_.evaluation_graph_digest(), {}};
    result.outputs.reserve(members.value().size());
    for (const auto& member : members.value()) {
        auto output = member.output;
        const auto [first, end] = material_outputs.equal_range(output);
        if (first != end) {
            auto next = first;
            if (++next != end)
                return Result::failure({core::ErrorCode::invalid_state,
                    "Choose among the material alternatives for " + member.sweep->source_identity + " in the graph."});
            output = first->second;
            const auto look = project::resolve_sweep_evaluation_output(document_, graph.value(), output);
            if (!look) return Result::failure(look.error());
            if (look.value().sweep_identity != member.sweep->source_identity || !look.value().material)
                return Result::failure({core::ErrorCode::stale_data, "A railing material output is bound to a different member."});
            ++result.pinned_materials;
        }
        result.outputs.push_back(output);
    }
    return Result::success(std::move(result));
}

core::Result<RailingSourceReview> ApplicationSession::review_railing_sources(
    std::string_view base_curve, const geometry::RailingParameters& parameters,
    std::optional<eval::NodeId> expected_recipe) const {
    using Result = core::Result<RailingSourceReview>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return Result::failure({core::ErrorCode::invalid_state, "Create railing sources in a saved standalone project."});
    }
    const auto base = document_.curve_paths().find(std::string(base_curve));
    if (base == document_.curve_paths().end()) {
        return Result::failure({core::ErrorCode::not_found, "Select a saved base curve for the railing."});
    }
    auto members = geometry::build_railing_sources(base->second, parameters);
    if (!members) return Result::failure(members.error());
    const auto previous_graph = document_.evaluation_graph_digest();
    eval::EvaluationGraph graph;
    if (previous_graph) {
        auto loaded = read_evaluation_graph(*project_path_, *previous_graph);
        if (!loaded) return Result::failure(loaded.error());
        graph = std::move(loaded).value();
    }
    const auto found = project::find_railing_recipe(graph, parameters.source_identity);
    if (!found) return Result::failure(found.error());
    const auto& prior = found.value();
    if ((prior ? std::optional<eval::NodeId>{prior->node} : std::nullopt) != expected_recipe) {
        return Result::failure({core::ErrorCode::stale_data, "Load the saved railing recipe before regenerating it."});
    }
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    std::vector<VerifiedRailingMember> old_members;
    if (prior) {
        auto verified = verify_railing_members(document_, graph, snapshot.value(), *prior);
        if (!verified) return Result::failure(verified.error());
        old_members = std::move(verified).value();
    }
    project::RailingEvaluationRecipe recipe;
    recipe.node = expected_recipe.value_or(eval::NodeId{});
    recipe.parameters = parameters;
    recipe.base_curve = base->first;
    recipe.base_digest = graph_bytes_digest(base->second.serialize());
    if (prior) recipe.members = prior->members;
    recipe.members.resize(std::max(recipe.members.size(), members.value().size()));
    for (std::size_t index = 0U; index < recipe.members.size(); ++index) {
        if (base->first == geometry::railing_member_identity(parameters.source_identity, index) + ".path") {
            return Result::failure({core::ErrorCode::invalid_argument, "A railing cannot use its own generated member as a base curve."});
        }
    }
    project::ProjectDocument candidate = document_;
    std::vector<geometry::RailingMemberSource> retired;
    for (std::size_t index = members.value().size(); index < old_members.size(); ++index) {
        const auto& old = old_members[index];
        if (!exclusive_railing_curve(document_, snapshot.value(), old) ||
            std::any_of(snapshot.value().connections.begin(), snapshot.value().connections.end(),
                [&](const auto& edge) { return edge.output_node == old.output; })) {
            return Result::failure({core::ErrorCode::invalid_state, "A post scheduled for removal still has downstream users."});
        }
        for (const auto& node : snapshot.value().nodes) {
            if (node.type.value != project::kEvaluationRailingType || node.id == recipe.node) continue;
            const auto dependent = project::read_railing_recipe(graph, node.id);
            if (!dependent) return Result::failure(dependent.error());
            if (dependent.value().base_curve == old.centerline->source_identity) {
                return Result::failure({core::ErrorCode::invalid_state, "A post scheduled for removal is another railing's base curve."});
            }
        }
        retired.push_back({*old.centerline, *old.sweep});
        if (auto stored = retire_railing_member(candidate, retired.back()); !stored) return Result::failure(stored.error());
        if (auto removed = graph.remove_node(old.output); !removed) return Result::failure(removed.error());
        if (auto removed = graph.remove_node(old.curve_node); !removed) return Result::failure(removed.error());
        recipe.members[index].output = {};
    }

    std::string encoded;
    std::vector<eval::NodeId> outputs;
    outputs.reserve(members.value().size());
    for (std::size_t index = 0U; index < members.value().size(); ++index) {
        auto& member = members.value()[index];
        const auto curve_revision = next_curve_path_revision(member.centerline.source_identity);
        const auto sweep_revision = next_sweep_source_revision(member.sweep.source_identity);
        if (!curve_revision) return Result::failure(curve_revision.error());
        if (!sweep_revision) return Result::failure(sweep_revision.error());
        const auto* old = index < old_members.size() ? &old_members[index] : nullptr;
        bool changed = true;
        if (old) {
            member.centerline.source_revision = old->centerline->source_revision;
            if (member.centerline.serialize() != old->centerline->serialize()) {
                if (!exclusive_railing_curve(document_, snapshot.value(), *old)) {
                    return Result::failure({core::ErrorCode::invalid_state, "The railing cannot revise a member curve used by another source."});
                }
                member.centerline.source_revision = curve_revision.value();
            }
            member.sweep.centerline_revision = member.centerline.source_revision;
            member.sweep.source_revision = old->sweep->source_revision;
            changed = member.sweep.serialize() != old->sweep->serialize();
            if (changed) member.sweep.source_revision = sweep_revision.value();
        } else {
            const auto& retired_pin = recipe.members[index];
            const auto expected_curve = retired_pin.curve_revision.value() == 0U ? core::Revision{1U} : retired_pin.curve_revision.next();
            const auto expected_sweep = retired_pin.sweep_revision.value() == 0U ? core::Revision{1U} : retired_pin.sweep_revision.next();
            if (curve_revision.value() != expected_curve || sweep_revision.value() != expected_sweep ||
                document_.curve_paths().contains(member.centerline.source_identity) ||
                document_.sweep_sources().contains(member.sweep.source_identity)) {
                return Result::failure({core::ErrorCode::invalid_argument, "A railing member name has unrelated project lineage."});
            }
            member.centerline.source_revision = curve_revision.value();
            member.sweep.centerline_revision = curve_revision.value();
            member.sweep.source_revision = sweep_revision.value();
        }
        const auto preview = geometry::build_sweep_mesh(member.sweep, member.centerline);
        if (!preview) return Result::failure(preview.error().with_context(member.sweep.source_identity));
        if (auto stored = stage_railing_member(candidate, member); !stored) return Result::failure(stored.error());
        auto output = old ? old->output : eval::NodeId{};
        if (changed) {
            auto updated = old
                ? project::rebind_sweep_evaluation_graph(candidate, std::move(graph), output, member.sweep.source_identity)
                : project::append_sweep_evaluation_graph(candidate, std::move(graph), member.sweep.source_identity);
            if (!updated) return Result::failure(updated.error());
            output = updated.value().output;
            graph = std::move(updated).value().graph;
        }
        outputs.push_back(output);
        recipe.members[index] = {output, member.centerline.source_revision, member.sweep.source_revision};
        encoded.append(member.centerline.serialize());
        encoded.append(member.sweep.serialize());
    }
    recipe.member_digest = graph_bytes_digest(encoded);
    const auto recorded = project::set_railing_recipe(graph, recipe);
    if (!recorded) return Result::failure(recorded.error());
    auto bytes = graph.serialize();
    if (!bytes) return Result::failure(bytes.error());
    if (const auto reopened = eval::EvaluationGraph::deserialize(bytes.value()); !reopened) {
        return Result::failure(reopened.error().with_context("candidate railing graph"));
    }
    const auto graph_digest = graph_bytes_digest(bytes.value());
    if (previous_graph && *previous_graph == graph_digest) {
        return Result::failure({core::ErrorCode::invalid_argument, "The saved railing already matches this recipe."});
    }
    RailingSourceReview review;
    review.session_ = evaluation_graph_review_identity_;
    review.project_path_ = *project_path_;
    review.project_generation_ = project_generation_;
    review.project_revision_ = document_.revision();
    review.identity_ = parameters.source_identity;
    review.base_curve_ = base->first;
    review.base_revision_ = base->second.source_revision;
    review.base_digest_ = recipe.base_digest;
    review.member_digest_ = recipe.member_digest;
    review.members_ = std::move(members).value();
    review.retired_ = std::move(retired);
    review.regenerating_ = prior.has_value();
    review.recipe_node_ = recorded.value();
    review.outputs_ = std::move(outputs);
    review.previous_graph_ = previous_graph;
    review.graph_digest_ = graph_digest;
    review.graph_bytes_ = std::move(bytes).value();
    return Result::success(std::move(review));
}

core::Result<DispatchReceipt> HumanApplicationAccess::create_railing_sources(
    ApplicationSession& session, RailingSourceReview& review, std::string justification) {
    return session.create_railing_sources(HumanActionAdmission{}, review, std::move(justification));
}

core::Result<DispatchReceipt> ApplicationSession::create_railing_sources(
    HumanActionAdmission, RailingSourceReview& review, std::string justification) {
    if (active_source_ != OperationSource::human || review.session_.lock() != evaluation_graph_review_identity_ ||
        !project_path_ || *project_path_ != review.project_path_ || !journal_ || opened_condition_link_companions_) {
        return failure({core::ErrorCode::invalid_state, "An active human railing review from this project is required."});
    }
    const auto base = document_.curve_paths().find(review.base_curve_);
    if (project_generation_ != review.project_generation_ || document_.revision() != review.project_revision_ ||
        document_.evaluation_graph_digest() != review.previous_graph_ ||
        base == document_.curve_paths().end() || base->second.source_revision != review.base_revision_ ||
        graph_bytes_digest(base->second.serialize()) != review.base_digest_) {
        return failure({core::ErrorCode::stale_data, "The reviewed railing base or project has changed."});
    }
    if (!valid_graph_justification(justification)) {
        return failure({core::ErrorCode::invalid_argument, "Enter a justification for creating the railing sources."});
    }
    if (review.previous_graph_) {
        const auto previous = read_evaluation_graph(*project_path_, *review.previous_graph_);
        if (!previous) return failure(previous.error());
    }
    project::ProjectDocument candidate = document_;
    for (const auto& member : review.retired_) {
        if (auto stored = retire_railing_member(candidate, member); !stored) return failure(stored.error());
    }
    for (const auto& member : review.members_) {
        if (auto stored = stage_railing_member(candidate, member); !stored) return failure(stored.error());
    }
    const auto prior = review.previous_graph_ ? review.previous_graph_->hex() : "none";
    const std::string label = review.regenerating_ ? "Regenerate Railing Sources" : "Create Railing Sources";
    auto result = commit_evaluation_graph_blob(std::move(candidate), review.graph_bytes_, review.graph_digest_,
        label,
        label + ": " + justification + " railing=" + review.identity_ +
            " base=" + review.base_curve_ + " base_digest=" + review.base_digest_.hex() +
            " members=" + review.member_digest_.hex() + " retired=" + std::to_string(review.retired_.size()) +
            " graph_before=" + prior + " graph_after=" + review.graph_digest_.hex());
    if (result) review.session_.reset();
    return result;
}

core::Result<eval::EvaluationGraph> ApplicationSession::load_current_evaluation_graph(
    const AttachedEvaluationGraph& source) const {
    using Result = core::Result<eval::EvaluationGraph>;
    if (!project_path_ || source.project_generation != project_generation_ ||
        source.project_revision != document_.revision() || document_.evaluation_graph_digest() != source.source_digest) {
        return Result::failure({core::ErrorCode::stale_data, "Inspect the current graph before evaluating this output."});
    }
    return read_evaluation_graph(*project_path_, source.source_digest);
}

core::Result<project::SweepEvaluationOutput> ApplicationSession::resolve_attached_sweep_output(
    const AttachedEvaluationGraph& source, eval::NodeId output) const {
    const auto graph = load_current_evaluation_graph(source);
    if (!graph) return core::Result<project::SweepEvaluationOutput>::failure(graph.error());
    return project::resolve_sweep_evaluation_output(document_, graph.value(), output);
}

core::Result<geometry::SweptMeshProduct> ApplicationSession::evaluate_attached_sweep_graph(
    const AttachedEvaluationGraph& source, eval::NodeId output,
    std::optional<attributes::UvSetId> uv_set) const {
    const auto sweep = resolve_attached_sweep_output(source, output);
    if (!sweep) return core::Result<geometry::SweptMeshProduct>::failure(sweep.error());
    return sweep_source_preview(sweep.value().sweep_identity, uv_set);
}

core::Result<SweepOutputBakeReview> ApplicationSession::review_sweep_output_bake(
    const AttachedEvaluationGraph& source, eval::NodeId output,
    std::optional<render::MaterialId> material) const {
    using Result = core::Result<SweepOutputBakeReview>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return Result::failure({core::ErrorCode::invalid_state, "Bake a sweep output in a saved standalone project."});
    }
    const auto sweep = resolve_attached_sweep_output(source, output);
    if (!sweep) return Result::failure(sweep.error());
    if (sweep.value().material) {
        if (material && material != sweep.value().material) {
            return Result::failure({core::ErrorCode::invalid_argument,
                "Rebind the graph's material output before baking a different material."});
        }
        material = sweep.value().material;
    }
    return review_resolved_sweep_bake(source, output, sweep.value(), material);
}

core::Result<SweepOutputBakeReview> ApplicationSession::review_resolved_sweep_bake(
    const AttachedEvaluationGraph& source, eval::NodeId output,
    const project::SweepEvaluationOutput& sweep, std::optional<render::MaterialId> material,
    std::map<render::MaterialId, attributes::UvSetId>* prepared_materials) const {
    using Result = core::Result<SweepOutputBakeReview>;
    SweepOutputBakeReview review;
    review.session_ = evaluation_graph_review_identity_;
    review.project_path_ = *project_path_;
    review.project_generation_ = source.project_generation;
    review.project_revision_ = source.project_revision;
    review.graph_digest_ = source.source_digest;
    review.output_ = output;
    if (material) {
        const auto& catalog = document_.material_catalog();
        const auto& materials = catalog.materials();
        const auto selected = materials.find(*material);
        if (selected == materials.end()) {
            return Result::failure({core::ErrorCode::not_found, "The selected bake material is missing."});
        }
        if (prepared_materials && prepared_materials->contains(*material)) {
            review.uv_set_ = prepared_materials->at(*material);
        } else {
            const auto& definition = selected->second.definition;
            std::vector<assets::TextureAssetId> used;
            for (const auto* ref : {&definition.base_color, &definition.metallic_roughness, &definition.normal,
                    &definition.occlusion, &definition.emissive, &definition.clearcoat_map,
                    &definition.clearcoat_roughness_map, &definition.anisotropy_map}) {
                if (*ref && std::find(used.begin(), used.end(), ref->asset) == used.end()) used.push_back(ref->asset);
            }
            const auto textures = load_authoring_textures(used);
            if (!textures) return Result::failure(textures.error());
            const auto program = production::compile_authoring_material(catalog, *material, std::nullopt, textures.value().get());
            if (!program) return Result::failure(program.error().with_context("Sweep bake material"));
            review.uv_set_ = program.value().uv_set().value_or(render::kUv0);
            if (prepared_materials) prepared_materials->emplace(*material, review.uv_set_);
        }
        review.material_ = *material;
        review.material_revision_ = selected->second.revision;
        review.material_name_ = selected->second.name;
    }
    auto product = sweep_source_preview(sweep.sweep_identity, review.uv_set_);
    if (!product) return Result::failure(product.error());
    if (review.material_) {
        if (auto slot = set_sweep_bake_material_slot(product.value().mesh); !slot) return Result::failure(slot.error());
    }
    review.mesh_digest_ = project::canonical_mesh_snapshot_digest(product.value().mesh);
    review.sweep_identity_ = product.value().source_identity;
    review.sweep_revision_ = product.value().source_revision;
    review.centerline_revision_ = product.value().centerline_revision;
    review.owner_scene_revision_ = product.value().owner_scene_revision;
    review.vertices_ = product.value().mesh.vertex_count();
    review.faces_ = product.value().mesh.face_count();
    return Result::success(std::move(review));
}

core::Result<DispatchReceipt> HumanApplicationAccess::bake_sweep_output(
    ApplicationSession& session, SweepOutputBakeReview& review, std::string name, std::string justification) {
    return session.bake_sweep_output(HumanActionAdmission{}, review, std::move(name), std::move(justification));
}

core::Result<geometry::SweptMeshProduct> ApplicationSession::evaluate_reviewed_sweep_bake(
    const SweepOutputBakeReview& review, const eval::EvaluationGraph& graph) const {
    using Result = core::Result<geometry::SweptMeshProduct>;
    const auto sweep = project::resolve_sweep_evaluation_output(document_, graph, review.output_);
    if (!sweep) return Result::failure(sweep.error());
    if (sweep.value().material && sweep.value().material != review.material_) {
        return Result::failure({core::ErrorCode::stale_data, "The graph's material no longer matches the reviewed bake."});
    }
    auto baked = sweep_source_preview(sweep.value().sweep_identity, review.uv_set_);
    if (!baked) return baked;
    auto& product = baked.value();
    if (review.material_) {
        const auto& materials = document_.material_catalog().materials();
        const auto selected = materials.find(*review.material_);
        if (selected == materials.end() || selected->second.revision != review.material_revision_) {
            return Result::failure({core::ErrorCode::stale_data, "The reviewed bake material has changed."});
        }
        if (auto slot = set_sweep_bake_material_slot(product.mesh); !slot) return Result::failure(slot.error());
    }
    if (product.source_identity != review.sweep_identity_ || product.source_revision != review.sweep_revision_ ||
        product.centerline_revision != review.centerline_revision_ || product.owner_scene_revision != review.owner_scene_revision_ ||
        project::canonical_mesh_snapshot_digest(product.mesh) != review.mesh_digest_) {
        return Result::failure({core::ErrorCode::stale_data, "The sweep output no longer reproduces the reviewed bake."});
    }
    return baked;
}

std::string ApplicationSession::sweep_bake_lineage(const SweepOutputBakeReview& review) {
    auto evidence = " output=" + std::to_string(review.output_.value) + " mesh=" + review.mesh_digest_.hex() +
        " uv_set=" + std::to_string(review.uv_set_);
    if (review.material_) {
        evidence += " material=" + std::to_string(*review.material_) +
            " material_revision=" + std::to_string(review.material_revision_.value());
    }
    return evidence;
}

core::Result<DispatchReceipt> ApplicationSession::bake_sweep_output(
    HumanActionAdmission, SweepOutputBakeReview& review, std::string name, std::string justification) {
    if (active_source_ != OperationSource::human || review.session_.lock() != evaluation_graph_review_identity_ ||
        !project_path_ || *project_path_ != review.project_path_ || !journal_ || opened_condition_link_companions_) {
        return failure({core::ErrorCode::invalid_state, "An active human bake review from this standalone project is required."});
    }
    if (!valid_graph_justification(name) || name.size() > 128U || !valid_graph_justification(justification)) {
        return failure({core::ErrorCode::invalid_argument, "Enter an object name and a justification for the bake."});
    }
    const auto graph = load_current_evaluation_graph(
        {review.project_generation_, review.project_revision_, review.graph_digest_, {}});
    if (!graph) return failure(graph.error());
    auto baked = evaluate_reviewed_sweep_bake(review, graph.value());
    if (!baked) return failure(baked.error());
    project::ProjectDocument candidate = document_;
    auto catalog = review.material_ ? candidate.material_catalog() : project::MaterialCatalog{};
    const auto object = stage_sweep_bake(candidate, catalog, std::move(baked).value(), std::move(name), review.material_);
    if (!object) return failure(object.error());
    if (review.material_) {
        if (auto stored = candidate.set_material_catalog(std::move(catalog)); !stored) return failure(stored.error());
    }
    AffectedSet affected;
    affected.objects.push_back(object.value());
    editor::ProjectCommandAdmission admission;
    auto result = execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Bake Sweep Output"),
        "Bake Sweep Output: " + justification + " graph=" + review.graph_digest_.hex() + sweep_bake_lineage(review),
        std::move(affected));
    if (result) review.session_.reset();
    return result;
}

core::Result<SweepGroupBakeReview> ApplicationSession::review_sweep_group_bake(
    const AttachedEvaluationGraph& source, std::span<const eval::NodeId> outputs,
    std::optional<render::MaterialId> default_material) const {
    using Result = core::Result<SweepGroupBakeReview>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return Result::failure({core::ErrorCode::invalid_state, "Bake a sweep group in a saved standalone project."});
    }
    if (outputs.size() < 2U || outputs.size() > 128U) {
        return Result::failure({core::ErrorCode::invalid_argument, "Select two to 128 sweep outputs."});
    }
    const std::set<eval::NodeId> selected(outputs.begin(), outputs.end());
    if (selected.size() != outputs.size() || !*selected.begin()) {
        return Result::failure({core::ErrorCode::invalid_argument, "Sweep group outputs must be valid and unique."});
    }
    const auto graph = load_current_evaluation_graph(source);
    if (!graph) return Result::failure(graph.error());
    SweepGroupBakeReview review;
    review.members_.reserve(selected.size());
    std::set<std::string> sources;
    std::map<render::MaterialId, attributes::UvSetId> prepared_materials;
    std::string lineage;
    std::size_t vertices = 0U, faces = 0U;
    for (const auto output : selected) {
        const auto sweep = project::resolve_sweep_evaluation_output(document_, graph.value(), output);
        if (!sweep) return Result::failure(sweep.error());
        if (!sources.insert(sweep.value().sweep_identity).second) {
            return Result::failure({core::ErrorCode::invalid_argument, "Select one output per authored sweep in the group."});
        }
        auto member = review_resolved_sweep_bake(source, output, sweep.value(),
            sweep.value().material ? sweep.value().material : default_material, &prepared_materials);
        if (!member) return Result::failure(member.error());
        vertices += member.value().vertices();
        faces += member.value().faces();
        if (vertices > geometry::SweepSource::kMaxGeneratedElements || faces > geometry::SweepSource::kMaxGeneratedElements) {
            return Result::failure({core::ErrorCode::validation_failed, "The sweep group exceeds the aggregate mesh budget."});
        }
        lineage += sweep_bake_lineage(member.value()) + "\n";
        review.members_.push_back(std::move(member).value());
    }
    review.member_digest_ = graph_bytes_digest(lineage);
    return Result::success(std::move(review));
}

core::Result<DispatchReceipt> HumanApplicationAccess::bake_sweep_group(
    ApplicationSession& session, SweepGroupBakeReview& review, std::string name, std::string justification) {
    return session.bake_sweep_group(HumanActionAdmission{}, review, std::move(name), std::move(justification));
}

core::Result<DispatchReceipt> ApplicationSession::bake_sweep_group(
    HumanActionAdmission, SweepGroupBakeReview& review, std::string name, std::string justification) {
    if (active_source_ != OperationSource::human || !project_path_ || !journal_ || opened_condition_link_companions_ ||
        review.members_.size() < 2U) {
        return failure({core::ErrorCode::invalid_state, "An active human group bake review is required."});
    }
    if (!valid_graph_justification(name) || name.size() > 128U || !valid_graph_justification(justification)) {
        return failure({core::ErrorCode::invalid_argument, "Enter a group name and a justification for the bake."});
    }
    const auto& first = review.members_.front();
    const auto graph = load_current_evaluation_graph(
        {first.project_generation_, first.project_revision_, first.graph_digest_, {}});
    if (!graph) return failure(graph.error());
    project::ProjectDocument candidate = document_;
    const auto root = candidate.create_object(std::move(name));
    if (!root) return failure(root.error());
    const bool has_material = std::any_of(review.members_.begin(), review.members_.end(),
        [](const auto& member) { return member.material_.has_value(); });
    auto catalog = has_material ? candidate.material_catalog() : project::MaterialCatalog{};
    AffectedSet affected;
    affected.objects.push_back(root.value());
    std::string node_ids;
    for (const auto& member : review.members_) {
        if (member.session_.lock() != evaluation_graph_review_identity_ || *project_path_ != member.project_path_ ||
            member.project_generation_ != first.project_generation_ || member.project_revision_ != first.project_revision_ ||
            member.graph_digest_ != first.graph_digest_) {
            return failure({core::ErrorCode::stale_data, "The group bake review is foreign or was already used."});
        }
        auto baked = evaluate_reviewed_sweep_bake(member, graph.value());
        if (!baked) return failure(baked.error());
        const auto object = stage_sweep_bake(candidate, catalog, std::move(baked).value(),
            member.sweep_identity_, member.material_);
        if (!object) return failure(object.error());
        if (auto parented = candidate.scene_.set_parent(object.value(), root.value()); !parented) {
            return failure(parented.error());
        }
        if (!node_ids.empty()) node_ids += ',';
        node_ids += std::to_string(member.output_.value);
        affected.objects.push_back(object.value());
    }
    if (has_material) {
        if (auto stored = candidate.set_material_catalog(std::move(catalog)); !stored) return failure(stored.error());
    }
    editor::ProjectCommandAdmission admission;
    auto result = execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), "Bake Sweep Group"),
        "Bake Sweep Group: " + justification + " graph=" + first.graph_digest_.hex() +
            " nodes=" + node_ids + " member_digest=" + review.member_digest_.hex(),
        std::move(affected));
    if (result) {
        for (auto& member : review.members_) member.session_.reset();
    }
    return result;
}

core::Result<geometry::SweptMeshProduct> ApplicationSession::evaluate_authored_sweep_graph(
    std::string_view sweep_identity) const {
    using Result = core::Result<geometry::SweptMeshProduct>;
    const auto draft = project::make_sweep_evaluation_graph(document_, sweep_identity);
    if (!draft) return Result::failure(draft.error());
    const auto sweep = project::resolve_sweep_evaluation_graph(document_, draft.value().graph, draft.value().output);
    if (!sweep) return Result::failure(sweep.error());
    return sweep_source_preview(sweep.value());
}

core::Result<SweepEvaluationGraphReview> ApplicationSession::review_sweep_evaluation_graph(
    std::string_view sweep_identity, std::optional<eval::NodeId> rebound_output) const {
    using Result = core::Result<SweepEvaluationGraphReview>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return Result::failure({core::ErrorCode::invalid_state,
            "Save this standalone project before attaching an evaluation graph."});
    }
    const auto previous_graph = document_.evaluation_graph_digest();
    if (rebound_output && !previous_graph) {
        return Result::failure({core::ErrorCode::invalid_state, "A saved evaluation graph is required to rebind an output."});
    }
    eval::EvaluationGraph base;
    if (previous_graph) {
        auto loaded = read_evaluation_graph(*project_path_, *previous_graph);
        if (!loaded) return Result::failure(loaded.error());
        base = std::move(loaded).value();
    }
    const auto draft = rebound_output
        ? project::rebind_sweep_evaluation_graph(document_, std::move(base), *rebound_output, sweep_identity)
        : project::append_sweep_evaluation_graph(document_, std::move(base), sweep_identity);
    if (!draft) return Result::failure(draft.error());
    const auto preview = sweep_source_preview(sweep_identity);
    if (!preview) return Result::failure(preview.error());
    auto bytes = draft.value().graph.serialize();
    if (!bytes) return Result::failure(bytes.error());
    if (const auto reopened = eval::EvaluationGraph::deserialize(bytes.value()); !reopened) {
        return Result::failure(reopened.error().with_context("candidate sweep graph exceeds reader limits"));
    }

    SweepEvaluationGraphReview review;
    review.session_ = evaluation_graph_review_identity_;
    review.project_path_ = *project_path_;
    review.project_generation_ = project_generation_;
    review.project_revision_ = document_.revision();
    review.sweep_identity_ = preview.value().source_identity;
    review.centerline_identity_ = preview.value().centerline_identity;
    review.sweep_revision_ = preview.value().source_revision;
    review.centerline_revision_ = preview.value().centerline_revision;
    review.previous_graph_ = previous_graph;
    review.output_ = draft.value().output;
    review.curve_node_ = draft.value().curve;
    review.rebound_output_ = rebound_output;
    review.digest_ = graph_bytes_digest(bytes.value());
    review.bytes_ = std::move(bytes).value();
    return Result::success(std::move(review));
}

core::Result<SweepEvaluationGraphReview> ApplicationSession::review_sweep_graph_material(
    const AttachedEvaluationGraph& source, eval::NodeId target, render::MaterialId material) const {
    using Result = core::Result<SweepEvaluationGraphReview>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return Result::failure({core::ErrorCode::invalid_state, "Material graph edits require a saved standalone project."});
    }
    if (source.project_generation != project_generation_ || source.project_revision != document_.revision() ||
        document_.evaluation_graph_digest() != source.source_digest) {
        return Result::failure({core::ErrorCode::stale_data, "Inspect the current graph before reviewing a material output."});
    }
    auto graph = read_evaluation_graph(*project_path_, source.source_digest);
    if (!graph) return Result::failure(graph.error());
    auto draft = project::bind_sweep_evaluation_material(document_, std::move(graph).value(), target, material);
    if (!draft) return Result::failure(draft.error());
    auto bytes = draft.value().graph.serialize();
    if (!bytes) return Result::failure(bytes.error());
    if (const auto reopened = eval::EvaluationGraph::deserialize(bytes.value()); !reopened) {
        return Result::failure(reopened.error().with_context("candidate material graph exceeds reader limits"));
    }
    const auto& sweep = document_.sweep_sources().at(draft.value().resolved.sweep_identity);
    SweepEvaluationGraphReview review;
    review.session_ = evaluation_graph_review_identity_;
    review.project_path_ = *project_path_;
    review.project_generation_ = source.project_generation;
    review.project_revision_ = source.project_revision;
    review.sweep_identity_ = sweep.source_identity;
    review.centerline_identity_ = sweep.centerline_identity;
    review.sweep_revision_ = sweep.source_revision;
    review.centerline_revision_ = sweep.centerline_revision;
    review.previous_graph_ = source.source_digest;
    review.output_ = draft.value().output;
    review.material_ = material;
    review.material_target_ = target;
    review.material_reference_ = draft.value().graph.find_node(review.output_)->parameters_digest;
    review.digest_ = graph_bytes_digest(bytes.value());
    review.bytes_ = std::move(bytes).value();
    return Result::success(std::move(review));
}

core::Result<EvaluationGraphParameterReview> ApplicationSession::review_evaluation_graph_parameters(
    const AttachedEvaluationGraph& source, std::vector<eval::GraphParameterEdit> edits) const {
    using Result = core::Result<EvaluationGraphParameterReview>;
    if (!project_path_ || !journal_ || opened_condition_link_companions_) {
        return Result::failure({core::ErrorCode::invalid_state, "Evaluation graph edits require a saved standalone project."});
    }
    if (source.project_generation != project_generation_ || source.project_revision != document_.revision() ||
        document_.evaluation_graph_digest() != source.source_digest) {
        return Result::failure({core::ErrorCode::stale_data, "Inspect the current evaluation graph before reviewing edits."});
    }
    if (edits.empty() || edits.size() > eval::EvaluationGraph::kMaxParameterEdits ||
        std::any_of(edits.begin(), edits.end(), [](const auto& edit) {
            const auto& digest = edit.parameters_digest;
            return digest.empty() || digest.size() > 256U ||
                std::any_of(digest.begin(), digest.end(), [](unsigned char ch) {
                    return ch <= 0x20U || ch == 0x7fU;
                });
        })) {
        return Result::failure({core::ErrorCode::invalid_argument, "Each edit requires a nonempty parameter reference of up to 256 bytes."});
    }
    auto graph = read_evaluation_graph(*project_path_, source.source_digest);
    if (!graph) return Result::failure(graph.error());
    for (const auto& edit : edits) {
        const auto* node = graph.value().find_node(edit.node);
        if (node && (node->type.value == project::kEvaluationCurveType || node->type.value == project::kEvaluationSweepType ||
                     node->type.value == project::kEvaluationSweepMaterialType || node->type.value == project::kEvaluationRailingType ||
                     node->type.value == project::kEvaluationSketchPadType)) {
            return Result::failure({core::ErrorCode::unsupported, "Use the typed authoring controls to review this source reference."});
        }
    }
    auto effect = graph.value().replace_node_parameters(source.source_digest.hex(), edits);
    if (!effect) return Result::failure(effect.error());
    if (effect.value().changed_nodes.empty()) {
        return Result::failure({core::ErrorCode::invalid_argument, "The selected parameter references already match."});
    }
    auto bytes = graph.value().serialize();
    if (!bytes) return Result::failure(bytes.error());

    EvaluationGraphParameterReview review;
    review.session_ = evaluation_graph_review_identity_;
    review.project_path_ = *project_path_;
    review.project_generation_ = project_generation_;
    review.project_revision_ = document_.revision();
    review.source_digest_ = source.source_digest;
    review.result_digest_ = graph_bytes_digest(bytes.value());
    review.edits_ = std::move(edits);
    review.effect_ = std::move(effect).value();
    review.candidate_bytes_ = std::move(bytes).value();
    return Result::success(std::move(review));
}

core::Result<DispatchReceipt> HumanApplicationAccess::commit_evaluation_graph_parameters(
    ApplicationSession& session, EvaluationGraphParameterReview& review, std::string justification) {
    return session.commit_evaluation_graph_parameters(HumanActionAdmission{}, review, std::move(justification));
}

core::Result<DispatchReceipt> HumanApplicationAccess::attach_sweep_evaluation_graph(
    ApplicationSession& session, SweepEvaluationGraphReview& review, std::string justification) {
    return session.attach_sweep_evaluation_graph(HumanActionAdmission{}, review, std::move(justification));
}

core::Result<DispatchReceipt> ApplicationSession::attach_sweep_evaluation_graph(
    HumanActionAdmission, SweepEvaluationGraphReview& review, std::string justification) {
    if (active_source_ != OperationSource::human || review.session_.lock() != evaluation_graph_review_identity_) {
        return failure({core::ErrorCode::invalid_state, "An active human sweep graph review is required."});
    }
    if (!project_path_ || *project_path_ != review.project_path_ ||
        project_generation_ != review.project_generation_ || document_.revision() != review.project_revision_ ||
        document_.evaluation_graph_digest() != review.previous_graph_) {
        return failure({core::ErrorCode::stale_data, "Review the sweep graph again after changing projects or sources."});
    }
    if (!valid_graph_justification(justification)) {
        return failure({core::ErrorCode::invalid_argument, "Enter a justification of up to 512 bytes without control characters."});
    }
    const auto checked = review.material_
        ? review_sweep_graph_material(
            {review.project_generation_, review.project_revision_, *review.previous_graph_, {}},
            review.material_target_, *review.material_)
        : review_sweep_evaluation_graph(review.sweep_identity_, review.rebound_output_);
    if (!checked) return failure(checked.error());
    if (checked.value().bytes_ != review.bytes_ || checked.value().output_ != review.output_) {
        return failure({core::ErrorCode::stale_data, "The sweep graph no longer reproduces the reviewed source."});
    }
    const std::string label = review.material_ ? "Bind Sweep Graph Material" :
        (review.rebound_output_ ? "Rebind Sweep Evaluation Node" :
            (review.previous_graph_ ? "Append Sweep Evaluation Node" : "Attach Sweep Evaluation Graph"));
    const auto previous = review.previous_graph_ ? review.previous_graph_->hex() : "none";
    const auto material = review.material_ ? " material=" + review.material_reference_ : std::string{};
    auto result = commit_evaluation_graph_blob(review.bytes_, review.digest_, label,
        label + ": " + justification + " sweep=" + review.sweep_identity_ +
            " output=" + std::to_string(review.output_.value) +
            " source=" + previous + " result=" + review.digest_.hex() + material);
    if (result) review.session_.reset();
    return result;
}

core::Result<DispatchReceipt> ApplicationSession::commit_evaluation_graph_parameters(
    HumanActionAdmission, EvaluationGraphParameterReview& review, std::string justification) {
    if (active_source_ != OperationSource::human || review.session_.lock() != evaluation_graph_review_identity_ ||
        !project_path_ || *project_path_ != review.project_path_) {
        return failure({core::ErrorCode::invalid_state, "An active human review from this project is required."});
    }
    if (!valid_graph_justification(justification)) {
        return failure({core::ErrorCode::invalid_argument, "Enter a justification of up to 512 bytes without control characters."});
    }
    const AttachedEvaluationGraph source{review.project_generation_, review.project_revision_, review.source_digest_, {}};
    const auto checked = review_evaluation_graph_parameters(source, review.edits_);
    if (!checked) return failure(checked.error());
    if (checked.value().candidate_bytes_ != review.candidate_bytes_) {
        return failure({core::ErrorCode::stale_data, "The evaluation graph edit no longer reproduces the reviewed result."});
    }
    auto result = commit_evaluation_graph_blob(review.candidate_bytes_, review.result_digest_,
        "Edit Evaluation Graph Parameters", "Edit Evaluation Graph Parameters: " + justification +
            " source=" + review.source_digest_.hex() + " result=" + review.result_digest_.hex());
    if (result) review.session_.reset();
    return result;
}

core::Result<DispatchReceipt> ApplicationSession::commit_evaluation_graph_blob(
    std::string_view bytes, const assets::Sha256Digest& digest, std::string label, std::string operation) {
    return commit_evaluation_graph_blob(document_, bytes, digest, std::move(label), std::move(operation));
}

core::Result<DispatchReceipt> ApplicationSession::commit_evaluation_graph_blob(
    project::ProjectDocument candidate, std::string_view bytes, const assets::Sha256Digest& digest,
    std::string label, std::string operation, AffectedSet affected, std::optional<ParameterPayload> parameters) {
    if (auto changed = candidate.set_evaluation_graph_digest(digest); !changed) {
        return failure(changed.error());
    }
    assets::BlobStore store(project_path_->parent_path() / "blobs");
    const auto stored = store.put(bytes, std::string{eval::kEvaluationGraphMediaType});
    if (!stored) return failure(stored.error());
    if (stored.value().digest != digest) {
        return failure({core::ErrorCode::validation_failed, "The stored graph does not match the reviewed content."});
    }
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::ReplaceProjectDocumentCommand>(
        admission, document_, std::move(candidate), std::move(label)), std::move(operation),
        std::move(affected), std::move(parameters));
}

core::Result<void> ApplicationSession::copy_managed_sources_for_save(
    const std::filesystem::path& destination) const {
    if (!project_path_) return core::Result<void>::success();
    try {
        const auto from = std::filesystem::weakly_canonical(std::filesystem::absolute(*project_path_).parent_path());
        const auto to = std::filesystem::weakly_canonical(std::filesystem::absolute(destination).parent_path());
        if (from == to) return core::Result<void>::success();
        auto graph_digests = history_.retained_evaluation_graph_digests();
        if (const auto& current = document_.evaluation_graph_digest()) graph_digests.insert(*current);
        assets::BlobStore source_graphs(from / "blobs");
        assets::BlobStore target_graphs(to / "blobs");
        for (const auto& digest : graph_digests) {
            const auto bytes = need(source_graphs.read(digest));
            const auto stored = need(target_graphs.put(bytes, std::string{eval::kEvaluationGraphMediaType}));
            if (stored.digest != digest) throw std::runtime_error("Save As evaluation graph digest changed while copying");
        }
        assets::BlobStore source_store(from / ".carto-assets" / "source-blobs");
        assets::BlobStore target_store(to / ".carto-assets" / "source-blobs");
        std::set<assets::Sha256Digest> digests;
        for (const auto& [id, texture] : document_.material_catalog().textures()) {
            static_cast<void>(id);
            if (texture.relative_locator != source_store.path_for(texture.content_digest).lexically_relative(from).generic_string())
                throw std::runtime_error("Save As requires managed texture sources; external texture locators must be imported first");
            digests.insert(texture.content_digest);
            const auto lineage = need(texture.lineage_digests());
            digests.insert(lineage.begin(), lineage.end());
        }
        for (const auto& [identity, record] : document_.source_asset_registry().records()) {
            static_cast<void>(identity);
            if (record.relative_source_path == source_store.path_for(record.source_digest).lexically_relative(from).generic_string())
                digests.insert(record.source_digest);
        }
        for (const auto& [identity, plane] : document_.presentation_catalog().reference_planes()) {
            static_cast<void>(identity); digests.insert(plane.source_digest);
        }
        // Copies are immutable. Failed publication can leave harmless cached
        // blobs, while the current project and destination document stay intact.
        for (const auto& digest : digests) {
            const auto bytes = need(source_store.read(digest));
            const auto stored = need(target_store.put(bytes, "application/octet-stream"));
            if (stored.digest != digest) throw std::runtime_error("Save As source digest changed while copying");
        }
        return core::Result<void>::success();
    } catch (const std::exception& error) {
        return core::Result<void>::failure({core::ErrorCode::io_error, error.what()});
    }
}

core::Result<ApplicationSession::PreparedBakeCageCapture> ApplicationSession::prepare_bake_cage_capture(
    const CaptureBakeCageAction& action, bool include_preview) const {
    using Prepared = core::Result<PreparedBakeCageCapture>;
    if (project_generation_ != action.expected_project_generation || document_.revision() != action.expected_project_revision)
        return Prepared::failure({core::ErrorCode::stale_data, "The cage review belongs to an earlier project version."});
    if (!project_path_ || !action.target_object || !action.cage_object || action.target_object == action.cage_object ||
        !std::isfinite(action.maximum_offset) || action.maximum_offset <= 0.0 || action.maximum_offset > 1'000'000.0)
        return Prepared::failure({core::ErrorCode::invalid_argument, "Choose a distinct cage object and a valid offset limit in a saved project."});
    if (!std::isfinite(action.offset_scale) || action.offset_scale <= 0.0)
        return Prepared::failure({core::ErrorCode::invalid_argument, "Cage offset scale must be finite and positive."});
    if (action.vertex_scales.size() > kMaxBakeCageVertexEdits)
        return Prepared::failure({core::ErrorCode::invalid_argument, "The cage has too many individual offset adjustments."});
    std::uint64_t preceding_vertex = 0U;
    for (const auto& edit : action.vertex_scales) {
        if (edit.vertex.value <= preceding_vertex || !std::isfinite(edit.scale) || edit.scale <= 0.0)
            return Prepared::failure({core::ErrorCode::invalid_argument,
                "Cage offset adjustments need unique ordered vertex IDs and finite positive scales."});
        preceding_vertex = edit.vertex.value;
    }
    if (selection_.mode() != editor::SelectionMode::object || selection_.selected_objects().size() != 1U ||
        selection_.selected_objects().front() != action.target_object)
        return Prepared::failure({core::ErrorCode::invalid_state, "Select the target mesh object before capturing a cage."});
    const auto* target_object = document_.scene().find(action.target_object);
    const auto* cage_object = document_.scene().find(action.cage_object);
    if (!target_object || !target_object->mesh_asset || target_object->locked || !target_object->visible ||
        !cage_object || !cage_object->mesh_asset)
        return Prepared::failure({core::ErrorCode::invalid_state, "Choose a cage mesh and a visible, unlocked target mesh."});
    for (const auto& instance : document_.scene().objects_sorted()) {
        if (instance.mesh_asset == target_object->mesh_asset && instance.locked)
            return Prepared::failure({core::ErrorCode::invalid_state, "The cage edit would affect a locked target instance."});
    }
    const auto target_asset = *target_object->mesh_asset;
    const auto cage_asset = *cage_object->mesh_asset;
    const auto target = document_.meshes().find(target_asset);
    const auto cage = document_.meshes().find(cage_asset);
    if (target == document_.meshes().end() || cage == document_.meshes().end() ||
        target->second.revision() != action.expected_mesh_revision)
        return Prepared::failure({core::ErrorCode::stale_data, "The target revision or cage mesh is no longer current."});
    const auto& target_mesh = target->second;
    const auto& cage_mesh = cage->second;
    if (target_mesh.vertex_count() == 0U || target_mesh.face_count() == 0U ||
        target_mesh.vertex_count() != cage_mesh.vertex_count() || target_mesh.face_count() != cage_mesh.face_count() ||
        target_mesh.vertex_count() > production::kMaxBakeSourceTriangles ||
        target_mesh.face_count() > production::kMaxBakeSourceTriangles)
        return Prepared::failure({core::ErrorCode::validation_failed, "The cage must have the same bounded vertex and face counts as the target."});
    const auto target_faces = target_mesh.faces_sorted();
    const auto cage_faces = cage_mesh.faces_sorted();
    if (!std::equal(target_faces.begin(), target_faces.end(), cage_faces.begin(), cage_faces.end(),
            [](const auto& left, const auto& right) { return left.id == right.id && left.vertices == right.vertices; }))
        return Prepared::failure({core::ErrorCode::validation_failed, "The cage must preserve the target's stable face and corner correspondence."});
    const auto frame = production::bind_bake_projection_frame(document_, action.cage_object.value,
        action.target_object.value, cage_asset, target_asset);
    if (!frame) return Prepared::failure(frame.error());
    const auto target_vertices = target_mesh.vertices_sorted();
    const auto cage_vertices = cage_mesh.vertices_sorted();
    const auto compiled = target_mesh.compile();
    if (!compiled) return Prepared::failure(compiled.error());
    if (compiled.value().vertex_ids.size() != target_vertices.size() ||
        compiled.value().normals.size() != target_vertices.size())
        return Prepared::failure({core::ErrorCode::validation_failed, "The target lacks complete stable vertex normals."});

    const std::string layer_id(production::kCapturedBakeCageOffsetLayer);
    attributes::AttributeLayer layer{{layer_id, attributes::AttributeDomain::vertex, attributes::AttributeType::vec3}, {}};
    layer.values.reserve(target_vertices.size());
    BakeCageCaptureReview review;
    review.vertex_count = target_vertices.size();
    review.minimum_offset = action.maximum_offset;
    auto edit = action.vertex_scales.begin();
    for (std::size_t i = 0U; i < target_vertices.size(); ++i) {
        if (target_vertices[i].id != cage_vertices[i].id || target_vertices[i].id != compiled.value().vertex_ids[i])
            return Prepared::failure({core::ErrorCode::validation_failed, "The cage must preserve every stable target vertex ID."});
        double scale = action.offset_scale;
        if (edit != action.vertex_scales.end() && edit->vertex == target_vertices[i].id) {
            scale *= edit->scale;
            ++edit;
        }
        const auto offset = (frame.value().position(cage_vertices[i].position) - target_vertices[i].position) * scale;
        const double distance = offset.length();
        if (!std::isfinite(distance) || distance > action.maximum_offset ||
            !(core::dot(offset, compiled.value().normals[i]) > 1e-12))
            return Prepared::failure({core::ErrorCode::validation_failed,
                "Cage vertex " + std::to_string(target_vertices[i].id.value) + " is inward, collapsed or outside the offset limit."});
        review.minimum_offset = std::min(review.minimum_offset, distance);
        review.maximum_offset = std::max(review.maximum_offset, distance);
        layer.values.emplace_back(offset);
    }
    if (edit != action.vertex_scales.end())
        return Prepared::failure({core::ErrorCode::stale_data, "A cage adjustment references a vertex outside the target mesh."});
    if (include_preview) {
        const auto target_pose = document_.scene().world_transform(action.target_object);
        if (!target_pose) return Prepared::failure(target_pose.error());
        const auto& pose = target_pose.value();
        const auto world_point = [&](core::Vec3d position) {
            return pose.translation + pose.rotation.rotate(core::componentwise_multiply(pose.scale, position));
        };
        const auto displaced_point = [&](geometry::VertexId vertex) -> std::optional<core::Vec3d> {
            const auto it = std::lower_bound(target_vertices.begin(), target_vertices.end(), vertex,
                [](const auto& target_vertex, const auto& id) { return target_vertex.id < id; });
            if (it == target_vertices.end() || it->id != vertex) return std::nullopt;
            const auto index = static_cast<std::size_t>(it - target_vertices.begin());
            return it->position + std::get<core::Vec3d>(layer.values[index]);
        };
        using Segment = std::array<core::Vec3d, 2>;
        const auto add_segment = [&](std::vector<Segment>& lines, core::Vec3d start, core::Vec3d end) {
            const Segment segment{world_point(start), world_point(end)};
            if (!segment[0].finite() || !segment[1].finite()) return false;
            lines.push_back(segment);
            return true;
        };
        constexpr std::size_t kCageEdgeLimit = 4096U;
        constexpr std::size_t kCageOffsetLimit = 512U;
        review.edge_count = target_mesh.edge_count();
        const auto edges = target_mesh.edges_sorted(kCageEdgeLimit);
        review.cage_edges_world.reserve(edges.size());
        for (const auto& edge : edges) {
            const auto first = displaced_point(edge.first);
            const auto second = displaced_point(edge.second);
            if (!first || !second || !add_segment(review.cage_edges_world, *first, *second)) {
                return Prepared::failure({core::ErrorCode::validation_failed, "The cage edge cannot be displayed in world space."});
            }
        }
        const auto sample_count = std::min(target_vertices.size(), kCageOffsetLimit);
        review.offsets_world.reserve(sample_count);
        for (std::size_t i = 0U; i < sample_count; ++i) {
            const std::size_t index = i * target_vertices.size() / sample_count;
            const auto start = target_vertices[index].position;
            const Segment endpoints{world_point(start), world_point(start + std::get<core::Vec3d>(layer.values[index]))};
            if (!endpoints[0].finite() || !endpoints[1].finite()) {
                return Prepared::failure({core::ErrorCode::validation_failed, "The cage offset cannot be displayed in world space."});
            }
            review.offsets_world.push_back({target_vertices[index].id, endpoints});
        }
    }
    auto payload = target_mesh.attributes();
    if (const auto* current = payload.find(layer_id)) {
        if (current->descriptor.domain != layer.descriptor.domain || current->descriptor.type != layer.descriptor.type)
            return Prepared::failure({core::ErrorCode::invalid_state, "The reserved bake cage layer has an incompatible type."});
        review.replaces_existing = true;
        if (auto removed = payload.remove_layer(layer_id); !removed) return Prepared::failure(removed.error());
    }
    if (auto count = payload.set_domain_count(attributes::AttributeDomain::vertex, target_mesh.vertex_count()); !count)
        return Prepared::failure(count.error());
    if (auto added = payload.add_layer(std::move(layer)); !added) return Prepared::failure(added.error());
    auto candidate = target_mesh;
    if (auto updated = candidate.set_attribute_payload(std::move(payload), target_mesh.uv_sets()); !updated)
        return Prepared::failure(updated.error());
    const auto binding = production::bind_bake_projection_cage(candidate, layer_id);
    if (!binding) return Prepared::failure(binding.error());
    const auto previous = project::canonical_mesh_snapshot_digest(target_mesh);
    const auto cage_basis = project::canonical_mesh_snapshot_digest(cage_mesh);
    if (previous.is_zero() || cage_basis.is_zero())
        return Prepared::failure({core::ErrorCode::validation_failed, "The target or cage cannot produce a stable mesh digest."});
    std::string proof = "CARTO_BAKE_CAGE_CAPTURE 3\n" + std::to_string(action.target_object.value) + '\n' +
        std::to_string(action.cage_object.value) + '\n' + std::to_string(std::bit_cast<std::uint64_t>(action.maximum_offset)) + '\n' +
        std::to_string(std::bit_cast<std::uint64_t>(action.offset_scale)) + '\n' +
        previous.hex() + '\n' + cage_basis.hex() + '\n' + binding.value().content_digest.hex();
    for (const auto& scale : action.vertex_scales) {
        proof += '\n' + std::to_string(scale.vertex.value) + '/' + std::to_string(std::bit_cast<std::uint64_t>(scale.scale));
    }
    review.review_digest = assets::sha256(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(proof.data()), proof.size()});
    return Prepared::success({target_asset, std::move(candidate), std::move(review)});
}

core::Result<BakeCageCaptureReview> ApplicationSession::review_bake_cage_capture(const CaptureBakeCageAction& action) const {
    auto prepared = prepare_bake_cage_capture(action, true);
    if (!prepared) return core::Result<BakeCageCaptureReview>::failure(prepared.error());
    return core::Result<BakeCageCaptureReview>::success(std::move(prepared).value().review);
}

core::Result<DispatchReceipt> ApplicationSession::capture_bake_cage(const CaptureBakeCageAction& action) {
    if (active_source_ != OperationSource::human || action.reviewed_digest.is_zero())
        return failure({core::ErrorCode::unsupported, "A human must review this cage before applying it."});
    auto prepared = prepare_bake_cage_capture(action);
    if (!prepared) return failure(prepared.error());
    if (prepared.value().review.review_digest != action.reviewed_digest)
        return failure({core::ErrorCode::stale_data, "The cage no longer matches the reviewed offsets."});
    auto& candidate = prepared.value();
    editor::ProjectCommandAdmission admission;
    return execute_command(std::make_unique<editor::SetProjectMeshCommand>(admission, document_,
        candidate.target_mesh, action.expected_project_revision, action.expected_mesh_revision, std::move(candidate.mesh)),
        "Capture Bake Cage from object " + std::to_string(action.cage_object.value) + " " + action.reviewed_digest.hex(),
        AffectedSet{{action.target_object}, {}, {}, {}, {candidate.target_mesh}});
}

core::Result<DispatchReceipt> ApplicationSession::adopt_baked_material_map(
    const AdoptBakedMaterialMapAction& action) {
    if (active_source_ != OperationSource::human)
        return failure({core::ErrorCode::unsupported, "bake adoption requires human admission"});
    if (action.expected_project_generation != project_generation_ ||
        action.expected_project_revision != document_.revision())
        return failure({core::ErrorCode::stale_data, "bake adoption project snapshot is stale"});
    if (!project_path_ || !has_text(action.justification))
        return failure({core::ErrorCode::invalid_argument, "save the project and supply a bake adoption justification"});
    try {
        const auto* object = document_.scene().find(action.object);
        if (!object || !object->mesh_asset || object->locked || !object->visible)
            throw std::runtime_error("bake target must be a visible, unlocked mesh object");
        const auto& mesh = document_.meshes().at(*object->mesh_asset);
        auto catalog = document_.material_catalog();
        auto material = catalog.materials().at(action.material);
        if (material.revision != action.expected_material_revision || material.revision.exhausted())
            return failure({core::ErrorCode::stale_data, "bake adoption material snapshot is stale"});
        const auto check_artifact = [](const production::ProductionArtifactReceipt& receipt,
                                        std::span<const std::uint8_t> bytes) {
            if (bytes.empty() || bytes.size() > 68U * 1024U * 1024U ||
                receipt.output_bytes != bytes.size() || receipt.output_digest != assets::sha256(bytes))
                throw std::runtime_error("bake artifact bytes do not match the published receipt");
            need(receipt.validate());
        };
        check_artifact(action.receipt, action.artifact_bytes);
        const bool padded = action.receipt.key.algorithm == production::kBakePaddingAlgorithm;
        if (padded != action.padding_input.has_value())
            throw std::runtime_error("a padded bake must include its original artifact and receipt");
        const auto& input_receipt = padded ? action.padding_input->receipt : action.receipt;
        const auto& input_bytes = padded ? action.padding_input->artifact_bytes : action.artifact_bytes;
        std::optional<production::BakePaddingArtifact> padding;
        if (padded) {
            check_artifact(input_receipt, input_bytes);
            padding = need(production::BakePaddingArtifact::deserialize(action.artifact_bytes));
            const auto pad_key = need(production::bake_padding_cook_key(padding->recipe, action.receipt.key.platform_profile));
            if (pad_key != action.receipt.key)
                throw std::runtime_error("padding receipt key does not match the artifact recipe");
            need(production::validate_publication(action.receipt, pad_key.source, {}));
        }
        const auto mesh_namespace = document_.source_namespace() + "/mesh/";
        const auto identity = mesh_namespace + std::to_string(*object->mesh_asset);
        const auto checked_pixels = [&](auto& input, const production::BakeRecipe& binding) {
            if (binding.target.identity != identity || !binding.source.identity.starts_with(mesh_namespace))
                throw std::runtime_error("bake source or target belongs to a different project or mesh");
            const auto id = std::string_view(binding.source.identity).substr(mesh_namespace.size());
            std::uint64_t source_asset = 0U;
            const auto parsed = std::from_chars(id.data(), id.data() + id.size(), source_asset);
            if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || source_asset == 0U ||
                std::to_string(source_asset) != id)
                throw std::runtime_error("bake source does not name a canonical project mesh identity");
            const auto source = document_.meshes().find(source_asset);
            if (source == document_.meshes().end())
                throw std::runtime_error("bake source mesh is absent from the current project");
            if (binding.projection_frame && binding.projection_frame->target_object != object->id.value)
                throw std::runtime_error("bake frame names a different target scene object");
            need(production::validate_bake_projection_frame(document_, binding, source_asset, *object->mesh_asset));
            need(production::validate_bake_sources(binding, source->second, mesh));
            if (!padding) {
                need(production::validate_normal_bake_cage(binding, source->second, mesh));
                return std::move(input.rgba8);
            }
            need(production::validate_bake_padding_sources(
                *padding, production::BakePaddingInputRef{std::cref(input)}, source->second, mesh));
            return std::move(padding->rgba8);
        };
        production::BakeRecipe recipe;
        std::vector<std::uint8_t> rgba;
        bool normal = false;
        production::ProductionCookKey key;
        if (input_receipt.key.algorithm == production::kBakeAmbientOcclusionAlgorithm) {
            auto artifact = need(production::AmbientOcclusionMapArtifact::deserialize(input_bytes));
            recipe = artifact.recipe.binding;
            key = need(production::bake_ambient_occlusion_cook_key(
                artifact.recipe, input_receipt.key.platform_profile));
            rgba = checked_pixels(artifact, recipe);
        } else if (input_receipt.key.algorithm == production::kBakeNormalAlgorithm) {
            auto artifact = need(production::NormalMapArtifact::deserialize(input_bytes));
            if (artifact.normal_space != production::BakeNormalSpace::tangent || artifact.projection_misses)
                throw std::runtime_error("only complete tangent-space normal bakes can be adopted");
            recipe = artifact.recipe;
            normal = true;
            key = need(production::bake_production_cook_key(
                recipe, production::BakeNormalSpace::tangent, input_receipt.key.platform_profile));
            rgba = checked_pixels(artifact, recipe);
        } else throw std::runtime_error("this bake output has no supported material slot; adopt AO or tangent normal");
        if (key != input_receipt.key)
            throw std::runtime_error("bake receipt key does not match the artifact recipe");
        need(production::validate_publication(input_receipt, key.source, {}));
        const auto tiles = need(production::enumerate_bake_tiles(mesh, recipe.target_uv_set));
        if (recipe.tile_u || recipe.tile_v || tiles.size() != 1U || tiles.front().tile_u || tiles.front().tile_v)
            throw std::runtime_error("UDIM baking is preserved, but multi-tile material binding is unsupported; no tile substituted");
        for (const auto* ref : {&material.definition.base_color, &material.definition.metallic_roughness,
                &material.definition.normal, &material.definition.occlusion, &material.definition.emissive,
                &material.definition.transmission_map, &material.definition.thickness_map,
                &material.definition.anisotropy_map, &material.definition.clearcoat_map,
                &material.definition.clearcoat_roughness_map, &material.definition.clearcoat_normal_map})
            if (*ref && ref->uv_set != recipe.target_uv_set)
                throw std::runtime_error("material maps must use the same UV identity as the bake");
        const auto bytes = tga(recipe.width, recipe.height, rgba);
        const auto root = std::filesystem::absolute(*project_path_).parent_path();
        assets::BlobStore store(root / ".carto-assets" / "source-blobs");
        // Preserve the complete artifact and receipt, not only a flattened image.
        const auto artifact_blob = need(store.put(action.artifact_bytes, "application/x-carto-bake"));
        production::ProductionReceiptLedger ledger;
        std::string input_lineage;
        if (padded) {
            const auto input_blob = need(store.put(input_bytes, "application/x-carto-bake"));
            input_lineage = ";input_artifact=" + input_blob.digest.hex();
            need(ledger.append(input_receipt));
        }
        need(ledger.append(action.receipt));
        const auto receipt_text = ledger.serialize();
        const auto receipt_blob = need(store.put(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(receipt_text.data()), receipt_text.size()),
            "application/x-carto-production-receipts"));
        const auto reason_blob = need(store.put(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(action.justification.data()), action.justification.size()), "text/plain"));
        const std::string provenance = std::string(padded ? "cartographer.bake_adoption.v2" :
            "cartographer.bake_adoption.v1") + ";artifact=" + artifact_blob.digest.hex() +
            input_lineage + ";receipt=" + receipt_blob.digest.hex() + ";reason=" + reason_blob.digest.hex();
        const auto id = register_map(catalog, store, root, bytes,
            padded ? (normal ? "Padded tangent normal" : "Padded ambient occlusion")
                   : (normal ? "Baked tangent normal" : "Baked ambient occlusion"),
            provenance, recipe.width, recipe.height);
        auto& ref = normal ? material.definition.normal : material.definition.occlusion;
        ref = {}; ref.asset = id; ref.uv_set = recipe.target_uv_set;
        ref.interpretation = render::TextureInterpretation::linear;
        ref.normal_convention = recipe.normal_convention == production::BakeNormalConvention::opengl_y_plus
            ? render::NormalConvention::opengl_y_plus : render::NormalConvention::directx_y_minus;
        material.revision = material.revision.next();
        need(catalog.replace_material(std::move(material)));
        return commit_material_catalog(std::move(catalog), action.expected_project_revision, "Adopt Baked Material Map");
    } catch (const std::exception& error) {
        return failure({core::ErrorCode::validation_failed, error.what()});
    }
}

core::Result<biological::FurCoatGuideSource> ApplicationSession::begin_fur_coat_guides(
    const StaticMeshCopyBasis& target, const std::optional<project::BiologicalAuthoringKey>& key,
    std::uint32_t uv_set, std::uint32_t width, std::uint32_t height,
    biological::LayerId underfur, biological::LayerId guard_hair) const {
    using Result = core::Result<biological::FurCoatGuideSource>;
    if (target.expected_project_generation != project_generation_ ||
        target.expected_project_revision != document_.revision()) {
        return Result::failure({core::ErrorCode::stale_data, "fur guide target belongs to an earlier project snapshot"});
    }
    const auto* object = document_.scene().find(target.source);
    const auto mesh = document_.meshes().find(target.source_mesh);
    if (!object || object->mesh_asset != target.source_mesh || mesh == document_.meshes().end() ||
        mesh->second.revision() != target.mesh_revision) {
        return Result::failure({core::ErrorCode::stale_data, "fur guide target mesh has changed"});
    }
    const auto tiles = production::enumerate_bake_tiles(mesh->second, uv_set);
    if (!tiles) return Result::failure(tiles.error());
    if (std::none_of(tiles.value().begin(), tiles.value().end(),
            [](const auto& tile) { return tile.tile_u == 0U && tile.tile_v == 0U; })) {
        return Result::failure({core::ErrorCode::unsupported, "fur guides require authored faces in UV tile 1001"});
    }
    const auto surface_digest = project::canonical_mesh_snapshot_digest(mesh->second);
    if (!key) return biological::prepare_artistic_fur_coat_guides(surface_digest, uv_set, width, height);
    const auto source = biological_authoring_source(*key, target.expected_project_revision);
    if (!source) return Result::failure(source.error());
    return biological::prepare_fur_coat_guide_source(source.value(), surface_digest, width, height, underfur, guard_hair);
}

core::Result<FurGuideSkin> decode_fur_guide_skin(std::span<const std::uint8_t> bytes,
    std::uint32_t width, std::uint32_t height, std::optional<assets::Sha256Digest> expected) {
    using Result = core::Result<FurGuideSkin>;
    using Coat = biological::FurCoatTexture;
    if (!width || !height || width > Coat::kMaxExtent || height > Coat::kMaxExtent ||
        static_cast<std::uint64_t>(width) * height > Coat::kMaxTexels)
        return Result::failure({core::ErrorCode::invalid_argument, "skin needs a bounded guide canvas"});
    const assets::TextureSourceLimits limits{FurGuideSkin::kMaxEncodedBytes, std::max(width, height),
        static_cast<std::uint64_t>(width) * height, 1U};
    const auto inspected = assets::inspect_texture_source(bytes, {}, limits);
    if (!inspected) return Result::failure(inspected.error());
    if (inspected.value().width != width || inspected.value().height != height)
        return Result::failure({core::ErrorCode::invalid_argument, "skin extent differs from the guide canvas"});
    if (inspected.value().format == assets::TextureSourceFormat::png && inspected.value().bit_depth == 16U) {
        auto decoded = assets::decode_png_rgba16(bytes, limits);
        if (decoded) {
            const auto digest = biological::fur_skin_digest16(decoded.value().pixels);
            if (!expected || *expected == digest)
                return Result::success({{}, std::move(decoded).value().pixels, digest});
        } else if (!expected) {
            return Result::failure(decoded.error());
        }
        // Older guides recorded the digest of this same PNG decoded as RGBA8.
    }
    auto decoded = assets::decode_texture_rgba8(bytes, limits);
    if (!decoded) return Result::failure(decoded.error());
    const auto digest = assets::sha256(decoded.value().pixels);
    if (expected && *expected != digest)
        return Result::failure({core::ErrorCode::stale_data, "decoded skin digest differs from the guide file"});
    return Result::success({std::move(decoded).value().pixels, {}, digest});
}

core::Result<FurCoatMaterialReview> ApplicationSession::review_fur_coat_material(
    const FurCoatMaterialRequest& request) const {
    using Result = core::Result<FurCoatMaterialReview>;
    const auto& target = request.target;
    if (target.expected_project_generation != project_generation_ ||
        target.expected_project_revision != document_.revision()) {
        return Result::failure({core::ErrorCode::stale_data, "fur coat target belongs to an earlier project snapshot"});
    }
    const auto& scene = document_.scene();
    const auto* object = scene.find(target.source);
    const auto mesh = document_.meshes().find(target.source_mesh);
    if (!object || object->mesh_asset != target.source_mesh || mesh == document_.meshes().end() ||
        mesh->second.revision() != target.mesh_revision) {
        return Result::failure({core::ErrorCode::stale_data, "fur coat target mesh has changed"});
    }
    for (const auto& instance : scene.objects_sorted()) {
        if (instance.mesh_asset != target.source_mesh) continue;
        const scene::SceneObject* current = &instance;
        for (std::size_t depth = 0U;; ++depth) {
            if (!current || depth >= 1024U || current->locked || !current->visible) {
                return Result::failure({core::ErrorCode::invalid_state,
                    "fur coat needs every instance of its target mesh in a visible unlocked hierarchy"});
            }
            if (!current->parent) break;
            current = scene.find(*current->parent);
        }
    }
    const auto& catalog = document_.material_catalog();
    const auto material = catalog.materials().find(request.material);
    const auto assignment = catalog.assignments().find({target.source_mesh, request.region});
    if (material == catalog.materials().end() || material->second.revision != request.material_revision ||
        assignment == catalog.assignments().end() || assignment->second.material != request.material) {
        return Result::failure({core::ErrorCode::stale_data, "fur coat material region or source material has changed"});
    }
    if (assignment->second.variant || catalog.material_graph_bindings().contains(request.material)) {
        return Result::failure({core::ErrorCode::unsupported, "fur coat adoption requires a direct material region without a graph or variant"});
    }
    const auto& definition = material->second.definition;
    for (const auto* ref : {&definition.metallic_roughness, &definition.normal, &definition.occlusion, &definition.emissive,
            &definition.transmission_map, &definition.thickness_map, &definition.anisotropy_map, &definition.clearcoat_map,
            &definition.clearcoat_roughness_map}) {
        if (*ref && ref->uv_set != request.uv_set) {
            return Result::failure({core::ErrorCode::unsupported, "fur coat and the retained material maps must share a UV set"});
        }
    }
    const auto surface_digest = project::canonical_mesh_snapshot_digest(mesh->second);
    const bool artistic = request.mode == biological::FurCoatGuideMode::artistic;
    if (artistic == request.source.has_value() || (artistic && !request.expected_surface_digest)) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur review requires the source evidence for its guide mode"});
    }
    if (request.expected_surface_digest && *request.expected_surface_digest != surface_digest) {
        return Result::failure({core::ErrorCode::stale_data, "fur guide surface does not match the target mesh snapshot"});
    }
    using Coat = biological::FurCoatTexture;
    static_assert(Coat::kMaxTexels <= production::kMaxBakeTangentFrameTexels);
    if (request.width == 0U || request.height == 0U || request.width > Coat::kMaxExtent ||
        request.height > Coat::kMaxExtent || static_cast<std::uint64_t>(request.width) * request.height > Coat::kMaxTexels) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur coat canvas exceeds its raster bounds"});
    }
    if (request.gutter_texels > production::kMaxBakePaddingTexels)
        return Result::failure({core::ErrorCode::invalid_argument, "fur coat gutter exceeds its supported radius"});
    if (request.layer_roughness) {
        const auto unit = [](double value) { return std::isfinite(value) && value >= 0.0 && value <= 1.0; };
        if (!unit(request.layer_roughness->underfur) || !unit(request.layer_roughness->guard_hair))
            return Result::failure({core::ErrorCode::invalid_argument, "fur layer roughness must be within [0,1]"});
    }
    if (request.layer_occlusion && !request.layer_occlusion->valid())
        return Result::failure({core::ErrorCode::invalid_argument, "fur layer occlusion must be within [0,1]"});
    if (request.layer_anisotropy && !request.layer_anisotropy->valid())
        return Result::failure({core::ErrorCode::invalid_argument, "fur layer anisotropy must be within [0,1]"});
    const bool bake_anisotropy = request.layer_anisotropy && request.layer_anisotropy->enabled();
    if (bake_anisotropy && definition.anisotropy > 0.0 && request.uv_set != definition.anisotropy_tangent_uv())
        return Result::failure({core::ErrorCode::unsupported, "skin anisotropy requires its original tangent UV frame"});
    const auto slot_id = production::authoring_material_slot_layer(mesh->second);
    if (!slot_id) return Result::failure(slot_id.error());
    const auto* slots = slot_id.value() ? mesh->second.attributes().find(*slot_id.value()) : nullptr;
    if (!slots || slots->descriptor.domain != attributes::AttributeDomain::face ||
        slots->descriptor.type != attributes::AttributeType::uint32 || slots->values.size() != mesh->second.face_count()) {
        return Result::failure({core::ErrorCode::validation_failed, "fur coat requires authored region IDs on the target faces"});
    }
    const auto faces = mesh->second.faces_sorted();
    std::vector<geometry::FaceId> covered_faces;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        const auto* slot = std::get_if<std::uint32_t>(&slots->values[i]);
        if (!slot || *slot == 0U)
            return Result::failure({core::ErrorCode::validation_failed, "the mesh has an invalid face region ID"});
        if (*slot == request.region) covered_faces.push_back(faces[i].id);
    }
    if (covered_faces.empty())
        return Result::failure({core::ErrorCode::validation_failed, "no mesh faces use the selected fur coat region"});
    if (!std::isfinite(request.relief_strength) || request.relief_strength < 0.0 || request.relief_strength > 1.0 ||
        (request.layer_relief && (!request.layer_relief->valid() || request.relief_strength != 0.0)))
        return Result::failure({core::ErrorCode::invalid_argument, "use either shared or independent fur relief strengths within [0,1]"});
    const bool has_relief = request.layer_relief ? request.layer_relief->enabled() : request.relief_strength > 0.0;
    if (request.underfur_strands.size() > Coat::kMaxSegments ||
        request.guard_strands.size() > Coat::kMaxSegments - request.underfur_strands.size()) {
        return Result::failure({core::ErrorCode::invalid_argument, "fur strand count exceeds its raster bounds"});
    }
    std::vector<core::Vec2d> strand_roots;
    strand_roots.reserve(request.underfur_strands.size() + request.guard_strands.size());
    for (const auto& layer : {std::span<const biological::FurUvStrand>(request.underfur_strands),
                             std::span<const biological::FurUvStrand>(request.guard_strands)}) {
        for (const auto& strand : layer) {
            if (strand.path.empty())
                return Result::failure({core::ErrorCode::invalid_argument, "fur strand has no root"});
            strand_roots.push_back(strand.path.front());
        }
    }
    auto region_coverage = production::rasterize_bake_face_region_coverage(mesh->second, request.uv_set,
        request.width, request.height, covered_faces, request.gutter_texels != 0U,
        has_relief || request.layer_occlusion.has_value() || !strand_roots.empty(), strand_roots, bake_anisotropy);
    if (!region_coverage) return Result::failure(region_coverage.error());
    std::vector<std::uint16_t> derived_skin;
    std::optional<assets::Sha256Digest> skin_source;
    if (request.derive_skin_from_material) {
        if (!request.skin_rgba.empty() || !request.skin_rgba16.empty() || request.expected_strand_input_digest)
            return Result::failure({core::ErrorCode::invalid_argument, "material skin requires an editable guide draft"});
        std::shared_ptr<const production::AuthoringTextureLibrary> textures;
        if (definition.base_color) {
            if (definition.base_color.uv_set != request.uv_set)
                return Result::failure({core::ErrorCode::unsupported, "material skin needs the same UV set as the fur guides"});
            const auto source = catalog.textures().find(definition.base_color.asset);
            if (source == catalog.textures().end())
                return Result::failure({core::ErrorCode::not_found, "the saved base-color texture source is missing"});
            const std::array used{source->first};
            auto loaded = load_authoring_textures(used);
            if (!loaded) return Result::failure(loaded.error());
            textures = std::move(loaded).value();
            skin_source = source->second.content_digest;
        }
        auto pixels = production::rasterize_authoring_base_color16(catalog, definition,
            request.width, request.height, textures.get());
        if (!pixels) return Result::failure(pixels.error());
        derived_skin = std::move(pixels).value();
    }
    const auto& skin = request.skin_rgba;
    const auto& skin16 = request.derive_skin_from_material ? derived_skin : request.skin_rgba16;
    std::vector<std::uint16_t> base_normals;
    std::optional<assets::Sha256Digest> normal_source;
    if (has_relief && definition.normal) {
        const auto source = catalog.textures().find(definition.normal.asset);
        if (source == catalog.textures().end())
            return Result::failure({core::ErrorCode::not_found, "the saved normal texture source is missing"});
        const std::array used{source->first};
        const auto textures = load_authoring_textures(used);
        if (!textures) return Result::failure(textures.error());
        auto sampled = production::rasterize_authoring_fur_data16(catalog, definition,
            request.width, request.height, assets::TextureSemantic::normal, textures.value().get());
        if (!sampled) return Result::failure(sampled.error());
        base_normals = std::move(sampled).value();
        normal_source = source->second.content_digest;
    }
    std::vector<std::uint16_t> base_anisotropy;
    std::optional<assets::Sha256Digest> anisotropy_source;
    if (bake_anisotropy && definition.anisotropy > 0.0) {
        std::shared_ptr<const production::AuthoringTextureLibrary> textures;
        if (definition.anisotropy_map) {
            const auto source = catalog.textures().find(definition.anisotropy_map.asset);
            if (source == catalog.textures().end())
                return Result::failure({core::ErrorCode::not_found, "the saved anisotropy texture is missing"});
            const std::array used{source->first};
            auto loaded = load_authoring_textures(used);
            if (!loaded) return Result::failure(loaded.error());
            textures = std::move(loaded).value();
            anisotropy_source = source->second.content_digest;
        }
        auto sampled = production::rasterize_authoring_fur_data16(catalog, definition,
            request.width, request.height, assets::TextureSemantic::anisotropy, textures.get());
        if (!sampled) return Result::failure(sampled.error());
        base_anisotropy = std::move(sampled).value();
    }
    auto coat = [&]() -> core::Result<biological::FurCoatTexture> {
        const auto tangent_frames = std::move(region_coverage.value().uv_to_tangent);
        const std::span<const std::uint32_t> strand_islands(region_coverage.value().sample_islands);
        const biological::FurCoatTextureRequest bake_request{
            request.expected_authoring_digest, surface_digest,
            request.width, request.height, {request.underfur, request.underfur_strands},
            {request.guard_hair, request.guard_strands}, skin, request.mode, artistic ? request.uv_set : 0U,
            region_coverage.value().selected, request.relief_strength, {}, request.layer_relief,
            region_coverage.value().islands,
            {strand_islands.first(request.underfur_strands.size()), strand_islands.subspan(request.underfur_strands.size())},
            request.layer_anisotropy, {}, tangent_frames, true, base_normals, base_anisotropy, skin16,
            {request.painted_strokes[0U], request.painted_strokes[1U]}};
        if (artistic) return biological::bake_artistic_fur_coat_texture(bake_request);
        auto source = biological_authoring_source(*request.source, target.expected_project_revision);
        if (!source) return core::Result<biological::FurCoatTexture>::failure(source.error());
        return biological::bake_fur_coat_texture(source.value(), bake_request);
    }();
    if (!coat) return Result::failure(coat.error());
    if (request.expected_strand_input_digest &&
        *request.expected_strand_input_digest != coat.value().strand_input_digest) {
        return Result::failure({core::ErrorCode::stale_data, "fur bake did not reproduce the selected guide file"});
    }
    const auto has_visible_strand = [](const std::vector<std::uint16_t>& rgba) {
        for (std::size_t i = 3U; i < rgba.size(); i += 4U) {
            if (rgba[i] > 0U) return true;
        }
        return false;
    };
    if (!has_visible_strand(coat.value().underfur_rgba16) && !has_visible_strand(coat.value().guard_hair_rgba16))
        return Result::failure({core::ErrorCode::validation_failed, "the fur guides produce no visible texels in this material region"});
    if (definition.alpha_mode == render::AlphaMode::opaque) {
        const auto& pixels = coat.value().coat_rgba16;
        for (std::size_t i = 3U; i < pixels.size(); i += 4U) {
            if (pixels[i] != 65535U) {
                return Result::failure({core::ErrorCode::invalid_argument,
                    "an opaque fur material requires an opaque coat composite; supply matching opaque skin"});
            }
        }
    }
    const auto& texture_digest = coat.value().texture_digest;
    std::string review_key = "cartographer.fur_coat_review.v1\n";
    for (const auto field : {target.expected_project_generation, target.expected_project_revision.value(),
            target.source.value, target.source_mesh, target.mesh_revision.value(), request.material,
            request.material_revision.value(), std::uint64_t{request.region}, std::uint64_t{request.uv_set}}) {
        review_key.append(std::to_string(field));
        review_key.push_back('\n');
    }
    review_key.append(texture_digest.hex());
    review_key.append("\nfur-root-uv-islands-v1");
    if (request.derive_skin_from_material) {
        review_key.append("\nmaterial-skin\n");
        if (skin_source) review_key.append(skin_source->hex());
    }
    if (normal_source) review_key.append("\nnormal-source\n").append(normal_source->hex());
    if (has_relief) review_key.append("\nfur-relief-uv-islands-v1");
    std::vector<std::uint16_t> packed_roughness, base_metallic_roughness;
    std::optional<assets::Sha256Digest> metallic_roughness_source;
    if (request.layer_roughness) {
        std::shared_ptr<const production::AuthoringTextureLibrary> textures;
        if (definition.metallic_roughness) {
            const auto source = catalog.textures().find(definition.metallic_roughness.asset);
            if (source == catalog.textures().end())
                return Result::failure({core::ErrorCode::not_found, "the saved metallic-roughness texture is missing"});
            const std::array used{source->first};
            auto loaded = load_authoring_textures(used);
            if (!loaded) return Result::failure(loaded.error());
            textures = std::move(loaded).value();
            metallic_roughness_source = source->second.content_digest;
        }
        auto sampled = production::rasterize_authoring_fur_data16(catalog, definition,
            request.width, request.height, assets::TextureSemantic::metallic_roughness, textures.get());
        if (!sampled) return Result::failure(sampled.error());
        base_metallic_roughness = std::move(sampled).value();
        packed_roughness = mix_fur_roughness(base_metallic_roughness, coat.value(), skin, skin16, *request.layer_roughness);
    }
    std::vector<std::uint16_t> occlusion, base_occlusion;
    std::optional<assets::Sha256Digest> occlusion_source;
    if (request.layer_occlusion) {
        if (definition.occlusion) {
            const auto source = catalog.textures().find(definition.occlusion.asset);
            if (source == catalog.textures().end())
                return Result::failure({core::ErrorCode::not_found, "the saved occlusion texture is missing"});
            const std::array used{source->first};
            const auto textures = load_authoring_textures(used);
            if (!textures) return Result::failure(textures.error());
            auto sampled = production::rasterize_authoring_fur_data16(catalog, definition,
                request.width, request.height, assets::TextureSemantic::occlusion, textures.value().get());
            if (!sampled) return Result::failure(sampled.error());
            base_occlusion = std::move(sampled).value();
            occlusion_source = source->second.content_digest;
        }
        auto baked = biological::bake_fur_coverage_occlusion16(
            coat.value(), region_coverage.value().islands, base_occlusion, *request.layer_occlusion);
        if (!baked) return Result::failure(baked.error());
        occlusion = std::move(baked).value();
    }
    std::vector<std::uint8_t> padded_coat;
    std::vector<std::uint16_t> padded_coat16, padded_normal16, padded_anisotropy16;
    if (request.gutter_texels != 0U) {
        auto gutter = production::bake_face_gutter_sources(request.width, request.height,
            region_coverage.value().selected, request.gutter_texels, region_coverage.value().neighbors);
        if (!gutter) return Result::failure(gutter.error());
        const auto copy_to_gutter = [&](auto pixels) {
            for (std::size_t i = 0U; i < gutter.value().size(); ++i) {
                const auto source = gutter.value()[i];
                if (source != production::kNoBakeGutterSource && source != i)
                    std::copy_n(pixels.data() + source * 4U, 4U, pixels.data() + i * 4U);
            }
            return pixels;
        };
        padded_coat = copy_to_gutter(coat.value().coat_rgba);
        padded_coat16 = copy_to_gutter(coat.value().coat_rgba16);
        if (!coat.value().relief_normal_rgba16.empty()) padded_normal16 = copy_to_gutter(coat.value().relief_normal_rgba16);
        if (bake_anisotropy) padded_anisotropy16 = copy_to_gutter(coat.value().anisotropy_rgba16);
        if (!packed_roughness.empty()) packed_roughness = copy_to_gutter(std::move(packed_roughness));
        if (!occlusion.empty()) occlusion = copy_to_gutter(std::move(occlusion));
        review_key.append("\nfur-clamped-gutter-v2\n").append(std::to_string(request.gutter_texels));
        review_key.append("\n").append(assets::sha256(padded_coat).hex());
    }
    if (request.layer_roughness) {
        review_key.append("\nfur-layer-roughness-v1\n");
        review_key.append(std::to_string(std::bit_cast<std::uint64_t>(request.layer_roughness->underfur))).push_back('\n');
        review_key.append(std::to_string(std::bit_cast<std::uint64_t>(request.layer_roughness->guard_hair))).push_back('\n');
        if (metallic_roughness_source) review_key.append("\n").append(metallic_roughness_source->hex());
    }
    if (request.layer_occlusion) {
        review_key.append("\nfur-layer-occlusion-v1\n");
        review_key.append(std::to_string(std::bit_cast<std::uint64_t>(request.layer_occlusion->underfur))).push_back('\n');
        review_key.append(std::to_string(std::bit_cast<std::uint64_t>(request.layer_occlusion->guard_hair))).push_back('\n');
        if (occlusion_source) review_key.append("\n").append(occlusion_source->hex());
    }
    if (bake_anisotropy) {
        review_key.append("\nfur-layer-anisotropy-v1\n");
        if (anisotropy_source) review_key.append("\n").append(anisotropy_source->hex());
    }
    FurCoatMaterialReview review;
    struct Map {
        std::string_view role;
        std::span<const std::uint16_t> samples;
        std::vector<std::uint8_t>& png;
    };
    const std::array maps{
        Map{"composite", padded_coat16.empty() ? coat.value().coat_rgba16 : padded_coat16, review.material_coat_png16},
        Map{"relief", padded_normal16.empty() ? coat.value().relief_normal_rgba16 : padded_normal16, review.material_normal_png16},
        Map{"metallic-roughness", packed_roughness, review.material_metallic_roughness_png16},
        Map{"occlusion", occlusion, review.material_occlusion_png16},
        Map{"anisotropy", padded_anisotropy16.empty() ? coat.value().anisotropy_rgba16 : padded_anisotropy16,
            review.material_anisotropy_png16},
        Map{"base-normal", base_normals, review.sampled_base_normal_png16},
        Map{"base-metallic-roughness", base_metallic_roughness, review.sampled_base_metallic_roughness_png16},
        Map{"base-occlusion", base_occlusion, review.sampled_base_occlusion_png16},
        Map{"base-anisotropy", base_anisotropy, review.sampled_base_anisotropy_png16},
        Map{"skin", skin16, review.skin_png16},
    };
    for (const auto& map : maps) {
        if (map.samples.empty()) continue;
        auto png = io::encode_rgba16_png(request.width, request.height, map.samples);
        if (!png) return Result::failure(png.error());
        map.png = std::move(png).value();
        review_key.append("\nfur-png16-v1 ").append(map.role).append(" ").append(assets::sha256(map.png).hex());
    }
    review.texture = std::move(coat).value();
    review.review_digest = graph_bytes_digest(review_key);
    review.region_coverage = std::move(region_coverage.value().selected);
    review.skin_source_texture = skin_source;
    review.region_faces = std::move(covered_faces);
    review.normal_source_texture = normal_source;
    review.padded_coat_rgba = std::move(padded_coat);
    review.padded_normal_rgba = fur_data_thumbnail(padded_normal16);
    review.material_metallic_roughness_rgba = fur_data_thumbnail(packed_roughness);
    review.metallic_roughness_source_texture = metallic_roughness_source;
    review.material_occlusion_rgba = fur_data_thumbnail(occlusion);
    review.occlusion_source_texture = occlusion_source;
    review.padded_anisotropy_rgba = fur_data_thumbnail(padded_anisotropy16);
    review.anisotropy_source_texture = anisotropy_source;
    return Result::success(std::move(review));
}

namespace {
bool valid_fur_preview_angles(FurCoatPreviewOptions options) {
    return std::isfinite(options.azimuth_radians) && std::abs(options.azimuth_radians) <= 3.142 &&
        std::isfinite(options.elevation_radians) && std::abs(options.elevation_radians) <= 1.31;
}

core::Result<FurCoatPreviewComparison> require_visible_fur_comparison(core::Result<FurCoatPreviewComparison> views) {
    if (views && views.value().original.visible_region_pixels == 0U && views.value().coat.visible_region_pixels == 0U)
        return core::Result<FurCoatPreviewComparison>::failure(
            {core::ErrorCode::invalid_state, "the selected fur region is hidden in both views at this angle"});
    return views;
}
} // namespace

core::Result<FurCoatMeshReview> ApplicationSession::begin_fur_coat_mesh_review(FurCoatMaterialRequest request) const try {
    using Result = core::Result<FurCoatMeshReview>;
    auto coat = review_fur_coat_material(request);
    if (!coat) return Result::failure(coat.error());
    FurCoatMeshReview review;
    review.session_ = fur_coat_review_identity_;
    review.project_path_ = project_path_;
    review.request_ = std::move(request);
    review.coat_ = std::move(coat).value();
    return Result::success(std::move(review));
} catch (const std::bad_alloc&) {
    return core::Result<FurCoatMeshReview>::failure({core::ErrorCode::invalid_state,
        "fur coat review could not allocate its bounded buffers"});
}

core::Result<production::AuthoringViewportImage> ApplicationSession::render_fur_coat_preview(
    const FurCoatMaterialRequest& request, const assets::Sha256Digest& review_digest,
    double azimuth_radians, bool show_coat) const {
    using Result = core::Result<production::AuthoringViewportImage>;
    auto views = render_fur_coat_views(request, review_digest, {azimuth_radians, 0.0, false}, !show_coat, show_coat);
    if (!views) return Result::failure(views.error());
    auto& view = show_coat ? views.value().coat : views.value().original;
    if (view.visible_region_pixels == 0U)
        return Result::failure({core::ErrorCode::invalid_state, "the selected fur region is not visible at this angle"});
    return Result::success(std::move(view.image));
}

core::Result<FurCoatPreviewComparison> ApplicationSession::render_fur_coat_comparison(
    const FurCoatMaterialRequest& request, const assets::Sha256Digest& review_digest, FurCoatPreviewOptions options) const {
    return require_visible_fur_comparison(render_fur_coat_views(request, review_digest, options, true, true));
}

core::Result<FurCoatPreviewComparison> ApplicationSession::render_fur_coat_comparison(
    FurCoatMeshReview& review, FurCoatPreviewOptions options) const {
    using Result = core::Result<FurCoatPreviewComparison>;
    if (!valid_fur_preview_angles(options))
        return Result::failure({core::ErrorCode::invalid_argument, "fur preview requires bounded view angles"});
    if (review.session_.lock() != fur_coat_review_identity_)
        return Result::failure({core::ErrorCode::stale_data, "fur coat review belongs to another session"});
    const auto& target = review.request_.target;
    if (review.project_path_ != project_path_ || target.expected_project_generation != project_generation_ ||
        target.expected_project_revision != document_.revision()) {
        review.views_.reset();
        return Result::failure({core::ErrorCode::stale_data, "fur coat review belongs to another project snapshot"});
    }
    return require_visible_fur_comparison(
        render_fur_coat_views(review.request_, review.coat_, options, true, true, review.views_));
}

core::Result<FurCoatPreviewComparison> ApplicationSession::render_fur_coat_views(
    const FurCoatMaterialRequest& request, const assets::Sha256Digest& review_digest,
    FurCoatPreviewOptions options, bool show_original, bool show_coat) const {
    using Result = core::Result<FurCoatPreviewComparison>;
    if (!valid_fur_preview_angles(options) || review_digest.is_zero())
        return Result::failure({core::ErrorCode::invalid_argument, "fur preview requires a reviewed coat and bounded view angles"});
    try {
        const auto current = review_fur_coat_material(request);
        if (!current) return Result::failure(current.error());
        const auto& coat = current.value();
        if (coat.review_digest != review_digest)
            return Result::failure({core::ErrorCode::stale_data, "fur coat or target differs from the reviewed material"});
        std::optional<FurCoatMeshReview::ViewSources> sources;
        return render_fur_coat_views(request, coat, options, show_original, show_coat, sources);
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

core::Result<FurCoatPreviewComparison> ApplicationSession::render_fur_coat_views(
    const FurCoatMaterialRequest& request, const FurCoatMaterialReview& coat,
    FurCoatPreviewOptions options, bool show_original, bool show_coat,
    std::optional<FurCoatMeshReview::ViewSources>& sources) const {
    using Result = core::Result<FurCoatPreviewComparison>;
    try {
        const auto transform = need(document_.scene().world_transform(request.target.source));
        const auto& mesh = document_.meshes().at(request.target.source_mesh);
        const auto world_point = [&](core::Vec3d position) {
            return transform.translation + transform.rotation.rotate(core::componentwise_multiply(transform.scale, position));
        };
        core::Bounds3d bounds;
        for (const auto& vertex : mesh.vertices_sorted()) bounds.include(world_point(vertex.position));
        if (!bounds.valid())
            return Result::failure({core::ErrorCode::validation_failed, "fur preview mesh has no finite world bounds"});
        const auto center = (bounds.minimum + bounds.maximum) * 0.5;
        const auto diagonal = bounds.maximum - bounds.minimum;
        const double radius = std::sqrt(diagonal.length_squared()) * 0.5;
        if (!std::isfinite(radius) || radius <= 0.0)
            return Result::failure({core::ErrorCode::validation_failed, "fur preview mesh has degenerate world bounds"});

        auto focus = center;
        auto frame_radius = radius;
        if (options.frame_region) {
            core::Bounds3d region_bounds;
            for (const auto face_id : coat.region_faces) {
                const auto* face = mesh.find_face(face_id);
                if (!face) return Result::failure({core::ErrorCode::stale_data, "fur preview face is missing"});
                for (const auto vertex_id : face->vertices) {
                    const auto* vertex = mesh.find_vertex(vertex_id);
                    if (!vertex) return Result::failure({core::ErrorCode::validation_failed, "fur preview face has a missing vertex"});
                    region_bounds.include(world_point(vertex->position));
                }
            }
            if (!region_bounds.valid())
                return Result::failure({core::ErrorCode::validation_failed, "fur preview region has no finite bounds"});
            focus = (region_bounds.minimum + region_bounds.maximum) * 0.5;
            frame_radius = (region_bounds.maximum - region_bounds.minimum).length() * 0.5;
            if (!focus.finite() || !std::isfinite(frame_radius) || frame_radius <= 0.0)
                return Result::failure({core::ErrorCode::validation_failed, "fur preview region has degenerate bounds"});
        }

        production::AuthoringViewportRequest render_request;
        render_request.width = render_request.height = 256U;
        const double half_yaw = options.azimuth_radians * 0.5;
        const double half_pitch = options.elevation_radians * -0.5;
        render_request.view.rotation =
            core::Quaternion{0, 0, std::sin(half_yaw), std::cos(half_yaw)} * render_request.view.rotation *
            core::Quaternion{std::sin(half_pitch), 0, 0, std::cos(half_pitch)};
        const auto focus_offset = (focus - center).length();
        render_request.view.position = focus + render_request.view.rotation.rotate({0.0, 0.0, 3.0 * radius + focus_offset});
        render_request.view.orthographic_height = 2.3 * frame_radius;
        render_request.view.near_plane = radius * 0.5;
        render_request.view.far_plane = radius * 5.0 + 2.0 * focus_offset;
        render_request.shadows.resolution = 256U;
        if (!sources) {
            auto original = prepare_authoring_viewport_request(render_request, request.target.expected_project_revision);
            if (!original) return Result::failure(original.error());
            sources.emplace(FurCoatMeshReview::ViewSources{std::move(original).value().textures, std::nullopt});
        }
        render_request.textures = sources->original_textures;
        auto render_view = [&](const project::ProjectDocument& document) -> core::Result<FurCoatPreviewView> {
            auto image = production::render_authoring_viewport(document, render_request);
            if (!image) return core::Result<FurCoatPreviewView>::failure(image.error());
            const auto& pixels = image.value();
            std::size_t visible = 0U;
            for (std::size_t i = 0U; i < pixels.objects.size(); ++i) {
                if (pixels.objects[i] == request.target.source &&
                    std::binary_search(coat.region_faces.begin(), coat.region_faces.end(), pixels.faces[i]))
                    ++visible;
            }
            return core::Result<FurCoatPreviewView>::success({std::move(image).value(), visible});
        };
        FurCoatPreviewComparison comparison;
        if (show_original) {
            auto original = render_view(document_);
            if (!original) return Result::failure(original.error());
            comparison.original = std::move(original).value();
        }
        if (!show_coat) return Result::success(std::move(comparison));

        if (!sources->coated_view) {
            auto prepared = prepare_fur_coat_preview_material(request, coat, sources->original_textures.get());
            if (!prepared) return Result::failure(prepared.error());
            sources->coated_view.emplace(std::move(prepared).value());
        }
        render_request.textures = sources->coated_view->textures;
        auto proposed = render_view(sources->coated_view->document);
        if (!proposed) return Result::failure(proposed.error());
        comparison.coat = std::move(proposed).value();
        return Result::success(std::move(comparison));
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

core::Result<FurCoatMeshReview::CoatedView> ApplicationSession::prepare_fur_coat_preview_material(
    const FurCoatMaterialRequest& request, const FurCoatMaterialReview& coat,
    const production::AuthoringTextureLibrary* original_textures) const {
    using Result = core::Result<FurCoatMeshReview::CoatedView>;
    try {
        auto catalog = document_.material_catalog();
        if (catalog.textures().size() >= project::MaterialCatalog::kMaxRecordsPerKind ||
            (!catalog.textures().empty() && catalog.textures().rbegin()->first == std::numeric_limits<assets::TextureAssetId>::max()) ||
            catalog.materials().size() >= project::MaterialCatalog::kMaxRecordsPerKind ||
            catalog.materials().rbegin()->first == std::numeric_limits<render::MaterialId>::max()) {
            return Result::failure({core::ErrorCode::invalid_state, "fur preview material or texture identity budget is exhausted"});
        }
        const auto& coat_texture = coat.texture;
        const production::AuthoringTextureLibrary empty_library;
        std::vector<production::AuthoringTextureAdmission> additions;
        const auto admit_preview_texture = [&](std::span<const std::uint8_t> encoded, std::string name) {
            if (catalog.textures().size() >= project::MaterialCatalog::kMaxRecordsPerKind ||
                (!catalog.textures().empty() &&
                    catalog.textures().rbegin()->first == std::numeric_limits<assets::TextureAssetId>::max()))
                throw std::runtime_error("fur preview texture identity budget is exhausted");
            project::TextureSourceRecord record;
            record.id = catalog.textures().empty() ? 1U : catalog.textures().rbegin()->first + 1U;
            record.content_digest = assets::sha256(encoded);
            record.name = std::move(name);
            record.relative_locator = ".carto-review/" + record.content_digest.hex() + ".png";
            record.provenance = "Transient fur review";
            record.format = assets::TextureSourceFormat::png;
            record.width = coat_texture.width;
            record.height = coat_texture.height;
            record.revision = core::Revision{1U};
            const auto id = record.id;
            need(catalog.insert_texture(std::move(record)));
            additions.push_back({&catalog.textures().at(id), encoded});
            return id;
        };
        auto material = catalog.materials().at(request.material);
        material.id = catalog.materials().rbegin()->first + 1U;
        material.name = "Fur review material";
        material.revision = core::Revision{1U};
        const auto sampler = fur_gutter_sampler(catalog, request.gutter_texels);
        use_fur_composite(material.definition, admit_preview_texture(coat.material_coat_png16,
            "Fur review composite"), request.uv_set);
        material.definition.base_color.sampler = sampler;
        if (!coat.material_normal_png16.empty()) {
            use_fur_relief(material.definition, admit_preview_texture(coat.material_normal_png16, "Fur review relief"), request.uv_set);
            material.definition.normal.sampler = sampler;
        }
        if (!coat.material_metallic_roughness_png16.empty())
            use_fur_roughness(material.definition, admit_preview_texture(coat.material_metallic_roughness_png16,
                "Fur review roughness"), request.uv_set, sampler);
        if (!coat.material_occlusion_png16.empty())
            use_fur_occlusion(material.definition, admit_preview_texture(coat.material_occlusion_png16,
                "Fur review occlusion"), request.uv_set, sampler);
        if (!coat.material_anisotropy_png16.empty())
            use_fur_anisotropy(material.definition, admit_preview_texture(coat.material_anisotropy_png16,
                "Fur review highlight direction"), request.uv_set, sampler);
        const auto material_id = material.id;
        need(catalog.insert_material(std::move(material)));
        need(catalog.replace_assignment({{request.target.source_mesh, request.region}, material_id, std::nullopt}));
        const auto& library = original_textures ? *original_textures : empty_library;
        auto textures = need(library.snapshot(additions));
        auto candidate = document_;
        need(candidate.set_material_catalog(std::move(catalog)));
        return Result::success({std::move(candidate), std::move(textures)});
    } catch (const std::exception& error) {
        return Result::failure({core::ErrorCode::validation_failed, error.what()});
    }
}

core::Result<DispatchReceipt> ApplicationSession::apply_fur_coat_material(const ApplyFurCoatMaterialAction& action) {
    if (active_source_ != OperationSource::human)
        return failure({core::ErrorCode::unsupported, "fur coat adoption requires human admission"});
    if (!project_path_ || !has_text(action.justification) || action.review_digest.is_zero())
        return failure({core::ErrorCode::invalid_argument, "save the project, review the fur coat, and supply a justification"});
    try {
        const auto& request = action.request;
        const auto coat = review_fur_coat_material(request);
        if (!coat) return failure(coat.error());
        if (coat.value().review_digest != action.review_digest)
            return failure({core::ErrorCode::stale_data, "fur coat output or target differs from the reviewed material"});
        const auto& texture = coat.value().texture;
        const auto underfur_png = need(io::encode_rgba16_png(texture.width, texture.height, texture.underfur_rgba16));
        const auto guard_hair_png = need(io::encode_rgba16_png(texture.width, texture.height, texture.guard_hair_rgba16));

        auto catalog = document_.material_catalog();
        if (catalog.materials().size() >= project::MaterialCatalog::kMaxRecordsPerKind ||
            catalog.materials().rbegin()->first == std::numeric_limits<render::MaterialId>::max()) {
            return failure({core::ErrorCode::invalid_state, "fur coat material identity budget is exhausted"});
        }
        auto material = catalog.materials().at(request.material);
        material.id = catalog.materials().rbegin()->first + 1U;
        material.name = "Baked fur coat";
        material.revision = core::Revision{1U};
        const auto sampler = fur_gutter_sampler(catalog, request.gutter_texels);

        const auto root = std::filesystem::absolute(*project_path_).parent_path();
        assets::BlobStore store(root / ".carto-assets" / "source-blobs");
        const auto inputs = need(store.put(texture.strand_source_bytes, "application/x-carto-fur-strands"));
        const auto coverage = need(store.put(coat.value().region_coverage, "application/octet-stream"));
        const auto reason = need(store.put(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(action.justification.data()), action.justification.size()), "text/plain"));
        const std::string common_lineage = "cartographer.fur_coat.v1;inputs=" + inputs.digest.hex() +
            ";coverage=" + coverage.digest.hex() + ";reason=" + reason.digest.hex();
        std::string receipt_reference;
        {
            // Store the review and output pins together to keep the catalog
            // record within its existing provenance-size limit.
            std::string receipt = "cartographer.fur_coat_receipt.v1\n" +
                texture.texture_digest.hex() + "\n" + action.review_digest.hex() + "\nfur-root-uv-islands-v1\n";
            receipt += "fur-coat-png16-v1 " + assets::sha256(coat.value().material_coat_png16).hex() + "\n";
            receipt += "fur-data-png16-v1\n";
            if (request.layer_relief) {
                receipt += "fur-layer-relief-v1 " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_relief->underfur)) + " " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_relief->guard_hair)) + "\n";
            } else if (!texture.relief_normal_rgba.empty()) {
                receipt += "relief_strength_bits " + std::to_string(std::bit_cast<std::uint64_t>(request.relief_strength)) + "\n";
            }
            if (request.gutter_texels != 0U) {
                receipt += "fur-clamped-gutter-v2 " + std::to_string(request.gutter_texels) + "\n";
                receipt += assets::sha256(coat.value().material_coat_png16).hex() + "\n";
                receipt += assets::sha256(coat.value().material_normal_png16).hex() + "\n";
            }
            if (!texture.relief_normal_rgba.empty()) receipt += "fur-relief-uv-islands-v1\n";
            if (request.layer_roughness) {
                receipt += "fur-layer-roughness-v1 " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_roughness->underfur)) + " " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_roughness->guard_hair)) + "\n";
                receipt += assets::sha256(coat.value().material_metallic_roughness_png16).hex() + "\n";
            }
            if (request.layer_occlusion) {
                receipt += "fur-layer-occlusion-v1 " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_occlusion->underfur)) + " " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_occlusion->guard_hair)) + "\n";
                receipt += assets::sha256(coat.value().material_occlusion_png16).hex() + "\n";
                if (coat.value().occlusion_source_texture) {
                    const auto base = need(store.put(coat.value().sampled_base_occlusion_png16, "image/png"));
                    receipt += "occlusion_source " + coat.value().occlusion_source_texture->hex() + "\n";
                    receipt += "occlusion_base " + base.digest.hex() + "\n";
                }
            }
            if (!coat.value().material_anisotropy_png16.empty()) {
                receipt += "fur-layer-anisotropy-v1 " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_anisotropy->underfur)) + " " +
                    std::to_string(std::bit_cast<std::uint64_t>(request.layer_anisotropy->guard_hair)) + "\n";
                receipt += assets::sha256(coat.value().material_anisotropy_png16).hex() + "\n";
                if (coat.value().anisotropy_source_texture)
                    receipt += "anisotropy_source " + coat.value().anisotropy_source_texture->hex() + "\n";
                if (!coat.value().sampled_base_anisotropy_png16.empty()) {
                    const auto base = need(store.put(coat.value().sampled_base_anisotropy_png16, "image/png"));
                    receipt += "anisotropy_base " + base.digest.hex() + "\n";
                }
            }
            const auto bytes = std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(receipt.data()), receipt.size());
            receipt_reference = ";receipt=" + need(store.put(bytes, "text/plain")).digest.hex();
        }
        std::string provenance = common_lineage + receipt_reference;
        if (coat.value().skin_source_texture) provenance += ";skin_source=" + coat.value().skin_source_texture->hex();
        if (!coat.value().skin_png16.empty()) {
            provenance += ";skin16=" + need(store.put(coat.value().skin_png16, "image/png")).digest.hex();
        } else if (!request.skin_rgba.empty()) {
            provenance += ";skin=" + need(store.put(request.skin_rgba, "application/octet-stream")).digest.hex();
        }
        const auto save = [&](const std::vector<std::uint8_t>& png, std::string name, std::string_view layer) {
            return register_map(catalog, store, root, png, std::move(name), provenance + ";layer=" + std::string(layer),
                texture.width, texture.height, assets::TextureSourceFormat::png);
        };
        static_cast<void>(save(underfur_png, "Baked underfur", "underfur"));
        static_cast<void>(save(guard_hair_png, "Baked guard hair", "guard_hair"));
        const auto base_color = save(coat.value().material_coat_png16, "Baked fur coat", "composite");
        use_fur_composite(material.definition, base_color, request.uv_set);
        material.definition.base_color.sampler = sampler;
        if (!texture.relief_normal_rgba.empty()) {
            std::string normal_lineage = common_lineage + receipt_reference + ";layer=relief_normal";
            if (coat.value().normal_source_texture) {
                const auto original = need(store.put(coat.value().sampled_base_normal_png16, "image/png"));
                normal_lineage += ";normal_source=" + coat.value().normal_source_texture->hex() +
                    ";normal_base=" + original.digest.hex();
            }
            const auto normal_id = register_map(catalog, store, root, coat.value().material_normal_png16,
                "Baked fur relief normal", std::move(normal_lineage), texture.width, texture.height,
                assets::TextureSourceFormat::png);
            use_fur_relief(material.definition, normal_id, request.uv_set);
            material.definition.normal.sampler = sampler;
        }
        if (request.layer_roughness) {
            const auto base = need(store.put(coat.value().sampled_base_metallic_roughness_png16, "image/png"));
            std::string lineage = common_lineage + receipt_reference + ";layer=roughness;mr_base=" + base.digest.hex();
            if (coat.value().metallic_roughness_source_texture)
                lineage += ";mr_source=" + coat.value().metallic_roughness_source_texture->hex();
            const auto map = register_map(catalog, store, root,
                coat.value().material_metallic_roughness_png16, "Baked fur metallic-roughness", std::move(lineage),
                texture.width, texture.height, assets::TextureSourceFormat::png);
            use_fur_roughness(material.definition, map, request.uv_set, sampler);
        }
        if (request.layer_occlusion) {
            const auto map = register_map(catalog, store, root,
                coat.value().material_occlusion_png16, "Baked fur ambient occlusion",
                common_lineage + receipt_reference + ";layer=occlusion", texture.width, texture.height,
                assets::TextureSourceFormat::png);
            use_fur_occlusion(material.definition, map, request.uv_set, sampler);
        }
        if (!coat.value().material_anisotropy_png16.empty()) {
            const auto map = register_map(catalog, store, root,
                coat.value().material_anisotropy_png16, "Baked fur highlight direction",
                common_lineage + receipt_reference + ";layer=anisotropy", texture.width, texture.height,
                assets::TextureSourceFormat::png);
            use_fur_anisotropy(material.definition, map, request.uv_set, sampler);
        }
        const auto material_id = material.id;
        need(catalog.insert_material(std::move(material)));
        need(catalog.replace_assignment({{request.target.source_mesh, request.region}, material_id, std::nullopt}));
        return commit_material_catalog(std::move(catalog), request.target.expected_project_revision,
            "Apply Baked Fur Coat " + texture.texture_digest.hex());
    } catch (const std::exception& error) {
        return failure({core::ErrorCode::validation_failed, error.what()});
    }
}

core::Result<DispatchReceipt> ApplicationSession::pack_material_maps(const PackMaterialMapsAction& action) {
    if (active_source_ != OperationSource::human)
        return failure({core::ErrorCode::unsupported, "map packing requires human admission"});
    if (action.expected_project_generation != project_generation_ ||
        action.expected_project_revision != document_.revision())
        return failure({core::ErrorCode::stale_data, "map packing project snapshot is stale"});
    if (!project_path_) return failure({core::ErrorCode::invalid_state, "save before packing maps"});
    try {
        auto catalog = document_.material_catalog();
        auto material = catalog.materials().at(action.material);
        if (material.revision != action.expected_material_revision || material.revision.exhausted())
            return failure({core::ErrorCode::stale_data, "map packing material snapshot is stale"});
        const auto root = std::filesystem::absolute(*project_path_).parent_path();
        assets::BlobStore store(root / ".carto-assets" / "source-blobs");
        const auto decode = [&](assets::TextureAssetId id) {
            const auto& record = catalog.textures().at(id);
            const auto bytes = need(store.read(record.content_digest));
            auto image = need(assets::decode_texture_rgba8(bytes, production::authoring_texture_limits()));
            if (image.admission.source.digest != record.content_digest || image.admission.format != record.format ||
                image.admission.width != record.width || image.admission.height != record.height)
                throw std::runtime_error("packing source metadata differs from stored bytes");
            return image;
        };
        auto roughness = decode(action.roughness), metallic = decode(action.metallic);
        if (roughness.admission.width != metallic.admission.width || roughness.admission.height != metallic.admission.height)
            throw std::runtime_error("roughness and metallic maps must have matching dimensions; no implicit resampling");
        std::vector<std::uint8_t> rgba(roughness.pixels.size());
        for (std::size_t i = 0; i < rgba.size(); i += 4U) {
            rgba[i] = 255; rgba[i+1] = roughness.pixels[i];
            rgba[i+2] = metallic.pixels[i]; rgba[i+3] = 255;
        }
        const auto width = roughness.admission.width, height = roughness.admission.height;
        const auto id = register_map(catalog, store, root, tga(width, height, rgba), "Packed roughness + metallic",
            "cartographer.pbr_pack.v1;roughness.R=" + roughness.admission.source.digest.hex() +
            ";metallic.R=" + metallic.admission.source.digest.hex(), width, height);
        // Keep the authored mapping when replacing a source, but reset channels
        // to the packed G/B convention and force linear data interpretation.
        material.definition.metallic_roughness.asset = id;
        material.definition.metallic_roughness.channels = {};
        material.definition.metallic_roughness.interpretation = render::TextureInterpretation::linear;
        material.revision = material.revision.next();
        need(catalog.replace_material(std::move(material)));
        return commit_material_catalog(std::move(catalog), action.expected_project_revision, "Pack Roughness and Metallic Maps");
    } catch (const std::exception& error) {
        return failure({core::ErrorCode::validation_failed, error.what()});
    }
}

core::Result<TexturingReview> ApplicationSession::review_texturing(const TexturingCommand& command) const {
    ApplicationSession speculative;
    speculative.document_ = document_;
    speculative.project_generation_ = project_generation_;
    speculative.project_path_ = project_path_;
    const auto result = std::visit([&](const auto& action) {
        return HumanApplicationAccess::dispatch(speculative, action);
    }, command);
    if (!result) return core::Result<TexturingReview>::failure(result.error());
    TexturingReview review;
    review.command_ = command; review.generation_ = project_generation_;
    review.owner_ = this;
    review.before_ = document_.serialize(); review.after_ = speculative.document_.serialize();
    return core::Result<TexturingReview>::success(std::move(review));
}

core::Result<DispatchReceipt> HumanApplicationAccess::accept_texturing(
    ApplicationSession& session, TexturingReview& review, std::string justification) {
    return session.accept_texturing(HumanActionAdmission{}, review, std::move(justification));
}
core::Result<DispatchReceipt> ApplicationSession::accept_texturing(
    HumanActionAdmission admission, TexturingReview& review, std::string justification) {
    if (!review.active_ || review.owner_ != this || review.generation_ != project_generation_ || review.before_ != document_.serialize())
        return failure({core::ErrorCode::stale_data, "texturing review is consumed, stale, or belongs to another project"});
    if (!has_text(justification))
        return failure({core::ErrorCode::invalid_argument, "texturing acceptance requires a justification"});
    // Revalidate with the same native command before the single journaled commit.
    const auto verified = review_texturing(review.command_);
    if (!verified) return failure(verified.error());
    if (verified.value().after_ != review.after_)
        return failure({core::ErrorCode::stale_data, "texturing review no longer reproduces its proposed result"});
    auto result = std::visit([&](const auto& action) {
        return dispatch(admission, action, OperationSource::human, justification);
    }, review.command_);
    if (result) review.active_ = false;
    return result;
}
} // namespace carto::application
