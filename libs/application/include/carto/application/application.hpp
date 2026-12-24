#pragma once

#include <carto/assets/blob_store.hpp>
#include <carto/application/linked_scene_provider.hpp>
#include <carto/application/sculpt_preview_provider.hpp>
#include <carto/eval/scheduler.hpp>
#include <carto/application/viewport_appearance.hpp>
#include <carto/assets/source_registry.hpp>
#include <carto/attributes/domain.hpp>
#include <carto/attributes/uv.hpp>
#include <carto/core/diagnostic.hpp>
#include <carto/core/math.hpp>
#include <carto/core/result.hpp>
#include <carto/assets/texture_source.hpp>
#include <carto/biological/proxy_mesh.hpp>
#include <carto/character/anatomy.hpp>
#include <carto/biological/fur_coat_texture.hpp>
#include <carto/condition/authoring.hpp>
#include <carto/condition/sweep_endpoint.hpp>
#include <carto/connection/graph.hpp>
#include <carto/condition/effect_preview.hpp>
#include <carto/condition/vegetation_preview.hpp>
#include <carto/condition/state_branch.hpp>
#include <carto/engineering/authoring.hpp>
#include <carto/editor/authoring_context.hpp>
#include <carto/editor/command_bus.hpp>
#include <carto/editor/preview_transaction.hpp>
#include <carto/editor/selection.hpp>
#include <carto/editor/tools.hpp>
#include <carto/eval/graph.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/geometry/boolean.hpp>
#include <carto/geometry/bridge.hpp>
#include <carto/geometry/subdivision.hpp>
#include <carto/geometry/road_surface.hpp>
#include <carto/geometry/sign.hpp>
#include <carto/journal/journal.hpp>
#include <carto/io/gltf_export.hpp>
#include <carto/pose/ik_fk_mode_key_record.hpp>
#include <carto/pose/ik_control_frame.hpp>
#include <carto/production/lightmap_uv.hpp>
#include <carto/motion/retarget.hpp>
#include <carto/plugin_protocol/geometry_admission.hpp>
#include <carto/workspace/store.hpp>
#include <carto/weights/pose_preview.hpp>
#include <carto/project/accepted_autorig.hpp>
#include <carto/project/evaluation_sketch_pad.hpp>
#include <carto/project/evaluation_sweep.hpp>
#include <carto/project/project.hpp>
#include <carto/project/material_catalog.hpp>
#include <carto/production/decal.hpp>
#include <carto/production/closure.hpp>
#include <carto/production/sculpt_stack.hpp>
#include <carto/production/garment_asset.hpp>
#include <carto/production/uv_island_pack.hpp>
#include <carto/production/uv_planar_projection.hpp>
#include <carto/production/uv_relax.hpp>
#include <carto/render/render_scene.hpp>
#include <carto/production/authoring_viewport.hpp>
#include <carto/terrain/terrain_tile.hpp>

#include <cstddef>
#include <cstdint>
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace carto::ui {
class UiController;
}

namespace carto::agent {
class AgentTask;
class SceneQuery;
enum class GhostCorrectionKind : std::uint8_t;
enum class ProjectMergeSource : std::uint8_t;
struct AgentPlan;
struct ProjectMergeReview;
struct ProjectMergeResolution;
}

namespace carto::application {

class ApplicationSession;
class HumanApplicationAccess;

// Authoring actions require an admission object from a named front-end
// boundary. This prevents future proposal/AI code from treating the generic
// ApplicationAction variant as an implicit mutation authority.
class HumanActionAdmission final {
private:
    HumanActionAdmission() = default;

    friend class HumanApplicationAccess;
};

enum class Pane {
    outliner,
    viewport,
    inspector,
    problems,
    history,
};

struct WorkspaceState {
    std::vector<Pane> visible_panes{
        Pane::outliner,
        Pane::viewport,
        Pane::inspector,
        Pane::problems,
        Pane::history,
    };

    [[nodiscard]] core::Result<void> validate() const;
};

struct ObjectView {
    scene::SceneObject object;
    core::Transform world_transform = core::Transform::identity();
    std::optional<core::Revision> mesh_revision;
    bool has_authored_custom_normals = false;
};

struct SelectionView {
    editor::SelectionMode mode = editor::SelectionMode::object;
    std::vector<scene::ObjectId> objects;
    std::vector<geometry::VertexId> vertices{};
    std::vector<geometry::EdgeId> edges;
    std::vector<geometry::FaceId> faces;
    std::optional<scene::ObjectId> component_object;
    std::optional<core::Revision> component_mesh_revision;
    std::vector<editor::ComponentSelectionGroup> component_groups;
};

struct ViewportState {
    render::RenderScene scene;
    struct AttributeLine {
        core::Vec3d start;
        core::Vec3d end;
    };
    struct MeshAttributeOverlayData {
        core::Revision evaluated_mesh_revision;
        std::vector<AttributeLine> hard_edges;
        std::vector<AttributeLine> corner_normals;
        bool has_sharp_edge_layer = false;
        bool has_custom_normal_layer = false;
        bool hard_edge_scan_capped = false;
        bool corner_normal_scan_capped = false;
    };
    struct MeshAttributeOverlay {
        scene::ObjectId object;
        std::uint64_t mesh_asset = 0U;
        core::Revision source_revision;
        std::uint64_t project_generation = 0U;
        std::shared_ptr<const MeshAttributeOverlayData> data;
    };
    std::vector<MeshAttributeOverlay> attribute_overlays;
    // Authored face appearance per project mesh, resolved through the same
    // region -> assignment -> material chain as native rendering.
    std::shared_ptr<const std::map<std::uint64_t, MeshAppearance>> mesh_appearance;
    // Externally linked parts verified by the trusted provider. Their render
    // instances are in `scene` with no project mesh asset.
    std::shared_ptr<const LinkedViewportScene> linked;
    // Optional evaluated SculptStack display; see SculptPreviewProvider.
    SculptPreviewStatus sculpt_preview;
    core::Revision project_revision;
    std::optional<core::Diagnostic> error;
};

using OperationId = std::uint64_t;

enum class OperationSource {
    human,
    ai_proposal,
    agent_workbench,
    plugin,
    recovery,
};

enum class NativeTraceParameterization : std::uint8_t {
    normalized_face_distance,
    relative_displacement,
    parameterless,
    vertex_slide_fraction,
    directed_split_fraction,
    normalized_edge_bevel_width,
    mark_edge_sharp,
    clear_edge_sharp,
    custom_face_normal,
};

enum class NativeTraceTargetKind : std::uint8_t {
    object,
    face,
    vertex,
};

struct NativeStructureMatch {
    scene::ObjectId object;
    std::variant<std::monostate, geometry::FaceId, geometry::VertexId> component;
};

struct NativeEdgeBasis {
    geometry::VertexId first;
    geometry::VertexId second;
    double length = 0.0;
    core::Vec3d first_position{};
    core::Vec3d second_position{};
};

struct NativeMeshPreviewSegment {
    geometry::EdgeId edge;
    core::Vec3d first;
    core::Vec3d second;
    scene::ObjectId owner{};
};

struct NativeFaceDeletionRemovedValue {
    scene::ObjectId object{};
    std::uint64_t mesh_asset{};
    attributes::AttributeDomain domain{};
    std::uint64_t element_id{};
    std::string layer_id{};
    attributes::AttributeType type{};
    attributes::AttributeValue value{};
};
struct NativeFaceDeletionMeshImpact {
    scene::ObjectId object{};
    std::uint64_t mesh_asset{};
    assets::Sha256Digest source_digest{};
    assets::Sha256Digest result_digest{};
};
struct NativeFaceDeletionImpact {
    std::vector<NativeFaceDeletionMeshImpact> meshes{};
    std::vector<NativeFaceDeletionRemovedValue> removed_values{};
};

inline constexpr std::size_t kMaxNativeMergePreviewVertices = 512U;

struct NativeVertexSlideSupport {
    geometry::EdgeId edge;
    geometry::VertexId destination;
};

// One step of a recorded face-topology chain (inset, extrude, or poke) as
// structural evidence only: a normalized distance plus the pre-command face
// signature and post-command object signature captured on the exemplar.
struct NativeFaceChainStep {
    std::string tool_id;
    double normalized_distance = 0.0;
    assets::Sha256Digest component_signature;
    assets::Sha256Digest result_object_signature;
    // True when this step targets the same face the previous step targeted;
    // otherwise its face is one the previous step created.
    bool reuse_previous_face = false;
};

struct NativeFaceChainResolution {
    geometry::FaceId face;
    // Absolute distance resolved against the face's longest boundary edge;
    // absent for parameterless operations.
    std::optional<double> distance;
};

inline constexpr std::size_t kMaxNativeFaceChainSteps = 64U;

// Bounded, in-memory evidence for successful human native edits. The trace
// retains source identities only for the current session so export can
// replace them with aliases; it is never written into the project journal.
struct NativeOperationTraceEntry {
    OperationId operation_id = 0U;
    std::string tool_id;
    OperationSource source = OperationSource::human;
    core::Revision revision_before;
    core::Revision revision_after;
    scene::ObjectId target_object;
    std::variant<geometry::FaceId, geometry::VertexId, std::monostate, geometry::EdgeId> target_component;
    NativeTraceParameterization parameterization =
        NativeTraceParameterization::normalized_face_distance;
    double normalized_distance = 0.0;
    core::Vec3d relative_displacement;
    // A topology-only, alias-safe match key. It contains no source IDs,
    // names, coordinates, transforms, or project path.
    std::optional<assets::Sha256Digest> structure_signature;
    // Post-command object topology lets a human select and verify the source
    // exemplar after a topology edit has replaced its original component.
    std::optional<assets::Sha256Digest> result_object_structure_signature;
    double edge_fraction = 0.0;
    std::variant<std::monostate, geometry::EdgeId, geometry::VertexId> edge_reference{};
    std::optional<core::Vec3d> normal_direction = std::nullopt;
};

struct SculptLayerView {
    std::string identity;
    std::string name{};
    bool visible = true;
    double weight = 1.0;
    std::size_t stroke_count = 0U;
};

struct SpatialFieldView {
    std::string identity;
    spatial_field::FieldSemantic semantic = spatial_field::FieldSemantic::generic;
    core::Revision source_revision;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    assets::Sha256Digest digest;
};

struct CurvePathSourceView {
    std::string identity;
    core::Revision source_revision;
    std::size_t segment_count = 0U;
    assets::Sha256Digest digest;
};

struct RoadSourceView {
    std::string identity;
    core::Revision source_revision;
    std::string centerline_identity;
    core::Revision centerline_revision;
    double width_meters = 0.0;
    double shoulder_meters = 0.0;
    double maximum_grade_ratio = 0.0;
    double minimum_curve_radius_meters = 0.0;
    project::RoadSurfaceClass surface_class = project::RoadSurfaceClass::asphalt;
    project::RoadFunctionClass function_class = project::RoadFunctionClass::local;
    project::RoadAccessState access_state = project::RoadAccessState::open;
    project::RoadDrainageIntent drainage_intent = project::RoadDrainageIntent::none;
    assets::Sha256Digest digest;
};

struct SweepSourceView {
    geometry::SweepSource source;
    assets::Sha256Digest digest;
};

struct SignTextSourceView {
    geometry::SignTextSource source;
    assets::Sha256Digest digest;
};

struct DecalPlacementView {
    production::DecalPlacement placement;
    assets::Sha256Digest serialized_digest;
};

struct BiologicalAuthoringSourceView {
    project::BiologicalAuthoringKey key;
    assets::Sha256Digest payload_digest;
};

// Caller evidence for one active mesh-reimport review. The application checks
// the registered source identity, generation, and current digest before using
// the candidate digest only to suppress orphan classification.
struct PendingMeshReimportBlobReview final {
    std::uint64_t project_generation = 0U;
    core::Revision project_revision;
    std::string source_identity;
    core::Revision source_generation;
    assets::Sha256Digest current_source_digest;
    assets::Sha256Digest candidate_source_digest;

    [[nodiscard]] bool operator==(const PendingMeshReimportBlobReview&) const = default;
};

struct SourceAssetView {
    std::string identity;
    std::string relative_source_path;
    assets::SourceAssetKind kind = assets::SourceAssetKind::other;
    core::Revision source_generation;
    assets::Sha256Digest source_digest;
    std::string importer_identity;
    std::uint32_t importer_version = 0U;
    assets::SourceImportOptions options;
    std::string artifact_identity;
    assets::Sha256Digest artifact_digest;
    std::vector<assets::SourceDomainDigest> domain_digests;
    std::optional<std::uint64_t> bound_mesh_asset;
    std::optional<std::size_t> bound_mesh_vertex_count;
    std::optional<std::size_t> bound_mesh_face_count;
    std::vector<std::string> authored_tags;
    std::vector<std::string> dependencies;
    std::vector<assets::SourceDocumentProduct> document_products;
};

struct MaterialGraphView {
    std::string identity;
    core::Revision source_revision;
    std::size_t node_count = 0U;
};

struct MaterialGraphBindingView {
    render::MaterialId material = 0U;
    std::string graph_identity;
    core::Revision source_revision;
    assets::Sha256Digest source_digest;
    bool source_current = false;
    project::MaterialGraphEvaluationInputs inputs{};
};

// Ephemeral road authoring output. Both source receipts are required before a
// consumer may display the derived ribbon; the mesh is never persisted here.
struct RoadSurfacePreview {
    std::string road_identity;
    core::Revision road_revision;
    std::uint64_t project_generation = 0U;
    assets::Sha256Digest road_digest;
    assets::Sha256Digest centerline_digest;
    project::RoadSurfaceClass surface_class = project::RoadSurfaceClass::asphalt;
    geometry::RoadSurfaceMesh mesh;

    [[nodiscard]] bool matches(
        std::uint64_t current_project_generation,
        const RoadSourceView& road,
        const CurvePathSourceView& centerline) const {
        return project_generation == current_project_generation &&
            road.identity == road_identity && road.source_revision == road_revision &&
            road.digest == road_digest && road.surface_class == surface_class &&
            road.centerline_identity == mesh.centerline_identity &&
            road.centerline_revision == mesh.centerline_revision &&
            road.width_meters == mesh.road_width_meters &&
            road.shoulder_meters == mesh.shoulder_width_meters &&
            road.maximum_grade_ratio == mesh.maximum_grade_ratio &&
            road.minimum_curve_radius_meters == mesh.minimum_curve_radius_meters &&
            centerline.identity == mesh.centerline_identity &&
            centerline.source_revision == mesh.centerline_revision &&
            centerline.digest == centerline_digest &&
            static_cast<bool>(mesh.validate());
    }
};

enum class RoadTerrainCoordinateFrame : std::uint8_t {
    world_xz_elevation_y = 0U,
};

struct RoadTerrainCell final {
    std::uint32_t u = 0U;
    std::uint32_t v = 0U;
    core::Vec3d position;
    double terrain_elevation_meters = 0.0;
    double design_elevation_meters = 0.0;
    // Positive means terrain must be cut; negative means it must be filled.
    double signed_cut_depth_meters = 0.0;
    double represented_area_square_meters = 0.0;
};

// Disposable, explicitly non-engineering estimate where the authored road
// corridor intersects an exact terrain source. It does not model crossfall,
// compaction, drainage construction, or subsurface conditions.
struct RoadTerrainPreview final {
    static constexpr std::size_t kMaxCells = 65'536U;
    static constexpr std::uint64_t kMaxCandidateGridTests = 4'194'304U;

    std::uint64_t project_generation = 0U;
    RoadSurfacePreview road_surface;
    std::string terrain_identity;
    core::Revision terrain_revision;
    assets::Sha256Digest terrain_digest;
    spatial_field::FieldSemantic terrain_semantic =
        spatial_field::FieldSemantic::generic;
    core::Vec2d terrain_origin_xz{};
    double terrain_cell_size_meters = 0.0;
    std::uint32_t terrain_width = 0U;
    std::uint32_t terrain_height = 0U;
    RoadTerrainCoordinateFrame coordinate_frame =
        RoadTerrainCoordinateFrame::world_xz_elevation_y;
    std::uint64_t candidate_grid_tests = 0U;
    std::vector<RoadTerrainCell> cells;
    double cut_volume_cubic_meters = 0.0;
    double fill_volume_cubic_meters = 0.0;
    assets::Sha256Digest preview_digest;

