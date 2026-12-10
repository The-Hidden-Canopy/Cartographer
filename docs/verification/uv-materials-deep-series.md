# UV and materials deep-series closure

This document records the bounded implementation slice from the supplied UV +
materials remediation series. It is an evidence map, not a claim that the
entire series is complete.

## Implemented in this slice

- `attributes::UvSetTable` gives corner-domain `vec2` layers explicit stable
  `UvSetId` identity, independent active-for-editing and active-for-render
  policy, lightmap-candidate metadata, layer validation, and consumer-rebind
  deletion protection.
- The glTF exporter now consumes the active corner-domain render UV set as
  `TEXCOORD_0`. It expands the derived render stream at `(face, vertex)` UV
  seams, validates finite coverage, and reports missing active render UVs per
  mesh instead of flattening authored seams into vertex-domain data.
- The exporter derives and emits glTF `TANGENT` frames for UV-bearing meshes
  whose triangles produce a valid frame. Degenerate authored UV triangles are
  omitted from tangent emission and reported explicitly per export; no tangent
  data is fabricated.
- A validated face-domain `condition.material_region` layer now survives glTF
  export as deterministic mesh extras containing source face IDs and region
  IDs. The exporter does not fabricate a `materials` array; visual material
  realization remains an explicit downstream responsibility.
- The Motel 8 invertebrate authored slice now has a deterministic UV atlas
  pass: the active render UVs for the three referenced meshes use padded,
  non-overlapping face islands with an explicit `tile_policy_version` of 2.
  This is a bounded authored result, not a claim that Cartographer has a full
  interactive unwrap and packing workflow.
- `render::TextureRef` is now the compatibility name for an authored texture
  binding. It carries UV-set identity, sampler identity, UV transform, channel
  mapping, color interpretation, and normal convention. Non-finite transforms,
  zero UV identities, and unknown enum values fail closed.
- The native D3D12 graphics executor accepts bounded consecutive SRV and
  sampler prefixes. The existing one-texture form remains valid when
  `sampled_texture_count` is zero; `sampled_sampler_count` defaults to its
  legacy one-sampler form. Saved-scene PBR binds independent samplers for its
  five material texture slots.
- The built-in D3D12 PBR shader binds the five `StandardMaterial` texture
  semantics: base color, metallic/roughness, tangent normal, occlusion, and
  emissive. It also carries tangent plus handedness in the derived vertex
  payload and has a bounded masked-alpha path.
- The root-constant budget is intentionally 224 bytes for this first native
  five-slot pass. Five SRV descriptor tables and one sampler table consume the
  remaining D3D12 root-signature budget; this is why the pass does not pretend
  that a 256-byte root-constant layout is valid. The saved-scene shader uses a
  separate 192-byte root block plus five sampler tables, moving per-draw
  camera/material factors into flat vertex attributes to stay within the same
  64-DWORD limit.

## Evidence

- `cartographer_uv_material_contract_tests`: UV identity/layer validation,
  active-set switching, consumer-rebind deletion rejection, explicit texture
  binding validation, GPU ABI packing, and glTF `TEXCOORD_0` seam expansion plus
  `TANGENT` emission, face-region extras, and fail-closed rejection of invalid
  face-region IDs.
- `motel_08_invertebrate_uv_atlas_pass.carto`: 660 reopened face islands across
  meshes 8, 9, and 13, with source object/geometry/material-region preservation
  and mesh 10 unchanged.
- `build/headless-release`: 20/20 CTest tests passed.
- `build/d3d12-headless-release`: 21/21 CTest tests passed on the local Quadro
  P5200. The native test compiled the updated HLSL through DXC at runtime and
  executed the five-slot material draw, indexed draw/readback, tone map,
  shadow, temporal, compute, 8K temporal/probe, and hidden swapchain paths with empty
  debug receipts.

## Deliberately still open

The series remains incomplete for native acceptance of seam painting and
island extraction, native-verified repacking, verified directional stretch analysis,
comprehensive UDIM/lightmap workflows, and native-verified UV repair. The native
inspector reports edge-connected islands and can now submit a packed UV set as
a separate project edit or create a reviewed island mesh copy. Its bounded
area-equivalent texel-density estimate accepts assumed tile dimensions or
the saved dimensions and UV transforms of assigned direct base-color sources.
An unverified source-only directional view is described in
`uv-directional-density-source-20261125.md`. Both density views can measure in
mesh space or apply the selected object's saved scene-world scale. The
bounded face-island pass is intentionally not a replacement for those tools.
Tangent generation and derived glTF export now exist, but hard-normal splitting,
topology-aware invalidation and native acceptance of the UV repair path
remain open. Texture decode/residency,
MaterialGraph, OpenPBR/MaterialX, baking, IBL lookdev, color management, and
broader authored material realization remain open. The current native pass
uses a bounded five-table descriptor layout rather than a bindless or
streaming material system.

## Code-only continuation — 2026-10-25

