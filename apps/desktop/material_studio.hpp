#pragma once

// The Material studio: material, material-graph, texture, lightmap and fur-coat
// authoring. It reaches the shell only through MaterialStudioHost; its drafts
// live here. The viewport and close-guard read the public state below.

#include "studio_fur_guide_chart.hpp"
#include "studio_fur_guide_stroke.hpp"
#include "studio_host.hpp"
#include "studio_material_draft.hpp"
#include "studio_material_graph_draft.hpp"
#include "studio_uv_inspection.hpp"
#include "uv_inspector.hpp"

#include <carto/application/application.hpp>
#include <carto/assets/blob_store.hpp>
#include <carto/biological/fur_coat_texture.hpp>
#include <carto/io/surface_library.hpp>
#include <carto/procedural/surface_asset.hpp>
#include <carto/project/project.hpp>
#include <carto/render/material.hpp>
#include <carto/ui/ui.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <string_view>

namespace carto::studio {

// Shell services the Material studio needs beyond the common StudioHost.
class MaterialStudioHost : public StudioHost {
public:
    [[nodiscard]] virtual carto::application::ApplicationSession& studio_session() = 0;
    virtual void studio_clear_scene_capture() = 0;
    [[nodiscard]] virtual const UvInspectionCapture* studio_uv_inspection() const = 0;
    [[nodiscard]] virtual carto::attributes::UvSetId& studio_uv_inspection_set_id() = 0;
    [[nodiscard]] virtual const std::string& studio_uv_inspection_message() const = 0;
    virtual void studio_inspect_selected_uv_set(const carto::ui::UiSnapshot& snapshot) = 0;
    [[nodiscard]] virtual std::optional<carto::scene::ObjectId> studio_uv_target_object(
        const carto::ui::UiSnapshot& snapshot) const = 0;
    [[nodiscard]] virtual const std::optional<carto::assets::BlobOrphanReport>&
    studio_source_blob_inventory() const = 0;
    [[nodiscard]] virtual std::uint64_t studio_source_blob_inventory_project_generation() const = 0;
    [[nodiscard]] virtual carto::core::Revision studio_source_blob_inventory_project_revision() const = 0;
    [[nodiscard]] virtual const std::optional<std::filesystem::path>&
    studio_source_blob_inventory_project_path() const = 0;
    [[nodiscard]] virtual const std::optional<carto::application::PendingMeshReimportBlobReview>&
    studio_source_blob_inventory_pending_mesh_review() const = 0;
    [[nodiscard]] virtual const std::optional<carto::ui::SourceMeshReimportReview>&
    studio_source_mesh_reimport_review() const = 0;
    [[nodiscard]] virtual const std::optional<std::filesystem::path>& studio_completed_bake_manifest() const = 0;
    [[nodiscard]] virtual bool studio_completed_bake_has_padding() const = 0;
    [[nodiscard]] virtual const std::string& studio_agent_goal() const = 0;
    [[nodiscard]] virtual std::uint64_t studio_biological_asset_id() const = 0;
    [[nodiscard]] virtual const std::array<char, 129>& studio_biological_source_namespace() const = 0;
    [[nodiscard]] virtual bool studio_agent_material_scope_is_complete(
        const carto::ui::UiSnapshot& snapshot) const = 0;
    virtual bool studio_draft_material_assignment_in_agent(
        const carto::ui::UiSnapshot& snapshot, carto::render::MaterialId material,
        std::uint32_t region) = 0;
    virtual void studio_draw_lightmap_uv_entry(const carto::ui::UiSnapshot& snapshot,
                                               const char* entry_surface) = 0;
    virtual void studio_draw_material_lightmap_review(
        const carto::ui::UiSnapshot& snapshot,
        carto::application::GenerateUniqueLightmapUvAction action) = 0;
    virtual void studio_draw_object_aging(const carto::ui::UiSnapshot& snapshot,
                                          carto::scene::ObjectId object) = 0;

protected:
    MaterialStudioHost() = default;
    MaterialStudioHost(const MaterialStudioHost&) = default;
    MaterialStudioHost& operator=(const MaterialStudioHost&) = default;
    ~MaterialStudioHost() = default;
};

class MaterialStudio final {
public:
    explicit MaterialStudio(MaterialStudioHost& host) noexcept : host_(host) {}
    MaterialStudio(const MaterialStudio&) = delete;
    MaterialStudio& operator=(const MaterialStudio&) = delete;

