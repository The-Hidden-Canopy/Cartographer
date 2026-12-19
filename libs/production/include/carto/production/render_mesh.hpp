#pragma once

#include <carto/geometry/mesh.hpp>
#include <carto/production/closure.hpp>
#include <carto/render/gpu_abi.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace carto::project {
class ProjectDocument;
}

namespace carto::production {

inline constexpr std::uint32_t kRenderMeshArtifactFormatVersion = 5U;
inline constexpr std::size_t kMaxRenderMeshArtifactBytes = 256U * 1024U * 1024U;
inline constexpr std::size_t kMaxRenderMeshArtifactVertices = 2'000'000U;
inline constexpr std::size_t kMaxRenderMeshArtifactIndices = 6'000'000U;
inline constexpr std::size_t kMaxRenderMeshArtifactSubmeshes = 65'536U;
inline constexpr std::size_t kMaxRenderMeshArtifactUvStreams = 8U;

struct RenderMeshVertex {
    geometry::VertexId source_vertex;
    core::Vec3d position;
    core::Vec3d normal;
    // uv remains the primary/render stream (UV0) for source compatibility.
    std::optional<core::Vec2d> uv;
    std::optional<core::Vec2d> uv1{};
    std::optional<core::Vec4d> color;
    std::optional<core::Vec4d> tangent;
    // Additional authored UV streams, ordered by RenderMeshArtifact metadata.
    std::vector<core::Vec2d> additional_uvs{};
};

struct RenderMeshSubmesh {
    std::optional<std::uint32_t> material_slot;
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;

    [[nodiscard]] bool operator==(const RenderMeshSubmesh&) const noexcept = default;
};

struct RenderMeshBounds {
    core::Bounds3d aabb;
    core::Vec3d sphere_center;
    double sphere_radius = 0.0;

    [[nodiscard]] core::Result<void> validate() const;
};

// Portable derived geometry only. It contains no material definitions, runtime
// handles, paths, telemetry, or representation-selection policy.
struct RenderMeshArtifact {
    core::Revision source_revision;
    core::Revision mesh_revision;
    assets::Sha256Digest source_digest;
    std::vector<RenderMeshVertex> vertices{};
    std::vector<std::uint32_t> indices;
    std::vector<geometry::FaceId> triangle_faces;
    std::vector<RenderMeshSubmesh> submeshes;
    std::vector<attributes::UvSetId> additional_uv_set_ids;
    // Absent for legacy artifacts whose first two stream identities were not
    // encoded. Version 5 stores zero for an unknown identity.
    std::optional<attributes::UvSetId> uv_set_id;
    std::optional<attributes::UvSetId> uv1_set_id;
    std::size_t tangent_handedness_repairs{0U};

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] core::Result<RenderMeshBounds> bounds() const;
    // One deterministic cluster bound per canonical material submesh.
    [[nodiscard]] core::Result<std::vector<RenderMeshBounds>> submesh_bounds() const;
    [[nodiscard]] core::Result<std::vector<std::uint8_t>> serialize() const;
    [[nodiscard]] static core::Result<RenderMeshArtifact> deserialize(
        std::span<const std::uint8_t> bytes);
};

struct RenderMeshCompileOptions {
    // UV selection is explicit: null means omit UVs; a set ID must resolve to
    // an authored corner-domain vec2 set on this mesh.
    std::optional<attributes::UvSetId> uv_set;
    // Optional secondary/lightmap stream. It must resolve independently and
    // must not alias uv_set.
    std::optional<attributes::UvSetId> uv1_set;
    bool generate_tangents = false;
    // When absent, triangles have no material assignment. When present, this
    // must name a face-domain uint32 slot-index layer.
    std::optional<std::string> material_slot_layer;
    // Optional authored color4 layer. Vertex and corner domains are supported;
    // corner colors participate in deterministic seam splitting.
    std::optional<std::string> vertex_color_layer;
    // Optional corner-domain vec3 authored normals. When omitted, the compiler
    // consumes `cartographer.normal0` if present and otherwise derives normals
    // from the source geometry. Normal discontinuities split render vertices.
    std::optional<std::string> normal_layer;
    // Additional authored corner-domain UV sets beyond uv_set and uv1_set.
    // The compiler canonicalizes these identities into sorted order.
    std::vector<attributes::UvSetId> additional_uv_sets{};
};