The native UV instrument now has a saved-project inspector. It can load the
selected mesh's catalog of at most 256 UV sets and report internal UV seams, faces
whose UV bounds span integer tile boundaries, degenerate UV triangles, and
unique overlapping inter-face pairs. Reports require a clean saved project and
are bound to its generation and revision, selected object, mesh asset and mesh
revision, and UV-set ID. The overlap scan is capped at one million candidate
pairs; a capped report labels its overlap count as a lower bound. The edge
preview is sampled independently and is not presented as a complete rendered
atlas. This code was not built or tested, and no native interaction or visual
acceptance evidence was collected. The same instrument now permits one selected
face corner to be edited by a human through a project-generation/revision and
mesh-revision bound application action and the existing undoable project-mesh command. It
checks the selected face/corner, expected source UV, finite coordinate bounds,
and locked shared instances, and records exact before/after coordinates in the
project operation. A save is required before refreshing the durable report for
another edit. A focused source test covers invalid coordinates, stale project
generation/revision, mesh-revision and corner values, wrong-face refusal, Agent-task refusal,
successful history admission, and save/reopen undo/redo; it was not run. This
edit path was not built. Native interaction and multi-tile texture baking remain
open.

The inspector also reports edge-connected UV island count. It joins two mapped
faces only when they share a topological edge and both endpoint UV coordinates
agree under the seam diagnostic tolerance; faces touching only at one vertex
remain separate. Face storage is bounded by the existing corner ceiling. The
UV material contract suite now covers contiguous faces, a UV seam split,
vertex-only contact, and triangle-count refusal. These tests were authored but
not run, and the desktop was not built.

Code-only integration continuation (2026-10-25): the inspector now retains
deterministically ordered face membership for each current UV island, keyed for
display by its lowest face ID. From one selected face, the native instrument can
select the complete island through a single atomic application action. The
action binds project generation/revision and mesh revision, rejects empty,
duplicate, missing, stale, or over-65,536 face requests without changing
selection, and changes editor selection only; it does not write the project,
journal, or undo history. Application and UV-contract cases were authored but
not built or run. Native interaction remains unverified.

The same batch-selection path is now wired to the inspector's overlap and
cross-tile diagnostics. Overlap selection says explicitly when a capped scan
provides only observed lower-bound faces. These native controls remain
unverified; the atomic application action cases cover their shared admission
boundary, not button click-through.

The same inspector now estimates per-triangle area-equivalent pixels per world
unit from the stored source geometry and UV triangles. The user must provide
tile width and height in pixels; dimensions are bounded to 16,384 per axis and
are explicitly labeled as uniform assumptions for every integer UV tile. The
report excludes and counts degenerate UV triangles, degenerate surface
triangles, and surface-area overflow, and displays a min/max range rather than
claiming a directional-stretch or texture-asset measurement. The UV material
contract suite includes a known-density fixture and missing-resolution refusal;
it was authored but not run. No native build or interaction acceptance was
performed.

The native editor also provides a human-only seam alignment action. With one
face selected, it can copy both UV endpoint coordinates from the adjacent face
to the selected face as one command. It binds project generation/revision,
mesh revision, edge and face identities, and all four source endpoint values;
boundary edges, locked shared instances, stale snapshots, and already aligned
edges refuse. The project-mesh command records one history/journal operation
for both endpoints. A history/persistence fixture covers stale endpoint and
mesh revisions, wrong selected face, stale generation, boundary-edge and
already-aligned refusal, save/reopen, undo, and redo; it was authored but not
run. This is seam alignment only; it does not unwrap, pack, or extract islands.

### BakeGraph tile preflight wiring (2026-10-26, code-only)

The saved UV inspector now calls the production `enumerate_bake_tiles` function
for the selected mesh and UV set. It displays the exact ordered tile
coordinates accepted by the CPU normal-map scheduler, or that scheduler's
refusal reason for empty, out-of-range, or cross-boundary coverage. A refusal
leaves seam, overlap, island, and density diagnostics available. This is a
read-only preflight: it does not compile pixels, access a cache, or publish an
artifact. The UV material contract target links `carto_production` to satisfy
the shared scheduler dependency. No build or tests were run; native rendering
and click-through remain unverified. Desktop bake execution and multi-tile bake
acceptance remain open.

## Sprint repair ledger — code only, 2026-10-25

**Capability gained:** the saved UV report now includes edge-connected island
count and a per-triangle area-equivalent texel-density range. A human can edit
one selected UV corner or align both endpoints of a shared seam through normal
project history.

**Boundary improved:** UV seams split island connectivity; faces meeting at a
single vertex do not merge. Density requires explicit tile width and height,
rejects zero or excessive inputs, counts degenerate/unavailable triangles, and
does not infer texture dimensions or directional stretch. Edit actions reject
stale project/mesh/corner snapshots, malformed values, locked shared owners,
and nonhuman callers.