    [[nodiscard]] core::Result<void> validate() const;
    // Compares source receipts only. UI caches should call this after the
    // builder has validated the product; it deliberately avoids rescanning
    // the bounded sample array on every frame.
    [[nodiscard]] bool matches_sources(
        std::uint64_t current_project_generation,
        const RoadSourceView& road,
        const CurvePathSourceView& centerline,
        const SpatialFieldView& terrain) const noexcept;
    [[nodiscard]] bool matches(
        std::uint64_t current_project_generation,
        const RoadSourceView& road,
        const CurvePathSourceView& centerline,
        const SpatialFieldView& terrain) const;
};

struct SpatialFieldPreview {
    static constexpr std::uint32_t kMaxPreviewAxis = 32U;
    std::string identity;
    spatial_field::FieldSemantic semantic = spatial_field::FieldSemantic::generic;
    core::Revision source_revision;
    core::Vec2d origin_uv{};
    double cell_size = 1.0;
    double minimum_value = 0.0;
    double maximum_value = 1.0;
    std::uint32_t source_width = 0U;
    std::uint32_t source_height = 0U;
    std::uint32_t preview_width = 0U;
    std::uint32_t preview_height = 0U;
    std::vector<double> values;
};

// Read-only projection of the DV012 engineering authoring sidecar. The
// authoritative records remain owned by carto_engineering and are never
// exposed as a mutable UI copy.
struct EngineeringAuthoringView {
    bool present = false;
    assets::Sha256Digest digest;
    std::string project_namespace;
    core::Revision authored_revision;
    std::size_t source_count = 0U;
    std::size_t part_count = 0U;
    std::size_t occurrence_count = 0U;
    std::size_t topology_count = 0U;
    std::size_t bom_count = 0U;
    std::size_t requirement_count = 0U;
    std::size_t characteristic_count = 0U;
    std::size_t target_count = 0U;
    std::size_t derived_product_count = 0U;
    struct Source {
        std::uint64_t id = 0U;
        std::string kind;
        std::string locator;
        std::string revision;
        assets::Sha256Digest digest;
    };
    std::vector<Source> sources;
    struct Topology {
        std::uint64_t id = 0U;
        std::uint64_t source_id = 0U;
        std::uint64_t part_id = 0U;
        std::string kind;
        std::string external_id;
        std::string source_revision;
    };
    std::vector<Topology> topology;
    struct Requirement {
        std::uint64_t id = 0U;
        std::uint64_t source_id = 0U;
        std::vector<std::uint64_t> topology_ids;
        engineering::RequirementKind model_kind =
            engineering::RequirementKind::dimensional_distance;
        std::string kind;
        std::string extraction;
        double nominal = 0.0;
        double plus = 0.0;
        double minus = 0.0;
        std::string unit;
        std::string callout;
        std::string original_text;
        std::string acceptance_rule;
        bool enabled = true;
        std::uint32_t source_page = 0U;
        std::string source_section;
        std::string human_review_justification;
        std::string unsupported_content;
    };
    std::vector<Requirement> requirements;
    struct Characteristic {
        std::uint64_t id = 0U;
        std::uint64_t requirement_id = 0U;
        std::vector<std::uint64_t> topology_ids;
        std::string kind;
        std::string status;
        std::string sensor_type;
        std::string tool_center_frame;
        std::string coverage_kind;
        double coverage_percentage = 0.0;
        std::uint32_t priority = 0U;
        double min_standoff = 0.0;
        double preferred_standoff = 0.0;
        double max_standoff = 0.0;
        bool contact_required = false;
    };
    std::vector<Characteristic> characteristics;
    struct Target {
        std::uint64_t id = 0U;
        std::uint64_t characteristic_id = 0U;
        std::uint64_t source_topology_id = 0U;
        std::string status;
        std::string generation_basis;
        double standoff = 0.0;
        bool human_authored = false;
        core::Vec3d pose_translation{};
    };
    std::vector<Target> targets;
    struct WorkcellEntity {
        std::uint64_t id = 0U;
        std::string kind;
        std::string name{};
        std::string source;
        core::Transform transform = core::Transform::identity();
        bool enabled = false;
        bool reference_frame = false;
    };
    struct WorkcellKeepOut {
        std::uint64_t id = 0U;
        std::string kind;
        std::string purpose;
        std::string source;
        core::Transform transform = core::Transform::identity();
        core::Vec3d dimensions{1.0, 1.0, 1.0};
        bool enabled = false;
    };
    struct Workcell {
        std::uint64_t id = 0U;
        std::string revision;
        std::string robot_model_identity;
        std::string robot_source_identity;
        std::string active_tool_frame;
        std::string capability_profile;
        std::string sensor_identity;
        std::vector<WorkcellEntity> entities;
        std::vector<WorkcellKeepOut> keep_outs;
        std::vector<engineering::WorkcellRevisionRecord> revision_history;
    };
    std::optional<Workcell> workcell;
    struct PathSample {
        std::uint32_t sequence = 0U;
        double normalized = 0.0;
        core::Transform tool_pose = core::Transform::identity();
        std::optional<std::uint64_t> target_id;
        std::string status;
        double clearance = 0.0;
    };
    struct Path {
        std::uint64_t id = 0U;
        assets::Sha256Digest basis_digest;
        core::Revision basis_revision;
        std::string status;
        std::optional<engineering::VantaPathResultReceipt> vanta_receipt;
        std::vector<PathSample> samples;
    };
    std::optional<Path> path;
    struct BomLine {
        std::uint64_t id = 0U;
        std::uint64_t source_id = 0U;
        std::string part_number;
        std::string revision;
        std::string description;
        std::string material;
        double quantity = 0.0;
        std::string unit;
        std::optional<std::uint64_t> mapped_part_id;
        std::string mapped_revision;
        std::string mapped_material;
        std::optional<double> assembly_quantity;
        std::string reconciliation;
    };
    std::vector<BomLine> bom;
    bool stale = false;
    bool workcell_present = false;
    bool path_present = false;
    bool publication_ready = false;
    bool consumer_admissible = false;
    std::string status;
};

// Read-only projection of the public CONDITION source-authoring contract.
// This contains authored counts and admission state only; it never exposes a
// mutable runtime or behavioral model to the UI.
struct ConditionAuthoringView {
    bool present = false;
    assets::Sha256Digest digest;
    std::string project_namespace;
    core::Revision authored_revision;
    std::size_t source_count = 0U;
    std::size_t asset_count = 0U;
    std::size_t safe_place_count = 0U;
    std::size_t familiarity_count = 0U;
    std::size_t view_condition_count = 0U;
    std::size_t variant_count = 0U;
    std::size_t temporal_package_count = 0U;
    std::size_t surface_state_count = 0U;
    std::size_t interaction_anchor_count = 0U;
    std::size_t collection_count = 0U;
    std::size_t prefab_count = 0U;
    std::size_t prefab_instance_count = 0U;
    std::size_t connection_port_count = 0U;
    std::size_t connection_edge_count = 0U;
    std::size_t region_kit_count = 0U;
    std::size_t audio_source_count = 0U;
    std::size_t acoustic_zone_count = 0U;
    std::size_t effect_source_count = 0U;
    std::size_t particle_emitter_count = 0U;
    std::size_t field_influence_count = 0U;
    std::size_t vegetation_scatter_count = 0U;
    std::vector<std::uint64_t> vegetation_scatter_ids;
    std::size_t kinematic_assembly_count = 0U;
    std::size_t state_branch_count = 0U;
    struct Source {
        std::uint64_t id = 0U;
        std::string kind;
        std::string label;
        std::string locator;
        std::string revision;
        assets::Sha256Digest digest;
        bool current = true;
        bool reviewed = false;
        std::vector<std::string> diagnostics;
    };
    struct Asset {
        std::uint64_t id = 0U;
        std::string stable_name;
        std::string asset_class;
        std::uint64_t authored_object_id = 0U;
    };
    struct InteractionAnchor {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::string kind;
        std::string interaction_class;
        core::Transform transform = core::Transform::identity();
        core::Vec3d approach_direction{0.0, 0.0, 1.0};
        core::Vec3d clearance{1.0, 1.0, 1.0};
        bool enabled = true;
    };
    struct Prefab {
        std::uint64_t id = 0U;
        std::string name{};
        std::vector<std::uint64_t> asset_ids;
        std::vector<std::string> sockets;
        std::vector<std::uint64_t> variant_ids;
        core::Revision source_revision;
    };
    struct PrefabInstance {
        std::uint64_t id = 0U;
        std::uint64_t prefab_id = 0U;
        std::string name{};
        std::uint64_t root_object_id = 0U;
        std::size_t member_count = 0U;
        bool current = false;
        std::string status;
        bool rebase_review_available = false;
        std::size_t rebase_change_count = 0U;
        std::vector<std::string> rebase_changes;
        std::string rebase_status;
        core::Revision rebase_authoring_revision;
        assets::Sha256Digest rebase_authoring_digest;
        std::vector<std::uint64_t> member_asset_ids;
    };
    struct Collection {
        std::uint64_t id = 0U;
        std::string name{};
        std::vector<std::uint64_t> asset_ids;
        std::vector<std::uint64_t> child_collection_ids;
        std::string semantic_class;
    };
    struct RegionKit {
        std::uint64_t id = 0U;
        std::string name{};
        std::vector<std::uint64_t> asset_ids;
        std::vector<std::uint64_t> prefab_ids;
        std::vector<std::string> required_classes;
        double interaction_coverage = 0.0;
        double familiarity_coverage = 0.0;
        bool collision_validation_required = true;
        bool semantic_validation_required = true;
    };
    struct Variant {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::string name{};
        std::string kind;
        std::string semantic_id;
    };
    struct AudioSource {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::uint64_t clip_source_id = 0U;
        core::Transform local_transform = core::Transform::identity();
        std::string bus;
        double gain = 1.0;
        double minimum_distance = 0.0;
        double maximum_distance = 0.0;
        bool spatial = true;
        bool enabled = true;
    };
    struct AcousticZone {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        core::Transform local_transform = core::Transform::identity();
        std::string shape;
        core::Vec3d half_extents{1.0, 1.0, 1.0};
        double radius = 0.0;
        std::string acoustic_class;
        std::string semantic_region;
        std::uint16_t priority = 0U;
        bool enabled = true;
    };
    struct EffectSource {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::string semantic_owner;
        std::string normal_state;
        std::string disabled_state;
        bool enabled = true;
    };
    struct KinematicAssembly {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::string source_identity;
        core::Revision source_revision;
        std::size_t joint_count = 0U;
        std::size_t part_binding_count = 0U;
        bool part_bindings_current = false;
        std::vector<std::uint64_t> hinge_joint_ids;
    };
    std::vector<Source> sources;
    struct SafePlace {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::array<double, 8> values{};
    };
    struct SurfaceState {
        std::uint64_t id = 0U;
        std::uint64_t asset_id = 0U;
        std::string occupancy;
        std::string maintenance;
        std::string damage;
        double wetness = 0.0;
    };
    struct StateBranch {
        std::uint64_t id = 0U;
        std::uint64_t parent_branch_id = 0U;
        std::string name{};
        std::string applicability;
        std::size_t delta_count = 0U;
    };
    std::vector<Asset> assets;
    std::vector<InteractionAnchor> interaction_anchors;
    std::vector<Collection> collections;
    std::vector<Prefab> prefabs;
    std::vector<PrefabInstance> prefab_instances;
    std::vector<RegionKit> region_kits;
    std::vector<Variant> variants;
    std::vector<SafePlace> safe_places;
    std::vector<SurfaceState> surface_states;
    std::vector<StateBranch> state_branches;
    std::vector<AudioSource> audio_sources;
    std::vector<AcousticZone> acoustic_zones;
    std::vector<EffectSource> effect_sources;
    std::vector<KinematicAssembly> kinematic_assemblies;
    bool stale = false;
    bool publication_ready = false;
    bool consumer_admissible = false;
    std::string status;
};

struct AttachedEvaluationGraph {
    std::uint64_t project_generation;
    core::Revision project_revision;
    assets::Sha256Digest source_digest;
    eval::GraphSnapshot graph;
};

struct RailingBakeGroupSelection {
    std::uint64_t project_generation;
    core::Revision project_revision;
    assets::Sha256Digest graph_digest;
    std::vector<eval::NodeId> outputs;
    std::size_t pinned_materials{0U};
};

class EvaluationGraphParameterReview {
public:
    [[nodiscard]] const eval::GraphParameterEditReceipt& effect() const noexcept { return effect_; }
    [[nodiscard]] const assets::Sha256Digest& result_digest() const noexcept { return result_digest_; }

private:
    friend class ApplicationSession;
    std::weak_ptr<const std::uint8_t> session_;
    std::filesystem::path project_path_;
    std::uint64_t project_generation_{};
    core::Revision project_revision_;
    assets::Sha256Digest source_digest_;
    assets::Sha256Digest result_digest_;
    std::vector<eval::GraphParameterEdit> edits_;
    eval::GraphParameterEditReceipt effect_;
    std::string candidate_bytes_;
};

class SweepEvaluationGraphReview {
public:
    [[nodiscard]] const std::string& sweep_identity() const noexcept { return sweep_identity_; }
    [[nodiscard]] const std::string& centerline_identity() const noexcept { return centerline_identity_; }
    [[nodiscard]] core::Revision sweep_revision() const noexcept { return sweep_revision_; }
    [[nodiscard]] core::Revision centerline_revision() const noexcept { return centerline_revision_; }
    [[nodiscard]] std::uint64_t project_generation() const noexcept { return project_generation_; }
    [[nodiscard]] core::Revision project_revision() const noexcept { return project_revision_; }
    [[nodiscard]] const assets::Sha256Digest& graph_digest() const noexcept { return digest_; }
    [[nodiscard]] const std::optional<assets::Sha256Digest>& previous_graph_digest() const noexcept { return previous_graph_; }
    [[nodiscard]] eval::NodeId output() const noexcept { return output_; }
    [[nodiscard]] eval::NodeId curve_node() const noexcept { return curve_node_; }
    [[nodiscard]] std::optional<eval::NodeId> rebound_output() const noexcept { return rebound_output_; }
    [[nodiscard]] const std::string& material_reference() const noexcept { return material_reference_; }

private:
    friend class ApplicationSession;
    std::weak_ptr<const std::uint8_t> session_;
    std::filesystem::path project_path_;
    std::uint64_t project_generation_{};
    core::Revision project_revision_;
    std::string sweep_identity_;
    std::string centerline_identity_;
    core::Revision sweep_revision_;
    core::Revision centerline_revision_;
    std::optional<assets::Sha256Digest> previous_graph_;
    assets::Sha256Digest digest_;
    eval::NodeId output_;
    eval::NodeId curve_node_;
    std::optional<eval::NodeId> rebound_output_;
    std::optional<render::MaterialId> material_;
    eval::NodeId material_target_;
    std::string material_reference_;
    std::string bytes_;
};

class RailingSourceReview {
public:
    [[nodiscard]] std::uint64_t project_generation() const noexcept { return project_generation_; }
    [[nodiscard]] core::Revision project_revision() const noexcept { return project_revision_; }
    [[nodiscard]] const std::string& base_curve() const noexcept { return base_curve_; }
    [[nodiscard]] std::size_t post_count() const noexcept { return members_.size() >= 2U ? members_.size() - 2U : 0U; }
    [[nodiscard]] std::size_t retired_count() const noexcept { return retired_.size(); }
    [[nodiscard]] bool regenerating() const noexcept { return regenerating_; }
    [[nodiscard]] eval::NodeId recipe_node() const noexcept { return recipe_node_; }
    [[nodiscard]] const assets::Sha256Digest& member_digest() const noexcept { return member_digest_; }
    [[nodiscard]] const assets::Sha256Digest& graph_digest() const noexcept { return graph_digest_; }
    [[nodiscard]] std::span<const eval::NodeId> outputs() const noexcept { return outputs_; }

private:
    friend class ApplicationSession;
    std::weak_ptr<const std::uint8_t> session_;
    std::filesystem::path project_path_;
    std::uint64_t project_generation_{};
    core::Revision project_revision_;
    std::string identity_;
    std::string base_curve_;
    core::Revision base_revision_;
    assets::Sha256Digest base_digest_;
    assets::Sha256Digest member_digest_;
    std::vector<geometry::RailingMemberSource> members_;
    std::vector<geometry::RailingMemberSource> retired_;
    bool regenerating_{false};
    eval::NodeId recipe_node_{};
    std::vector<eval::NodeId> outputs_;
    std::optional<assets::Sha256Digest> previous_graph_;
    assets::Sha256Digest graph_digest_;
    std::string graph_bytes_;
};

class SweepOutputBakeReview {
public:
    [[nodiscard]] eval::NodeId output() const noexcept { return output_; }
    [[nodiscard]] const assets::Sha256Digest& mesh_digest() const noexcept { return mesh_digest_; }
    [[nodiscard]] const std::string& sweep_identity() const noexcept { return sweep_identity_; }
    [[nodiscard]] const std::string& material_name() const noexcept { return material_name_; }
    [[nodiscard]] attributes::UvSetId uv_set() const noexcept { return uv_set_; }
    [[nodiscard]] std::size_t vertices() const noexcept { return vertices_; }
    [[nodiscard]] std::size_t faces() const noexcept { return faces_; }

private:
    friend class ApplicationSession;
    std::weak_ptr<const std::uint8_t> session_;
    std::filesystem::path project_path_;
    std::uint64_t project_generation_{};
    core::Revision project_revision_;
    assets::Sha256Digest graph_digest_;
    assets::Sha256Digest mesh_digest_;
    eval::NodeId output_;
    std::string sweep_identity_;
    core::Revision sweep_revision_;
    core::Revision centerline_revision_;
    core::Revision owner_scene_revision_;
    std::optional<render::MaterialId> material_;
    core::Revision material_revision_;
    std::string material_name_;
    attributes::UvSetId uv_set_{render::kUv0};
    std::size_t vertices_{};
    std::size_t faces_{};
};

class SweepGroupBakeReview {
public:
    [[nodiscard]] std::span<const SweepOutputBakeReview> members() const noexcept { return members_; }
    [[nodiscard]] const assets::Sha256Digest& member_digest() const noexcept { return member_digest_; }

private:
    friend class ApplicationSession;
    std::vector<SweepOutputBakeReview> members_;
    assets::Sha256Digest member_digest_;
};

struct ApplicationSnapshot {
    std::string project_name;
    std::string source_namespace;
    std::optional<std::filesystem::path> project_path;
    std::uint64_t project_generation = 0;
    core::Revision project_revision;
    bool dirty = false;
    bool opened_condition_link_companions = false;
    std::vector<ObjectView> objects;
    SelectionView selection;
    std::vector<editor::ToolDescriptor> tools;
    std::size_t undo_count = 0;
    std::size_t redo_count = 0;
    std::vector<core::Diagnostic> problems;
    std::vector<NativeOperationTraceEntry> native_operation_trace;
    WorkspaceState workspace;
    ViewportState viewport;
    std::optional<std::uint64_t> sculpt_mesh_asset;
    std::optional<assets::Sha256Digest> sculpt_stack_digest;
    std::vector<SculptLayerView> sculpt_layers;
    std::vector<SpatialFieldView> spatial_fields;
    std::vector<CurvePathSourceView> curve_paths;
    std::vector<RoadSourceView> road_sources;
    std::vector<SweepSourceView> sweep_sources;
    std::vector<SignTextSourceView> sign_text_sources;
    std::vector<DecalPlacementView> decal_placements;
    std::vector<BiologicalAuthoringSourceView> biological_sources;
    std::vector<SourceAssetView> source_assets;
    std::size_t source_asset_tombstone_count = 0U;
    std::vector<project::TextureSourceRecord> texture_sources;
    std::vector<render::MaterialAsset> materials;
    std::vector<MaterialGraphView> material_graphs;
    std::vector<MaterialGraphBindingView> material_graph_bindings;
    std::vector<project::MaterialRegionKey> material_regions;
    std::vector<project::MaterialRegionAssignment> material_assignments;
    project::PresentationCatalog presentation_catalog;
    project::ProjectAuthoringStandards authoring_standards;
    EngineeringAuthoringView engineering;
    ConditionAuthoringView condition;
};

enum class RecoveryInspectionState {
    unavailable,
    clean,
    pending,
    blocked,
};

struct RecoveryJournalEntry {
    core::Revision revision_before;
    core::Revision revision_after;
    std::string event_type;
    std::string operation;
    std::optional<OperationSource> source;
    std::string provenance_id;
};

// Read-only startup evidence. Inspection never mutates the project, journal,
// command history, or in-memory application state. `pending` means the
// journal is ahead of the saved project (or the project file is missing), so a
// future explicit recovery decision may be offered. `blocked` means the
// durable evidence is malformed or semantically inconsistent and must not be
// presented as recoverable state.
struct RecoveryInspection {
    std::filesystem::path project_path;
    std::filesystem::path journal_path;
    RecoveryInspectionState state = RecoveryInspectionState::unavailable;
    std::optional<core::Revision> project_revision;
    core::Revision durable_revision;
    std::size_t journal_entry_count = 0U;
    std::vector<RecoveryJournalEntry> journal_entries;
    std::optional<core::Diagnostic> diagnostic;

    [[nodiscard]] core::Result<void> validate() const;
};

struct AffectedSet {
    std::vector<scene::ObjectId> objects;
    std::vector<geometry::VertexId> vertices{};
    std::vector<geometry::EdgeId> edges;
    std::vector<geometry::FaceId> faces;
    // Mesh identities can remain relevant after their scene objects are
    // detached or removed by a governed command.
    std::vector<std::uint64_t> mesh_assets{};
};

struct ParameterPayload {
    std::optional<core::Transform> transform;
    std::optional<double> distance;
    std::optional<core::Vec3d> position;
    std::optional<bool> remove_orphaned_vertices;
    std::optional<double> factor;
    std::optional<geometry::EdgeId> support_edge;
    std::optional<std::uint32_t> segments;
    std::optional<core::Vec3d> normal;
    std::optional<bool> edge_sharp;
    std::optional<double> bevel_profile{};
    std::optional<bool> preserve_face_deletion_attributes{};
};

// What opening an older-schema project did. A file this build can rewrite
// is upgraded on open: its exact original bytes are kept at backup_path and
// the project is saved at to_schema. A linked CONDITION scene is not
// rewritten on open, because its companions are bound to the file, and an
// open with upgrade_older_schema off leaves the file as it is; both are
// upgraded in memory only and file_rewritten stays false.
struct ProjectUpgradeReceipt {
    std::uint32_t from_schema = 0U;
    std::uint32_t to_schema = 0U;
    bool file_rewritten = false;
    std::filesystem::path backup_path;
};

// One sentence for the person who opened the project.
[[nodiscard]] std::string project_upgrade_summary(const ProjectUpgradeReceipt& upgrade);

struct DispatchReceipt {
    std::string action;
    core::Revision revision_before;
    core::Revision revision_after;
    bool document_changed = false;
    OperationId operation_id = 0U;
    OperationSource source = OperationSource::human;
    std::string provenance_id;
    AffectedSet affected;
    std::optional<ParameterPayload> parameters;
    std::vector<core::Diagnostic> warnings;
    // Set only when an opted-in open applied automatic startup recovery from
    // the durable journal; that receipt carries OperationSource::recovery so
    // callers can surface the automatic provenance like explicit recovery.
    bool automatic_recovery_applied = false;
    // Set only when an open read a project written with an older schema.
    std::optional<ProjectUpgradeReceipt> project_upgrade{};
};

struct NewProjectAction {
    std::string name{};
    bool discard_dirty = false;
};

struct OpenProjectOptions {
    // Opt-in automatic startup recovery. When inspection reports `pending`,
    // the open applies the latest verified snapshot-bearing journal entry
    // through the same replay path as the explicit recovery action; any other
    // state keeps the existing open behavior.
    bool auto_recover = false;
    // An older-schema project is upgraded on open: a backup of the original
    // is kept beside it and the current schema is saved. Turn this off for
    // reads that must leave the file untouched; the project is then upgraded
    // in memory only, and the file changes on the next save.
    bool upgrade_older_schema = true;
};

struct OpenProjectAction {
    OpenProjectAction() = default;
    OpenProjectAction(
        std::filesystem::path project_path,
        bool discard = false,
        OpenProjectOptions open_options = {})
        : path(std::move(project_path)),
          discard_dirty(discard),
          options(open_options) {}

    std::filesystem::path path;
    bool discard_dirty = false;
    OpenProjectOptions options;
};

struct RecoverProjectAction {
    std::filesystem::path path;
    bool discard_dirty = false;
};

struct SaveProjectAction {
    std::optional<std::filesystem::path> path;
    // Linked saves publish to a new directory. Standard .carto saves ignore it.
    std::optional<std::filesystem::path> linked_output_directory = {};
    std::string linked_human_reason = {};
    std::stop_token linked_stop = {};
    // Import/create callers can refuse an existing project or journal under
    // the same writer lease used for save. Ordinary Save/Save As is unchanged.
    bool require_new_target = false;
    // Writes an uncompressed copy to `path` for tools that predate compressed
    // projects. The session keeps its own file, journal and unsaved state.
    bool uncompressed_copy = false;
};

struct SetWorkspaceAction {
    WorkspaceState workspace;
};

struct SetSelectionModeAction {
    editor::SelectionMode mode;
};

struct ConvertSelectionAction {
    editor::SelectionMode mode;
};

struct ExpandSelectionAction {
    editor::SelectionExpansion expansion;
};

struct SelectShortestPathAction {
    geometry::VertexId goal;
    std::optional<scene::ObjectId> owner = std::nullopt;
    bool by_length = false;
};

struct SelectObjectAction {
    scene::ObjectId object;
    editor::SelectionOperation operation = editor::SelectionOperation::replace;
};

struct SelectVertexAction {
    scene::ObjectId object;
    geometry::VertexId vertex;
    editor::SelectionOperation operation = editor::SelectionOperation::replace;
};

struct SelectFaceAction {
    scene::ObjectId object;
    geometry::FaceId face;
    editor::SelectionOperation operation = editor::SelectionOperation::replace;
};

struct SelectFaceBatchAction {
    static constexpr std::size_t kMaxFaces = 65'536U;
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    std::vector<geometry::FaceId> faces;
};

struct SelectEdgeAction {
    scene::ObjectId object;
    geometry::EdgeId edge;
    editor::SelectionOperation operation = editor::SelectionOperation::replace;
};

struct SetObjectTransformAction {
    scene::ObjectId object;
    core::Transform transform;
    std::optional<core::Revision> expected_project_revision;
};

struct ModuleSnapAnchor {
    scene::ObjectId object;
    std::uint64_t mesh_asset;
    core::Revision mesh_revision;
    std::variant<geometry::VertexId, geometry::EdgeId, geometry::FaceId> element;
    std::optional<geometry::EdgeId> boundary_edge{};
};

enum class ModuleSnapMode { position, align_orientation, align_face_edges, mate_face_edges };

struct SnapModuleAnchorsAction {
    ModuleSnapAnchor moving;
    ModuleSnapAnchor target;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
    ModuleSnapMode mode = ModuleSnapMode::position;
    bool attach_to_target = false;
    bool keep_mate = false;
};

struct DetachModuleAction {
    scene::ObjectId module;
    scene::ObjectId expected_parent;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
};

struct RefreshChildModuleMatesAction {
    scene::ObjectId target;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
    bool include_descendants{false};
};

struct ModuleSnapBoundaryPreview {
    std::array<core::Vec3d, 2U> moving;
    std::array<core::Vec3d, 2U> proposed;
    std::array<core::Vec3d, 2U> target;
};

struct ModuleSnapReview {
    core::Vec3d moving_world;
    core::Vec3d target_world;
    core::Transform proposed_local;
    std::optional<double> rotation_radians{};
    std::optional<ModuleSnapBoundaryPreview> boundary{};
    std::optional<scene::ObjectId> proposed_parent{};
};

struct ChildModuleMateReview {
    scene::ObjectId module;
    ModuleSnapReview placement;
    bool moves{false};
    bool moves_with_parent{false};
};

struct InvokeToolAction {
    std::string tool_id;
    editor::ToolArguments arguments;
};

struct RepeatLastToolAction {};

struct MeshCleanupOptions {
    static constexpr std::size_t kMaxCandidates = 4096U;
    static constexpr std::size_t kMaxCandidatePairChecks = 1'000'000U;
    static constexpr std::size_t kMaxMergedVertices = 4096U;
    static constexpr std::size_t kMaxRemovedFaces = 64U;
    static constexpr std::size_t kMaxMeshElements = 100'000U;
    double merge_distance = 1.0e-6;
    std::size_t max_candidates = kMaxCandidates;
    std::size_t max_candidate_pair_checks = kMaxCandidatePairChecks;
    std::size_t max_merged_vertices = kMaxMergedVertices;
    std::size_t max_removed_faces = kMaxRemovedFaces;
};

// Read-only, revision-bound findings that can be displayed for human review.
// Findings do not authorize cleanup mutation; edits still need a separate
// explicit review and commit path.
struct MeshCleanupDisconnectedVertexFan {
    geometry::VertexId vertex;
    std::vector<std::vector<geometry::FaceId>> face_components;

