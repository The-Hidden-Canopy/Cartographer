#include <carto/editor/preview_transaction.hpp>
#include <carto/editor/command_bus.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>

namespace carto::editor {

namespace {

core::Diagnostic invalid(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_argument, std::move(message));
}

core::Diagnostic invalid_state(std::string message) {
    return core::Diagnostic(core::ErrorCode::invalid_state, std::move(message));
}

core::Diagnostic stale(std::string message) {
    return core::Diagnostic(core::ErrorCode::stale_data, std::move(message));
}

bool valid_kind(PreviewKind kind) noexcept {
    return kind == PreviewKind::object_transform ||
        kind == PreviewKind::object_translation_delta ||
        kind == PreviewKind::extrude_face ||
        kind == PreviewKind::inset_face || kind == PreviewKind::set_vertex_position ||
        kind == PreviewKind::poke_face ||
        kind == PreviewKind::set_material_region_assignment ||
        kind == PreviewKind::generate_unique_lightmap_uv || kind == PreviewKind::slide_vertex ||
        kind == PreviewKind::split_edge || kind == PreviewKind::bevel_edge ||
        kind == PreviewKind::loop_cut || kind == PreviewKind::knife_cut ||
        kind == PreviewKind::bevel_vertex || kind == PreviewKind::dissolve_edge ||
        kind == PreviewKind::tri_to_quad || kind == PreviewKind::remove_face ||
        kind == PreviewKind::set_edge_sharp || kind == PreviewKind::merge_vertices ||
        kind == PreviewKind::merge_by_distance || kind == PreviewKind::set_face_normal;
}

} // namespace