**Governance preserved:** coordinate and seam edits remain human-only and enter
through `SetProjectMeshCommand`, retaining project revision, command history,
journal, undo, and redo. Diagnostics are read-only; density controls are
assumptions, not live asset claims. The Cartographer internal application/UI
action contract changed, but no permission, organization, network API, or
serialized project schema contract changed. There is no cross-product mutation
path.

**Tests:** authored UV-edit and seam-alignment history/persistence adversarial
coverage plus UV-inspector island, density, invalid-resolution, and
triangle-budget cases.
Run: none, by the current no-test sprint instruction. Not run: all builds,
tests, native interaction, rendering, and multi-tile bake acceptance.

**Rejected:** direct native mesh writes; treating default resolution as
detected asset state; calling area-equivalent density directional stretch;
extracting or repacking islands from a diagnostic count; promoting this code
without build, test, and native evidence.

**Risks and rollback:** the header-only inspector and native UI changes are
unbuilt, so compile and UI integration defects may remain. Density assumes a
uniform resolution for every integer UV tile and reports an area-equivalent
range only. Roll back only the UV inspector/action/UI/test/documentation hunks;
preserve unrelated dirty work in shared files.

**Cross-product trace:** direct impact is Cartographer only. Experimental
Internal RegOS, IDA_Training, hidden_canopy_bot, and Ask_IDA were not changed;
no cross-product API/schema, dataset, training, deployment, or release contract
was touched. Dataset progress: unchanged. Training progress: unchanged.
Capability progress: code expanded, unverified. Promotion progress: unchanged;
acceptance remains open.

### Code-only continuation — UV island selection (2026-10-25)

**Capability gained:** the UV inspector's edge-connected island report now
provides stable current face membership. The native instrument can select that
island, reported overlap faces, and cross-tile faces through one batch action.
When overlap work is capped, the UI labels its selectable faces as partial.

**Boundary improved:** the action is bounded to 65,536 faces and checks the
captured project generation, project revision, mesh revision, object, duplicate
IDs, and existence of every face. It builds a candidate editor selection and
publishes it only after every face passes.

**Governance preserved:** island selection remains ephemeral editor state. It
does not mutate geometry, project revision, command history, or journal. The
existing source-bound UV report remains the only source of island membership.

**Tests:** authored UV-island membership assertions and application happy-path,
stale-snapshot, wrong-object, duplicate, missing-face, and over-budget cases.
Those action cases cover the common selection boundary, not native button
click-through. Run: none, per the no-test sprint instruction. Not run: build,
test, native interaction, and display acceptance.

**Rejected:** repeated per-face dispatches that could leave a partial
selection; persisting selection state; treating capped overlap findings as
complete; changing UV coordinates or topology; implying island extraction or
repacking.

**Risks and rollback:** code is unbuilt; the new action and desktop adapter may
contain integration defects. Roll back only the UV island report/action/UI/test
hunks and this ledger entry.

**Cross-product trace:** direct impact is Cartographer. RegOS,
IDA_Training, hidden_canopy_bot, and Ask_IDA contracts are untouched. Dataset,
training, deployment, and promotion progress are unchanged.

### Code-only continuation — UV island packing command (2026-10-25)

**Capability gained:** the existing deterministic island packer is now wired
from the UV instrument into the normal human application path. A selected mesh
can pack one authored UV set into a separate non-active set with bounded
resolution, padding, tile count, density policy, and optional quarter-turn
rotation. The source set remains intact; the resulting mesh change is one
`SetProjectMeshCommand` with a digest-derived journal operation, undo, and redo.

**Boundary improved:** packing refuses stale project generation/revision or
mesh revision, a non-selected owner, missing source UV set, hidden or locked
targets, any locked shared-mesh instance, invalid IDs/settings, and nonhuman
mutation. The reusable mesh builder validates the artifact against its exact
source and refuses missing corner identities or conflicting output layers.
The output never silently becomes the active edit or render set.

**Governance preserved:** the kernel builds an immutable packed mesh candidate;
application admission performs current-source checks and commits via the
existing command, journal, and project history. No project schema change or
cross-product mutation path was added.

**Tests:** authored application and UI coverage for stale generation/revision,
wrong owner, missing source set, raw AI refusal, one-step history, preserved
source set, non-active output set, undo/redo, save/reopen, and operation
lineage. Run: none, per the active user instruction. Not run: build, tests,
native click-through, and multi-tile bake acceptance.

**Rejected:** replacing the source UV set, activating output implicitly,
applying the artifact through a direct project transaction in the UI path,
and treating packing as a texture bake or full UV acceptance.

**Risks and rollback:** new production/application/UI integration is unbuilt and
may contain compile or integration defects. No serialized schema was added;
the output is stored in the existing mesh attribute and UV-set payload. Roll
back only the new packed-mesh helper, action/dispatch route, UV instrument
controls, authored regressions, and this section.

**Cross-product trace:** direct impact is Cartographer only. RegOS,
IDA_Training, hidden_canopy_bot, and Ask_IDA remain untouched. Dataset,
training, deployment, and promotion progress are unchanged; capability progress
is code-only and unverified.