    [[nodiscard]] bool operator==(const MeshCleanupDisconnectedVertexFan&) const = default;
};

struct MeshCleanupBoundaryEdgeComponent {
    // Edge-connected through shared endpoint vertex IDs. A point-touch can
    // join otherwise distinct boundary loops; junctions are exposed below.
    std::vector<geometry::EdgeId> edges;
    std::vector<geometry::VertexId> endpoints;
    std::vector<geometry::VertexId> junctions;
    bool closed_loop = false;
    // Sorted unique faces adjacent to this component's boundary edges.
    std::vector<geometry::FaceId> incident_faces;

    [[nodiscard]] bool operator==(const MeshCleanupBoundaryEdgeComponent&) const = default;
};

struct MeshCleanupCollinearFaceCorner {
    geometry::FaceId face;
    geometry::VertexId previous;
    geometry::VertexId corner;
    geometry::VertexId next;

    [[nodiscard]] bool operator==(const MeshCleanupCollinearFaceCorner&) const = default;
};

// A corner omitted from the collinearity decision. Flags describe each
// incident edge independently; neither finding authorizes a topology edit.
struct MeshCleanupUnmeasurableFaceCorner {
    geometry::FaceId face;
    geometry::VertexId previous;
    geometry::VertexId corner;
    geometry::VertexId next;
    bool incoming_coincident = false;
    bool outgoing_coincident = false;
    bool incoming_nonfinite = false;
    bool outgoing_nonfinite = false;

    [[nodiscard]] bool operator==(const MeshCleanupUnmeasurableFaceCorner&) const = default;
};

struct MeshCleanupNonPlanarFace {
    geometry::FaceId face;
    // Maximum normalized distance from a deterministic plane through the
    // first vertex, first nonzero edge and strongest later normalized cross
    // product, as a sine-like residual.
    double maximum_relative_deviation = 0.0;

    [[nodiscard]] bool operator==(const MeshCleanupNonPlanarFace&) const = default;
};

struct MeshCleanupTriangleShape {
    geometry::FaceId face;
    // 2*sqrt(3)*twice_area/sum(edge_length_squared), in (0, 1].
    // This is a dimensionless shape measurement, not an error verdict.
    double score = 0.0;

    [[nodiscard]] bool operator==(const MeshCleanupTriangleShape&) const = default;
};

// A source attribute value that points at a topologically unreferenced
// vertex. Non-vertex domains cannot be removed as part of a vertex batch.
struct MeshCleanupOrphanReference {
    geometry::VertexId target;
    std::string layer_id;
    attributes::AttributeDomain domain = attributes::AttributeDomain::vertex;
    std::size_t value_index = 0U;
    std::optional<geometry::VertexId> source_vertex;
};

struct MeshCleanupDuplicateFaceDetail {
    bool reversed_from_first = false;
    std::optional<std::uint32_t> material_slot;
};

struct MeshCleanupIssueReport {
    std::uint64_t project_generation = 0U;
    core::Revision project_revision;
    scene::ObjectId object;
    std::uint64_t mesh_asset = 0U;
    core::Revision mesh_revision;
    assets::Sha256Digest source_digest;
    // Open edge identities. Boundary edges may be intentional on an open
    // surface; this read-only finding does not imply a repair is required.
    std::vector<geometry::EdgeId> boundary_edges;
    std::vector<geometry::VertexId> unreferenced_vertices;
    std::vector<MeshCleanupOrphanReference> orphan_references;
    // False means the bounded attribute scan was truncated; the recorded
    // references must not be treated as a complete dependency graph.
    bool orphan_reference_scan_complete = true;
    // Distinct IDs at identical finite positions, grouped and ordered by the
    // lowest stable VertexId. Coincidence is diagnostic evidence, not a weld.
    std::vector<std::vector<geometry::VertexId>> coincident_vertex_groups;
    // Each exact cycle group is ordered by stable FaceId; rotation and winding
    // do not affect whether two face loops belong to the same group.
    std::vector<std::vector<geometry::FaceId>> duplicate_face_groups;
    // Each detail compares winding to the lowest stable FaceId in its group.
    std::map<geometry::FaceId, MeshCleanupDuplicateFaceDetail> duplicate_face_details;
    std::optional<std::string> duplicate_face_material_layer;
    std::string duplicate_face_material_issue;
    // Incident faces separated into edge-connected components at one vertex.
    // A point contact can be intentional and this finding does not authorize a split.
    std::vector<MeshCleanupDisconnectedVertexFan> disconnected_vertex_fans;
    // Whole-mesh face components connected by shared topological edges.
    // Separate shells may be intentional; this finding is read-only.
    std::vector<std::vector<geometry::FaceId>> disconnected_face_components;
    // Boundary edges grouped by shared endpoint IDs. These are diagnostic
    // summaries only; open boundaries may be intentional.
    std::vector<MeshCleanupBoundaryEdgeComponent> boundary_edge_components;
    // Exact collinear consecutive positions where the middle corner lies
    // between its neighbors. This does not authorize dropping authored data.
    std::vector<MeshCleanupCollinearFaceCorner> collinear_face_corners;
    // Consecutive coincident positions or unrepresentable edge differences
    // prevent the collinearity scan from classifying these corners.
    std::vector<MeshCleanupUnmeasurableFaceCorner> unmeasurable_face_corners;
    // N-gons with a measurable normalized out-of-plane residual beyond the
    // arithmetic tolerance. This finding does not authorize triangulation.
    std::vector<MeshCleanupNonPlanarFace> nonplanar_faces;
    // N-gons omitted from planarity classification when finite edge
    // subtraction or the reference plane could not be measured safely.
    std::vector<geometry::FaceId> unmeasurable_planarity_faces;
    // Triangle faces only, sorted by ascending score then stable face ID.
    // Polygons are not triangulated for this diagnostic.
    std::vector<MeshCleanupTriangleShape> triangle_shapes;
    // Triangle faces for which the scaled measurement cannot be computed.
    std::vector<geometry::FaceId> unmeasurable_triangle_shapes;
};

// Ephemeral human review of one exact merge proposal. This cannot be
// manufactured from caller-authored patch bytes or copied into a second token.
class MeshCleanupReview final {
public:
    MeshCleanupReview(const MeshCleanupReview&) = delete;
    MeshCleanupReview& operator=(const MeshCleanupReview&) = delete;
    MeshCleanupReview(MeshCleanupReview&&) noexcept = default;
    MeshCleanupReview& operator=(MeshCleanupReview&&) noexcept = default;
    [[nodiscard]] bool active() const noexcept { return active_ != nullptr; }
    void cancel() noexcept { active_.reset(); }
    [[nodiscard]] std::uint64_t project_generation() const { return project_generation_; }
    [[nodiscard]] core::Revision project_revision() const { return project_revision_; }
    [[nodiscard]] scene::ObjectId object() const { return object_; }
    [[nodiscard]] std::uint64_t mesh_asset() const { return mesh_asset_; }
    [[nodiscard]] core::Revision mesh_revision() const { return mesh_revision_; }
    [[nodiscard]] const assets::Sha256Digest& source_digest() const { return source_digest_; }
    [[nodiscard]] const assets::Sha256Digest& result_digest() const { return result_digest_; }
    [[nodiscard]] const MeshCleanupOptions& options() const { return options_; }
    [[nodiscard]] const std::vector<geometry::VertexId>& candidates() const { return candidates_; }
    [[nodiscard]] const geometry::TopologyEditReceipt& receipt() const { return receipt_; }
    [[nodiscard]] const std::vector<geometry::FaceId>& modified_faces() const { return modified_faces_; }

private:
    friend class ApplicationSession;
    MeshCleanupReview() = default;
    std::unique_ptr<bool> active_ = std::make_unique<bool>(true);
    std::weak_ptr<const std::uint8_t> session_identity_;
    std::uint64_t project_generation_ = 0U;
    core::Revision project_revision_;
    scene::ObjectId object_;
    std::uint64_t mesh_asset_ = 0U;
    core::Revision mesh_revision_;
    assets::Sha256Digest source_digest_;
    assets::Sha256Digest result_digest_;
    MeshCleanupOptions options_;
    std::vector<geometry::VertexId> candidates_;
    geometry::TopologyEditReceipt receipt_;
    std::vector<geometry::FaceId> modified_faces_;
};

struct UnreferencedVertexRemovedAttribute {
    geometry::VertexId vertex;
    std::string layer_id;
    attributes::AttributeType type;
    attributes::AttributeValue value;
};

// Single-use human review for explicit removal of unreferenced vertices.
class UnreferencedVertexRemovalReview final {
public:
    UnreferencedVertexRemovalReview(const UnreferencedVertexRemovalReview&) = delete;
    UnreferencedVertexRemovalReview& operator=(const UnreferencedVertexRemovalReview&) = delete;
    UnreferencedVertexRemovalReview(UnreferencedVertexRemovalReview&&) noexcept = default;
    UnreferencedVertexRemovalReview& operator=(UnreferencedVertexRemovalReview&&) noexcept = default;
    [[nodiscard]] bool active() const noexcept { return active_ != nullptr; }
    void cancel() noexcept { active_.reset(); }
    [[nodiscard]] std::uint64_t project_generation() const { return project_generation_; }
    [[nodiscard]] core::Revision project_revision() const { return project_revision_; }
    [[nodiscard]] scene::ObjectId object() const { return object_; }
    [[nodiscard]] std::uint64_t mesh_asset() const { return mesh_asset_; }
    [[nodiscard]] core::Revision mesh_revision() const { return mesh_revision_; }
    [[nodiscard]] const std::vector<geometry::VertexId>& vertices() const { return vertices_; }
    [[nodiscard]] const assets::Sha256Digest& source_digest() const { return source_digest_; }
    [[nodiscard]] const assets::Sha256Digest& result_digest() const { return result_digest_; }
    [[nodiscard]] const geometry::TopologyEditReceipt& receipt() const { return receipt_; }
    [[nodiscard]] const std::vector<UnreferencedVertexRemovedAttribute>& removed_attributes() const {
        return removed_attributes_;
    }
private:
    friend class ApplicationSession;
    UnreferencedVertexRemovalReview() = default;
    std::unique_ptr<bool> active_ = std::make_unique<bool>(true);
    std::weak_ptr<const std::uint8_t> session_identity_;
    std::uint64_t project_generation_ = 0U;
    core::Revision project_revision_;
    scene::ObjectId object_;
    std::uint64_t mesh_asset_ = 0U;
    core::Revision mesh_revision_;
    assets::Sha256Digest source_digest_;
    assets::Sha256Digest result_digest_;
    std::vector<geometry::VertexId> vertices_;
    std::vector<UnreferencedVertexRemovedAttribute> removed_attributes_;
    geometry::TopologyEditReceipt receipt_;
};

// Re-evaluates the previous tool with a complete replacement argument set.
// The tool identity and authoring selection remain revision-bound session state.
struct AdjustLastToolAction {
    editor::ToolArguments arguments;
};

struct CreateBoxAction {
    std::string object_name;
    core::Vec3d size{1.0, 1.0, 1.0};
};

struct CreatePlaneAction {
    std::string object_name;
    double width = 1.0;
    double depth = 1.0;
};

struct CreatePanelWithOpeningAction {
    std::string object_name;
    geometry::PanelOpeningParameters parameters;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
};

struct CreateSolidStairAction {
    std::string object_name;
    geometry::SolidStairParameters parameters;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
};

struct CreateSketchPadAction {
    std::string object_name;
    geometry::DimensionedSketch sketch;
    double depth;
    bool generate_uv;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
    bool keep_recipe = false;
    std::optional<geometry::SketchRevolveOptions> revolve;
};

struct RegenerateSketchPadAction {
    scene::ObjectId object;
    eval::NodeId expected_recipe;
    assets::Sha256Digest expected_mesh_digest;
    geometry::DimensionedSketch sketch;
    double depth;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
    std::vector<geometry::SketchPadCut> cuts;
    std::optional<geometry::SketchRevolveOptions> revolve;
    std::optional<assets::Sha256Digest> expected_candidate_digest{};
    std::optional<assets::Sha256Digest> expected_recipe_digest{};

    friend bool operator==(const RegenerateSketchPadAction&, const RegenerateSketchPadAction&) = default;
};

struct SketchPadRegenerationReview {
    assets::Sha256Digest candidate_digest;
    std::size_t face_count{0U};
    std::size_t edge_count{0U};
    std::vector<std::array<core::Vec3d, 2U>> edges_world;
    assets::Sha256Digest recipe_digest{};
};

struct MirrorMeshCopyAction {
    scene::ObjectId source;
    std::uint64_t source_mesh;
    core::Revision mesh_revision;
    geometry::MeshMirrorAxis axis;
    double local_plane;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;
    assets::Sha256Digest reviewed_mesh_digest{};
};

struct StaticMeshCopyBasis {
    scene::ObjectId source;
    std::uint64_t source_mesh;
    core::Revision mesh_revision;
    std::uint64_t expected_project_generation;
    core::Revision expected_project_revision;

    [[nodiscard]] bool operator==(const StaticMeshCopyBasis&) const noexcept = default;
};

struct SubdivideMeshCopyAction {
    StaticMeshCopyBasis basis;
    geometry::SubdivisionOptions options;
    assets::Sha256Digest reviewed_mesh_digest{};
};

struct StaticMeshCopyReview {
    assets::Sha256Digest result_digest;
    std::size_t face_count{};
    std::size_t edge_count{};
    std::vector<std::array<core::Vec3d, 2U>> edges_world;
};

struct UvIslandCopyAction {
    static constexpr std::size_t kMaxSourceCorners = 262'144U;
    StaticMeshCopyBasis basis;
    attributes::UvSetId uv_set{};
    geometry::FaceId seed;
    assets::Sha256Digest reviewed_mesh_digest{};
};

struct UvIslandCopyReview {
    StaticMeshCopyReview mesh;
    std::vector<geometry::FaceId> faces;
};

struct BridgeBoundaryCopyAction {
    StaticMeshCopyBasis basis;
    geometry::EdgeId first;
    geometry::EdgeId second;
    geometry::BoundaryBridgeOptions options;
    assets::Sha256Digest reviewed_mesh_digest{};
    bool check_scene_meshes = false;
};

struct BoundaryBridgeReview {
    assets::Sha256Digest result_digest{};
    std::vector<std::vector<core::Vec3d>> panels_world;
    std::vector<std::vector<std::array<core::Vec3d, 3U>>> panel_triangles_world;
    std::size_t first_loop_edges{};
    std::size_t second_loop_edges{};
    std::size_t resolved_offset{};
    std::optional<core::Vec2d> strip_uv_extent;
    std::optional<std::uint32_t> strip_udim_tile;
    std::optional<geometry::BoundaryBridgeRealization::StripUvPreview> strip_uv_preview;
};

struct BooleanMeshOperand {
    scene::ObjectId object;
    std::uint64_t mesh;
    core::Revision mesh_revision;
};

struct BooleanMeshCopyAction {
    static constexpr std::size_t kMaxCutters = 16U;
    StaticMeshCopyBasis target;
    scene::ObjectId cutter;
    std::uint64_t cutter_mesh;
    core::Revision cutter_mesh_revision;
    std::uint32_t cut_material_region = 0U;
    geometry::MeshBooleanOperation operation = geometry::MeshBooleanOperation::subtract;
    // Applied in order after the first cutter. Only subtraction has a batch
    // form. Every operand is pinned to the same project snapshot as target.
    std::vector<BooleanMeshOperand> additional_cutters{};
    assets::Sha256Digest reviewed_mesh_digest{};
    bool merge_coplanar_faces = false;
};

struct BooleanMeshCopyReview {
    struct Operand {
        std::size_t face_count{0U};
        std::size_t mixed_face_count{0U};
        std::size_t edge_count{0U};
        std::vector<std::array<core::Vec3d, 2U>> edges_world;
    };
    assets::Sha256Digest result_digest;
    std::size_t face_count{0U};
    std::size_t edge_count{0U};
    std::vector<std::array<core::Vec3d, 2U>> edges_world;
    std::size_t merged_planar_edges = 0U;
    // Target first, then each second operand in the admitted recipe order.
    std::vector<Operand> operands;
};

using SubtractMeshCopyAction = BooleanMeshCopyAction;

struct KnifeFaceStripAction {
    static constexpr std::size_t max_faces = 16U;
    StaticMeshCopyBasis basis;
    std::vector<geometry::FaceId> faces;
    geometry::EdgeId entry;
    geometry::EdgeId exit;
    // Each crossing runs from the edge's stable first endpoint.
    double fraction = 0.5;
    std::map<geometry::EdgeId, double> crossing_fractions;
    std::map<geometry::FaceId, std::vector<core::Vec3d>> face_waypoints;
    geometry::KnifeInteriorTransferPolicy interior_transfer = geometry::KnifeInteriorTransferPolicy::typed_defaults;
};

struct KnifeFaceStripReview {
    std::vector<geometry::FaceId> route;
    std::vector<geometry::EdgeId> entry_edges;
    std::vector<geometry::EdgeId> exit_edges;
    std::vector<geometry::EdgeId> shared_edges;
    std::map<geometry::EdgeId, std::pair<geometry::VertexId, geometry::VertexId>> crossing_vertices;
    std::vector<core::Vec3d> world_path;
};

struct CreateMeshObjectAction {
    std::string object_name;
    geometry::EditableMesh mesh;
    std::optional<assets::SourceImportRecord> source_record = std::nullopt;
    std::optional<core::Revision> expected_project_revision = std::nullopt;
};

// Session-bound, single-use human review for caller-supplied plugin geometry.
// Provider identity is a claim; the review never authenticates a process.
class PluginGeometryReview final {
public:
    PluginGeometryReview(const PluginGeometryReview&) = delete;
    PluginGeometryReview& operator=(const PluginGeometryReview&) = delete;
    PluginGeometryReview(PluginGeometryReview&&) noexcept = default;
    PluginGeometryReview& operator=(PluginGeometryReview&&) noexcept = default;
    [[nodiscard]] bool active() const noexcept { return active_ != nullptr; }
    void cancel() noexcept { active_.reset(); }
    [[nodiscard]] const geometry::EditableMesh& mesh() const noexcept { return mesh_; }
    [[nodiscard]] const std::string& object_name() const noexcept { return object_name_; }
    [[nodiscard]] const std::string& claimed_provider_id() const noexcept { return provider_id_; }
    [[nodiscard]] providers::Version claimed_provider_version() const noexcept { return provider_version_; }
    [[nodiscard]] const std::string& request_id() const noexcept { return request_id_; }
    [[nodiscard]] const assets::Sha256Digest& request_digest() const noexcept { return request_digest_; }
    [[nodiscard]] const assets::Sha256Digest& result_digest() const noexcept { return result_digest_; }
    [[nodiscard]] const assets::Sha256Digest& mesh_digest() const noexcept { return mesh_digest_; }
    [[nodiscard]] std::uint64_t project_generation() const noexcept { return project_generation_; }
    [[nodiscard]] core::Revision project_revision() const noexcept { return project_revision_; }
    [[nodiscard]] const std::string& source_namespace() const noexcept { return source_namespace_; }
    [[nodiscard]] const std::filesystem::path& project_path() const noexcept { return project_path_; }
private:
    friend class ApplicationSession;
    PluginGeometryReview() = default;
    std::unique_ptr<bool> active_ = std::make_unique<bool>(true);
    std::weak_ptr<const std::uint8_t> session_identity_;
    std::uint64_t project_generation_ = 0U;
    core::Revision project_revision_{};
    std::string source_namespace_{};
    std::filesystem::path project_path_{};
    geometry::EditableMesh mesh_{};
    std::string object_name_{};
    std::string provider_id_{};
    providers::Version provider_version_{};
    std::string request_id_{};
    assets::Sha256Digest request_digest_{};
    assets::Sha256Digest result_digest_{};
    assets::Sha256Digest mesh_digest_{};
};

// Source and every embedded image must already be in this saved project's
// content-addressed blob store. The action never reads an external URI.
struct ImportGltfSceneAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    std::string expected_source_namespace;
    std::string source_identity;
    core::Revision expected_source_generation;
    assets::Sha256Digest source_digest;
    bool rights_confirmed = false;
    std::string justification;
    bool allow_default_material_projection = false;
    // Total logical RGBA8 image validation work, not resident memory.
    std::uint64_t max_image_decode_work_bytes = 1024ULL * 1024ULL * 1024ULL;
};

// Canonical digest for the geometry domain imported by Cartographer's native
// OBJ/PLY/STL providers. Attributes and presentation data are intentionally
// excluded until those importers preserve them.
[[nodiscard]] assets::Sha256Digest canonical_mesh_geometry_digest(
    const geometry::EditableMesh& mesh);
[[nodiscard]] core::Result<std::optional<assets::Sha256Digest>>
canonical_mesh_material_region_digest(const geometry::EditableMesh& mesh);