    void draw_instrument(const carto::ui::UiSnapshot& snapshot, bool& open);

    // Read by the shell's viewport, inspector and close-guard.
    carto::render::MaterialId selected_material_id = 0U;
    bool material_draft_dirty = false;
    std::string selected_material_graph_identity;
    std::optional<carto::project::MaterialGraphEvaluation> material_graph_cpu_preview;
    carto::project::MaterialGraphEvaluationInputs material_graph_cpu_inputs;
    std::string material_graph_cpu_preview_identity;
    bool material_graph_draft_dirty = false;

private:
    using UiSnapshot = carto::ui::UiSnapshot;

    MaterialStudioHost& host_;

    bool material_library_rights_confirmed = false;
    // Generated surfaces: the edited recipe, a small lit swatch of it, and the
    // background job that generates the full-size maps.
    struct SurfaceSwatch { std::string key; std::vector<std::uint32_t> pixels; std::string error; };
    struct SurfaceJob {
        std::uint64_t project_generation = 0U;
        std::string recipe;
        carto::core::Result<std::vector<std::uint8_t>> library;
    };
    std::vector<carto::procedural::GeneratorDescriptor> surface_generators;
    carto::procedural::AssetRecipe surface_recipe;
    double surface_repeats = 1.0;
    SurfaceSwatch surface_swatch;
    std::future<SurfaceSwatch> surface_swatch_task;
    std::future<SurfaceJob> surface_task;
    void draw_generated_surfaces(const UiSnapshot& snapshot);
    std::uint32_t lightmap_uv_output = 2;
    std::uint32_t lightmap_uv_resolution = 1024;
    std::uint32_t material_region_id = 1U;
    struct LoadedFurCoatGuides {
        carto::biological::FurCoatGuideSource source;
        carto::assets::Sha256Digest file_digest;
        carto::application::FurGuideSkin skin;
        std::optional<carto::application::StaticMeshCopyBasis> draft_target;
        bool use_material_skin = false;
        std::array<std::uint64_t, 2U> draft_last_strand_id{};
        carto::studio::FurGuideDraftHistory draft_history{};
        std::array<int, 2U> draft_selected_guide{1, 1};
        std::array<int, 2U> draft_selected_knot{1, 1};
        struct KnotMove {
            std::size_t layer;
            std::uint64_t guide_id;
            std::size_t knot;
            carto::core::Revision project_revision;
        };
        std::optional<KnotMove> draft_knot_move{};
        struct StrandStyleDraft {
            std::size_t layer;
            std::uint64_t guide_id;
            double root_width;
            double tip_width;
            double opacity;
            std::array<double, 3U> root_color;
            std::array<double, 3U> tip_color;
        };
        std::optional<StrandStyleDraft> style_draft{};
    };
    struct ReviewedFurCoat {
        carto::application::FurCoatMeshReview review;
        std::optional<carto::application::FurCoatPreviewComparison> mesh_preview;
    };
    std::optional<LoadedFurCoatGuides> loaded_fur_coat;
    std::optional<ReviewedFurCoat> reviewed_fur_coat;
    std::uint32_t fur_coat_uv_set = 1U;
    bool fur_draft_biological_source = false;
    std::uint32_t fur_draft_width = 1024U, fur_draft_height = 1024U;
    std::uint64_t fur_draft_underfur = 0U, fur_draft_guard = 0U;
    int fur_draft_layer = 0;
    bool fur_draft_edit_knots = false;
    bool fur_draft_check_chart = true;
    bool fur_draft_stream = false;
    int fur_draft_stream_fibers = 16;
    float fur_draft_stream_spread = 18.0F, fur_draft_stream_length = 24.0F;
    float fur_draft_root_width = 2.0F, fur_draft_tip_fraction = 0.15F, fur_draft_opacity = 0.85F;
    std::array<float, 3U> fur_draft_root_color{0.04F, 0.022F, 0.013F};
    std::array<float, 3U> fur_draft_tip_color{0.28F, 0.19F, 0.11F};
    carto::studio::FurGuideStroke fur_draft_stroke;
    int fur_coat_preview_layer = 2;
    float fur_coat_relief_strength = 0.0F;
    bool fur_coat_use_layer_relief = false;
    float fur_coat_underfur_relief = 0.15F, fur_coat_guard_relief = 0.45F;
    bool fur_coat_use_layer_roughness = false;
    float fur_coat_underfur_roughness = 0.65F, fur_coat_guard_roughness = 0.36F;
    bool fur_coat_use_layer_occlusion = false;
    float fur_coat_underfur_occlusion = 0.35F, fur_coat_guard_occlusion = 0.20F;
    bool fur_coat_use_layer_anisotropy = false;
    float fur_coat_underfur_anisotropy = 0.25F, fur_coat_guard_anisotropy = 0.65F;
    int fur_coat_gutter_texels = 0;
    float fur_coat_preview_angle = 25.0F;
    float fur_coat_preview_elevation = 0.0F;
    bool fur_coat_preview_region = true;
    std::array<char, 513U> fur_coat_justification{};
    carto::studio::MaterialDraftIdentity material_draft_identity{};
    carto::render::StandardMaterial material_draft;
    bool material_draft_loaded = false;
    bool material_live_apply = true;
    std::optional<carto::application::TexturingReview> material_source_review;
    carto::render::StandardMaterial material_review_before, material_review_after;
    std::array<char, 256> material_review_reason{};
    carto::assets::TextureAssetId material_roughness_source = 0U;
    carto::assets::TextureAssetId material_metallic_source = 0U;
    std::array<char, 257> material_graph_identity_buffer{};
    std::optional<carto::studio::PendingMaterialGraphSelection> pending_material_graph_selection;
    bool material_graph_selection_needs_choice = false;
    carto::project::MaterialGraph material_graph_draft;
    carto::studio::MaterialGraphDraftIdentity material_graph_draft_identity{};
    std::optional<carto::assets::Sha256Digest> material_graph_draft_digest;
    std::optional<carto::project::MaterialGraphCompileReport> material_graph_compile_report;
    carto::render::MaterialId material_graph_cpu_inputs_material = 0U;
    std::string material_graph_cpu_preview_message;
    std::uint64_t selected_material_graph_node = 0U;
    bool material_graph_draft_loaded = false;
    int material_graph_new_node_kind = 0;
    int material_graph_new_node_type = 0;
    int material_graph_new_surface_input = 0;
    std::uint64_t material_graph_new_texture_asset = 0U;
    std::uint64_t material_graph_new_texture_uv_set = 1U;
    std::uint64_t material_graph_new_texture_u_input = 0U;
    std::uint64_t material_graph_new_texture_v_input = 0U;
    std::array<char, 257U> material_graph_texture_source_filter{};
    std::array<char, 129> material_graph_new_parameter_name{
        'n', 'e', 'w', '.', 'p', 'a', 'r', 'a', 'm', 'e', 't', 'e', 'r', '\0'};
    std::array<char, 129> material_graph_parameter_draft{};
    std::uint64_t material_graph_parameter_node = 0U;
    std::string material_graph_parameter_identity;
    bool material_graph_parameter_draft_loaded = false;
    std::string material_graph_edit_diagnostic;
    std::array<char, 96> material_name_buffer{
        'N', 'e', 'w', ' ', 'M', 'a', 't', 'e', 'r', 'i', 'a', 'l', '\0'};

    void clear_material_graph_cpu_preview();
    void clear_material_graph_cpu_inputs();
    void refresh_material_graph_report();
    bool accept_material_graph_candidate(carto::project::MaterialGraph candidate);
    bool draw_material_graph_texture_source_combo(
        const UiSnapshot& snapshot, std::string_view label,
        std::uint64_t& selected_asset);
    void draw_material_graph_topology_controls(const UiSnapshot& snapshot);
    bool draw_fur_guide_style(LoadedFurCoatGuides& loaded, std::size_t layer,
        carto::biological::FurUvStrand& strand, const carto::desktop::UvSetInspectionReport* chart_report);
    void draw_fur_guide_canvas(LoadedFurCoatGuides& loaded, const UiSnapshot& snapshot);
    void draw_fur_coat_material(const UiSnapshot& snapshot,
                                std::optional<carto::scene::ObjectId> selected_object);
};

} // namespace carto::studio