### Desktop target source-list wiring (2026-10-26, code-only)

Added `uv_inspector.hpp` to the explicit source list for the desktop executable.
`main.cpp` already includes the header; the source-list entry keeps it visible
in generated IDE projects with the other native instrument headers. This is
project wiring only and does not alter behavior or the build graph's linked
libraries.

**Tests and verification:** no build or tests were run. The file inclusion and
CMake target declaration were inspected in source. Native UI acceptance remains
open.

**Risks and rollback:** generator-specific project visibility remains
unverified. Remove the one `uv_inspector.hpp` source-list entry to roll back.
No serialized data, public API, dependency, or mutation boundary changed.

**Rejected:** treating CMake source-list visibility as evidence that the UV
instrument compiles or works in the native editor.

### Saved-scene D3D12 authored UV stream mapping (2026-10-26, code-only)

Material texture slots resolve their authored UV-set IDs to the primary or
secondary coordinate stream carried by the derived render-mesh artifact.
Project preparation selects the normal-map UV set for tangent generation and
binds stream identities into the request and mesh-cache digests. The artifact
currently supports two distinct UV sets. One tangent frame is available per
vertex, so every normal map on an object must use the primary stream; the
renderer refuses multiple normal-map UV identities rather than sampling with
a tangent basis derived from another set. Direct request, UV1 pixel-effect, and
unsupported-boundary cases are authored but were not built or run. This is
source-only progress; native shader and visual acceptance remain open.

### Bounded additional UV streams for saved-scene rendering (2026-10-26, code-only)

Render-mesh artifact v4 now carries up to eight identity-bound UV streams while
preserving v1-v3 decoding. Additional coordinates participate in corner seam
splitting, canonical artifact validation, serialization, and byte accounting.
The project adapter maps each material slot to a matching stream, including
sets beyond UV0/UV1. One tangent frame remains available per vertex, so normal
maps must use the primary stream. Production artifact, scene request, saved
project, malformed-input, and pixel-effect regression cases were authored but
not built or run. This supersedes the earlier two-stream ceiling; the feature
is source-only until native build and capture review.

### Review packed UV layouts before Apply

The native packing panel stages the canonical pack artifact and shows
per-tile face counts, scale or area-equivalent density, and a sampled
wire layout. Each visible edge joins two actual packed corners from one
source face. The preview draws up to 2,048 sampled face edges per tile
and retains at most 32,768 across all tiles. Each tile labels its sample
count. The sample is a visual review of the staged layout.

The pending review clears when the selected object, revisions or pack
settings change. **Apply reviewed UV pack** recomputes the canonical
artifact and requires its digest to match. Existing programmatic callers
can still use the human packing action without submitting a review
digest. The authoring gate, source layer, active render set, journal and
undo route stay in place. Preserve-density mode sends zero as its target
world density even after the operator used uniform-density mode.

Changed files are `apps/desktop/main.cpp`,
`libs/application/include/carto/application/application.hpp`,
`libs/application/src/application.cpp`,
`libs/geometry/mesh/include/carto/geometry/mesh.hpp`,
`libs/geometry/mesh/src/mesh.cpp`, this handoff, and the local queue.
No tests or builds ran. Integration should cover multiple tiles, stable
corner winding, sparse large previews, exact artifact mismatch after a
setting or source change, locked shared instances, density mode switching,
and undo and save/reopen. Review and Apply each compile on their existing
synchronous desktop path. The draw sample can omit details on dense
meshes. Roll back the review UI, digest comparison, and sample extraction
together. Guessed chart rectangles and using the visual sample as
publication evidence were rejected.

### Review UV relaxation before Apply

The native Relax panel stages the existing triangle relaxation on a
copy. It shows the count of moved corners, the largest displacement in
UV units, and up to 4,096 changed face edges overlaid on their source
positions. The preview measures actual output coordinates. It remains
possible to recognize a no-move result before creating the new set.

Changing the exact object, mesh or project revisions, source or output
UV identity, or solver settings clears the draft. **Apply reviewed UV
relaxation** recomputes the candidate and compares the complete mesh
digest. Existing programmatic callers retain the human-only direct
relaxation route. The solver, fixed seams and borders, source and active
UV layers, shared instance locks, project history and undo continue to
use existing paths.

Changed files are `apps/desktop/main.cpp`,
`libs/application/include/carto/application/application.hpp`,
`libs/application/src/application.cpp`, this document and the local
queue. No tests or builds ran. Integration should cover fixed and
movable corners, explicit seams, no-move results, sampled dense charts,
stale digest or solver settings, locked shared instances, and undo and
save/reopen parity. The synchronous preview adds a bounded source walk
and mesh digest. The visual sample can omit changes, and global UV
overlap remains unmeasured. Roll back the review UI, result digest
guard and sample extraction together. Rejected comparing only sampled
coordinates at Apply or treating relaxation as an overlap repair.

#### Pin corners during relaxation