// Appends one deterministic point stroke to the currently selected vertex's
// project-bound SculptStack. The UI snapshot generation and revision are
// rechecked before authoring and only the human command boundary may apply
// this action.
struct AppendSculptStrokeAction {
    core::Revision expected_project_revision;
    production::SculptStrokeMode mode = production::SculptStrokeMode::add;
    double radius = 0.25;
    double strength = 0.05;
    std::uint64_t expected_project_generation = 0U;
    production::SculptSymmetryMode symmetry = production::SculptSymmetryMode::none;
    std::uint32_t radial_symmetry_count = 4U;
    core::Vec3d symmetry_axis_local{1.0, 0.0, 0.0};
};

// Commits samples captured against a viewport generation/revision snapshot.
// Each sample must carry a stable source-surface anchor that resolves against
// the current mesh.
struct AppendSculptSurfaceStrokeAction {
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t mesh_asset = 0U;
    production::SculptStrokeMode mode = production::SculptStrokeMode::add;
    double radius = 0.25;
    double strength = 0.05;
    std::vector<production::SculptStrokeSample> samples;
    std::uint64_t expected_project_generation = 0U;
    production::SculptSymmetryMode symmetry = production::SculptSymmetryMode::none;
    std::uint32_t radial_symmetry_count = 4U;
    core::Vec3d symmetry_axis_local{1.0, 0.0, 0.0};
};

// Updates one layer on the currently selected mesh. Layer edits are
// revision-bound project mutations and may only enter through the human path.
struct SetSculptLayerVisibilityAction {
    core::Revision expected_project_revision;
    std::uint64_t mesh_asset = 0U;
    std::string layer_identity;
    bool visible = true;
    std::uint64_t expected_project_generation = 0U;
};

struct SetSculptLayerWeightAction {
    core::Revision expected_project_revision;
    std::uint64_t mesh_asset = 0U;
    std::string layer_identity;
    double weight = 1.0;
    std::uint64_t expected_project_generation = 0U;
};

// `target_index` is the final zero-based position in the authored stack.
struct MoveSculptLayerAction {
    core::Revision expected_project_revision;
    std::uint64_t mesh_asset = 0U;
    std::string layer_identity;
    std::size_t target_index = 0U;
    std::uint64_t expected_project_generation = 0U;
};

// Creates a source-bound garment with one panel covering the selected mesh.
// Fabric values are explicit authored inputs, not measured material properties.
struct CreateGarmentSourceAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    std::string garment_identity;
    production::GarmentFabricIntent fabric;
};

struct SetGarmentFabricAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    production::GarmentFabricIntent fabric;
};

struct DetachGarmentClothReceiptAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    assets::Sha256Digest expected_receipt_digest;
    bool confirmed = false;
};

// Human-authored mesh-local collision proxy; no simulated fit is implied.
struct SetGarmentCollisionCapsuleAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    production::GarmentCollisionCapsule capsule;
    bool expect_existing = false;
    bool remove = false;
};

// Human edit of one pin in an existing source-bound garment. Target coordinates
// are in the garment mesh's local frame; no solved cloth state is implied.
struct SetGarmentPinAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    geometry::VertexId vertex;
    std::string pin_identity;
    core::Vec3d target_position;
    double compliance = 0.0;
    bool remove = false;
};

// Authored semantic anchor, not a resolved body target or solved cloth state.
struct SetGarmentAttachmentAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    geometry::VertexId vertex;
    std::string attachment_identity;
    std::string target_identity;
    core::Vec3d target_position;
    double compliance = 0.0;
    bool remove = false;
};

// Default: move a reviewed proper subset into a new panel. Explicit existing
// destination mode may remove the source identity only with a whole-panel
// selection and remove_source_if_empty confirmation. Rename changes the
// reviewed panel identity and retains its faces.
struct SplitGarmentPanelAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::string source_panel_identity;
    std::string new_panel_identity;
    std::vector<geometry::FaceId> faces;
    bool move_to_existing = false;
    bool remove_source_if_empty = false;
    bool rename_panel = false;
};

struct SelectGarmentPanelFacesAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::string panel_identity;
};

struct SelectGarmentSeamEdgesAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::string seam_identity;
};

struct SelectGarmentAnchorVertexAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::string anchor_identity;
};

struct SelectGarmentPatternVertexAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::string panel_identity;
    geometry::FaceId face;
    geometry::VertexId vertex;
};

struct ApplySkinWeightPaintAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    geometry::VertexId vertex;
    std::string rig_identity;
    core::Revision expected_record_revision;
    weights::PaintedWeightCandidate candidate;
};

struct ApplySkinWeightStrokeAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::string rig_identity;
    core::Revision expected_record_revision;
    assets::Sha256Digest expected_record_digest;
    weights::SourceVertexPaintStroke stroke;
    std::vector<assets::Sha256Digest> expected_receipts;
};

// The target identity selects pin-to-attachment conversion. A missing target
// explicitly converts a semantic attachment to a pin.
struct ConvertGarmentAnchorAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    geometry::VertexId vertex;
    std::string anchor_identity;
    std::optional<std::string> attachment_target_identity;
};

struct UpgradeGarmentSourceAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    std::uint64_t expected_mesh_asset = 0U;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    bool confirmed = false;
};

// Add one explicit correspondence between two disjoint boundary edges.
// `reverse_second` chooses which endpoints pair; no fit is inferred.
struct AddGarmentSeamAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    geometry::EdgeId first_edge;
    geometry::EdgeId second_edge;
    std::string seam_identity;
    bool reverse_second = false;
    double compliance = 0.0;
};

// Explicit pairing of two selected open boundary chains of equal length.
struct AddGarmentSeamChainsAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::vector<geometry::EdgeId> edges;
    std::string seam_identity;
    bool reverse_second = false;
    double compliance = 0.0;
};

struct EditGarmentSeamAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    core::Revision expected_mesh_revision;
    assets::Sha256Digest expected_garment_digest;
    std::vector<geometry::EdgeId> edges;
    std::string seam_identity;
    double compliance = 0.0;
    bool remove = false;
    bool reverse_pairing = false;
};

// Duplicates only an authored mesh instance. The new root object retains the
// source mesh asset identity; it does not copy geometry or hierarchy state.
struct DuplicateMeshInstanceAction {
    scene::ObjectId source;
    std::string object_name;
    core::Vec3d local_translation_offset{};
};

// Duplicates one authored mesh instance into a bounded batch of new root
// objects that all reference the source mesh asset. Every placement carries
// an explicit finite local translation offset; the batch is validated and
// commits atomically through the same undoable, journaled history path.
struct DuplicateMeshInstanceBatchAction {
    scene::ObjectId source;
    std::vector<editor::MeshInstanceBatchInstance> instances;
    // A current human-reviewed array may change the parent's child set.
    std::optional<core::Revision> expected_hierarchy_revision{};
};

// Commits only the exact current field-driven preview and a matching native
// botanical mesh source. ApplicationSession recomputes the preview and checks
// project/source revisions before admitting the single undoable batch.
struct CreatePlantScatterBatchAction {
    core::Revision expected_project_revision;
    condition::Id recipe_id = 0U;
    assets::Sha256Digest expected_preview_digest;
    scene::ObjectId botanical_source_object;
};

struct ImportEngineeringFixtureAction {};
struct ImportEngineeringAuthoringAction { std::string serialized_document; };
struct ImportEngineeringBomCsvAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::string locator;
    std::string csv_bytes;
};
struct ImportEngineeringRequirementCsvAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::string locator;
    std::string csv_bytes;
};
struct ImportEngineeringPathResultAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::string result_bytes;
};
struct AttachEngineeringEvidenceAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    engineering::SourceKind kind = engineering::SourceKind::drawing;
    std::string locator;
    std::string source_bytes;
};
struct CreateEngineeringRequirementAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::uint64_t source_id = 0U;
    std::vector<std::uint64_t> topology_ids;
    engineering::RequirementKind kind = engineering::RequirementKind::dimensional_distance;
    double nominal = 0.0;
    double plus = 0.0;
    double minus = 0.0;
    std::string unit = "millimeters";
    std::uint32_t source_page = 0U;
    std::string source_section;
    std::string source_callout;
    std::string original_text;
    std::string acceptance_rule;
};
enum class RequirementReviewDecision : std::uint8_t { verify, correct, reject };
struct ReviewEngineeringRequirementAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    engineering::Id requirement_id = 0U;
    RequirementReviewDecision decision = RequirementReviewDecision::verify;
    engineering::RequirementKind corrected_kind = engineering::RequirementKind::dimensional_distance;
    double corrected_nominal = 0.0;
    double corrected_plus = 0.0;
    double corrected_minus = 0.0;
    std::string corrected_unit;
    std::string corrected_acceptance_rule;
    std::string justification;
};
struct CreateEngineeringCharacteristicAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::uint64_t requirement_id = 0U;
    engineering::InspectionKind kind = engineering::InspectionKind::point_measurement;
    engineering::SensorConstraint sensor;
    engineering::CoverageConstraint coverage;
    engineering::AccessConstraint access;
    std::uint32_t priority = 0U;
};
struct CreateEngineeringTargetAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::uint64_t characteristic_id = 0U;
    std::uint64_t source_topology_id = 0U;
    core::Transform sensor_pose = core::Transform::identity();
    double standoff = 0.0;
    std::string pose_frame = "workcell";
    std::string justification;
};
struct UpdateEngineeringWorkcellAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::string expected_workcell_revision;
    std::string new_workcell_revision;
    std::optional<std::uint64_t> entity_id;
    std::optional<std::uint64_t> keep_out_id;
    core::Transform transform = core::Transform::identity();
    core::Vec3d dimensions{1.0, 1.0, 1.0};
    std::string justification;
};
struct CreateEngineeringKeepOutAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::string expected_workcell_revision;
    std::string new_workcell_revision;
    std::string purpose;
    core::Vec3d center{};
    core::Vec3d dimensions{1.0, 1.0, 1.0};
    std::string justification;
};
struct CreateEngineeringWorkcellFrameAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::string expected_workcell_revision;
    std::string new_workcell_revision;
    std::string name{};
    core::Transform transform = core::Transform::identity();
    std::string justification;
};
struct ReviewEngineeringTargetAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    std::uint64_t target_id = 0U;
    engineering::TargetStatus decision = engineering::TargetStatus::proposed;
};

struct InvalidateEngineeringSourceAction {
    engineering::Id source_id = 0U;
    std::string new_revision;
    assets::Sha256Digest new_digest;
};

struct ImportConditionFixtureAction {};
struct ImportConditionAuthoringAction { std::string serialized_document; };
struct BindConditionAssetObjectAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::Id asset_id = 0U;
    scene::ObjectId object_id{};
};
struct AddConditionInteractionAnchorAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::InteractionAnchor anchor;
};
struct AddConditionPrefabAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::PrefabRecord prefab;
};
struct InstantiateConditionPrefabAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::Id prefab_id = 0U;
    std::string name{};
    core::Vec3d world_position{};
};
enum class ConditionPrefabRebaseMeshChoice : std::uint8_t {
    keep_instance_snapshot = 0U,
    use_current_source_snapshot = 1U,
};
enum class ConditionPrefabRebasePlacementChoice : std::uint8_t {
    keep_instance_placement = 0U,
    use_current_source_placement = 1U,
};
enum class ConditionPrefabRemovedMemberChoice : std::uint8_t {
    detach_scene_object = 0U,
    delete_scene_object = 1U,
};
struct ConditionPrefabRebaseDecision {
    condition::Id asset_id = 0U;
    std::optional<ConditionPrefabRebaseMeshChoice> mesh;
    std::optional<ConditionPrefabRebasePlacementChoice> placement;
    std::optional<ConditionPrefabRemovedMemberChoice> removed_member;
    bool include_added_member = false;
};
struct RebaseConditionPrefabAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    assets::Sha256Digest expected_authoring_digest;
    condition::Id instance_id = 0U;
    std::string justification;
    std::vector<ConditionPrefabRebaseDecision> decisions;
};
struct ReplaceConnectionPortGraphAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    assets::Sha256Digest expected_graph_digest;
    connection::ConnectionPortGraph graph;
};
struct AddConnectionPortAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    assets::Sha256Digest expected_graph_digest;
    // The application assigns a stable port identity after checking the
    // reviewed graph. Callers must leave `port.id` empty.
    connection::ConnectionPort port;
};
struct RemoveConnectionPortAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    assets::Sha256Digest expected_graph_digest;
    connection::PortId port_id;
};
struct RemoveConnectionEdgeAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    assets::Sha256Digest expected_graph_digest;
    std::uint64_t edge_id = 0U;
};
struct ConnectConditionPrefabSocketsAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    assets::Sha256Digest expected_graph_digest;
    core::Revision expected_authoring_revision;
    assets::Sha256Digest expected_authoring_digest;
    condition::Id first_instance_id = 0U;
    std::string first_socket;
    condition::Id second_instance_id = 0U;
    std::string second_socket;
    connection::ConnectionKind kind = connection::ConnectionKind::mechanical;
};
struct AddConditionCollectionAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::CollectionRecord collection;
};
struct AddConditionRegionKitAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::RegionKitManifest region_kit;
};
struct AddConditionKinematicAssemblyAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    condition::KinematicAssemblySource assembly;
};
using ConditionAuthoredRecord = std::variant<
    condition::InteractionAnchor,
    condition::PrefabRecord,
    condition::CollectionRecord,
    condition::RegionKitManifest,
    condition::KinematicAssemblySource>;
struct ReplaceConditionAuthoredRecordAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    ConditionAuthoredRecord record;
};
enum class ConditionAuthoredRecordKind : std::uint8_t {
    interaction_anchor,
    prefab,
    collection,
    region_kit,
    kinematic_assembly,
};
struct DeleteConditionAuthoredRecordAction {
    core::Revision expected_project_revision;
    core::Revision expected_authoring_revision;
    ConditionAuthoredRecordKind kind = ConditionAuthoredRecordKind::interaction_anchor;
    condition::Id id = 0U;
};

struct InvalidateConditionSourceAction {
    condition::Id source_id = 0U;
    std::string new_revision;
    assets::Sha256Digest new_digest;
};

struct ApplySourceReimportPlanAction {
    assets::SourceReimportPlan plan;
};

struct RelinkMovedSourceAction {
    std::string identity;
    assets::Sha256Digest staged_digest;
};

struct CreateSpatialFieldAction {
    std::string identity;
    spatial_field::FieldSemantic semantic = spatial_field::FieldSemantic::generic;
    core::Vec2d origin_uv{};
    double cell_size = 1.0;
    std::uint32_t width = 32U;
    std::uint32_t height = 32U;
    double minimum_value = 0.0;
    double maximum_value = 1.0;
    double initial_value = 0.0;
};

struct PaintSpatialFieldAction {
    std::string identity;
    spatial_field::FieldBrush brush;
};

struct CreateMaterialAction {
    core::Revision expected_project_revision;
    std::string name{};
    render::StandardMaterial definition;
};

struct UpdateMaterialAction {
    core::Revision expected_project_revision;
    render::MaterialId material_id = 0U;
    core::Revision expected_material_revision;
    render::StandardMaterial definition;
};

struct SetMaterialRegionAssignmentAction {
    core::Revision expected_project_revision;
    project::MaterialRegionKey key;
    std::optional<render::MaterialId> material;
    std::optional<project::MaterialVariantId> variant;
};

// Human assignment creates/updates face slots and catalog binding atomically.
// Empty faces means the entire mesh; shared instances observe the same asset.
struct AssignMaterialToMeshAction {
    std::uint64_t expected_project_generation=0;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    render::MaterialId material=0;
    core::Revision expected_material_revision;
    std::vector<geometry::FaceId> faces;
    std::optional<project::MaterialVariantId> variant;
};

// Creates a human or animal body skeleton from a built-in body plan: one
// scene object per anatomical role, parented as the plan says and named by
// role, plus the matching kinematic graph under "body.<plan>.<n>" whose
// joint ids are the joint objects' ids. Built-in plans carry no third-party
// rights, so agents and people may both create bodies.
struct CreateBodySkeletonAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    character::BodyPlan plan = character::BodyPlan::biped_human;
    character::BodyProportions proportions{};
    // World placement of the body's root joint.
    core::Transform placement = core::Transform::identity();
};

struct ImportRigModuleAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    std::string canonical_module;
    bool ownership_or_license_confirmed = false;
};
struct ImportGltfMaterialLibraryAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    std::vector<std::uint8_t> source_bytes;
    bool ownership_or_license_confirmed = false;
    // The canonical recipe text of a generated library. The project then keeps
    // the recipe as the source instead of the library file, whose images it
    // already stores as textures.
    std::string generator_recipe{};
};
struct ApplyObjectAgingAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    project::ObjectAgingLayer layer;
};
struct RemoveObjectAgingAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    scene::ObjectId object;
};
struct ApplySharedRigAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    project::RigTemplateBinding binding;
    bool correspondence_confirmed = false;
    bool ownership_or_license_confirmed = false;
};
struct CaptureSharedRigModuleAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    scene::ObjectId root;
    std::string module_identity;
    bool ownership_or_license_confirmed = false;
};
struct UnlinkSharedRigAction {
    std::uint64_t expected_project_generation = 0;
    core::Revision expected_project_revision;
    scene::ObjectId root;
};

struct GenerateUniqueLightmapUvAction {
    struct ReviewBasis {
        std::uint64_t project_generation{};
        core::Revision mesh_revision;
        assets::Sha256Digest artifact_digest{};

        [[nodiscard]] bool operator==(const ReviewBasis&) const noexcept = default;
    };
    core::Revision expected_project_revision;
    scene::ObjectId object;
    attributes::UvSetId output_uv_set = 0U;
    std::uint32_t resolution = 0U;
    std::uint32_t padding_texels = 0U;
    std::uint32_t maximum_udim_tiles = 0U;
    // The desktop review captures this basis. Legacy human and scoped Agent
    // actions retain their existing admission when no review was requested.
    std::optional<ReviewBasis> review_basis{};

    [[nodiscard]] bool operator==(const GenerateUniqueLightmapUvAction&) const noexcept = default;
};

struct LightmapUvReview {
    struct Tile {
        production::LightmapUvTileReceipt receipt;
        std::vector<std::array<core::Vec2d, 2U>> face_edges;
        std::vector<std::array<core::Vec2d, 2U>> padded_charts{};
    };
    assets::Sha256Digest artifact_digest{};
    double texels_per_mesh_unit{};
    std::vector<Tile> tiles;
};

struct PackUvIslandsAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    attributes::UvSetId source_uv_set = 0U;
    attributes::UvSetId output_uv_set = 0U;
    std::uint32_t resolution = 0U;
    std::uint32_t padding_texels = 0U;
    std::uint32_t maximum_udim_tiles = 1U;
    production::UvIslandDensityPolicy density_policy =
        production::UvIslandDensityPolicy::preserve_source_uv;
    double target_texels_per_world_unit = 0.0;
    bool allow_quarter_turn_rotation = false;
    assets::Sha256Digest reviewed_artifact{};

    [[nodiscard]] bool operator==(const PackUvIslandsAction&) const noexcept = default;
};

struct UvIslandPackReview {
    struct Tile {
        production::UvIslandPackTileReceipt receipt;
        std::vector<std::array<core::Vec2d, 2U>> face_edges;
    };
    assets::Sha256Digest artifact_digest{};
    double pixels_per_uv_unit{};
    double texels_per_world_unit{};
    std::vector<Tile> tiles;
    std::optional<std::uint64_t> copied_explicit_seam_marks{};
};

struct RelaxUvTrianglesAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    attributes::UvSetId source_uv_set = 0U;
    attributes::UvSetId output_uv_set = 0U;
    std::uint32_t iterations = 10U;
    double strength = 0.5;
    assets::Sha256Digest reviewed_mesh_digest{};
    std::vector<geometry::CornerId> pinned_corners{};

    [[nodiscard]] bool operator==(const RelaxUvTrianglesAction&) const noexcept = default;
};

struct UvRelaxReview {
    struct ChangedEdge {
        std::array<core::Vec2d, 2U> before;
        std::array<core::Vec2d, 2U> after;
    };
    assets::Sha256Digest mesh_digest{};
    std::size_t corners{};
    std::size_t moved_corners{};
    std::size_t changed_face_edges{};
    double max_displacement{};
    std::vector<ChangedEdge> sampled_edges;
    std::vector<core::Vec2d> pinned_positions;
    assets::Sha256Digest acceptance_digest{};
};

struct RepairDegenerateUvAction {
    StaticMeshCopyBasis basis{};
    attributes::UvSetId source_uv_set{};
    attributes::UvSetId output_uv_set{};
    std::uint32_t resolution{1024U};
    std::uint32_t padding_texels{4U};
    std::uint32_t maximum_tiles{8U};
    // Overlap repairs require the review digest binding the pair and recipe.
    assets::Sha256Digest reviewed_mesh_digest{};
    std::optional<production::DegenerateUvRepairSettings::OverlapPair> overlap_pair;
};

struct DegenerateUvRepairReview {
    struct Tile {
        std::uint32_t udim_tile{};
        std::size_t face_count{};
        std::vector<std::array<core::Vec2d, 2U>> face_edges;
    };
    assets::Sha256Digest mesh_digest{};
    std::vector<geometry::FaceId> repaired_faces;
    std::vector<Tile> tiles;
    assets::Sha256Digest acceptance_digest{};
};

struct ProjectUvPlanarAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    attributes::UvSetId output_uv_set = 0U;
    production::UvProjectionPlane plane = production::UvProjectionPlane::xy;
    core::Vec2d origin{};
    double scale = 1.0;
    core::Vec2d offset{};
};

struct SetUvCoordinateAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    attributes::UvSetId uv_set = 0U;
    geometry::FaceId face;
    geometry::VertexId vertex;
    core::Vec2d expected_coordinate;
    core::Vec2d coordinate;
};

struct SetUvSeamMarkAction {
    static constexpr std::size_t kMaxStrokeEdges = 256U;
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    attributes::UvSetId uv_set = 0U;
    geometry::FaceId selected_face;
    geometry::EdgeId edge;
    bool expected_marked = false;
    bool marked = false;
    // A stroke applies the same explicit marker to a single selected object.
    // The single-edge fields remain the selected-face route.
    std::vector<geometry::EdgeId> stroke_edges{};
};

