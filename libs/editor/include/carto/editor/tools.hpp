#pragma once

#include <carto/core/math.hpp>
#include <carto/core/result.hpp>
#include <carto/editor/command_bus.hpp>

#include <cstddef>
#include <functional>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace carto::editor {

inline constexpr std::size_t kMaxEdgeSharpBatchEdges = 512U;
inline constexpr std::size_t kMaxFaceNormalBatchFaces = 64U;

// The registered native kernel identity is editor metadata, not an AI
// capability. Keeping it beside the factory registration lets descriptive
// consumers detect an ID/factory contract drift instead of guessing from the
// display name or tool ID alone.
enum class ToolKernelKind {
    unclassified,
    editable_mesh_extrude_face,
    editable_mesh_inset_face,
    editable_mesh_delete_face,
    editable_mesh_set_vertex_position,
    editable_mesh_slide_vertex,
    editable_mesh_split_edge,
    editable_mesh_loop_cut,
    editable_mesh_bevel_edge,
    editable_mesh_bevel_vertex,
    editable_mesh_dissolve_edge,
    editable_mesh_tri_to_quad,
    editable_mesh_merge_vertices,
    editable_mesh_poke_face,
    editable_mesh_knife_cut,
    editable_mesh_merge_by_distance,
    editable_mesh_set_edge_sharp,
    editable_mesh_set_face_normal,
};

struct ToolDescriptor {
    std::string id;
    std::string display_name;
    ToolKernelKind kernel = ToolKernelKind::unclassified;
};

[[nodiscard]] core::Result<geometry::EditableMesh> prepare_face_custom_normal(
    const geometry::EditableMesh& mesh, geometry::FaceId face, core::Vec3d normal);
[[nodiscard]] core::Result<geometry::EditableMesh> prepare_face_custom_normals(
    const geometry::EditableMesh& mesh, const std::vector<geometry::FaceId>& faces, core::Vec3d normal);
[[nodiscard]] core::Result<geometry::EditableMesh> prepare_edge_sharp_marks(
    const geometry::EditableMesh& mesh, const std::vector<geometry::EdgeId>& edges, bool sharp);

struct ToolContext {
    ToolContext(
        ProjectCommandAdmission admission,
        project::ProjectDocument& document,
        const SelectionState& selection);

    [[nodiscard]] const SelectionState& selection() const noexcept { return selection_; }
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_extrude_selected_face_command(double distance, geometry::ExtrusionAttributePolicy policy =
        geometry::ExtrusionAttributePolicy::refuse, double uv_scale = 1.0) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_inset_selected_face_command(double distance, geometry::InsetEdgeTransferPolicy edge_policy =
        geometry::InsetEdgeTransferPolicy::refuse) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_set_selected_vertex_position_command(core::Vec3d position) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_set_selected_face_normal_command(core::Vec3d normal) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_clear_selected_mesh_normals_command() const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_set_selected_edge_sharp_command(bool sharp) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_slide_selected_vertex_command(
        std::optional<geometry::EdgeId> support_edge,
        double factor) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_delete_selected_face_command(bool remove_orphaned_vertices,
                                      bool preserve_surviving_attributes = false) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_split_selected_edge_command(double factor) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_loop_cut_selected_edge_command(double factor = 0.5) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_bevel_selected_edge_command(double width, std::uint32_t segments,
                                     double profile = 0.5, bool close_ends = false,
                                     std::optional<std::uint32_t> material_region = std::nullopt,
                                     bool isolate_strip_uv = false) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_bevel_selected_vertex_command(double width, std::uint32_t segments,
                                       double profile = 0.5, bool fit_cap_plane = false) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_dissolve_selected_edge_command() const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_tri_to_quad_selected_faces_command(
        std::optional<geometry::FaceId> second_triangle = std::nullopt) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_merge_selected_vertices_command(
        geometry::VertexMergeMode mode = geometry::VertexMergeMode::target,
        std::optional<geometry::VertexId> second_vertex = std::nullopt) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_merge_selected_vertices_by_distance_command(
        double distance, std::optional<geometry::VertexId> second_vertex = std::nullopt) const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_poke_selected_face_command() const;
    [[nodiscard]] core::Result<std::unique_ptr<EditorCommand>>
    make_knife_cut_selected_face_command(
        std::vector<core::Vec3d> path,
        geometry::KnifeInteriorTransferPolicy interior_transfer = geometry::KnifeInteriorTransferPolicy::typed_defaults) const;

private:
    friend class ::carto::application::ApplicationSession;