The UV inspector can pin and unpin exact corners on the inspected mesh.
The same pin applies to every connected occurrence of that UV node across
continuous edges. Existing seam and border constraints stay fixed. The
Relax panel uses pins that match the current selected mesh, source set and
project revision. Review verifies the pinned coordinates and draws their
positions in the before-and-after preview. The acceptance digest binds the
ordered pins and result mesh, and pinned requests require that digest.

Changed the relaxation kernel and header, application action and review,
native corner inspector and Relax panel, work queue and this handoff. Drafts
hold up to 256 source corners. Apply still creates an inactive set through
the human command and undo path. Draft pins expire when the saved revision
changes. Tests, builds and visual checks were deferred. Integration should
cover multiple pinned aliases, equal coordinates on separate seams, missing
or duplicate corners, no-move results, stale review and undo/reopen. Rollback
removes the draft controls, pin digest and solver pin argument. Pinning by
vertex alone was rejected because one vertex can have several UV nodes.

### Preserve explicit seams on packed UV sets

The packer copies the source set's edge-domain seam layer onto the new
packed set when the source layer exists. It preserves every boolean
value on the same stable edge, including boundary marks and false
values. Destination seam-layer collisions refuse before packing. The
UV coordinate layer cannot use the reserved seam namespace.

The canonical artifact binds the source edge IDs and seam flags. A
change to markings can invalidate a reviewed artifact even when it
produces the same packed coordinates. The desktop shows the actual
number of explicit marks transferred. Pack operations sourced from an
explicit seam layer record the full artifact digest in a `uvp3`
history label. Existing unmarked packs keep their earlier digest and
history behavior. Old artifacts made from a source with an explicit
seam layer require a fresh compile. Existing saved UV sets remain
readable.

Changed files are `libs/production/src/uv_island_pack.cpp`,
`libs/production/include/carto/production/uv_island_pack.hpp`,
`libs/application/src/application.cpp`,
`libs/application/include/carto/application/application.hpp`,
`apps/desktop/main.cpp`, this handoff and the local queue. No tests or
builds ran. Integration should check continuous and split source
coordinates, explicit interior and boundary marks, all-false and absent
layers, orphaned destination seam collisions, identical layouts with
changed marks, artifact refusal, existing unmarked digests, and undo and
save/reopen. Extra work is bounded by source topology. Roll back the
transfer and artifact extension together. Rejected deriving authored
marks from coordinate gaps or silently reusing a destination seam layer.

### UV seam brush

The UV inspector can mark or clear explicit seams on shared edges of one
selected mesh object. It samples the canvas trajectory and stages up to
256 changed edges. Each hit uses the nearest inspected segment and
skips ties between distinct topology edges. Separate UV sides of one edge
share its identity. The canvas highlights the exact staged edges, with a
notice when ambiguous hits were omitted. A stroke that leaves the canvas
or exceeds the work bound is discarded.

**Apply seam stroke** checks the project and mesh revisions, selection,
instance locks, shared-edge topology, and previous marker values. It
publishes one undoable mesh edit through the existing journal. Its receipt
lists the affected edges and its journal label includes their canonical
digest. The edit keeps UV coordinates and other layers. Clearing an
explicit mark leaves any underlying coordinate discontinuity visible.

Source files are `apps/desktop/main.cpp`,
`apps/desktop/uv_inspector.hpp`, `libs/application/src/application.cpp`
and `libs/application/include/carto/application/application.hpp`.
No tests or builds ran. Integration should cover continuous and split
edges, stacked charts, partial strokes, dense and long stroke bounds,
hidden and locked hierarchies, selection changes, stale data, undo and
redo, save and reopen, and journal rollback. Dense UVs can reach the
segment bound or yield ambiguous hits at the preview's scale. Separate
live edge edits and inferred seam welding were rejected. Rollback removes
the stroke mode and its action branch together. The existing reader
retains saved seam marks.

### Extracted UV island mesh copies

With one face selected on the inspected saved mesh, **Review UV island
mesh copy** derives its island from shared edges, the selected UV set's
endpoint coordinates and explicit seam marks. The application computes
the face set from its current source, and the panel requires it to match
the inspected face set. Review highlights the UV outline and draws a
bounded wire overlay of the resulting mesh. **Create reviewed UV island
copy** recomputes it against the current selection and compares the
complete mesh digest.

The copy uses incident faces, vertices, edges and corners with stable
source IDs. It preserves their exact attribute values and all UV sets.
Only material regions present in the copy receive assignments. Existing
material variant scope still governs each retained assignment. A surviving
reference to an omitted vertex refuses. The original object and mesh stay
in place. The sibling inherits the source's parent and local transform,
so it initially overlaps the source. The human command creates one
journal and undo entry with the source mesh, revision, UV set, seed and
reviewed result digest. There is no project-format change.