struct AlignUvSeamAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId object;
    attributes::UvSetId uv_set = 0U;
    geometry::FaceId selected_face;
    geometry::FaceId adjacent_face;
    geometry::EdgeId edge;
    // selected edge endpoints, then adjacent-face endpoints, each in EdgeRecord order.
    std::array<core::Vec2d, 4U> expected_coordinates{};
};

struct SetMaterialGraphAction {
    core::Revision expected_project_revision;
    std::optional<core::Revision> expected_graph_revision;
    std::optional<assets::Sha256Digest> expected_graph_digest;
    project::MaterialGraph graph;
};

struct SetMaterialGraphBindingAction {
    core::Revision expected_project_revision;
    render::MaterialId material_id = 0U;
    core::Revision expected_material_revision;
    std::optional<std::string> graph_identity;
    std::optional<core::Revision> expected_graph_revision;
    std::optional<assets::Sha256Digest> expected_graph_digest;
};

struct SetMaterialGraphInputsAction {
    core::Revision expected_project_revision;
    render::MaterialId material_id = 0U;
    core::Revision expected_material_revision;
    std::string graph_identity;
    core::Revision expected_graph_revision;
    assets::Sha256Digest expected_graph_digest;
    project::MaterialGraphEvaluationInputs inputs{};
};

struct ImportMaterialTextureSourceAction {
    core::Revision expected_project_revision;
    assets::Sha256Digest content_digest;
    assets::TextureSourceFormat format = assets::TextureSourceFormat::png;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::string name{};
};

// Explicit adoption of a published single-tile CPU bake. The receipt and exact
// artifact bytes are retained; no worker is allowed to mutate project truth.
struct AdoptBakedMaterialMapAction {
    struct PaddingInput {
        production::ProductionArtifactReceipt receipt;
        std::vector<std::uint8_t> artifact_bytes;
    };

    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    scene::ObjectId object;
    render::MaterialId material = 0U;
    core::Revision expected_material_revision;
    production::ProductionArtifactReceipt receipt;
    std::vector<std::uint8_t> artifact_bytes;
    std::string justification;
    std::optional<PaddingInput> padding_input{};
};

inline constexpr std::size_t kMaxBakeCageVertexEdits = 512U;

struct BakeCageVertexScale {
    geometry::VertexId vertex;
    double scale = 1.0;
    [[nodiscard]] bool operator==(const BakeCageVertexScale&) const = default;
};

struct CaptureBakeCageAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_mesh_revision;
    scene::ObjectId target_object;
    scene::ObjectId cage_object;
    double maximum_offset = 0.1;
    assets::Sha256Digest reviewed_digest;
    double offset_scale = 1.0;
    std::vector<BakeCageVertexScale> vertex_scales;
    [[nodiscard]] bool operator==(const CaptureBakeCageAction&) const = default;
};

struct BakeCageOffsetGuide {
    geometry::VertexId vertex;
    std::array<core::Vec3d, 2> endpoints;
};

struct BakeCageCaptureReview {
    assets::Sha256Digest review_digest;
    std::size_t vertex_count = 0U;
    double minimum_offset = 0.0;
    double maximum_offset = 0.0;
    bool replaces_existing = false;
    std::size_t edge_count = 0U;
    std::vector<std::array<core::Vec3d, 2>> cage_edges_world;
    std::vector<BakeCageOffsetGuide> offsets_world;
};

struct FurLayerRoughness {
    double underfur = 0.65, guard_hair = 0.36;
    [[nodiscard]] constexpr bool operator==(const FurLayerRoughness&) const = default;
};

struct FurGuideSkin {
    // Fits a full 2K RGBA16 PNG, including lossless container overhead.
    static constexpr std::size_t kMaxEncodedBytes = 40U * 1024U * 1024U;
    std::vector<std::uint8_t> rgba;
    std::vector<std::uint16_t> rgba16;
    assets::Sha256Digest sample_digest;
    [[nodiscard]] bool empty() const noexcept { return rgba.empty() && rgba16.empty(); }
};

[[nodiscard]] core::Result<FurGuideSkin> decode_fur_guide_skin(std::span<const std::uint8_t> bytes,
    std::uint32_t width, std::uint32_t height, std::optional<assets::Sha256Digest> expected = std::nullopt);

struct FurCoatMaterialRequest {
    StaticMeshCopyBasis target;
    std::optional<project::BiologicalAuthoringKey> source;
    assets::Sha256Digest expected_authoring_digest;
    std::uint32_t region{}, uv_set{}, width{}, height{};
    render::MaterialId material{};
    core::Revision material_revision;
    biological::LayerId underfur, guard_hair;
    std::vector<biological::FurUvStrand> underfur_strands, guard_strands;
    std::vector<std::uint8_t> skin_rgba;
    // A file-backed review also pins the surface and the exact canonical guide bytes.
    std::optional<assets::Sha256Digest> expected_surface_digest;
    std::optional<assets::Sha256Digest> expected_strand_input_digest;
    biological::FurCoatGuideMode mode = biological::FurCoatGuideMode::biological_source;
    bool derive_skin_from_material = false;
    double relief_strength = 0.0;
    std::uint32_t gutter_texels = 0U;
    std::optional<FurLayerRoughness> layer_roughness;
    std::optional<biological::FurLayerRelief> layer_relief{};
    std::optional<biological::FurLayerOcclusion> layer_occlusion;
    std::optional<biological::FurLayerAnisotropy> layer_anisotropy{};
    std::vector<std::uint16_t> skin_rgba16{};
    std::array<std::vector<std::size_t>, 2U> painted_strokes{};
};

struct ApplyFurCoatMaterialAction {
    FurCoatMaterialRequest request;
    assets::Sha256Digest review_digest;
    std::string justification;
};

struct FurCoatMaterialReview {
    biological::FurCoatTexture texture;
    assets::Sha256Digest review_digest;
    std::vector<std::uint8_t> region_coverage{};
    std::optional<assets::Sha256Digest> skin_source_texture;
    std::vector<geometry::FaceId> region_faces;
    std::vector<std::uint8_t> sampled_base_normal_png16;
    std::optional<assets::Sha256Digest> normal_source_texture;
    std::vector<std::uint8_t> padded_coat_rgba, padded_normal_rgba;
    std::vector<std::uint8_t> material_metallic_roughness_rgba, sampled_base_metallic_roughness_png16;
    std::optional<assets::Sha256Digest> metallic_roughness_source_texture;
    std::vector<std::uint8_t> material_occlusion_rgba, sampled_base_occlusion_png16;
    std::optional<assets::Sha256Digest> occlusion_source_texture;
    std::vector<std::uint8_t> padded_anisotropy_rgba, sampled_base_anisotropy_png16;
    std::optional<assets::Sha256Digest> anisotropy_source_texture;
    // Exact source bytes consumed by the preview and Apply action.
    std::vector<std::uint8_t> material_coat_png16{}, material_normal_png16{}, material_metallic_roughness_png16{},
        material_occlusion_png16{}, material_anisotropy_png16{}, skin_png16{};

    [[nodiscard]] std::span<const std::uint8_t> material_coat() const noexcept {
        return padded_coat_rgba.empty() ? texture.coat_rgba : padded_coat_rgba;
    }
    [[nodiscard]] std::span<const std::uint8_t> material_normal() const noexcept {
        return padded_normal_rgba.empty() ? texture.relief_normal_rgba : padded_normal_rgba;
    }
    [[nodiscard]] std::span<const std::uint8_t> material_anisotropy() const noexcept {
        return padded_anisotropy_rgba.empty() ? texture.anisotropy_rgba : padded_anisotropy_rgba;
    }
};

struct FurCoatPreviewOptions {
    double azimuth_radians = 0.0;
    double elevation_radians = 0.0;
    bool frame_region = true;
};

struct FurCoatPreviewView {
    production::AuthoringViewportImage image;
    std::size_t visible_region_pixels = 0U;
};

struct FurCoatPreviewComparison {
    FurCoatPreviewView original, coat;
};

// Owns one baked review and its disposable mesh preview inputs. Only the
// session that admitted the source can render it.
class FurCoatMeshReview final {
public:
    FurCoatMeshReview(FurCoatMeshReview&&) = default;
    FurCoatMeshReview& operator=(FurCoatMeshReview&&) = delete;
    [[nodiscard]] const FurCoatMaterialRequest& request() const noexcept { return request_; }
    [[nodiscard]] const FurCoatMaterialReview& coat() const noexcept { return coat_; }
    [[nodiscard]] ApplyFurCoatMaterialAction take_apply_action(std::string justification) && {
        session_.reset();
        return {std::move(request_), coat_.review_digest, std::move(justification)};
    }

private:
    friend class ApplicationSession;
    FurCoatMeshReview() = default;

    struct CoatedView {
        project::ProjectDocument document;
        std::shared_ptr<const production::AuthoringTextureLibrary> textures{};
    };
    struct ViewSources {
        std::shared_ptr<const production::AuthoringTextureLibrary> original_textures;
        std::optional<CoatedView> coated_view;
    };
    FurCoatMaterialRequest request_;
    FurCoatMaterialReview coat_;
    std::weak_ptr<const std::uint8_t> session_;
    std::optional<std::filesystem::path> project_path_;
    std::optional<ViewSources> views_;
};

// Source maps stay intact. R is unused, G is roughness, B is metallic.
struct PackMaterialMapsAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    render::MaterialId material = 0U;
    core::Revision expected_material_revision;
    assets::TextureAssetId roughness = 0U;
    assets::TextureAssetId metallic = 0U;
};

struct ReimportMaterialTextureSourceAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    assets::TextureAssetId texture_id = 0U;
    core::Revision expected_texture_revision;
    assets::Sha256Digest expected_content_digest;
    assets::Sha256Digest content_digest;
    assets::TextureSourceFormat format = assets::TextureSourceFormat::png;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
};

struct SetPresentationCatalogAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    project::PresentationCatalog catalog;
};

struct SetProjectAuthoringStandardsAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    project::ProjectAuthoringStandards standards;
};

struct SetRoadAuthoringAction {
    core::Revision expected_project_revision;
    geometry::CurvePath centerline;
    project::RoadSource road;
};

struct SetStandaloneCurvePathAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    geometry::CurvePath curve;
    std::optional<assets::Sha256Digest> expected_existing_curve;
};

struct CreateRoadSurfaceInstanceAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    std::string road_identity;
    core::Revision expected_road_revision;
    assets::Sha256Digest expected_road_digest;
    std::string centerline_identity;
    core::Revision expected_centerline_revision;
    assets::Sha256Digest expected_centerline_digest;
    std::uint32_t samples_per_segment = 0U;
};

struct SetSweepSourceAction {
    core::Revision expected_project_revision;
    geometry::SweepSource source;
};

struct SetBiologicalAuthoringAction {
    core::Revision expected_project_revision;
    biological::BiologicalAuthoringDocument source;
};

struct CreateBiologicalProxyInstanceAction {
    core::Revision expected_project_revision;
    project::BiologicalAuthoringKey source_key;
    core::Revision expected_source_revision;
    biological::StructureId structure;
    assets::Sha256Digest expected_source_payload_digest;
    assets::Sha256Digest expected_product_digest;
};

struct SetSignTextSourceAction {
    core::Revision expected_project_revision;
    geometry::SignTextSource source;
};

struct SetDecalPlacementAction {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    core::Revision expected_placement_revision;
    production::DecalPlacement placement;
};

struct CreateSignTextObjectAction {
    core::Revision expected_project_revision;
    std::string source_identity;
    core::Revision expected_source_revision;
};

struct UndoAction {};
struct RedoAction {};

using ApplicationAction = std::variant<
    NewProjectAction,
    OpenProjectAction,
    RecoverProjectAction,
    SaveProjectAction,
    SetWorkspaceAction,
    SetSelectionModeAction,
    ConvertSelectionAction,
    ExpandSelectionAction,
    SelectShortestPathAction,
    SelectObjectAction,
    SelectVertexAction,
    SelectFaceAction,
    SelectFaceBatchAction,
    SelectEdgeAction,
    SetObjectTransformAction,
    SnapModuleAnchorsAction,
    DetachModuleAction,
    InvokeToolAction,
    RepeatLastToolAction,
    AdjustLastToolAction,
    CreateBoxAction,
    CreatePlaneAction,
    CreatePanelWithOpeningAction,
    CreateSolidStairAction,
    CreateSketchPadAction,
    RegenerateSketchPadAction,
    MirrorMeshCopyAction,
    SubdivideMeshCopyAction,
    UvIslandCopyAction,
    BridgeBoundaryCopyAction,
    BooleanMeshCopyAction,
    KnifeFaceStripAction,
    CreateMeshObjectAction,
    ImportGltfSceneAction,
    AppendSculptStrokeAction,
    AppendSculptSurfaceStrokeAction,
    SetSculptLayerVisibilityAction,
    SetSculptLayerWeightAction,
    MoveSculptLayerAction,
    CreateGarmentSourceAction,
    SetGarmentFabricAction,
    SetGarmentPinAction,
    SplitGarmentPanelAction,
    AddGarmentSeamAction,
    AddGarmentSeamChainsAction,
    EditGarmentSeamAction,
    DuplicateMeshInstanceAction,
    DuplicateMeshInstanceBatchAction,
    CreatePlantScatterBatchAction,
    ImportEngineeringFixtureAction,
    ImportEngineeringAuthoringAction,
    ImportEngineeringBomCsvAction,
    ImportEngineeringRequirementCsvAction,
    ImportEngineeringPathResultAction,
    AttachEngineeringEvidenceAction,
    CreateEngineeringRequirementAction,
    ReviewEngineeringRequirementAction,
    CreateEngineeringCharacteristicAction,
    CreateEngineeringTargetAction,
    UpdateEngineeringWorkcellAction,
    CreateEngineeringKeepOutAction,
    CreateEngineeringWorkcellFrameAction,
    ReviewEngineeringTargetAction,
    InvalidateEngineeringSourceAction,
    ImportConditionFixtureAction,
    ImportConditionAuthoringAction,
    BindConditionAssetObjectAction,
    AddConditionInteractionAnchorAction,
    AddConditionPrefabAction,
    InstantiateConditionPrefabAction,
    RebaseConditionPrefabAction,
    ReplaceConnectionPortGraphAction,
    AddConnectionPortAction,
    RemoveConnectionPortAction,
    RemoveConnectionEdgeAction,
    ConnectConditionPrefabSocketsAction,
    AddConditionCollectionAction,
    AddConditionRegionKitAction,
    AddConditionKinematicAssemblyAction,
    ReplaceConditionAuthoredRecordAction,
    DeleteConditionAuthoredRecordAction,
    InvalidateConditionSourceAction,
    ApplySourceReimportPlanAction,
    RelinkMovedSourceAction,
    CreateSpatialFieldAction,
    PaintSpatialFieldAction,
    CreateMaterialAction,
    UpdateMaterialAction,
    SetMaterialRegionAssignmentAction,
    AssignMaterialToMeshAction,
    ImportRigModuleAction,
    ImportGltfMaterialLibraryAction,
    ApplyObjectAgingAction,
    RemoveObjectAgingAction,
    ApplySharedRigAction,
    CaptureSharedRigModuleAction,
    UnlinkSharedRigAction,
    GenerateUniqueLightmapUvAction,
    PackUvIslandsAction,
    ProjectUvPlanarAction,
    RelaxUvTrianglesAction,
    RepairDegenerateUvAction,
    SetUvCoordinateAction,
    SetUvSeamMarkAction,
    AlignUvSeamAction,
    SetMaterialGraphAction,
    SetMaterialGraphBindingAction,
    SetMaterialGraphInputsAction,
    ImportMaterialTextureSourceAction,
    AdoptBakedMaterialMapAction,
    CaptureBakeCageAction,
    ApplyFurCoatMaterialAction,
    PackMaterialMapsAction,
    ReimportMaterialTextureSourceAction,
    SetPresentationCatalogAction,
    SetProjectAuthoringStandardsAction,
    SetRoadAuthoringAction,
    SetStandaloneCurvePathAction,
    CreateRoadSurfaceInstanceAction,
    SetSweepSourceAction,
    SetBiologicalAuthoringAction,
    SetSignTextSourceAction,
    SetDecalPlacementAction,
    CreateSignTextObjectAction,
    CreateBiologicalProxyInstanceAction,
    UndoAction,
    RedoAction,
    SetGarmentAttachmentAction,
    SetGarmentCollisionCapsuleAction,
    DetachGarmentClothReceiptAction,
    SelectGarmentPanelFacesAction,
    SelectGarmentSeamEdgesAction,
    SelectGarmentAnchorVertexAction,
    ConvertGarmentAnchorAction,
    UpgradeGarmentSourceAction,
    SelectGarmentPatternVertexAction,
    ApplySkinWeightPaintAction,
    ApplySkinWeightStrokeAction,
    RefreshChildModuleMatesAction,
    CreateBodySkeletonAction>;

using TexturingCommand = std::variant<CreateMaterialAction, UpdateMaterialAction,
    AssignMaterialToMeshAction>;

// AI and human hosts can inspect the same command on a private copy. Applying
// a review still requires the existing human admission boundary.
class TexturingReview final {
public:
    [[nodiscard]] bool active() const noexcept { return active_; }
    void cancel() noexcept { active_ = false; }
    [[nodiscard]] const std::string& before() const noexcept { return before_; }
    [[nodiscard]] const std::string& after() const noexcept { return after_; }
private:
    friend class ApplicationSession;
    TexturingCommand command_;
    std::uint64_t generation_ = 0U;
    const ApplicationSession* owner_ = nullptr;
    std::string before_, after_;
    bool active_ = true;
};

// Complete explicit input for a human-reviewed autorig commit. The source
// content and source-binding provenance remain caller assertions.
struct AcceptAutorigRequest {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    std::string identity;
    core::Revision expected_record_revision;
    character::AutorigAnalysisRequest analysis;
    character::AutorigCandidateSet candidates;
    character::AutorigReviewAcceptance acceptance;
    std::vector<character::AutorigFinalNode> nodes;
    character::RigDefinition rig;
    kinematic::JointLimitSet limits;
    kinematic::SkinBinding source_binding;
    character::SkinWeightLayer source_layer;
    weights::WeightCorrespondence correspondence;
    weights::JointTransferMap joint_map;
    weights::WeightTransferOptions transfer_options;
    std::optional<weights::WeightLocks> locks;
};

struct ConfigureAutorigIkFkRequest {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    std::string identity;
    core::Revision expected_record_revision;
    std::vector<pose::IkFkAuthoring> configurations;
};

// Explicit adoption copies a detached workspace into the project's single
// authoring history. It never writes the detached workspace or its journal.
struct AdoptControlWorkspaceRequest {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    std::string rig_identity;
    core::Revision expected_rig_revision;
    assets::Sha256Digest expected_rig_digest;
    std::string workspace_bytes;
    std::string justification;
};

// Historical source remains inspectable after a rig edit; its stored rig
// pins do not establish currentness until the evaluator checks them.
struct ControlWorkspaceView {
    core::Revision revision;
    assets::Sha256Digest digest;
    std::string source_namespace;
    std::string rig_identity;
    core::Revision rig_revision;
    assets::Sha256Digest rig_digest;
    workspace::CharacterSourceStore source;
};

struct ControlWorkspaceSkinView {
    scene::ObjectId object;
    std::uint64_t mesh_asset = 0U;
    core::Revision mesh_revision;
    std::vector<std::uint32_t> indices;
    weights::SkinPosePreview deformation;
};

struct RetargetClipRange {
    core::Revision revision;
    character::RationalTime first;
    std::int64_t last = 0;
    scene::ObjectId destination;
    std::vector<project::RetargetClipLayer> layers;
};

struct ControlWorkspaceRetargetView {
    ControlWorkspaceSkinView skin;
    motion::RetargetResult retarget;
};

struct FkRotationKeyValues {
    std::array<core::Vec3d, 3U> radians{}; // root, middle, effector
};

// CPU evaluation of authored control tracks, optionally with source skin.
struct ControlWorkspacePoseView {
    pose::IkFkMode mode;
    pose::FkPose pose;
    assets::Sha256Digest workspace_digest;
    std::optional<ControlWorkspaceSkinView> skin{};
    std::optional<pose::IkControlState> selected_ik{};
    std::optional<FkRotationKeyValues> selected_fk{};
};

struct IkTargetKeyValues {
    core::Vec3d target;
    core::Vec3d pole_direction;
    std::optional<motion::InterpolationKind> interpolation{};
};

struct IkTargetKeyPreview {
    IkTargetKeyValues controls;
    core::Vec3d effector;
    double residual = 0.0;
};

enum class IkFkKeyChange { insert, move, remove, set_target, remove_target, set_fk_rotation, remove_fk_rotation };

class IkFkKeyReview final {
public:
    IkFkKeyReview(const IkFkKeyReview&) = delete;
    IkFkKeyReview& operator=(const IkFkKeyReview&) = delete;
    IkFkKeyReview(IkFkKeyReview&&) noexcept = default;
    IkFkKeyReview& operator=(IkFkKeyReview&&) noexcept = default;
    [[nodiscard]] bool active() const noexcept { return active_ != nullptr; }
    void cancel() noexcept { active_.reset(); }
    [[nodiscard]] const assets::Sha256Digest& proposal_digest() const { return proposal_digest_; }
    [[nodiscard]] const pose::FkToIkControlFrameProposal& proposal() const {
        return std::get<pose::FkToIkControlFrameProposal>(proposal_);
    }
    [[nodiscard]] const IkTargetKeyPreview* target_key_preview() const noexcept {
        return std::get_if<IkTargetKeyPreview>(&proposal_);
    }
    [[nodiscard]] const FkRotationKeyValues* fk_key_preview() const noexcept {
        return std::get_if<FkRotationKeyValues>(&proposal_);
    }
    [[nodiscard]] character::RationalTime tick() const { return tick_; }
    [[nodiscard]] IkFkKeyChange change() const noexcept { return change_; }
    [[nodiscard]] character::RationalTime source_tick() const { return source_tick_; }
private:
    friend class ApplicationSession;
    IkFkKeyReview() = default;
    std::unique_ptr<bool> active_ = std::make_unique<bool>(true);
    std::weak_ptr<const std::uint8_t> session_identity_;
    std::uint64_t generation_ = 0U;
    core::Revision project_revision_;
    core::Revision workspace_revision_;
    assets::Sha256Digest workspace_digest_;
    std::string rig_identity_;
    core::Revision rig_revision_;
    assets::Sha256Digest rig_digest_;
    character::CharacterId character_;
    character::RationalTime tick_;
    character::RationalTime source_tick_;
    IkFkKeyChange change_ = IkFkKeyChange::insert;
    character::ControlId chain_mode_;
    assets::Sha256Digest proposal_digest_;
    std::string result_workspace_;
    std::variant<pose::FkToIkControlFrameProposal, IkTargetKeyPreview, FkRotationKeyValues> proposal_;
    std::optional<IkTargetKeyValues> requested_target_;
    std::optional<FkRotationKeyValues> requested_fk_;
};

