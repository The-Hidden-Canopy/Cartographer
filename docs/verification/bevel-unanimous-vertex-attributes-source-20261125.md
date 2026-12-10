# Bevel vertex attributes — source continuation

Edge and vertex bevels preserve object-domain layers and vertex-domain layers
when every original source contributor reached through a generated vertex's
kernel receipt has exactly the same value. Continuous vertex attributes can
also interpolate when every step in the receipt lineage is a two-parent
segment and the generated position establishes finite, bounded weights.
Weights compose through multi-segment cap lineage. Unknown or non-collinear
steps, including three-parent rounded arcs, require unanimity; categorical
values always require unanimity. Single-parent generated values follow their
explicit origin. Cycles and missing parents refuse. Each layer with unanimous
sources retains its exact value, including signed zero. Source and destination
vertex identities and each created vertex's receipt lineage are checked. Face
layers are preserved for unchanged faces and single-source incident-face
children; a new edge-bevel face requires both incident source faces to agree,
and a new vertex-bevel cap requires its incident fan to agree. Receipt origin
kind and the selected source identity are checked before this mapping. The
kernel receipt itself is retained without rewriting its origin IDs. New edge
values copy only when all edges bounding affected source faces agree for that
layer; unchanged edges retain their values. The source neighborhood is bounded
to 256 edges and one million generated-edge/source mappings. Conflicts or
budget excess refuse. Corners, including UV coordinates, retain unchanged
identities and map new corners through their original faces and vertex
contributors. Source corners for the same vertex across contributing faces
must agree. Continuous values interpolate only with proven geometric weights;
categorical values require unanimity. Marked UV seams on the selected edge or
incident vertex edges refuse, even when current coordinates happen to match.
Missing parents, conflicting corners and a million-source mapping budget also
refuse. The native controls describe these limits. Nonzero vertex references
must resolve in both the source and the result; removed references refuse.
This is bounded transfer, not a general bevel unwrap or seam-generation tool.

The transfer stages geometry and attributes on a copy, validates the result,
then publishes the candidate and its revision-bound topology receipt. Existing
direct and selected commands, native preview, persistent project patches and
replay use the same adapter. Newly supported attributed bevel dispatch requires
a human source; prior agent restrictions remain in force. Meshes without attribute payload still use the
kernel's original bevel behavior. No patch bytes or schema were changed;
older builds may nevertheless refuse to replay newly accepted bevel patches
on meshes with attribute payloads. Snapshot/export a compatible project before
using an older reader.

Changed files: `libs/mesh_attributes/include/carto/mesh_attributes/provenance.hpp`,
`libs/mesh_attributes/src/provenance.cpp`, `libs/editor/src/command_bus.cpp`,
`libs/application/src/application.cpp`, `libs/project/src/project.cpp`, `apps/desktop/main.cpp`,
`docs/roadmap.md` and this handoff. No new AI authority, external API, audit
path or product contract is introduced. RegOS, IDA_Training,
hidden_canopy_bot and Ask_IDA are untouched; dataset, training and promotion
status are unchanged.

No tests, test authoring, builds or visual checks were run, per instruction.
Integration should cover edge and vertex bevels over all supported profiles,
unanimous and conflicting values of each attribute type, finite weighted values,
transitive cap lineage, near-degenerate segments and rounded-arc refusals,
mixed unchanged and
generated vertices, missing/removed vertex references, object cardinality,
face-value agreement/conflict and incident child-face mapping, edge support
agreement/conflict and mapping budgets, multiple UV sets, face-local corner
interpolation, discontinuous or explicitly marked seams, corner mapping budget,
revision exhaustion, unchanged meshes after failure,
multi-selection atomicity, preview/commit parity, receipt lineage, undo/redo,
patch replay and save/reopen. Compilation, performance and native interaction
are unverified. Large source domains may add copying and exact comparisons.

Rollback: route bevel commands, previews and project replay back to the kernel
methods and remove these adapter declarations and implementation. Projects
that contain newly accepted attributed-bevel patches require a compatible
reader or restoration of an earlier snapshot before rollback. Rejected:
inventing weights or generated UVs, overwriting divergent source values,
remapping a removed vertex reference by guess, and claiming general attribute
coverage or integration acceptance.