Changed source includes the geometry mesh and mesh attribute transfer,
UV attribute tolerance, project material-region query, application
action and review, UI dispatch, and desktop UV panel and viewport.
No tests or builds ran. Integration should cover a single face and a
large island, explicit seams with equal coordinates, split coordinates,
vertex-only contact, two UV sets with different islands, orphaned vertex
references, retained and omitted material regions, scoped variants,
revision changes, transformed parents, undo and redo, and save/reopen.
Source topology and the wire sample are bounded. Roll back the island
action, desktop review and subset helper together. Existing saved
sibling meshes remain readable. Removing faces from the original and
copying material assignments for omitted regions were rejected.

### Repair collapsed UV faces

The UV inspector can review and apply repair of the faces whose compiled
triangles collapse in the inspected set. The application derives the
face set from the exact selected mesh and compares it with the saved
inspection. It projects each affected planar face from its 3D geometry,
including triangulable concave faces, and uses the existing padded chart
packer for those faces. Only empty standard UDIM tiles are used.
Preserved face bounds conservatively mark every tile they touch.
All repaired triangles must exceed the inspector's area threshold with
positive winding after placement.

Review reports the affected face count and destinations. Apply rebuilds the exact candidate against the
current project, selection and mesh revision and checks its full digest.
The existing human mesh command journals one undoable change. The new
inactive UV set copies healthy face coordinates and explicit seam values.
Topology, active sets and original UV data are preserved.

Changed source is the shared UV area threshold and desktop inspector,
`libs/production/{include/carto/production/lightmap_uv.hpp,src/lightmap_uv.cpp}`,
the application action and dispatcher, and the desktop UV panel.
The existing lightmap command keeps its convex-face rules. A nonplanar
repair face, insufficient empty tiles or a remaining degenerate triangle
refuses the full candidate. Existing overlaps outside the repair remain.
Overwriting the active set and reusing occupied tiles were rejected.

No tests or builds ran. Integration should check collapsed triangles,
concave planar faces, nonplanar refusal, very small chart bounds, explicit
seams, multiple tiles, cross-tile preserved faces, no empty tile, stale
preview, protected shared instances, undo and reopen. Rollback removes the
repair action, UI and repair-only chart use. Saved outputs use the existing
UV set format.

#### Review every repaired tile

The review now stores the face count and authored boundary edges for every
destination tile. The application reads the candidate UV payload and refuses
missing corners, cross-tile faces, duplicate tiles and empty tile receipts.
The desktop tile selector pages through all edges in batches of 2,048 using
the existing tile canvas. Order follows repaired face IDs and face winding.

Changed the application review type and builder, `apps/desktop/main.cpp`,
the local work queue and this handoff. Apply remains human-only and binds
the same project, selection, mesh revision and candidate digest. Review can
hold up to 262,144 edge pairs under the existing source-corner limit. A page
boundary can split the outline of a face. Builds, tests and visual checks
were deferred. Integration should check two or more tiles, a tile with
multiple pages, selection and revision invalidation, and undo and reopen.
Roll back the tile review payload and controls together. Continuing to
sample only the start of a tile was rejected.

#### Repair one observed overlap pair

The UV repair panel lets the operator choose an observed pair and which face
to relocate. The production kernel rechecks the two source faces' compiled UV
triangles with the same positive-area predicate as the inspector. It refuses
missing or equal faces, edge-only contact and checks that exceed one million
triangle pairs. The existing planar packer places the chosen face in an empty
standard UDIM tile. Other face coordinates and explicit seam marks are copied
to the new inactive UV set.

Changed the shared UV predicate, repair settings and compiler, application
review and Apply, desktop UV inspector and repair controls, queue and handoff.
The review digest binds both ordered faces, the recipe and the candidate mesh.
Apply rebuilds it from the current selected mesh and journals one human edit.
This repairs the selected overlap. Other pairs may still overlap, and the moved
face can lose continuity with adjacent charts in the repaired set. Builds,
tests and visual checks were deferred. Integration should cover genuine overlap,
edge contact, both face choices, partial inspector scans, stale review, changed
pair or settings, occupied tiles, shared locked instances, undo and reopen.
Rollback removes the optional pair and restores the collapsed-face-only route.
Automatically choosing which face or island to move was rejected.

#### Preserve the island when repairing an overlap

The operator can move the chosen face's entire connected UV island. Island
copy and overlap repair now use the same seam-aware membership traversal.
The kernel checks that the retained face is outside the moved island, then
translates the island into the first empty standard tile with the requested
padding. It verifies that the rounded result preserves affected triangle
areas and the seed island's face membership. The desktop compares the moved
faces to its inspected island and previews their destination edges.

Changed the lightmap/UV repair kernel and header, the application island copy
and overlap digest, desktop repair controls, queue and this handoff. Apply
binds the move mode, pair, recipe and result through the existing human
journal and undo path. Oversized islands and overlaps within one island
refuse whole-island relocation. Other chart conflicts can remain. Builds,
tests and visual checks were deferred. Integration should cover explicit and
implicit seams, mirrored charts, width and padding limits, a same-island
pair, absent empty tiles, and undo and reopen. Rollback removes the relocation
choice and its digest branch. Automatic rescaling was rejected.