// Stores only an unadmitted raw curve draft. The selected layer is not a
// complete layer snapshot or a CAS on evaluated/current mode. The record does
// not retain the matched pose or certify human approval of a particular match.
// Supplied pose, source, frame, clock and crosswalk assertions are not authenticated.
struct StoreUnadmittedModeKeyDraftRequest {
    std::uint64_t expected_project_generation = 0U;
    std::string expected_source_namespace;
    core::Revision expected_project_revision;
    std::string rig_identity;
    core::Revision expected_rig_record_revision;
    assets::Sha256Digest expected_rig_record_digest;
    std::string draft_identity;
    core::Revision expected_draft_revision;
    bool acknowledge_unadmitted_assertions = false;
    std::string justification;
    character::MotionDocument document;
    temporal::MotionClip clip;
    temporal::TemporalChannel channel;
    motion::AnimationLayer layer;
    pose::ModeKeyIntentContext context;
    pose::ModeIntentCrosswalk crosswalk;
    pose::IkFkMode source_mode = pose::IkFkMode::fk;
    pose::IkFkMode target_mode = pose::IkFkMode::fk;
    pose::LocalPose source_locals;
    std::optional<pose::IkControlState> source_ik;
    pose::IkFkModeKeyRecord expected_record;
};

// Historical unadmitted raw curve data; this is not an evaluated mode or a
// complete layer snapshot and does not establish source, pose, frame, clock
// or crosswalk authority, nor execution or physical effect. Checked pins are
// historical insertion-time claims, not currentness. The envelope digest checks
// integrity; it does not authenticate its claims. Undo may remove a draft
// and permit its identity and row revision to be reused; references must also
// bind project generation/revision, digest and asserted branch/restore lineage.
struct UnadmittedModeKeyDraftView {
    std::string checked_project_namespace;
    core::Revision checked_project_revision;
    std::string checked_rig_identity;
    core::Revision checked_rig_revision;
    assets::Sha256Digest checked_rig_digest;
    core::Revision record_revision;
    assets::Sha256Digest digest;
    assets::Sha256Digest envelope_digest;
    pose::IkFkModeKeyRecord record;
};

// Explicit loss decision for a historical (possibly stale) record. This
// clears authoring metadata, not physical or evaluated state.
struct ClearHistoricalAutorigIkFkRequest {
    std::uint64_t expected_project_generation = 0U;
    core::Revision expected_project_revision;
    std::string identity;
    core::Revision expected_record_revision;
    bool acknowledge_configuration_loss = false;
    std::string justification;
};

struct AcceptedAutorigView {
    core::Revision record_revision;
    project::AcceptedAutorigBundle bundle;
    assets::Sha256Digest record_digest;
};

struct AutorigProjectReview {
    StaticMeshCopyBasis basis;
    character::AutorigAnalysisRequest analysis;
    character::AutorigCandidateReview review;
    std::size_t component_count = 0U;
    std::size_t ambiguous_vertex_count = 0U;
    std::size_t unmatched_vertex_count = 0U;
};

struct AutorigJointAdoption {
    character::AutorigCandidateJointId preview;
    kinematic::JointId durable;
    bool ball = false;
    double angular_limit_degrees = 0.0;
};

struct AutorigLimbAdoption {
    pose::TwoBoneChain chain;
    character::ControlId target;
    character::ControlId pole;
    character::ControlId mode;
    double target_extent = 0.0;
    double max_position_jump = 1e-6;
};

struct AutorigAdoptionRequest {
    std::string identity;
    character::RigId rig;
    character::RigLayerId weight_layer;
    bool mesh_aligned_rest_axes = false;
    std::vector<AutorigJointAdoption> joints;
    std::optional<AutorigLimbAdoption> limb;
    std::vector<AutorigLimbAdoption> limbs{};
};

struct AutorigLimbRestReview {
    character::ControlId mode;
    std::optional<pose::IkFkSwitchProposal> match;
    std::string diagnostic;
};

class AutorigAdoptionReview final {
public:
    AutorigAdoptionReview(AutorigAdoptionReview&&) noexcept = default;
    AutorigAdoptionReview& operator=(AutorigAdoptionReview&&) noexcept = default;
    AutorigAdoptionReview(const AutorigAdoptionReview&) = delete;
    AutorigAdoptionReview& operator=(const AutorigAdoptionReview&) = delete;
    [[nodiscard]] const assets::Sha256Digest& digest() const noexcept { return digest_; }
    [[nodiscard]] double smoothing_residual() const noexcept { return smoothing_residual_; }
    [[nodiscard]] std::uint64_t influenced_vertices() const noexcept { return influenced_vertices_; }
    [[nodiscard]] const std::vector<AutorigLimbRestReview>& limb_reviews() const noexcept { return limb_reviews_; }
    [[nodiscard]] const std::optional<pose::IkFkSwitchProposal>& rest_switch() const noexcept {
        static const std::optional<pose::IkFkSwitchProposal> empty;
        return limb_reviews_.empty() ? empty : limb_reviews_.front().match;
    }
    [[nodiscard]] const std::string& rest_switch_diagnostic() const noexcept {
        static const std::string empty;
        return limb_reviews_.empty() ? empty : limb_reviews_.front().diagnostic;
    }
private:
    friend class ApplicationSession;
    AutorigAdoptionReview() = default;
    std::weak_ptr<const std::uint8_t> session_;
    StaticMeshCopyBasis basis_{};
    std::string identity_;
    std::string bytes_;
    assets::Sha256Digest digest_;
    assets::Sha256Digest weight_receipt_;
    double smoothing_residual_ = 0.0;
    std::uint64_t influenced_vertices_ = 0U;
    std::vector<AutorigLimbRestReview> limb_reviews_;
};

// Historical source snapshot only: freshness is not evaluated and this is
// neither an observed nor executed state.
struct HistoricalAutorigView {
    core::Revision record_revision;
    project::AcceptedAutorigBundle bundle;
};