core::Result<void> PreviewParameters::validate(PreviewKind kind, bool use_selected_components) const {
    if (!valid_kind(kind)) {
        return core::Result<void>::failure(invalid("preview kind is invalid"));
    }
    if (inset_edge_policy.has_value() &&
        (kind != PreviewKind::inset_face ||
         (*inset_edge_policy != geometry::InsetEdgeTransferPolicy::refuse &&
          *inset_edge_policy != geometry::InsetEdgeTransferPolicy::uniform_boundary &&
          *inset_edge_policy != geometry::InsetEdgeTransferPolicy::boundary_ring_spokes_default))) {
        return core::Result<void>::failure(invalid("inset edge policy is invalid for this preview"));
    }
    if (extrusion_attribute_policy.has_value() &&
        (kind != PreviewKind::extrude_face ||
         (*extrusion_attribute_policy != geometry::ExtrusionAttributePolicy::refuse &&
          *extrusion_attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_default &&
          *extrusion_attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_default_mark_seams &&
          *extrusion_attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams))) {
        return core::Result<void>::failure(invalid("extrusion attribute policy is invalid for this preview"));
    }
    if (extrusion_uv_scale.has_value() &&
        (kind != PreviewKind::extrude_face || !extrusion_attribute_policy.has_value() ||
         *extrusion_attribute_policy != geometry::ExtrusionAttributePolicy::cap_source_sides_project_uv_mark_seams ||
         !std::isfinite(*extrusion_uv_scale) || *extrusion_uv_scale < geometry::kMinExtrusionUvScale ||
         *extrusion_uv_scale > geometry::kMaxExtrusionUvScale)) {
        return core::Result<void>::failure(invalid("extrusion UV scale is invalid for this preview"));
    }
    if ((kind != PreviewKind::slide_vertex && kind != PreviewKind::split_edge &&
         kind != PreviewKind::loop_cut && factor.has_value()) ||
        (kind != PreviewKind::slide_vertex && kind != PreviewKind::split_edge && support_edge.has_value())) {
        return core::Result<void>::failure(invalid("preview kind cannot use the supplied edge parameters"));
    }
    const bool bevel = kind == PreviewKind::bevel_edge || kind == PreviewKind::bevel_vertex;
    if (fit_vertex_bevel_cap && (kind != PreviewKind::bevel_vertex || bevel_profile.value_or(0.5) != 0.5)) {
        return core::Result<void>::failure(invalid("a fitted cap is available for flat vertex bevel previews"));
    }
    if (close_edge_bevel_ends && kind != PreviewKind::bevel_edge) {
        return core::Result<void>::failure(invalid("closed ends are available for edge bevel previews"));
    }
    if (bevel_material_region && (kind != PreviewKind::bevel_edge || !close_edge_bevel_ends)) {
        return core::Result<void>::failure(invalid("a bevel material region requires closed ends"));
    }
    if (isolate_bevel_strip_uv && (kind != PreviewKind::bevel_edge || !close_edge_bevel_ends)) {
        return core::Result<void>::failure(invalid("a separate bevel UV island requires closed ends"));
    }
    if (!bevel && (segments.has_value() || bevel_profile.has_value())) {
        return core::Result<void>::failure(invalid("non-bevel preview contains bevel parameters"));
    }
    if (kind != PreviewKind::knife_cut && (knife_chord.has_value() || !knife_path.empty() || knife_interior_transfer)) {
        return core::Result<void>::failure(invalid("non-knife preview contains knife parameters"));
    }
    if (knife_interior_transfer &&
        *knife_interior_transfer != geometry::KnifeInteriorTransferPolicy::typed_defaults &&
        *knife_interior_transfer != geometry::KnifeInteriorTransferPolicy::triangle_barycentric &&
        *knife_interior_transfer != geometry::KnifeInteriorTransferPolicy::polygon_piecewise) {
        return core::Result<void>::failure(invalid("knife interior transfer policy is invalid"));
    }
    if (kind != PreviewKind::tri_to_quad && second_triangle.has_value()) {
        return core::Result<void>::failure(invalid("only triangle conversion accepts a second face ID"));
    }
    if (kind != PreviewKind::remove_face &&
        (remove_orphaned_vertices.has_value() || preserve_face_deletion_attributes.has_value())) {
        return core::Result<void>::failure(invalid("only face removal accepts an orphan cleanup choice"));
    }
    if (kind != PreviewKind::set_edge_sharp && edge_sharp.has_value()) {
        return core::Result<void>::failure(invalid("only an edge sharp mark preview accepts a sharp state"));
    }
    if (kind != PreviewKind::set_face_normal && normal.has_value()) {
        return core::Result<void>::failure(invalid("only a face normal preview accepts a normal direction"));
    }
    const bool vertex_merge = kind == PreviewKind::merge_vertices || kind == PreviewKind::merge_by_distance;
    if ((!vertex_merge && second_vertex.has_value()) ||
        (kind != PreviewKind::merge_vertices && (merge_at_center || selected_merge_mode))) {
        return core::Result<void>::failure(invalid("vertex merge arguments require the matching preview kind"));
    }
    const bool has_material_parameters = material_region_id.has_value() ||
        material_id.has_value() || material_variant_id.has_value();
    const bool has_lightmap_uv_parameters = lightmap_uv_set_id.has_value() ||
        lightmap_resolution.has_value() || lightmap_padding_texels.has_value() ||
        lightmap_maximum_udim_tiles.has_value();
    if (kind != PreviewKind::set_material_region_assignment && has_material_parameters) {
        return core::Result<void>::failure(invalid(
            "non-material preview contains material assignment parameters"));
    }
    if (kind != PreviewKind::generate_unique_lightmap_uv && has_lightmap_uv_parameters) {
        return core::Result<void>::failure(invalid(
            "non-lightmap preview contains lightmap UV parameters"));
    }
    if (kind == PreviewKind::set_face_normal) {
        const double length_squared = normal ? normal->length_squared() : 0.0;
        if (!normal || !normal->finite() || !std::isfinite(length_squared) || length_squared <= 1e-24 ||
            transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "face normal preview requires only a finite, nonzero mesh-local direction"));
        }
        return core::Result<void>::success();
    }
    if (vertex_merge) {
        const bool valid_vertices = use_selected_components ? !second_vertex.has_value() : (second_vertex && *second_vertex);
        if (!valid_vertices || transform.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid("vertex merge requires selected vertices or an explicit second vertex"));
        }
        if (kind == PreviewKind::merge_vertices) {
            const bool valid_mode = use_selected_components ? !merge_at_center && selected_merge_mode &&
                (*selected_merge_mode == geometry::VertexMergeMode::target ||
                 *selected_merge_mode == geometry::VertexMergeMode::center ||
                 *selected_merge_mode == geometry::VertexMergeMode::last_selected)
                : merge_at_center.has_value() && !selected_merge_mode;
            if (!valid_mode || distance.has_value()) {
                return core::Result<void>::failure(invalid("vertex merge requires one valid merge mode"));
            }
        } else if (!distance.has_value() || !std::isfinite(*distance) || *distance <= 0.0) {
            return core::Result<void>::failure(invalid("merge-by-distance requires a finite positive mesh-local distance"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::knife_cut) {
        if (!knife_path.empty()) {
            if (knife_chord || transform || distance || position || knife_path.size() < 2U ||
                knife_path.size() > geometry::KnifeCutPatch::kMaxPathPoints ||
                !std::all_of(knife_path.begin(), knife_path.end(), [](const core::Vec3d& point) {
                    return point.finite();
                })) {
                return core::Result<void>::failure(invalid(
                    "knife stroke preview requires only a bounded finite mesh-local path"));
            }
            return core::Result<void>::success();
        }
        const auto interior_fraction = [](double fraction) {
            return std::isfinite(fraction) && fraction > 0.0 && fraction < 1.0;
        };
        if (!knife_chord || !knife_chord->first_edge || !knife_chord->second_edge ||
            knife_chord->first_edge == knife_chord->second_edge ||
            !interior_fraction(knife_chord->first_fraction) ||
            !interior_fraction(knife_chord->second_fraction) ||
            transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "knife preview requires two distinct boundary edges with interior fractions"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::tri_to_quad) {
        const bool valid_pair = use_selected_components ? !second_triangle.has_value()
            : (second_triangle && *second_triangle);
        if (!valid_pair ||
            transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "triangle conversion requires two selected faces or one selected face and an explicit second face ID"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::remove_face) {
        if (!remove_orphaned_vertices.has_value() ||
            transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "face removal requires only an explicit orphan cleanup choice"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::set_edge_sharp) {
        if (!edge_sharp.has_value() ||
            transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "edge sharp mark preview requires only an explicit sharp state"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::loop_cut || kind == PreviewKind::dissolve_edge) {
        if (transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(kind == PreviewKind::loop_cut
                ? "loop cut accepts only an optional cut fraction"
                : "edge dissolve has no adjustable parameters"));
        }
        if (factor.has_value() && (!std::isfinite(*factor) || *factor <= 0.0 || *factor >= 1.0)) {
            return core::Result<void>::failure(invalid("loop cut fraction must be strictly between zero and one"));
        }
        return core::Result<void>::success();
    }
    if (bevel) {
        if (!distance.has_value() || !std::isfinite(*distance) || *distance <= 0.0 ||
            !segments || *segments < 1U || *segments > 64U ||
            (!bevel_profile && *segments != 1U) ||
            (bevel_profile && (!std::isfinite(*bevel_profile) || *bevel_profile < 0.0 ||
                *bevel_profile > 1.0 || (kind == PreviewKind::bevel_vertex &&
                    *segments == 1U && *bevel_profile != 0.5))) ||
            support_edge.has_value() || factor.has_value() ||
            transform.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "bevel requires a finite positive width, one to 64 segments, and a valid profile"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::split_edge) {
        if (!factor.has_value() || !std::isfinite(*factor) || *factor <= 0.0 || *factor >= 1.0 ||
            support_edge.has_value() || transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "edge split requires only a finite factor strictly between zero and one"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::slide_vertex) {
        if (!factor.has_value() || !std::isfinite(*factor) || *factor <= 0.0 || *factor >= 1.0 ||
            (support_edge.has_value() && support_edge->value == 0U) ||
            (use_selected_components && support_edge.has_value()) ||
            transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "vertex slide requires only a finite factor strictly between zero and one and an optional non-zero support edge"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::object_transform) {
        if (!transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(
                invalid("object transform preview requires only a transform"));
        }
        if (!transform->finite()) {
            return core::Result<void>::failure(
                invalid("object transform preview requires a finite transform"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::object_translation_delta) {
        if (!position.has_value() || transform.has_value() || distance.has_value()) {
            return core::Result<void>::failure(invalid(
                "object translation preview requires only a displacement"));
        }
        if (!position->finite()) {
            return core::Result<void>::failure(invalid(
                "object translation preview requires a finite displacement"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::extrude_face || kind == PreviewKind::inset_face) {
        if (!distance.has_value() || transform.has_value() || position.has_value()) {
            return core::Result<void>::failure(invalid(
                "face operation preview requires only a distance"));
        }
        if (!std::isfinite(*distance) || *distance <= 0.0) {
            return core::Result<void>::failure(
                invalid("face operation preview distance must be finite and strictly positive"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::poke_face) {
        if (transform.has_value() || distance.has_value() || position.has_value()) {
            return core::Result<void>::failure(
                invalid("face poke preview does not accept parameters"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::set_material_region_assignment) {
        if (transform.has_value() || distance.has_value() || position.has_value() ||
            !material_region_id.has_value() || material_region_id.value() == 0U ||
            !material_id.has_value() || material_id.value() == 0U ||
            (material_variant_id.has_value() && material_variant_id.value() == 0U)) {
            return core::Result<void>::failure(invalid(
                "material assignment preview requires non-zero region and material IDs, "
                "an optional non-zero variant ID, and no unrelated parameters"));
        }
        return core::Result<void>::success();
    }
    if (kind == PreviewKind::generate_unique_lightmap_uv) {
        if (transform.has_value() || distance.has_value() || position.has_value() ||
            !lightmap_uv_set_id.has_value() || lightmap_uv_set_id.value() == 0U ||
            !lightmap_resolution.has_value() || lightmap_resolution.value() < 16U ||
            lightmap_resolution.value() > 8192U ||
            !lightmap_padding_texels.has_value() ||
            lightmap_padding_texels.value() == 0U ||
            lightmap_padding_texels.value() > lightmap_resolution.value() / 8U ||
            !lightmap_maximum_udim_tiles.has_value() ||
            lightmap_maximum_udim_tiles.value() == 0U ||
            lightmap_maximum_udim_tiles.value() > 100U) {
            return core::Result<void>::failure(invalid(
                "unique lightmap UV preview requires a non-zero set ID, bounded resolution, "
                "positive padding, and a bounded UDIM tile count"));
        }
        return core::Result<void>::success();
    }
    if (!position.has_value() || transform.has_value() || distance.has_value()) {
        return core::Result<void>::failure(
            invalid("vertex position preview requires only a position"));
    }
    if (!position->finite()) {
        return core::Result<void>::failure(
            invalid("vertex position preview requires a finite position"));
    }
    return core::Result<void>::success();
}

core::Result<AuthoringPreview> AuthoringPreview::begin(
    core::Revision base_revision,
    AuthoringContext context,
    PreviewKind kind) {
    if (auto result = context.validate(); !result) {
        return core::Result<AuthoringPreview>::failure(result.error().with_context(
            "authoring preview context"));
    }
    if (!valid_kind(kind)) {
        return core::Result<AuthoringPreview>::failure(invalid("preview kind is invalid"));
    }
    if ((kind == PreviewKind::object_transform ||
         kind == PreviewKind::object_translation_delta ||
         kind == PreviewKind::set_material_region_assignment ||
         kind == PreviewKind::generate_unique_lightmap_uv) &&
        (context.selection_mode != SelectionMode::object || context.objects.size() != 1U)) {
        return core::Result<AuthoringPreview>::failure(invalid(
            "object operation preview requires exactly one selected object"));
    }
    if (kind == PreviewKind::knife_cut &&
        (context.selection_mode != SelectionMode::face || context.faces.size() != 1U ||
         !context.component_object.has_value())) {
            return core::Result<AuthoringPreview>::failure(invalid(
            "face operation preview requires exactly one object-bound selected face"));
    }
    if (kind == PreviewKind::set_face_normal) {
        if (context.selection_mode != SelectionMode::face || context.component_groups.empty()) {
            return core::Result<AuthoringPreview>::failure(invalid("normal preview requires object-bound faces"));
        }
        std::size_t remaining = kMaxFaceNormalBatchFaces;
        for (const auto& group : context.component_groups) {
            if (group.faces.size() > remaining) {
                return core::Result<AuthoringPreview>::failure(invalid("normal preview exceeds its selected face limit"));
            }
            remaining -= group.faces.size();
        }
    }
    if (kind == PreviewKind::remove_face || kind == PreviewKind::poke_face ||
        kind == PreviewKind::inset_face || kind == PreviewKind::extrude_face) {
        std::size_t remaining = kMaxSelectedFacesPerDeletion;
        if (context.selection_mode != SelectionMode::face || context.component_groups.empty()) {
            return core::Result<AuthoringPreview>::failure(invalid(
                "face preview requires object-bound selected faces"));
        }
        for (const auto& group : context.component_groups) {
            if (group.faces.empty() || group.faces.size() > remaining) {
                return core::Result<AuthoringPreview>::failure(invalid(
                    "face preview exceeds the selected-face batch limit"));
            }
            remaining -= group.faces.size();
        }
    }
    if (kind == PreviewKind::tri_to_quad) {
        const auto& groups = context.component_groups;
        if (context.selection_mode != SelectionMode::face || groups.empty() || groups.size() > kMaxTrianglePreviewPairs ||
            std::any_of(groups.begin(), groups.end(), [&groups](const auto& group) {
                return group.faces.size() != 2U && !(groups.size() == 1U && group.faces.size() == 1U);
            })) {
            return core::Result<AuthoringPreview>::failure(invalid(
                "triangle preview needs one explicit partner or exactly two selected faces per owner"));
        }
    }
    if (kind == PreviewKind::set_vertex_position) {
        const auto& groups = context.component_groups;
        if (context.selection_mode != SelectionMode::vertex || groups.empty() ||
            groups.size() > kMaxVertexPositionPreviewOwners ||
            std::any_of(groups.begin(), groups.end(), [](const auto& group) { return group.vertices.size() != 1U; })) {
            return core::Result<AuthoringPreview>::failure(invalid(
                "vertex position preview requires exactly one vertex per selected mesh owner"));
        }
    }
    if (kind == PreviewKind::slide_vertex) {
        if (context.selection_mode != SelectionMode::vertex || context.component_groups.empty()) {
            return core::Result<AuthoringPreview>::failure(invalid("vertex slide preview requires object-bound vertices"));
        }
        std::size_t remaining = kMaxSelectedVerticesPerSlide;
        for (const auto& group : context.component_groups) {
            if (group.vertices.empty() || group.vertices.size() > remaining) {
                return core::Result<AuthoringPreview>::failure(invalid("vertex slide preview exceeds its selected vertex limit"));
            }
            remaining -= group.vertices.size();
        }
    }
    if (kind == PreviewKind::merge_vertices || kind == PreviewKind::merge_by_distance) {
        const auto& groups = context.component_groups;
        if (context.selection_mode != SelectionMode::vertex || groups.empty()) {
            return core::Result<AuthoringPreview>::failure(invalid(
                "merge preview requires object-bound vertices"));
        }
        const auto minimum = groups.size() > 1U ? 2U : 1U;
        const auto maximum = kind == PreviewKind::merge_vertices ? 2U : geometry::MergeByDistancePatch::kMaxCandidates;
        for (const auto& group : groups) {
            if (group.vertices.size() < minimum || group.vertices.size() > maximum) {
                return core::Result<AuthoringPreview>::failure(invalid(
                    "merge preview requires a valid vertex selection on every owner"));
            }
        }
    }

    if (kind == PreviewKind::split_edge || kind == PreviewKind::dissolve_edge || kind == PreviewKind::set_edge_sharp) {
        if (context.selection_mode != SelectionMode::edge || context.component_groups.empty()) {
            return core::Result<AuthoringPreview>::failure(invalid(
                "edge edit preview requires object-bound edges"));
        }
        std::size_t remaining = kMaxDissolvePreviewEdges;
        if (kind == PreviewKind::split_edge) remaining = kMaxSelectedEdgesPerSplit;
        if (kind == PreviewKind::set_edge_sharp) remaining = kMaxEdgeSharpBatchEdges;
        for (const auto& group : context.component_groups) {
            if (group.edges.size() > remaining) {
                return core::Result<AuthoringPreview>::failure(invalid(
                    "edge edit preview exceeds its selected-edge limit"));
            }
            remaining -= group.edges.size();
        }
    }
    if (kind == PreviewKind::bevel_edge || kind == PreviewKind::bevel_vertex) {
        const bool edge = kind == PreviewKind::bevel_edge;
        const auto mode = edge ? SelectionMode::edge : SelectionMode::vertex;
        std::size_t remaining = edge ? kMaxSelectedEdgesPerBevel : kMaxSelectedVerticesPerBevel;
        if (context.selection_mode != mode || context.component_groups.empty()) {
            return core::Result<AuthoringPreview>::failure(invalid(
                "bevel preview requires object-bound edges or vertices in the matching selection mode"));
        }
        for (const auto& group : context.component_groups) {
            const auto count = edge ? group.edges.size() : group.vertices.size();
            if (count == 0U || count > remaining) {
                return core::Result<AuthoringPreview>::failure(invalid(
                    "bevel preview exceeds its component limit or has an empty group"));
            }
            remaining -= count;
        }
    }
    if (kind == PreviewKind::loop_cut &&
        (context.selection_mode != SelectionMode::edge || context.component_groups.empty() ||
         context.component_groups.size() > kMaxLoopCutPreviewRingEdges ||
         std::any_of(context.component_groups.begin(), context.component_groups.end(),
             [](const auto& group) { return group.edges.size() != 1U; }))) {
        return core::Result<AuthoringPreview>::failure(invalid(
            "loop cut preview requires one seed edge per selected mesh owner"));
    }

    AuthoringPreview preview;
    preview.base_revision_ = base_revision;
    preview.context_ = std::move(context);
    preview.kind_ = kind;
    preview.active_ = true;
    return core::Result<AuthoringPreview>::success(std::move(preview));
}

core::Result<PreviewSnapshot> AuthoringPreview::update(
    const PreviewParameters& parameters) {
    if (!active_) {
        return core::Result<PreviewSnapshot>::failure(
            invalid_state("authoring preview is no longer active"));
    }
    const bool use_selected_components = context_.faces.size() == 2U || context_.vertices.size() > 1U ||
        ((kind_ == PreviewKind::merge_vertices || kind_ == PreviewKind::tri_to_quad || kind_ == PreviewKind::slide_vertex) &&
            context_.component_groups.size() > 1U);
    if (auto result = parameters.validate(kind_, use_selected_components); !result) {
        return core::Result<PreviewSnapshot>::failure(result.error().with_context(
            "authoring preview update"));
    }
    parameters_ = parameters;
    return core::Result<PreviewSnapshot>::success(
        PreviewSnapshot{base_revision_, context_, kind_, parameters_, true});
}

core::Result<void> AuthoringPreview::validate_commit(core::Revision current_revision) const {
    if (!active_) {
        return core::Result<void>::failure(
            invalid_state("authoring preview is no longer active"));
    }
    if (current_revision != base_revision_) {
        return core::Result<void>::failure(stale(
            "authoring preview was created against an older project revision"));
    }
    if (auto result = context_.validate(); !result) {
        return result;
    }
    const bool use_selected_components = context_.faces.size() == 2U || context_.vertices.size() > 1U ||
        ((kind_ == PreviewKind::merge_vertices || kind_ == PreviewKind::tri_to_quad || kind_ == PreviewKind::slide_vertex) &&
            context_.component_groups.size() > 1U);
    return parameters_.validate(kind_, use_selected_components);
}

void AuthoringPreview::cancel() noexcept {
    active_ = false;
    committed_ = false;
}

core::Result<MaterialGraphAuthoringReview> MaterialGraphAuthoringReview::begin(
    core::Revision base_project_revision,
    std::string identity,
    std::optional<project::MaterialGraph> current_graph) {
    const bool identity_valid = !identity.empty() &&
        identity.size() <= project::MaterialGraph::kMaxIdentityBytes &&
        std::all_of(identity.begin(), identity.end(), [](unsigned char byte) {
            return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                (byte >= '0' && byte <= '9') || byte == '.' || byte == '_' || byte == '-';
        });
    if (base_project_revision.exhausted() || !identity_valid) {
        return core::Result<MaterialGraphAuthoringReview>::failure(invalid(
            "material graph review requires a bounded identity and project revision"));
    }
    MaterialGraphAuthoringReview review;
    review.base_project_revision_ = base_project_revision;
    review.identity_ = std::move(identity);
    if (current_graph.has_value()) {
        if (auto result = current_graph->validate(); !result) {
            return core::Result<MaterialGraphAuthoringReview>::failure(result.error());
        }
        if (current_graph->identity != review.identity_) {
            return core::Result<MaterialGraphAuthoringReview>::failure(invalid(
                "material graph review source identity does not match its target"));
        }
        auto digest = current_graph->canonical_digest();
        if (!digest) {
            return core::Result<MaterialGraphAuthoringReview>::failure(digest.error());
        }
        review.expected_graph_revision_ = current_graph->revision;
        review.expected_graph_digest_ = digest.value();
        review.original_graph_ = std::move(current_graph);
    }
    return core::Result<MaterialGraphAuthoringReview>::success(std::move(review));
}

core::Result<void> MaterialGraphAuthoringReview::update(
    project::MaterialGraph candidate) {
    if (!active_) return core::Result<void>::failure(invalid_state(
        "material graph review is no longer active"));
    if (auto result = candidate.validate(); !result) return result;
    if (candidate.identity != identity_) {
        return core::Result<void>::failure(invalid(
            "material graph proposal cannot change its reviewed identity"));
    }
    if (original_graph_.has_value()) {
        const auto& original = *original_graph_;
        if (original.revision.exhausted() || candidate.revision != original.revision.next()) {
            return core::Result<void>::failure(invalid(
                "material graph proposal must advance exactly one source revision"));
        }
        std::set<std::uint64_t> expected_retired(original.retired_node_ids.begin(),
            original.retired_node_ids.end());
        for (const auto& node : original.nodes) {
            const bool retained = std::any_of(candidate.nodes.begin(), candidate.nodes.end(),
                [&](const auto& candidate_node) { return candidate_node.id == node.id; });
            if (!retained) expected_retired.insert(node.id);
        }
        if (candidate.retired_node_ids != std::vector<std::uint64_t>(
                expected_retired.begin(), expected_retired.end())) {
            return core::Result<void>::failure(invalid(
                "material graph proposal must preserve node tombstones and record removed nodes"));
        }
    } else if (candidate.revision != core::Revision(1U) ||
        !candidate.retired_node_ids.empty()) {
        return core::Result<void>::failure(invalid(
            "new material graph proposal must start at revision one without invented tombstones"));
    }
    auto digest = candidate.canonical_digest();
    if (!digest) return core::Result<void>::failure(digest.error());
    candidate_ = std::move(candidate);
    candidate_digest_ = digest.value();
    return core::Result<void>::success();
}

core::Result<void> MaterialGraphAuthoringReview::validate_commit(
    core::Revision current_project_revision,
    const std::optional<project::MaterialGraph>& current_graph) const {
    if (!active_ || current_project_revision != base_project_revision_ ||
        !candidate_.has_value() || !candidate_digest_.has_value()) {
        return core::Result<void>::failure(stale(
            "material graph review has no candidate or its project revision changed"));
    }
    if (original_graph_.has_value()) {
        if (!current_graph.has_value() || current_graph->identity != identity_ ||
            !expected_graph_revision_.has_value() ||
            current_graph->revision != *expected_graph_revision_) {
            return core::Result<void>::failure(stale(
                "material graph source changed after review began"));
        }
        auto current_digest = current_graph->canonical_digest();
        if (!current_digest || !expected_graph_digest_.has_value() ||
            current_digest.value() != *expected_graph_digest_) {
            return core::Result<void>::failure(stale(
                "material graph content changed after review began"));
        }
    } else if (current_graph.has_value()) {
        return core::Result<void>::failure(stale(
            "material graph identity appeared after the create review began"));
    }
    auto candidate_digest = candidate_->canonical_digest();
    if (!candidate_digest || candidate_digest.value() != *candidate_digest_) {
        return core::Result<void>::failure(stale(
            "material graph proposal changed after review"));
    }
    return core::Result<void>::success();
}

void MaterialGraphAuthoringReview::cancel() noexcept {
    active_ = false;
    candidate_.reset();
    candidate_digest_.reset();
}

} // namespace carto::editor