### Review generated lightmap layouts before Apply

The UV and Material workspaces now show the generated lightmap layout for
each occupied UDIM tile before publication. The preview uses the compiler's
actual corner coordinates and shows how many edges were sampled. The reported
packing scale is in texels per mesh-space unit. The configurable lightmap
controls and the one-tile Material shortcut both use this review.

Review is read-only. It captures the project generation and revision, mesh
revision, selected object and recipe. Apply reruns the same generator and
requires the full artifact digest to match. The existing mesh command journals
one undoable update to the shared mesh. Hidden and locked targets, locked
shared instances and output collisions still refuse. Generated UVs remain in
a new inactive set. Legacy command callers and scoped Agent Workbench drafts
retain their existing admission and naming.

Changed `apps/desktop/main.cpp`, `libs/application/src/application.cpp`,
`libs/application/include/carto/application/application.hpp`, the work queue
and this handoff. Both UV layout reviews share the bounded edge sampler and
tile canvas. The full compiler runs synchronously on Review and again on
Apply, so responsiveness on dense meshes remains open. The sampled preview
does not establish bake readiness. Immediate publication from the native
buttons was rejected.

Tests, builds and native interaction were deferred. Integration should cover
one and multiple tiles, exact artifact regeneration, changed recipe or
selection, hidden and shared locked meshes, mismatched digests, output-set
collision, face-mode Material entry, undo, redo and save/reopen. Rollback
removes the bound review and restores the previous controls and single-use
packing preview. No saved schema changed.

#### Page through packed and lightmap edges

Packed-island and generated-lightmap reviews now expose every face boundary
edge of each compiled tile. The review checks receipt counts and binds both
edge endpoints to the artifact's exact corners before showing the candidate.
The UV and Material workspaces share a pager with collapsed-face repair.
Each page shows up to 2,048 ordered edges. Changing tiles resets the page.

Changed the application review payload and collector, desktop canvas controls,
local queue and this handoff. Existing artifact limits still cap each review
at one million edge pairs. The complete preview can use up to about 32 MB of
edge storage, and a page boundary can split a face outline. Review remains
read-only. Apply still regenerates and checks the same digest through the
existing human command. Builds, tests and visual checks were deferred.
Integration should check large or multiple tiles, Material and UV entry
points, valid preview counts, stale review, Apply and undo. Rollback restores
the bounded sampler and the previous two review controls. Continuing to hide
edges beyond the sample was rejected.

#### Relax polygon UV charts

Relax UV charts uses the same triangulation as the compiled surface. It
maps each triangle to the original face corners. Authored polygon edges
carry seam and chart connectivity, while the compiled triangles provide
solver neighbors and winding checks. The source UV set and pins retain their
original identities. Apply adds a new set through the existing review and
project history path.

Changed `uv_relax.cpp`, `uv_relax.hpp`, the desktop Relax panel, the queue
and this handoff. The solver rejects mixed winding inside a polygon and
limits estimated triangulation work before compiling. Very large polygons
can therefore need to be split before relaxation. Undo and the saved
project schema follow the existing action. Builds, tests and visual review
were deferred during the code-only pass. Integration should exercise quads,
concave faces, coincident polygon diagonals, marked seams, pinned corner
aliases, mixed winding, work-limit refusal and undo. Rollback reverts the
solver and panel label for this pass. An independent fan triangulation was
rejected because it can disagree with the compiled surface on concave faces.

#### Project polygon UVs onto a plane

Planar projection now supports polygon meshes using the compiled triangles
to check each face. A projected triangle with near-zero area or mixed winding
within one face refuses before the existing project write. The output keeps
one coordinate per original corner, enters history as an inactive set, and
leaves existing UV sets and seam marks intact. Separate faces can still
overlap. The existing projection controls use the shared UV triangulation
work limit.

Changed `uv_planar_projection.cpp`, `uv_planar_projection.hpp`,
`uv_surface.hpp`, `uv_relax.cpp`, the desktop projection panel, the existing
kernel test, the queue and this handoff. The quad test now expects four
projected corners in XY and refusal in YZ. Builds, tests and execution were
deferred. Integration should also cover a concave face, folded projection,
work-limit refusal and native Apply, undo and reopen. Rollback restores the
triangular projection loop and inlines the existing relaxation limit. A
polygon bounding box was rejected because it misses internal folds.

#### Inspect and repair folds within a UV face

UV inspection flags a face when its compiled noncollapsed triangles have
both winding signs. A consistently mirrored face remains valid. The report
can select the folded faces as a batch and highlights their perimeter in
the UV canvas. The reviewed repair now recharts the union of collapsed
and folded faces into the existing empty-tile chart destination. Apply
keeps the exact reviewed mesh digest and the existing human command.