// The explicit human/local front-end adapter is the only production factory
// for HumanActionAdmission. AI proposals use the separate UI proposal API;
// the source/provenance overload is private to that host boundary and cannot
// be used as a public raw AI mutation route.
class HumanApplicationAccess final {
public:
    [[nodiscard]] static core::Result<DispatchReceipt> create_railing_sources(
        ApplicationSession& session, RailingSourceReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> bake_sweep_output(
        ApplicationSession& session, SweepOutputBakeReview& review, std::string name, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> bake_sweep_group(
        ApplicationSession& session, SweepGroupBakeReview& review, std::string name, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> attach_sweep_evaluation_graph(
        ApplicationSession& session, SweepEvaluationGraphReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> commit_evaluation_graph_parameters(
        ApplicationSession& session, EvaluationGraphParameterReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> accept_texturing(
        ApplicationSession& session, TexturingReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> adopt_control_workspace(
        ApplicationSession& session, const AdoptControlWorkspaceRequest& request);
    [[nodiscard]] static core::Result<DispatchReceipt> accept_ik_fk_key(
        ApplicationSession& session, IkFkKeyReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> commit_autorig(
        ApplicationSession& session, const AcceptAutorigRequest& request);
    [[nodiscard]] static core::Result<DispatchReceipt> adopt_reviewed_autorig(
        ApplicationSession& session, AutorigAdoptionReview& review);
    [[nodiscard]] static core::Result<DispatchReceipt> configure_autorig_ik_fk(
        ApplicationSession& session, const ConfigureAutorigIkFkRequest& request);
    [[nodiscard]] static core::Result<DispatchReceipt> store_unadmitted_mode_key_draft(
        ApplicationSession& session, const StoreUnadmittedModeKeyDraftRequest& request);
    [[nodiscard]] static core::Result<DispatchReceipt> clear_historical_autorig_ik_fk(
        ApplicationSession& session, const ClearHistoricalAutorigIkFkRequest& request);
    [[nodiscard]] static core::Result<DispatchReceipt> commit_mesh_cleanup(
        ApplicationSession& session, MeshCleanupReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> commit_unreferenced_vertex_removal(
        ApplicationSession& session, UnreferencedVertexRemovalReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> commit_plugin_geometry(
        ApplicationSession& session, PluginGeometryReview& review, std::string justification);
    [[nodiscard]] static core::Result<DispatchReceipt> dispatch(
        ApplicationSession& session,
        const ApplicationAction& action);
    [[nodiscard]] static core::Result<DispatchReceipt> commit_preview(
        ApplicationSession& session,
        editor::AuthoringPreview& preview);
    [[nodiscard]] static core::Result<DispatchReceipt> accept_agent_task(
        ::carto::agent::AgentTask& task);
    [[nodiscard]] static core::Result<DispatchReceipt> accept_agent_project_merge(
        ::carto::agent::AgentTask& task,
        const ::carto::agent::ProjectMergeReview& review,
        const ::carto::agent::ProjectMergeResolution& resolution,
        std::string justification);
    [[nodiscard]] static core::Result<void> answer_agent_clarification(
        ::carto::agent::AgentPlan& plan,
        std::string_view question_id,
        std::optional<std::string> candidate_id,
        std::optional<std::string> freeform_answer);

private:
    friend class ::carto::ui::UiController;
    friend class ::carto::agent::AgentTask;

    [[nodiscard]] static core::Result<void> correct_agent_ghost_transform(
        ::carto::agent::AgentTask& task,
        scene::ObjectId object,
        core::Transform transform,
        std::string justification);
    [[nodiscard]] static core::Result<void> correct_agent_ghost_vertex_position(
        ::carto::agent::AgentTask& task,
        scene::ObjectId object,
        geometry::VertexId vertex,
        core::Vec3d position,
        std::string justification);
    [[nodiscard]] static core::Result<void> correct_agent_ghost_face(
        ::carto::agent::AgentTask& task,
        scene::ObjectId object,
        geometry::FaceId face,
        ::carto::agent::GhostCorrectionKind kind,
        double distance,
        std::string justification);

    [[nodiscard]] static core::Result<DispatchReceipt> commit_preview(
        ApplicationSession& session,
        editor::AuthoringPreview& preview,
        OperationSource source,
        std::string_view provenance_id);
};

class ApplicationSession {
public:
    ApplicationSession();

    // Trusted desktop initialization only; install before opening a project.
    [[nodiscard]] core::Result<void> install_linked_scene_provider(
        std::shared_ptr<LinkedSceneProvider> provider);
    // Trusted host initialization only; install before opening a project.
    [[nodiscard]] core::Result<void> install_sculpt_preview_provider(
        std::shared_ptr<const SculptPreviewProvider> provider);
    // Session view state, never project data. While enabled the viewport shows
    // evaluated sculpt geometry and stroke authoring is refused, because
    // strokes anchor to the source surface rather than the displayed one.
    [[nodiscard]] core::Result<void> set_sculpt_preview_enabled(bool enabled);
    [[nodiscard]] bool sculpt_preview_enabled() const noexcept { return sculpt_preview_enabled_; }
    // Moves sculpt preview evaluation off snapshot(). A viewport cache miss
    // then queues the evaluation on worker threads and shows the authored
    // source until the result arrives. Results are revalidated against the
    // current project, mesh revision, stack digest and toggle before they are
    // shown, so stale products are dropped. Enable once, after installing a
    // provider that supports background evaluation.
    [[nodiscard]] core::Result<void> enable_background_sculpt_preview(
        std::size_t worker_count = 1U);
    [[nodiscard]] bool background_sculpt_preview() const noexcept {
        return sculpt_scheduler_ != nullptr;
    }
    // Admits finished background evaluations into the viewport cache and
    // returns how many changed a mesh's preview state. snapshot() calls this
    // itself; a frontend may call it to decide whether to redraw.
    std::size_t collect_sculpt_previews() const;
    [[nodiscard]] static core::Result<RecoveryInspection> inspect_recovery(
        const std::filesystem::path& project_path);

    [[nodiscard]] core::Result<DispatchReceipt> dispatch(
        HumanActionAdmission admission,
        const ApplicationAction& action,
        OperationSource source = OperationSource::human,
        std::string_view provenance_id = {});
    [[nodiscard]] core::Result<editor::AuthoringContext> authoring_context() const;
    [[nodiscard]] core::Result<engineering::AuthoringDocument> engineering_authoring() const;
    [[nodiscard]] core::Result<condition::AuthoringDocument> condition_authoring() const;
    [[nodiscard]] core::Result<assets::Sha256Digest> connection_port_graph_digest() const;
    [[nodiscard]] const connection::ConnectionPortGraph& connection_port_graph() const noexcept;
    [[nodiscard]] core::Result<assets::SourceReimportPlan> preview_source_reimport(
        std::vector<assets::SourceImportRecord> incoming) const;
    // Read-only retained generation, including an undone source's tombstone.
    // The caller must bind the same project context used for its later action.
    [[nodiscard]] core::Result<core::Revision> source_asset_generation(
        std::string_view identity, std::string_view expected_source_namespace,
        std::uint64_t expected_project_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<assets::SourceReimportPlan> preview_source_asset_metadata(
        std::string_view identity,
        core::Revision expected_source_generation,
        std::uint64_t expected_project_generation,
        core::Revision expected_project_revision,
        std::vector<std::string> authored_tags,
        std::vector<std::string> dependencies) const;
    // Verifies the project's managed source blob against its recorded digest.
    // This does not establish whether an original external source file changed.
    [[nodiscard]] core::Result<void> verify_source_asset_blob(
        std::string_view identity,
        core::Revision expected_source_generation,
        std::uint64_t expected_project_generation,
        core::Revision expected_project_revision) const;
    // Reports verified stored digests absent from current catalogs and bounded
    // durable journal snapshots, plus missing/corrupt durable references.
    // A current mesh-reimport review protects its candidate digest from
    // orphan_candidates without treating it as a missing durable reference.
    // Candidates remain advisory only; no deletion is offered.
    [[nodiscard]] core::Result<assets::BlobOrphanReport> inspect_source_blob_store(
        std::uint64_t expected_project_generation,
        core::Revision expected_project_revision,
        std::optional<PendingMeshReimportBlobReview> pending_mesh_reimport =
            std::nullopt) const;
    // Builds a full-registry reimport plan that adds one new source record.
    // The current registry is preserved and the generation is assigned from
    // retained lineage; this method never mutates project state.
    [[nodiscard]] core::Result<assets::SourceReimportPlan> preview_source_asset_addition(
        assets::SourceImportRecord incoming) const;
    // Reads only the current plane's digest-verified project-local source blob.
    // Missing, stale, or replaced source bytes fail without fallback or mutation.
    [[nodiscard]] core::Result<std::vector<std::uint8_t>>
    read_reference_image_source_bytes(std::string_view identity) const;
    // Decodes only a verified project-local TGA reference source. The result is
    // bounded and digest-bound; unsupported containers and missing/stale bytes
    // fail without fallback or mutation.
    [[nodiscard]] core::Result<assets::DecodedRgba8Texture>
    decode_reference_image_tga(std::string_view identity) const;
    // Verified project-local TGA, PNG or JPEG; PNG/JPEG require the platform
    // codec. Unsupported color metadata and stale sources fail closed.
    [[nodiscard]] core::Result<assets::DecodedRgba8Texture>
    decode_reference_image(std::string_view identity) const;
    [[nodiscard]] core::Result<condition::EffectPreviewResult> condition_effect_preview(
        condition::Id effect_source_id,
        std::string_view operating_state,
        double elapsed_seconds) const;
    [[nodiscard]] core::Result<condition::VegetationPreviewResult>
    condition_vegetation_preview(condition::Id recipe_id) const;
    [[nodiscard]] core::Result<condition::StateComparisonResult>
    condition_state_comparison(condition::Id left_branch_id, condition::Id right_branch_id) const;
    [[nodiscard]] core::Result<SpatialFieldPreview> spatial_field_preview(
        std::string_view identity) const;
    [[nodiscard]] core::Result<spatial_field::VectorFieldPreview>
    spatial_vector_field_preview(
        std::string_view u_component_identity,
        std::string_view v_component_identity,
        std::uint32_t max_preview_axis =
            spatial_field::VectorFieldPreview::kMaxPreviewAxis) const;
    [[nodiscard]] core::Result<terrain::TerrainTileProduct> terrain_tile_preview(
        std::string_view identity,
        std::uint32_t lod_step = 1U,
        double max_navigation_slope_degrees = 35.0,
        std::optional<double> water_level = std::nullopt) const;
    [[nodiscard]] core::Result<RoadSurfacePreview> road_surface_preview(
        std::string_view identity,
        std::uint32_t samples_per_segment = 32U) const;
    [[nodiscard]] core::Result<RoadTerrainPreview> road_terrain_preview(
        std::string_view road_identity,
        std::string_view terrain_identity,
        RoadTerrainCoordinateFrame coordinate_frame,
        std::uint32_t samples_per_segment = 32U) const;
    [[nodiscard]] core::Result<geometry::SweptMeshProduct> sweep_source_preview(
        std::string_view identity, std::optional<attributes::UvSetId> uv_set = std::nullopt) const;
    [[nodiscard]] core::Result<project::SketchPadRecipe> load_sketch_pad_recipe(scene::ObjectId object) const;
    [[nodiscard]] core::Result<SketchPadRegenerationReview> review_sketch_pad_regeneration(
        const RegenerateSketchPadAction& action) const;
    [[nodiscard]] core::Result<SnapModuleAnchorsAction> load_saved_module_mate(scene::ObjectId moving) const;
    [[nodiscard]] core::Result<RailingSourceReview> review_railing_sources(
        std::string_view base_curve, const geometry::RailingParameters& parameters,
        std::optional<eval::NodeId> expected_recipe = std::nullopt) const;
    [[nodiscard]] core::Result<project::RailingEvaluationRecipe> load_railing_recipe(std::string_view identity) const;
    [[nodiscard]] core::Result<RailingBakeGroupSelection> select_saved_railing_bake_group(
        std::string_view identity, eval::NodeId expected_recipe) const;
    [[nodiscard]] core::Result<condition::SweepEndpointSpatialReview>
    inspect_sweep_endpoint_spatial_fit(
        const condition::SweepEndpointPortBinding& binding,
        const condition::SweepEndpointSpatialPolicy& policy,
        std::uint64_t expected_project_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<production::DecalProjection> decal_placement_preview(
        const production::DecalPlacement& placement,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<geometry::CompiledMesh> decal_placement_source_mesh(
        const production::DecalPlacement& placement,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<production::DecalPlacement> make_decal_placement(
        scene::ObjectId target_object,
        std::uint64_t material_id,
        core::Vec3d center,
        core::Vec3d normal,
        core::Vec3d tangent,
        double width,
        double height,
        double depth,
        double minimum_normal_dot,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<biological::BiologicalAuthoringDocument>
    biological_authoring_source(
        const project::BiologicalAuthoringKey& key,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<biological::ProxyMeshProduct> biological_proxy_preview(
        const project::BiologicalAuthoringKey& key,
        core::Revision expected_project_revision,
        biological::StructureId structure) const;
    [[nodiscard]] core::Result<FurCoatMaterialReview> review_fur_coat_material(
        const FurCoatMaterialRequest& request) const;
    [[nodiscard]] core::Result<FurCoatMeshReview> begin_fur_coat_mesh_review(
        FurCoatMaterialRequest request) const;
    [[nodiscard]] core::Result<production::AuthoringViewportImage> render_fur_coat_preview(
        const FurCoatMaterialRequest& request, const assets::Sha256Digest& review_digest,
        double azimuth_radians, bool show_coat) const;
    [[nodiscard]] core::Result<FurCoatPreviewComparison> render_fur_coat_comparison(
        const FurCoatMaterialRequest& request, const assets::Sha256Digest& review_digest,
        FurCoatPreviewOptions options) const;
    [[nodiscard]] core::Result<FurCoatPreviewComparison> render_fur_coat_comparison(
        FurCoatMeshReview& review, FurCoatPreviewOptions options) const;
    [[nodiscard]] core::Result<biological::FurCoatGuideSource> begin_fur_coat_guides(
        const StaticMeshCopyBasis& target, const std::optional<project::BiologicalAuthoringKey>& source,
        std::uint32_t uv_set, std::uint32_t width, std::uint32_t height,
        biological::LayerId underfur, biological::LayerId guard_hair) const;
    [[nodiscard]] core::Result<geometry::CurvePath> curve_path_source(
        std::string_view identity) const;
    [[nodiscard]] core::Result<AutorigProjectReview> begin_autorig_review(
        const StaticMeshCopyBasis& basis, character::AutorigAxis symmetry_axis, double symmetry_offset,
        double symmetry_tolerance, std::vector<character::AutorigPartonomyNode> parts,
        std::vector<character::AutorigLandmarkConstraint> landmarks) const;
    [[nodiscard]] core::Result<void> replan_autorig_review(AutorigProjectReview& review) const;
    [[nodiscard]] core::Result<character::AutorigReviewAcceptance> accept_autorig_review(
        const AutorigProjectReview& review, character::AutorigConstraintProvenance decision) const;
    [[nodiscard]] core::Result<AutorigAdoptionReview> prepare_autorig_adoption(
        const AutorigProjectReview& review, const character::AutorigReviewAcceptance& acceptance,
        const AutorigAdoptionRequest& request) const;
    // Decodes a committed bundle only after checking the current source mesh.
    [[nodiscard]] core::Result<AcceptedAutorigView> accepted_autorig(
        std::string_view identity, std::uint64_t expected_project_generation,
        core::Revision expected_project_revision) const;
    // Reviews a supported rest-pose FK-to-IK key against the project-owned
    // workspace. The review is session-bound and has not changed source.
    [[nodiscard]] core::Result<IkFkKeyReview> review_ik_fk_key(
        std::string_view rig_identity, character::CharacterId character,
        character::RationalTime tick, std::uint64_t expected_generation,
        core::Revision expected_project_revision, character::ControlId chain_mode = {}) const;
    // Move or remove one reproducible terminal FK-to-IK key group.
    [[nodiscard]] core::Result<IkFkKeyReview> review_ik_fk_key_edit(
        std::string_view rig_identity, character::CharacterId character,
        character::RationalTime source_tick, std::optional<character::RationalTime> destination_tick,
        std::uint64_t expected_generation, core::Revision expected_project_revision,
        character::ControlId chain_mode = {}) const;
    // Set or erase a six-axis target/pole group inside an already active IK span.
    [[nodiscard]] core::Result<IkFkKeyReview> review_ik_target_key(
        std::string_view rig_identity, character::CharacterId character, character::RationalTime tick,
        std::optional<IkTargetKeyValues> controls, std::uint64_t expected_generation,
        core::Revision expected_project_revision, character::ControlId chain_mode = {}) const;
    [[nodiscard]] core::Result<IkFkKeyReview> review_fk_rotation_key(
        std::string_view rig_identity, character::CharacterId character, character::RationalTime tick,
        std::optional<FkRotationKeyValues> controls, std::uint64_t expected_generation,
        core::Revision expected_project_revision, character::ControlId chain_mode = {}) const;
    [[nodiscard]] core::Result<ControlWorkspaceView> control_workspace_source(
        std::uint64_t expected_generation, core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<AdoptControlWorkspaceRequest> prepare_rest_control_workspace(
        std::string_view rig_identity, character::CharacterId character, scene::ObjectId object,
        std::uint32_t ticks_per_second, std::uint64_t expected_generation,
        core::Revision expected_project_revision, std::string justification) const;
    [[nodiscard]] core::Result<ControlWorkspacePoseView> evaluate_control_workspace_pose(
        std::string_view rig_identity, character::CharacterId character,
        character::RationalTime tick, std::uint64_t expected_generation,
        core::Revision expected_project_revision, bool include_skin = false, character::ControlId chain_mode = {}) const;
    [[nodiscard]] core::Result<ControlWorkspacePoseView> preview_ik_fk_key_skin(const IkFkKeyReview& review) const;
    [[nodiscard]] core::Result<io::GltfRigAnimation> prepare_control_workspace_glb_animation(
        std::string_view rig_identity, character::CharacterId character, character::ControlId chain_mode,
        character::RationalTime first, std::int64_t last_tick, std::uint64_t expected_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<ControlWorkspaceRetargetView> preview_control_workspace_retarget(
        std::string_view source_rig, character::CharacterId character, character::RationalTime tick,
        character::ControlId chain_mode, std::string_view target_rig, scene::ObjectId target_object,
        const motion::RetargetMap& mapping, double translation_scale, std::uint64_t expected_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<io::GltfRigAnimation> prepare_control_workspace_retarget_glb_animation(
        std::string_view source_rig, character::CharacterId character, character::ControlId chain_mode,
        character::RationalTime first, std::int64_t last_tick, std::string_view target_rig, scene::ObjectId target_object,
        const motion::RetargetMap& mapping, double translation_scale, std::uint64_t expected_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<DispatchReceipt> save_retarget_clip(std::string name, const io::GltfRigAnimation& prepared,
        std::uint64_t expected_generation, core::Revision expected_project_revision, std::string justification);
    [[nodiscard]] core::Result<RetargetClipRange> retarget_clip_range(std::string_view name,
        std::uint64_t expected_generation, core::Revision expected_project_revision) const;
    [[nodiscard]] std::vector<std::string> retarget_clip_names(std::uint64_t expected_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<ControlWorkspaceSkinView> preview_saved_retarget_clip(std::string_view name, std::int64_t tick,
        std::uint64_t expected_generation, core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<io::GltfRigAnimation> prepare_saved_retarget_glb_animation(std::string_view name,
        std::uint64_t expected_generation, core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<DispatchReceipt> trim_retarget_clip(std::string_view name, core::Revision clip_revision,
        std::int64_t first, std::int64_t last, std::uint64_t expected_generation,
        core::Revision expected_project_revision, std::string justification);
    [[nodiscard]] core::Result<DispatchReceipt> set_retarget_clip_layers(std::string_view name, core::Revision clip_revision,
        std::vector<project::RetargetClipLayer> layers, std::uint64_t expected_generation,
        core::Revision expected_project_revision, std::string justification);
    // Historical inspection only: internal integrity is checked, but this is
    // not a current/evaluable rig or evidence that source geometry is fresh.
    [[nodiscard]] core::Result<HistoricalAutorigView> historical_autorig(
        std::string_view identity, std::uint64_t expected_project_generation,
        core::Revision expected_project_revision) const;
    [[nodiscard]] core::Result<UnadmittedModeKeyDraftView> unadmitted_mode_key_draft(
        std::string_view identity, std::uint64_t expected_project_generation,
        std::string_view expected_source_namespace, core::Revision expected_project_revision) const;
    // Computes a switch proposal only; no control values or mode are applied.
    [[nodiscard]] core::Result<pose::IkFkSwitchProposal> propose_autorig_ik_fk_switch(
        std::string_view identity, std::uint64_t expected_project_generation,
        core::Revision expected_project_revision, std::size_t chain_index,
        pose::IkFkMode target_mode, const pose::LocalPose& locals,
        const std::optional<pose::IkControlState>& world_ik = std::nullopt) const;
    [[nodiscard]] core::Result<core::Revision> next_curve_path_revision(
        std::string_view identity) const;
    [[nodiscard]] core::Result<core::Revision> next_road_source_revision(
        std::string_view identity) const;
    [[nodiscard]] core::Result<core::Revision> next_sweep_source_revision(
        std::string_view identity) const;
    [[nodiscard]] core::Result<core::Revision> next_biological_authoring_revision(
        const project::BiologicalAuthoringKey& key) const;
    [[nodiscard]] core::Result<core::Revision> next_sign_text_source_revision(
        std::string_view identity) const;
    [[nodiscard]] core::Result<project::MaterialGraph> material_graph_source(
        std::string_view identity) const;
    [[nodiscard]] core::Result<editor::AuthoringPreview> begin_preview(
        editor::PreviewKind kind) const;
    [[nodiscard]] core::Result<TexturingReview> review_texturing(
        const TexturingCommand& command) const;
    [[nodiscard]] core::Result<MeshCleanupReview> review_mesh_cleanup(
        scene::ObjectId object, std::vector<geometry::VertexId> candidates,
        MeshCleanupOptions options) const;
    [[nodiscard]] core::Result<MeshCleanupReview> review_mesh_cleanup_issues(
        scene::ObjectId object, MeshCleanupOptions options) const;
    [[nodiscard]] core::Result<UnreferencedVertexRemovalReview> review_unreferenced_vertex_removal(
        scene::ObjectId object, std::vector<geometry::VertexId> vertices) const;
    [[nodiscard]] core::Result<PluginGeometryReview> review_plugin_geometry(
        const plugin_protocol::GeometryCandidate& candidate,
        const plugin_protocol::Envelope& request, std::string object_name) const;
    [[nodiscard]] core::Result<MeshCleanupIssueReport> inspect_mesh_cleanup_issues(
        scene::ObjectId object) const;
    [[nodiscard]] core::Result<AttachedEvaluationGraph> inspect_attached_evaluation_graph() const;
    [[nodiscard]] core::Result<geometry::SweptMeshProduct> evaluate_attached_sweep_graph(
        const AttachedEvaluationGraph& source, eval::NodeId output,
        std::optional<attributes::UvSetId> uv_set = std::nullopt) const;
    [[nodiscard]] core::Result<SweepOutputBakeReview> review_sweep_output_bake(
        const AttachedEvaluationGraph& source, eval::NodeId output,
        std::optional<render::MaterialId> material = std::nullopt) const;
    [[nodiscard]] core::Result<SweepGroupBakeReview> review_sweep_group_bake(
        const AttachedEvaluationGraph& source, std::span<const eval::NodeId> outputs,
        std::optional<render::MaterialId> default_material = std::nullopt) const;
    [[nodiscard]] core::Result<geometry::SweptMeshProduct> evaluate_authored_sweep_graph(
        std::string_view sweep_identity) const;
    [[nodiscard]] core::Result<SweepEvaluationGraphReview> review_sweep_evaluation_graph(
        std::string_view sweep_identity, std::optional<eval::NodeId> rebound_output = std::nullopt) const;
    [[nodiscard]] core::Result<SweepEvaluationGraphReview> review_sweep_graph_material(
        const AttachedEvaluationGraph& source, eval::NodeId target, render::MaterialId material) const;
    [[nodiscard]] core::Result<EvaluationGraphParameterReview> review_evaluation_graph_parameters(
        const AttachedEvaluationGraph& source, std::vector<eval::GraphParameterEdit> edits) const;
    [[nodiscard]] core::Result<DispatchReceipt> commit_preview(
        HumanActionAdmission admission,
        editor::AuthoringPreview& preview,
        OperationSource source = OperationSource::human,
        std::string_view provenance_id = {});
    [[nodiscard]] ApplicationSnapshot snapshot() const;
    [[nodiscard]] core::Result<ModuleSnapReview> review_module_snap(const SnapModuleAnchorsAction& action) const;
    [[nodiscard]] core::Result<std::vector<ChildModuleMateReview>> review_child_module_mates(
        const RefreshChildModuleMatesAction& action) const;
    [[nodiscard]] core::Result<BoundaryBridgeReview> review_boundary_bridge(const BridgeBoundaryCopyAction& action) const;
    [[nodiscard]] core::Result<LightmapUvReview> review_unique_lightmap_uv(
        const GenerateUniqueLightmapUvAction& action) const;
    [[nodiscard]] core::Result<UvIslandPackReview> review_uv_island_pack(const PackUvIslandsAction& action) const;
    [[nodiscard]] core::Result<UvRelaxReview> review_uv_relaxation(const RelaxUvTrianglesAction& action) const;
    [[nodiscard]] core::Result<BakeCageCaptureReview> review_bake_cage_capture(const CaptureBakeCageAction& action) const;
    [[nodiscard]] core::Result<DegenerateUvRepairReview> review_degenerate_uv_repair(
        const RepairDegenerateUvAction& action) const;
    [[nodiscard]] core::Result<BooleanMeshCopyReview> review_boolean_mesh_copy(const BooleanMeshCopyAction& action) const;
    [[nodiscard]] core::Result<StaticMeshCopyReview> review_mirrored_mesh_copy(const MirrorMeshCopyAction& action) const;
    [[nodiscard]] core::Result<StaticMeshCopyReview> review_subdivided_mesh_copy(const SubdivideMeshCopyAction& action) const;
    [[nodiscard]] core::Result<UvIslandCopyReview> review_uv_island_copy(const UvIslandCopyAction& action) const;
    [[nodiscard]] core::Result<KnifeFaceStripReview> review_knife_face_strip(const KnifeFaceStripAction& action) const;
    [[nodiscard]] core::Result<NativeEdgeBasis> native_edge_basis(
        scene::ObjectId object, geometry::EdgeId edge,
        std::uint64_t expected_generation, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<assets::Sha256Digest> native_loop_cut_signature(
        scene::ObjectId object, geometry::EdgeId seed,
        std::uint64_t expected_generation, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<std::vector<NativeMeshPreviewSegment>> native_mesh_preview_segments(
        const editor::AuthoringPreview& preview) const;
    // Exact bounded loss disclosure for an active attribute-preserving face
    // deletion preview. This is read-only and does not authorize a commit.
    [[nodiscard]] core::Result<NativeFaceDeletionImpact> native_face_deletion_attribute_impact(
        const editor::AuthoringPreview& preview) const;
    [[nodiscard]] core::Result<std::vector<NativeVertexSlideSupport>> native_vertex_slide_supports(
        scene::ObjectId object, geometry::VertexId vertex,
        std::uint64_t expected_generation, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<std::vector<geometry::FaceId>> native_triangle_pair_candidates(
        scene::ObjectId object, geometry::FaceId triangle,
        std::uint64_t expected_generation, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<double> directed_split_factor(
        scene::ObjectId object, geometry::EdgeId edge, geometry::VertexId from,
        double fraction, std::uint64_t expected_generation, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<project::ProjectDocument> authoring_viewport_source(
        core::Revision expected_revision) const;
    // Read-only, digest-verified derived pixels from the saved project's store.
    // Native hosts retain this request with the matching immutable source.
    [[nodiscard]] core::Result<production::AuthoringViewportRequest> prepare_authoring_viewport_request(
        const production::AuthoringViewportRequest& request, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<production::AuthoringViewportImage> render_authoring_viewport(
        const production::AuthoringViewportRequest& request, core::Revision expected_revision) const;
    [[nodiscard]] core::Result<assets::Sha256Digest> native_structure_signature(
        scene::ObjectId object,
        std::variant<std::monostate, geometry::FaceId, geometry::VertexId> component) const;
    [[nodiscard]] core::Result<std::vector<NativeStructureMatch>> find_native_structure_matches(
        NativeTraceTargetKind kind,
        const assets::Sha256Digest& signature,
        std::optional<scene::ObjectId> excluded_object = std::nullopt) const;
    // Replays a face-topology chain on a private copy of the object's mesh to
    // resolve every step's face and absolute distance, verifying each step's
    // recorded pre-command face signature and post-command object signature.
    // Native face IDs are allocated deterministically per mesh, so the
    // resolved faces are the ones a speculative run of the same chain edits.
    // Read-only: the project document is never modified.
    [[nodiscard]] core::Result<std::vector<NativeFaceChainResolution>> resolve_native_face_chain(
        scene::ObjectId object,
        geometry::FaceId first_face,
        std::span<const NativeFaceChainStep> steps) const;

    [[nodiscard]] const WorkspaceState& workspace() const noexcept { return workspace_; }
    [[nodiscard]] core::Result<void> can_close(bool discard_dirty = false) const;

private:
    friend class ::carto::agent::AgentTask;
    friend class ::carto::agent::SceneQuery;
    friend class HumanApplicationAccess;
    [[nodiscard]] core::Result<DispatchReceipt> create_railing_sources(
        HumanActionAdmission, RailingSourceReview& review, std::string justification);
    [[nodiscard]] core::Result<project::SweepEvaluationOutput> resolve_attached_sweep_output(
        const AttachedEvaluationGraph& source, eval::NodeId output) const;
    [[nodiscard]] core::Result<eval::EvaluationGraph> load_current_evaluation_graph(
        const AttachedEvaluationGraph& source) const;
    [[nodiscard]] core::Result<SweepOutputBakeReview> review_resolved_sweep_bake(
        const AttachedEvaluationGraph& source, eval::NodeId output,
        const project::SweepEvaluationOutput& sweep, std::optional<render::MaterialId> material,
        std::map<render::MaterialId, attributes::UvSetId>* prepared_materials = nullptr) const;
    [[nodiscard]] core::Result<geometry::SweptMeshProduct> evaluate_reviewed_sweep_bake(
        const SweepOutputBakeReview& review, const eval::EvaluationGraph& graph) const;
    [[nodiscard]] static std::string sweep_bake_lineage(const SweepOutputBakeReview& review);
    [[nodiscard]] core::Result<std::shared_ptr<const production::AuthoringTextureLibrary>>
    load_authoring_textures(std::span<const assets::TextureAssetId> used) const;
    [[nodiscard]] core::Result<FurCoatPreviewComparison> render_fur_coat_views(
        const FurCoatMaterialRequest& request, const assets::Sha256Digest& review_digest,
        FurCoatPreviewOptions options, bool show_original, bool show_coat) const;
    [[nodiscard]] core::Result<FurCoatPreviewComparison> render_fur_coat_views(
        const FurCoatMaterialRequest& request, const FurCoatMaterialReview& coat,
        FurCoatPreviewOptions options, bool show_original, bool show_coat,
        std::optional<FurCoatMeshReview::ViewSources>& sources) const;
    [[nodiscard]] core::Result<FurCoatMeshReview::CoatedView> prepare_fur_coat_preview_material(
        const FurCoatMaterialRequest& request, const FurCoatMaterialReview& coat,
        const production::AuthoringTextureLibrary* original_textures) const;
    std::shared_ptr<const std::uint8_t> fur_coat_review_identity_ =
        std::make_shared<const std::uint8_t>(0U);
    [[nodiscard]] core::Result<DispatchReceipt> bake_sweep_output(
        HumanActionAdmission, SweepOutputBakeReview& review, std::string name, std::string justification);
    [[nodiscard]] core::Result<DispatchReceipt> bake_sweep_group(
        HumanActionAdmission, SweepGroupBakeReview& review, std::string name, std::string justification);
    [[nodiscard]] core::Result<DispatchReceipt> attach_sweep_evaluation_graph(
        HumanActionAdmission, SweepEvaluationGraphReview& review, std::string justification);
    [[nodiscard]] core::Result<DispatchReceipt> commit_evaluation_graph_blob(
        std::string_view bytes, const assets::Sha256Digest& digest, std::string label, std::string operation);
    [[nodiscard]] core::Result<DispatchReceipt> commit_evaluation_graph_blob(
        project::ProjectDocument candidate, std::string_view bytes, const assets::Sha256Digest& digest,
        std::string label, std::string operation, AffectedSet affected = {},
        std::optional<ParameterPayload> parameters = std::nullopt);
    [[nodiscard]] core::Result<DispatchReceipt> commit_evaluation_graph_parameters(
        HumanActionAdmission, EvaluationGraphParameterReview& review, std::string justification);
    std::shared_ptr<const std::uint8_t> evaluation_graph_review_identity_ =
        std::make_shared<const std::uint8_t>(0U);
    [[nodiscard]] ApplicationSnapshot snapshot_with_attribute_overlays(
        std::span<const scene::ObjectId> reviewed_objects) const;
    [[nodiscard]] core::Result<DispatchReceipt> adopt_control_workspace(
        HumanActionAdmission admission, const AdoptControlWorkspaceRequest& request);
    [[nodiscard]] core::Result<DispatchReceipt> accept_ik_fk_key(
        HumanActionAdmission admission, IkFkKeyReview& review, std::string justification);
    [[nodiscard]] core::Result<IkFkKeyReview> review_ik_fk_key_change(
        std::string_view rig_identity, character::CharacterId character,
        character::RationalTime source_tick, character::RationalTime tick, IkFkKeyChange change,
        std::uint64_t expected_generation, core::Revision expected_project_revision, character::ControlId chain_mode,
        std::optional<IkTargetKeyValues> requested_target = std::nullopt,
        std::optional<FkRotationKeyValues> requested_fk = std::nullopt) const;
    std::shared_ptr<const std::uint8_t> ik_fk_review_identity_ =
        std::make_shared<const std::uint8_t>(0U);
    [[nodiscard]] core::Result<DispatchReceipt> commit_autorig(
        HumanActionAdmission admission, const AcceptAutorigRequest& request);
    [[nodiscard]] core::Result<const geometry::EditableMesh*> autorig_review_mesh(const StaticMeshCopyBasis& basis) const;
    [[nodiscard]] core::Result<DispatchReceipt> adopt_reviewed_autorig(HumanActionAdmission, AutorigAdoptionReview& review);
    std::shared_ptr<const std::uint8_t> autorig_adoption_identity_ = std::make_shared<const std::uint8_t>(0U);
    [[nodiscard]] core::Result<DispatchReceipt> configure_autorig_ik_fk(
        HumanActionAdmission admission, const ConfigureAutorigIkFkRequest& request);
    [[nodiscard]] core::Result<DispatchReceipt> store_unadmitted_mode_key_draft(
        HumanActionAdmission admission, const StoreUnadmittedModeKeyDraftRequest& request);
    [[nodiscard]] core::Result<DispatchReceipt> clear_historical_autorig_ik_fk(
        HumanActionAdmission admission, const ClearHistoricalAutorigIkFkRequest& request);
    [[nodiscard]] core::Result<DispatchReceipt> commit_mesh_cleanup(
        HumanActionAdmission admission, MeshCleanupReview& review, std::string justification);
    [[nodiscard]] core::Result<DispatchReceipt> commit_unreferenced_vertex_removal(
        HumanActionAdmission admission, UnreferencedVertexRemovalReview& review, std::string justification);
    std::shared_ptr<const std::uint8_t> cleanup_review_identity_ =
        std::make_shared<const std::uint8_t>(0U);
    [[nodiscard]] core::Result<DispatchReceipt> commit_plugin_geometry(
        HumanActionAdmission admission, PluginGeometryReview& review, std::string justification);
    std::shared_ptr<const std::uint8_t> plugin_geometry_review_identity_ =
        std::make_shared<const std::uint8_t>(0U);

    [[nodiscard]] core::Result<void> set_workspace(WorkspaceState workspace);
    [[nodiscard]] core::Result<DispatchReceipt> new_project(const NewProjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> open_project(const OpenProjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> recover_project(
        const RecoverProjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> save_project(const SaveProjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> execute_command(
        std::unique_ptr<editor::EditorCommand> command,
        std::string action,
        AffectedSet affected = {},
        std::optional<ParameterPayload> parameters = std::nullopt);
    [[nodiscard]] core::Result<DispatchReceipt> accept_command_mutation(
        std::string action,
        core::Revision revision_before,
        project::ProjectDocument before_document,
        AffectedSet affected = {},
        std::optional<ParameterPayload> parameters = std::nullopt);
    [[nodiscard]] core::Result<DispatchReceipt> select_object(const SelectObjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_vertex(const SelectVertexAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_face(const SelectFaceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_face_batch(
        const SelectFaceBatchAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_edge(const SelectEdgeAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> convert_selection(
        const ConvertSelectionAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> expand_selection(
        const ExpandSelectionAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_shortest_path(
        const SelectShortestPathAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> dispatch_action(
        HumanActionAdmission admission, const ApplicationAction& action,
        OperationSource source, std::string_view provenance_id, bool confirmed_triangle_pair,
        bool confirmed_face_attribute_review);
    [[nodiscard]] core::Result<DispatchReceipt> invoke_tool(
        const InvokeToolAction& action, bool confirmed_triangle_pair = false,
        bool confirmed_face_attribute_review = false);
    [[nodiscard]] core::Result<void> rebind_last_tool_selection();
    [[nodiscard]] core::Result<DispatchReceipt> repeat_last_tool();
    [[nodiscard]] core::Result<DispatchReceipt> adjust_last_tool(
        const AdjustLastToolAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_box(const CreateBoxAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_plane(const CreatePlaneAction& action);
    [[nodiscard]] static core::Result<scene::ObjectId> stage_sweep_bake(
        project::ProjectDocument& candidate, project::MaterialCatalog& catalog,
        geometry::SweptMeshProduct product, std::string name, std::optional<render::MaterialId> material);
    [[nodiscard]] static core::Result<void> stage_railing_member(
        project::ProjectDocument& candidate, const geometry::RailingMemberSource& member);
    [[nodiscard]] static core::Result<void> retire_railing_member(
        project::ProjectDocument& candidate, const geometry::RailingMemberSource& member);
    [[nodiscard]] core::Result<DispatchReceipt> create_panel_with_opening(const CreatePanelWithOpeningAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_solid_stair(const CreateSolidStairAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_sketch_pad(const CreateSketchPadAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_saved_sketch_pad(
        const CreateSketchPadAction& action, geometry::EditableMesh mesh);
    [[nodiscard]] core::Result<DispatchReceipt> regenerate_sketch_pad(const RegenerateSketchPadAction& action);
    struct PreparedSketchPadRegeneration {
        project::SketchPadRecipe recipe;
        geometry::EditableMesh mesh;
        assets::Sha256Digest candidate_digest;
        assets::Sha256Digest recipe_digest;
    };
    [[nodiscard]] core::Result<PreparedSketchPadRegeneration> prepare_sketch_pad_regeneration(
        const RegenerateSketchPadAction& action, bool for_review) const;
    [[nodiscard]] core::Result<DispatchReceipt> create_mirrored_mesh_copy(const MirrorMeshCopyAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_subdivided_mesh_copy(const SubdivideMeshCopyAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_uv_island_copy(const UvIslandCopyAction& action);
    [[nodiscard]] core::Result<geometry::EditableMesh> prepare_uv_island_copy(
        const UvIslandCopyAction& action, const geometry::EditableMesh& source,
        std::vector<geometry::FaceId>* reviewed_faces = nullptr) const;
    [[nodiscard]] core::Result<DispatchReceipt> create_boundary_bridge_copy(const BridgeBoundaryCopyAction& action);
    [[nodiscard]] core::Result<geometry::EditableMesh> prepare_boundary_bridge(
        const BridgeBoundaryCopyAction& action, const geometry::EditableMesh& mesh,
        geometry::BoundaryBridgeRealization* realization = nullptr) const;
    [[nodiscard]] core::Result<DispatchReceipt> create_boolean_mesh_copy(const BooleanMeshCopyAction& action);
    [[nodiscard]] core::Result<geometry::EditableMesh> prepare_boolean_mesh_copy(
        const BooleanMeshCopyAction& action, const geometry::EditableMesh& target,
        std::size_t* merged_planar_edges = nullptr, std::vector<std::uint32_t>* face_sources = nullptr) const;
    [[nodiscard]] core::Result<DispatchReceipt> cut_knife_face_strip(const KnifeFaceStripAction& action);
    [[nodiscard]] core::Result<KnifeFaceStripReview> prepare_knife_face_strip(
        const KnifeFaceStripAction& action, std::optional<project::ProjectDocument>& candidate) const;
    [[nodiscard]] core::Result<void> validate_static_mesh_copy_operand(
        const scene::SceneObject& source, std::uint64_t mesh_asset) const;
    [[nodiscard]] core::Result<const geometry::EditableMesh*> resolve_static_mesh_copy_source(
        const StaticMeshCopyBasis& basis) const;
    [[nodiscard]] core::Result<StaticMeshCopyReview> review_static_mesh_copy(
        const StaticMeshCopyBasis& basis,
        const std::function<core::Result<geometry::EditableMesh>(const geometry::EditableMesh&)>& build) const;
    enum class MeshCopyMaterialScope { all_assigned, retained_regions };
    [[nodiscard]] core::Result<DispatchReceipt> create_static_mesh_copy(
        const StaticMeshCopyBasis& basis, std::string_view suffix, std::string label,
        const std::function<core::Result<geometry::EditableMesh>(const geometry::EditableMesh&)>& build,
        std::string_view journal_detail = {}, assets::Sha256Digest reviewed_mesh_digest = {},
        MeshCopyMaterialScope material_scope = MeshCopyMaterialScope::all_assigned);
    [[nodiscard]] core::Result<DispatchReceipt> snap_module_anchors(const SnapModuleAnchorsAction& action);
    [[nodiscard]] core::Result<ModuleSnapReview> review_module_snap_impl(
        const SnapModuleAnchorsAction& action, bool allow_unchanged, const scene::Scene* staged_scene = nullptr) const;
    [[nodiscard]] core::Result<std::vector<SnapModuleAnchorsAction>> load_child_module_mates(
        scene::ObjectId target, bool include_descendants) const;
    [[nodiscard]] core::Result<DispatchReceipt> refresh_child_module_mates(const RefreshChildModuleMatesAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> save_module_mate(
        const SnapModuleAnchorsAction& action, const ModuleSnapReview& review);
    [[nodiscard]] core::Result<DispatchReceipt> detach_module(const DetachModuleAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> commit_module_detachment(
        project::ProjectDocument candidate, const DetachModuleAction& action, const core::Transform& world_pose);
    [[nodiscard]] core::Result<DispatchReceipt> create_mesh_object(
        const CreateMeshObjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_gltf_scene(
        const ImportGltfSceneAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> append_sculpt_stroke(
        const AppendSculptStrokeAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> append_sculpt_surface_stroke(
        const AppendSculptSurfaceStrokeAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> commit_sculpt_stroke(
        std::uint64_t mesh_asset,
        scene::ObjectId object,
        production::SculptStroke stroke,
        std::string action_name,
        AffectedSet affected,
        std::optional<ParameterPayload> parameters = std::nullopt);
    [[nodiscard]] core::Result<DispatchReceipt> set_sculpt_layer_visibility(
        const SetSculptLayerVisibilityAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_sculpt_layer_weight(
        const SetSculptLayerWeightAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> move_sculpt_layer(
        const MoveSculptLayerAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_garment_source(
        const CreateGarmentSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_garment_fabric(
        const SetGarmentFabricAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> detach_garment_cloth_receipt(
        const DetachGarmentClothReceiptAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_garment_collision_capsule(
        const SetGarmentCollisionCapsuleAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_garment_pin(
        const SetGarmentPinAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_garment_attachment(
        const SetGarmentAttachmentAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> split_garment_panel(
        const SplitGarmentPanelAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_garment_panel_faces(
        const SelectGarmentPanelFacesAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_garment_seam_edges(
        const SelectGarmentSeamEdgesAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_garment_anchor_vertex(
        const SelectGarmentAnchorVertexAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> select_garment_pattern_vertex(
        const SelectGarmentPatternVertexAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> apply_skin_weight_paint(const ApplySkinWeightPaintAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> apply_skin_weight_stroke(const ApplySkinWeightStrokeAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> convert_garment_anchor(
        const ConvertGarmentAnchorAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> upgrade_garment_source(
        const UpgradeGarmentSourceAction& action);
    [[nodiscard]] core::Result<production::GarmentAsset> reviewed_garment_for_selection(
        std::uint64_t generation, core::Revision project_revision, scene::ObjectId object_id,
        std::uint64_t mesh_asset, core::Revision mesh_revision,
        assets::Sha256Digest garment_digest) const;
    [[nodiscard]] core::Result<DispatchReceipt> add_garment_seam(
        const AddGarmentSeamAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_garment_seam_chains(
        const AddGarmentSeamChainsAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> edit_garment_seam(
        const EditGarmentSeamAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> update_sculpt_layer(
        core::Revision expected_project_revision,
        std::uint64_t expected_project_generation,
        std::uint64_t mesh_asset,
        std::string_view layer_identity,
        std::optional<bool> visible,
        std::optional<double> weight,
        std::optional<std::size_t> target_index,
        std::string action_name);
    [[nodiscard]] core::Result<DispatchReceipt> duplicate_mesh_instance(
        const DuplicateMeshInstanceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> duplicate_mesh_instance_batch(
        const DuplicateMeshInstanceBatchAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_plant_scatter_batch(
        const CreatePlantScatterBatchAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_engineering_fixture();
    [[nodiscard]] core::Result<DispatchReceipt> import_engineering_authoring(
        const ImportEngineeringAuthoringAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_engineering_bom_csv(
        const ImportEngineeringBomCsvAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_engineering_requirement_csv(
        const ImportEngineeringRequirementCsvAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> attach_engineering_evidence(
        const AttachEngineeringEvidenceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_engineering_requirement(
        const CreateEngineeringRequirementAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> review_engineering_requirement(
        const ReviewEngineeringRequirementAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_engineering_characteristic(
        const CreateEngineeringCharacteristicAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_engineering_target(
        const CreateEngineeringTargetAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_engineering_path_result(
        const ImportEngineeringPathResultAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> update_engineering_workcell(
        const UpdateEngineeringWorkcellAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_engineering_keep_out(
        const CreateEngineeringKeepOutAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_engineering_workcell_frame(
        const CreateEngineeringWorkcellFrameAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> review_engineering_target(
        const ReviewEngineeringTargetAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> invalidate_engineering_source(
        const InvalidateEngineeringSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_condition_fixture();
    [[nodiscard]] core::Result<DispatchReceipt> import_condition_authoring(
        const ImportConditionAuthoringAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> bind_condition_asset_object(
        const BindConditionAssetObjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_condition_interaction_anchor(
        const AddConditionInteractionAnchorAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_condition_prefab(
        const AddConditionPrefabAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> instantiate_condition_prefab(
        const InstantiateConditionPrefabAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> rebase_condition_prefab(
        const RebaseConditionPrefabAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> replace_connection_port_graph(
        const ReplaceConnectionPortGraphAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_connection_port(
        const AddConnectionPortAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> remove_connection_port(
        const RemoveConnectionPortAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> remove_connection_edge(
        const RemoveConnectionEdgeAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> connect_condition_prefab_sockets(
        const ConnectConditionPrefabSocketsAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_condition_collection(
        const AddConditionCollectionAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_condition_region_kit(
        const AddConditionRegionKitAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> add_condition_kinematic_assembly(
        const AddConditionKinematicAssemblyAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> replace_condition_authored_record(
        const ReplaceConditionAuthoredRecordAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> delete_condition_authored_record(
        const DeleteConditionAuthoredRecordAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> invalidate_condition_source(
        const InvalidateConditionSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> apply_source_reimport_plan(
        const ApplySourceReimportPlanAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> relink_moved_source(
        const RelinkMovedSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_spatial_field(
        const CreateSpatialFieldAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> paint_spatial_field(
        const PaintSpatialFieldAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_material(
        const CreateMaterialAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> update_material(
        const UpdateMaterialAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_material_region_assignment(
        const SetMaterialRegionAssignmentAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> assign_material_to_mesh(
        const AssignMaterialToMeshAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_rig_module(const ImportRigModuleAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_body_skeleton(const CreateBodySkeletonAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_gltf_material_library(const ImportGltfMaterialLibraryAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> apply_object_aging(const ApplyObjectAgingAction&);
    [[nodiscard]] core::Result<DispatchReceipt> remove_object_aging(const RemoveObjectAgingAction&);
    [[nodiscard]] core::Result<DispatchReceipt> apply_shared_rig(const ApplySharedRigAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> capture_shared_rig(const CaptureSharedRigModuleAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> unlink_shared_rig(const UnlinkSharedRigAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> generate_unique_lightmap_uv(
        const GenerateUniqueLightmapUvAction& action);
    [[nodiscard]] core::Result<production::UniqueLightmapUvArtifact> prepare_unique_lightmap_uv(
        const GenerateUniqueLightmapUvAction& action, bool agent_names) const;
    [[nodiscard]] core::Result<DispatchReceipt> pack_uv_islands(
        const PackUvIslandsAction& action);
    [[nodiscard]] core::Result<production::UvIslandPackArtifact> prepare_uv_island_pack(
        const PackUvIslandsAction& action) const;
    [[nodiscard]] core::Result<DispatchReceipt> relax_uv_triangles(
        const RelaxUvTrianglesAction& action);
    struct PreparedUvRelaxation {
        std::uint64_t mesh_asset{};
        geometry::EditableMesh result;
    };
    [[nodiscard]] core::Result<PreparedUvRelaxation> prepare_uv_relaxation(
        const RelaxUvTrianglesAction& action) const;
    [[nodiscard]] core::Result<production::DegenerateUvRepairProduct> prepare_degenerate_uv_repair(
        const RepairDegenerateUvAction& action) const;
    [[nodiscard]] core::Result<DispatchReceipt> repair_degenerate_uv(const RepairDegenerateUvAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> project_uv_planar(
        const ProjectUvPlanarAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_uv_coordinate(
        const SetUvCoordinateAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_uv_seam_mark(
        const SetUvSeamMarkAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> align_uv_seam(
        const AlignUvSeamAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_material_graph(
        const SetMaterialGraphAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_material_graph_binding(
        const SetMaterialGraphBindingAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_material_graph_inputs(
        const SetMaterialGraphInputsAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> import_material_texture_source(
        const ImportMaterialTextureSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> adopt_baked_material_map(
        const AdoptBakedMaterialMapAction& action);
    struct PreparedBakeCageCapture {
        std::uint64_t target_mesh = 0U;
        geometry::EditableMesh mesh;
        BakeCageCaptureReview review;
    };
    [[nodiscard]] core::Result<PreparedBakeCageCapture> prepare_bake_cage_capture(
        const CaptureBakeCageAction& action, bool include_preview = false) const;
    [[nodiscard]] core::Result<DispatchReceipt> capture_bake_cage(const CaptureBakeCageAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> apply_fur_coat_material(
        const ApplyFurCoatMaterialAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> pack_material_maps(
        const PackMaterialMapsAction& action);
    [[nodiscard]] core::Result<void> copy_managed_sources_for_save(
        const std::filesystem::path& destination) const;
    [[nodiscard]] core::Result<DispatchReceipt> accept_texturing(
        HumanActionAdmission, TexturingReview& review, std::string justification);
    [[nodiscard]] core::Result<DispatchReceipt> reimport_material_texture_source(
        const ReimportMaterialTextureSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_presentation_catalog(
        const SetPresentationCatalogAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_project_authoring_standards(
        const SetProjectAuthoringStandardsAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> commit_material_catalog(
        project::MaterialCatalog catalog,
        core::Revision expected_project_revision,
        std::string action);
    [[nodiscard]] core::Result<DispatchReceipt> set_road_authoring(
        const SetRoadAuthoringAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_standalone_curve_path(
        const SetStandaloneCurvePathAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_road_surface_instance(
        const CreateRoadSurfaceInstanceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_sweep_source(
        const SetSweepSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_biological_authoring(
        const SetBiologicalAuthoringAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_sign_text_source(
        const SetSignTextSourceAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> set_decal_placement(
        const SetDecalPlacementAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_sign_text_object(
        const CreateSignTextObjectAction& action);
    [[nodiscard]] core::Result<DispatchReceipt> create_biological_proxy_instance(
        const CreateBiologicalProxyInstanceAction& action);
    [[nodiscard]] core::Result<ApplicationAction> preview_action(
        const editor::AuthoringPreview& preview) const;
    [[nodiscard]] core::Result<DispatchReceipt> undo();
    [[nodiscard]] core::Result<DispatchReceipt> redo();
    [[nodiscard]] core::Result<void> append_mutation_event(
        std::string_view action,
        core::Revision revision_before,
        core::Revision revision_after);
    [[nodiscard]] core::Result<DispatchReceipt> accept_speculative_result(
        const project::ProjectDocument& candidate,
        core::Revision expected_revision,
        std::string_view task_id,
        std::string_view objective_digest,
        std::string_view diff_digest);
    [[nodiscard]] core::Result<DispatchReceipt> accept_agent_project_merge(
        const project::ProjectDocument& candidate,
        core::Revision expected_revision,
        std::string_view task_id,
        std::string_view review_digest,
        std::string_view candidate_digest,
        std::string_view selected_source,
        std::string_view justification);
    [[nodiscard]] core::Result<DispatchReceipt> install_agent_rebase_branch(
        const project::ProjectDocument& candidate,
        core::Revision expected_revision,
        std::string_view checkpoint_task_id,
        std::string_view plan_context_digest,
        std::string_view checkpoint_source_digest);
    [[nodiscard]] core::Result<project::ProjectDocument> merge_agent_rebase_document(
        const project::ProjectDocument& base,
        const project::ProjectDocument& speculative,
        const std::vector<scene::ObjectId>& read_objects,
        const std::vector<std::uint64_t>& read_mesh_assets,
        const std::vector<scene::ObjectId>& write_objects,
        const std::vector<std::uint64_t>& write_mesh_assets,
        const std::vector<project::MaterialRegionKey>& read_material_regions = {},
        const std::vector<project::MaterialRegionKey>& write_material_regions = {}) const;
    [[nodiscard]] core::Result<project::ProjectDocument> merge_agent_rebase_step_document(
        const project::ProjectDocument& base,
        const project::ProjectDocument& speculative,
        const std::vector<scene::ObjectId>& write_objects,
        const std::vector<std::uint64_t>& write_mesh_assets,
        std::uint64_t revision_delta) const;
    [[nodiscard]] core::Result<void> install_agent_checkpoint_source(
        project::ProjectDocument checkpoint_source);
    struct SpeculativeCopyTag final {};
    ApplicationSession(const ApplicationSession& source, SpeculativeCopyTag);
    struct PreparedJournal {
        journal::Journal journal;
        bool created_file = false;
        bool appended_baseline = false;
        std::uintmax_t original_bytes = 0U;
    };
    [[nodiscard]] core::Result<PreparedJournal> prepare_journal(
        const std::filesystem::path& project_path,
        const project::ProjectDocument& document) const;
    [[nodiscard]] core::Result<void> require_discard_confirmation(bool discard_dirty) const;

    [[nodiscard]] core::Result<DispatchReceipt> accepted(
        std::string action,
        core::Revision revision_before,
        AffectedSet affected = {},
        std::optional<ParameterPayload> parameters = std::nullopt);
    void append_native_operation_trace(NativeOperationTraceEntry entry);
    [[nodiscard]] core::Result<DispatchReceipt> failure(core::Diagnostic diagnostic);
    void reset_editor_state() noexcept;

    struct ViewportMeshCacheEntry {
        std::uint64_t project_generation = 0U;
        const geometry::EditableMesh* source = nullptr;
        core::Revision source_revision;
        std::shared_ptr<const geometry::CompiledMesh> mesh;
        std::shared_ptr<const ViewportState::MeshAttributeOverlayData> attribute_overlay;
        std::optional<core::Diagnostic> attribute_overlay_error;
        // Set when `mesh` is an evaluated sculpt preview of this stack digest.
        std::optional<assets::Sha256Digest> sculpt_digest;
        std::optional<core::Diagnostic> sculpt_error;
        // `mesh` is the compiled source while a background evaluation of
        // `sculpt_digest` is outstanding.
        bool sculpt_pending = false;
    };

    struct SculptPreviewProduct {
        std::optional<geometry::CompiledMesh> mesh;
    };

    struct SculptPreviewJob {
        std::uint64_t mesh_asset = 0U;
        std::uint64_t project_generation = 0U;
        const geometry::EditableMesh* source = nullptr;
        core::Revision source_revision;
        assets::Sha256Digest sculpt_digest;
        std::shared_ptr<SculptPreviewProduct> product;
    };

    [[nodiscard]] core::Result<void> submit_sculpt_preview(
        std::uint64_t mesh_asset,
        const geometry::EditableMesh& source,
        const project::SerializedSculptStack& stack) const;

    project::ProjectDocument document_;
    std::optional<std::filesystem::path> project_path_;
    // Retained at open so removing a companion later cannot enable base-only Save.
    bool opened_condition_link_companions_ = false;
    std::shared_ptr<LinkedSceneProvider> linked_scene_provider_;
    std::shared_ptr<const SculptPreviewProvider> sculpt_preview_provider_;
    bool sculpt_preview_enabled_ = false;
    std::optional<LinkedSceneIdentity> linked_scene_identity_;
    std::shared_ptr<const LinkedViewportScene> linked_viewport_;
    mutable core::Revision appearance_revision_;
    mutable std::uint64_t appearance_generation_ = 0U;
    mutable std::shared_ptr<const std::map<std::uint64_t, MeshAppearance>> appearance_cache_;
    core::Revision saved_revision_;
    std::uint64_t project_generation_ = 0;
    bool speculative_copy_ = false;
    // snapshot() is a UI-thread read boundary. The cache is mutable so a
    // read-only snapshot can retain derived geometry without changing the
    // authoritative project document.
    mutable std::map<std::uint64_t, ViewportMeshCacheEntry> viewport_mesh_cache_;
    // Background sculpt evaluation; absent unless enabled. Jobs own copies of
    // their inputs, so a running job never reads the live document.
    mutable std::unique_ptr<eval::EvaluationScheduler> sculpt_scheduler_;
    mutable std::map<std::uint64_t, SculptPreviewJob> sculpt_jobs_;
    mutable std::uint64_t next_sculpt_job_ = 0U;
    editor::SelectionState selection_;
    editor::CommandBus history_;
    editor::ToolRegistry tools_;
    std::optional<journal::Journal> journal_;
    WorkspaceState workspace_;
    std::vector<core::Diagnostic> problems_;
    std::vector<NativeOperationTraceEntry> native_operation_trace_;
    std::optional<InvokeToolAction> last_tool_action_;
    std::optional<editor::AuthoringContext> last_tool_context_;
    OperationId next_operation_id_ = 1U;
    OperationSource active_source_ = OperationSource::human;
    std::string active_provenance_id_;
};

} // namespace carto::application