// Shared fidelity gate for explicit UV projections such as native upload and
// interchange narrowing. Checks finite coordinates/edges and preserves signed
// triangle orientation, including proven zero area. Uncertain near-collinear
// inputs fail closed. This does not impose an error budget on coordinate drift.
[[nodiscard]] core::Result<void> validate_uv_triangle_projection(
    const std::array<core::Vec2d, 3U>& source,
    const std::array<core::Vec2d, 3U>& projected);

// Float32 upload ABI consumed by the public native PBR vertex shader. The
// derived artifact remains double precision; this is an explicit, validated
// projection made only at the device boundary.
struct PbrUploadVertex {
    std::array<float, 4U> position{};
    std::array<float, 3U> normal{};
    std::array<float, 2U> uv0{};
    std::array<float, 4U> tangent{};
};

inline constexpr std::uint32_t kPbrUploadVertexStrideBytes = 52U;
static_assert(sizeof(PbrUploadVertex) == kPbrUploadVertexStrideBytes);
static_assert(std::is_trivially_copyable_v<PbrUploadVertex>);

struct PbrMeshUpload {
    core::Revision source_revision;
    core::Revision mesh_revision;
    assets::Sha256Digest source_digest;
    std::vector<PbrUploadVertex> vertices{};
    std::vector<std::uint32_t> indices;
    std::vector<RenderMeshSubmesh> submeshes;

    [[nodiscard]] core::Result<void> validate() const;
    [[nodiscard]] std::uint64_t resident_bytes() const noexcept;
};

// Produces the exact interleaved layout consumed by cartographer_pbr.hlsl.
// Missing authored UV/tangent data is rejected by default; the explicit
// material-constants overload may substitute neutral vertex values only when
// the caller supplies one validated constants record per submesh, in submesh
// order, and every record has no texture IDs. The caller must bind those
// records to the current material sources. Values that cannot be represented
// as finite float32, collapsed/reversed geometry, and changed authored UV
// orientation after narrowing fail closed, as do uncertain near-collinear UV
// orientations. Source-degenerate UVs are allowed only when they provably
// remain degenerate; missing texture-free UVs stay neutral.
[[nodiscard]] core::Result<PbrMeshUpload> pack_pbr_mesh_upload(
    const RenderMeshArtifact& artifact);
[[nodiscard]] core::Result<PbrMeshUpload> pack_pbr_mesh_upload(
    const RenderMeshArtifact& artifact,
    std::span<const render::GpuMaterialConstants> submesh_materials);

// Compiles one bounded public render-mesh representation from authoritative
// Cartographer mesh data. It never edits the source mesh. The caller supplies
// the enclosing saved-project source identity; source revision/digest are
// copied into the artifact and should be bound to the production receipt.
[[nodiscard]] core::Result<RenderMeshArtifact> compile_render_mesh_artifact(
    const AuthoritativeSource& source,
    const geometry::EditableMesh& mesh,
    const RenderMeshCompileOptions& options = {});

// Validates the whole ProjectDocument once and derives its source identity
// (revision and canonical-serialization digest). Callers compiling many meshes
// from one document reuse it instead of re-serializing per mesh.
[[nodiscard]] core::Result<AuthoritativeSource> project_render_source(
    std::string_view project_identity,
    const project::ProjectDocument& document);

// Saved-document overload: validates the whole ProjectDocument, derives its
// source digest from canonical project serialization, and selects the mesh by
// its project asset ID. project_identity must be a stable non-path identifier.
[[nodiscard]] core::Result<RenderMeshArtifact> compile_render_mesh_artifact(
    std::string_view project_identity,
    const project::ProjectDocument& document,
    std::uint64_t mesh_asset_id,
    const RenderMeshCompileOptions& options = {});

} // namespace carto::production