    ProjectCommandAdmission admission_;
    project::ProjectDocument& document_;
    const SelectionState& selection_;
};

// Fractions are measured from each edge's lower stable endpoint vertex ID.
struct KnifeChord {
    geometry::EdgeId first_edge;
    double first_fraction = 0.0;
    geometry::EdgeId second_edge;
    double second_fraction = 0.0;
};

struct ToolArguments {
    double distance = 0.0;
    core::Vec3d position{};
    bool remove_orphaned_vertices = true;
    double factor = 0.5;
    std::optional<geometry::EdgeId> support_edge;
    std::uint32_t segments = 1U;
    // Used by mesh.merge-vertices: target keeps the command's target position,
    // center moves it to the midpoint, and last_selected uses the latest vertex
    // pick as the survivor. The default command target remains the lower ID.
    geometry::VertexMergeMode merge_mode = geometry::VertexMergeMode::target;
    // Human-authored corner normal for mesh.set-face-normal. Zero is invalid,
    // so omitted arguments fail closed.
    core::Vec3d normal{};
    // Explicit source edge mark for mesh.set-edge-sharp. Omission fails closed.
    std::optional<bool> edge_sharp = std::nullopt;
    // Exact mesh-local path for the human viewport knife gesture. The tool
    // resolves its target only from the current one-face selection.
    std::vector<core::Vec3d> knife_path{};
    // 0.5 preserves the existing edge arc or flat vertex cap. Other tools
    // ignore this value.
    double bevel_profile = 0.5;
    std::optional<KnifeChord> knife_chord = std::nullopt;
    std::optional<geometry::FaceId> second_triangle = std::nullopt;
    std::optional<geometry::VertexId> second_vertex = std::nullopt;
    geometry::InsetEdgeTransferPolicy inset_edge_policy = geometry::InsetEdgeTransferPolicy::refuse;
    geometry::ExtrusionAttributePolicy extrusion_attribute_policy = geometry::ExtrusionAttributePolicy::refuse;
    double extrusion_uv_scale = 1.0;
    geometry::KnifeInteriorTransferPolicy knife_interior_transfer = geometry::KnifeInteriorTransferPolicy::typed_defaults;
    bool preserve_face_deletion_attributes = false;
    bool fit_vertex_bevel_cap = false;
    bool close_edge_bevel_ends = false;
    std::optional<std::uint32_t> bevel_material_region{};
    bool isolate_bevel_strip_uv = false;
};

using ToolFactory = std::function<core::Result<std::unique_ptr<EditorCommand>>(
    const ToolContext&,
    const ToolArguments&)>;

class ToolRegistry {
public:
    [[nodiscard]] core::Result<void> register_tool(
        ToolDescriptor descriptor,
        ToolFactory factory);
    [[nodiscard]] core::Result<void> register_builtin_tools();

    [[nodiscard]] core::Result<void> invoke(
        std::string_view tool_id,
        const ToolContext& context,
        const ToolArguments& arguments,
        CommandBus& history) const;

    [[nodiscard]] std::vector<ToolDescriptor> descriptors() const;

private:
    struct Entry {
        ToolDescriptor descriptor;
        ToolFactory factory;
    };

    std::map<std::string, Entry> tools_;
};

} // namespace carto::editor