Changed `uv_inspector.hpp`, desktop inspection and repair controls,
`lightmap_uv.hpp`, `lightmap_uv.cpp`, the queue and this handoff. Other face
coordinates and explicit seams carry forward to the new inactive set.
Geometry that cannot produce valid planar repair triangles refuses the
candidate. Builds, tests and native checks were deferred. Integration
should cover a folded quad, a collapsed and folded face counted once,
uniformly mirrored charts, stale review, shared-instance locking, undo and
reopen. Rollback removes the folded-face observation and restores collapsed
faces as the default repair target. Treating every negative UV triangle as
a fold was rejected because it would rechart intentional mirrors.

#### Rechart nonplanar repair faces

Collapsed and folded faces on nonplanar geometry can use the existing local
face basis to project a repair chart. Before review, each replacement must
preserve the compiled triangles with positive area and no same-face overlap.
The existing rechart command packs into an inactive set and Apply checks
the exact reviewed candidate through history and undo.

Changed `lightmap_uv.cpp`, `lightmap_uv.hpp`, the local queue and this
handoff. Regular lightmap generation still requires planar input.
Very dense repaired faces can reach the bounded overlap scan, and strongly
creased faces can refuse when projected triangles fold. Builds, tests and
visual checks were deferred. Integration should cover a bent quad, a
projection with overlapping triangles, a clipped or inverted candidate,
stale Apply and undo. Rollback restores the shared planarity guard and
removes the same-face overlap check. Accepting positive winding alone was
rejected because two triangles can still cover the same UV area.

#### Generate lightmap charts for concave planar faces

The unique-lightmap generator now accepts concave planar faces when the
compiled surface triangulation maps to a valid packed chart. Each polygon
keeps one chart and its original face and corner IDs. The generator checks
the final packed triangle area and same-face overlap before sealing the
artifact. The repair path shares those triangle checks. The existing shelf
packer still allocates each chart its own padded rectangle.

Changed `lightmap_uv.cpp`, `lightmap_uv.hpp`, the work queue and this
handoff. The existing triangulation and overlap work limits now also cap
lightmap polygon checks. A dense or numerically thin polygon can refuse
generation. Builds, tests and device execution were deferred. Integration
should cover concave ear clipping, self-crossing input, thin polygons, a
triangle-only project, multiple tiles, deterministic review and undo.
Rollback restores the convex guard and the repair-local triangle checks.
Packing concave polygons from bounds alone was rejected because a folded
or overlapping triangulation could enter a bake.

#### Validate lightmap chart geometry at Apply

The shared lightmap artifact validator now maps each saved UV corner back
to the compiled surface triangles and checks winding, area and same-face
overlap. It checks each padded chart rectangle against its own tile and
the other charts on that tile. Applying an artifact uses the same checks
as compiling one. A rehashed invalid layout refuses before a new UV set
enters the project history.

Changed `lightmap_uv.cpp`, `tests/lightmap_uv_tests.cpp`, the local queue
and this handoff. Existing version-2 receipts still use the same schema.
Thin triangles and hand-authored chart rectangles that intrude into
declared padding can now fail validation. The existing suite includes
rehashed inversion and coincident-chart cases alongside the generated
layout. Builds and tests were deferred. Integration should exercise padding
at a tile boundary, exact touching padded bounds, multiple tiles, invalid
triangle winding, and the usual save, Apply and undo paths. Rollback
restores the generator-only polygon checks. A digest-only Apply was
rejected because callers can rehash invalid coordinates.

#### Show chart padding in the lightmap layout review

The UV and Material lightmap review can switch from face edges to padded
chart rectangles for the selected tile. The application computes each
rectangle from the verified artifact and the requested texel margin and
checks the chart count against the tile receipt. The same paged canvas
shows up to 2,048 charts at a time and resets on view or tile changes.
Apply still binds the reviewed artifact digest through the human command.

Changed the application review payload and collector, desktop review
controls, local queue and this handoff. The review stores an extra pair of
2D coordinates for each face. Builds, tests and visual checks were deferred.
Integration should check multiple tiles, dense pages, stale review, and
Apply from both workspaces. Rollback removes the padding payload and
canvas mode. A separate editable padding value in review was rejected
because it could show a margin different from the artifact being applied.

#### Bind desktop tile bakes to the reviewed project

The UV inspection now passes the reviewed saved project revision and
digest to mesh-local CPU and D3D12 bake jobs. A stale saved snapshot
refuses at job admission, after compilation, or before the final
output rename. The CPU tangent-normal cache checks the same basis before
writing new cache entries. Mesh, UV and selected-source checks still
apply. World-position and material/surface ID already enforce their
project-bound recipes.

Changed `apps/desktop/main.cpp` and `apps/desktop/bake_workflow.hpp`.
Jobs that originate in the UV inspection can refuse after any saved
project change, even if the selected mesh is unchanged. Digesting the
saved snapshots adds serialization work at the existing checkpoints.
Builds and tests were deferred. Integration should try a normal bake,
a save during compilation, a same-revision replacement with different
content, and a cached tangent-normal bake. Rollback removes the optional
project basis from the desktop job and reuses the existing mesh and UV
checks. A UI-only guard was rejected because the saved project can
change after a job starts.
