#pragma once

#include <carto/attributes/provenance.hpp>
#include <carto/core/result.hpp>
#include <carto/geometry/mesh.hpp>

#include <span>

namespace carto::mesh_attributes {

// Removes explicitly reviewed unreferenced vertices while preserving surviving
// mesh-domain values by stable identity. Surviving references to removed or
// missing vertices refuse; the mesh is unchanged on any failure.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
remove_unreferenced_vertices_with_attribute_transfer(
    geometry::EditableMesh& mesh, const geometry::UnreferencedVertexRemovalPatch& patch);

// Explicit face removal preserving surviving attribute values by stable ID.
// Surviving vertex references to removed/missing vertices refuse atomically.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
delete_face_with_attribute_transfer(geometry::EditableMesh& mesh,
                                    geometry::FaceId face,
                                    bool remove_orphaned_vertices);
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
delete_faces_with_attribute_transfer(geometry::EditableMesh& mesh,
                                     const std::vector<geometry::FaceId>& faces,
                                     bool remove_orphaned_vertices);

// Copies exact surviving values and UV descriptors to a face subset.
[[nodiscard]] core::Result<geometry::EditableMesh> copy_faces_with_attribute_transfer(
    const geometry::EditableMesh& source, std::span<const geometry::FaceId> faces);

// Converts the geometry kernel's stable IDs into the domain ordering consumed
// by the generic attribute transfer layer. Positions and topology adjacency
// are deliberately not inferred here; only kernel-owned identity is carried.
[[nodiscard]] core::Result<attributes::StableTopologySnapshot>
stable_topology_snapshot(const geometry::EditableMesh& mesh);

// Derives transfer provenance across two validated mesh states. Created mesh
// elements receive empty source mappings and therefore require an explicit
// invalidate/duplicate policy at the attribute layer.
[[nodiscard]] core::Result<attributes::TopologyProvenance> derive_provenance(
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& destination);

// Adapts a validated geometry-kernel edit receipt into the source-index
// mappings consumed by the generic attribute transfer layer. The revision
// binding prevents a receipt from being applied to a different source or
// destination state, and unknown source identities fail closed.
[[nodiscard]] core::Result<attributes::TopologyProvenance> provenance_from_receipt(
    const geometry::EditableMesh& source,
    const geometry::EditableMesh& destination,
    const geometry::TopologyEditReceipt& receipt);

// Applies a two-vertex weld and transfers supported attribute domains from
// the exact source topology. Vertex references follow the merge receipt;
// conflicting edge contributors and ambiguous face/corner lineage refuse.
// The mesh is unchanged when transfer is refused.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
merge_vertices_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::VertexId target,
    geometry::VertexId source,
    geometry::VertexMergeMode mode);

// Applies bounded deterministic merge-by-distance and transfers supported
// mesh attributes from the exact source topology. Vertex references follow the
// merge receipt; conflicting edge contributors and ambiguous face/corner
// lineage refuse. The mesh is unchanged when transfer is refused.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
merge_by_distance_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    const std::vector<geometry::VertexId>& candidates,
    double distance);

// Applies a bounded single-face knife cut and transfers supported mesh
// attributes. Edge-interior endpoints receive position-weighted vertex and
// corner values. Generated path interiors preserve unanimous discrete values
// with complete face provenance. The opt-in triangle policy interpolates
// continuous interior values from the exact source triangle. The separate
// polygon policy uses the source compiler's triangulation, including proven
// exact shared edges, and refuses ambiguous points; the default keeps
// historical typed defaults.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
knife_cut_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::FaceId face,
    const std::vector<core::Vec3d>& path,
    geometry::KnifeInteriorTransferPolicy interior_transfer = geometry::KnifeInteriorTransferPolicy::typed_defaults);

// Splits one edge atomically and transfers supported mesh attributes. New
// vertex and per-face corner values use the receipt's geometric weights;
// discrete sources are copied only when all contributors agree; missing or
// conflicting values and ambiguous lineage are refused.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
split_edge_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::EdgeId edge,
    double factor);

// Retains agreeing face and shared-corner values when the diagonal is removed.
// Marked UV seams, sharp marks and unrecognized diagonal layers refuse the edit.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
tri_to_quad_with_attribute_transfer(
    geometry::EditableMesh& mesh, geometry::FaceId first, geometry::FaceId second);

// Transfers compatible values across each merged face component atomically.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
dissolve_edges_with_attribute_transfer(
    geometry::EditableMesh& mesh, const std::vector<geometry::EdgeId>& edges);

// Preserves face and boundary values, interpolates the new center, and gives
// the new spoke edges typed defaults.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
poke_face_with_attribute_transfer(geometry::EditableMesh& mesh, geometry::FaceId face);

// Splits a validated quad ring and transfers supported attributes. Generated
// connector-edge values are invalidated; split-point and face-local corner
// values use receipt-bound geometric interpolation.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
loop_cut_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::EdgeId edge,
    double factor = 0.5);

// Bevel preserves object values, unanimous incident-face values and unanimous
// generated vertex values. New edge values use unanimous support within a
// bounded provenance budget. Mixed sharp flags permit smooth new edges only
// when every previously marked edge survives by identity.
// Continuous values may also interpolate through receipt-named two-parent
// segments when geometric positions prove the weights; discrete conflicts and
// ambiguous rounded profiles refuse. Corners use face-local source vertices,
// require agreement across shared boundaries and refuse marked UV seam
// crossings. Other conflicting face or edge values and stale references refuse.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
bevel_edge_with_attribute_transfer(geometry::EditableMesh& mesh, geometry::EdgeId edge,
                                   double width, std::uint32_t segments, double profile,
                                   bool close_ends = false,
                                   std::optional<std::uint32_t> material_region = std::nullopt,
                                   bool isolate_strip_uv = false);
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
bevel_vertex_with_attribute_transfer(geometry::EditableMesh& mesh, geometry::VertexId vertex,
                                     double width, std::uint32_t segments, double profile, bool fit_cap_plane = false);

// Extrudes while preserving supported vertex, face and object attributes.
// Edge/corner layers refuse by default. The explicit cap_source_sides_default
// policy copies cap values and resets new side corners and vertical edges.
// The separate mark_seams policy additionally marks existing UV seam layers
// along the original boundary, cap boundary and vertical edges.
// The project_uv policy also projects each side independently into every
// existing UV set using the explicit UV-units-per-local-mesh-unit scale.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
extrude_face_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::FaceId face,
    double distance,
    geometry::ExtrusionAttributePolicy policy = geometry::ExtrusionAttributePolicy::refuse,
    double uv_scale = 1.0);

// Inset uses local, position-weighted triangular interpolation. By default
// edge layers refuse; uniform_boundary is an explicit policy requiring every
// source boundary edge to agree for each edge layer. The explicit
// boundary_ring_spokes_default policy copies corresponding boundary values to
// inner ring edges and assigns typed defaults to generated spokes.
[[nodiscard]] core::Result<geometry::TopologyEditReceipt>
inset_face_with_attribute_transfer(
    geometry::EditableMesh& mesh,
    geometry::FaceId face,
    double distance,
    geometry::InsetEdgeTransferPolicy edge_policy = geometry::InsetEdgeTransferPolicy::refuse);

} // namespace carto::mesh_attributes
