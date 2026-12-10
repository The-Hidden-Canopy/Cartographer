# Desktop distinct-source projection bake — source handoff

The saved-UV desktop workflow can now take a distinct source mesh asset for a
ambient-occlusion, bent-normal, tangent-normal, curvature, thickness or
height-displacement tile bake. AO, bent-normal and tangent-normal expose CPU
and D3D12 paths; curvature, thickness and height remain CPU paths. Zero or the target asset selects the existing
self-bake. The source is chosen by its saved project asset ID. Before starting,
the user must acknowledge that source and target use the same mesh-local frame;
the workflow does not apply scene-object transforms or infer a cage. The UI
exposes the bounded projection half extent and miss policy for CPU normals and
scalar maps, plus a mesh-local AO/bent-normal ray-origin bias for CPU and
D3D12 recipes. Existing recipe validation requires a positive bias smaller than
the maximum ray distance. AO and bent-normal rays originate on the target and
intersect the selected source only: the target is not automatically added as another occluder.
World-position and material/surface-ID controls keep their existing sources.

The desktop reloads the inspected saved project, compares the project revision
and digest, and captures the source mesh revision and geometry digest. The CPU
worker checks both source and target, constructs a recipe with distinct source
and target identities, and passes the respective meshes to scheduling,
artifact publication and read-back. It checks both inputs after compilation and
again before final publication. The CPU tangent-normal cache can reuse tiles
for distinct sources. D3D12 AO, bent-normal and normal pass the same
pinned source and target to their existing device schedulers and parity-gated
artifact publication. AO and bent-normal use the existing sampling model; the
three scalar maps use their existing CPU schedulers and source/target-bound
artifact publication and read-back. The normal
self-bake and its cache retain their existing route.

This is unbuilt, untested source work. No native interaction, pixels, measured
performance, GPU parity, real-asset correspondence, authored cage or World
state is claimed. Integration must verify distinct and self source success,
correct target UV, AO/bent occluder choice, bias bounds and CPU/D3D12 recipe
parity, normal/scalar projection, missing source, stale source and target
at each checkpoint, same-revision project replacement, projection misses and
bounds, output collision and cancellation, cache reuse, D3D12 device failure,
distinct-source CPU/device artifact parity, separate object transforms and explicit frame acknowledgement. Verify receipt identities
and the input mesh pair after publish and read-back. Existing pending staging
behavior on failure remains in force.

Files: `apps/desktop/bake_workflow.hpp`, `apps/desktop/main.cpp`, this handoff
and the local work queue. State changes remain limited to the existing
create-only artifact publication; no project or source mesh is mutated. The
user's frame acknowledgement is an assertion rather than verified alignment.
No tests or builds were run at the user's instruction.

Risks: the supplied asset ID can be semantically wrong even if the user confirms
its frame; AO/bent-normal sampling and normal/scalar projection use the existing
CPU reference models, which are not physical measurements. Distinct-source AO
and bent normal exclude the target mesh as an independent occluder. Earlier
D3D12 receipts recorded projection-worker wall time in a field named GPU time;
those historical values are not device timestamps. The source continuation in
`docs/verification/d3d12-bake-timestamp-source-20261125.md` instead requires
sealed dispatch timestamp evidence for new D3D12 publication. It does not
retroactively change historical receipts, and has not been built or tested. The
project digest load and baking can be expensive. An authored cage, scene
transform mapping and GPU distinct-source acceptance remain open. Existing
kernel and publication code remains unverified at this revision.

Rollback: remove the desktop source selection and acknowledgement, the optional
source parameter and two-input worker checks, and restore the self-bake wrapper;
preserve unrelated in-progress changes and already published artifacts. Rejected:
guessing scene transforms, silently falling back to the target, representing a
projection interval as an authored cage, and claiming GPU or runtime acceptance.

## Reuse CPU tangent-normal tiles for distinct sources

The desktop cache toggle now works with a separately selected source.
Each tile keeps the existing dependency key over source geometry,
target geometry, tile UVs, and bake settings. Cache publication and
readback resolve the two saved mesh identities separately and verify
the reviewed project snapshot and bound inputs.

Changed `apps/desktop/main.cpp`, `apps/desktop/bake_workflow.hpp`,
and the local queue. Existing cache entries and artifact receipts
keep their format. The cache can accumulate valid entries for each
distinct mesh pair. No build or tests ran. Integration should check
cold and warm reuse, source and target changes independently, and
receipt parity with caching disabled. Rollback restores the
distinct-source cache guard. Treating the target mesh as the source
at cache publication was rejected because it would verify the
wrong geometry.

## Adopt a distinct-source bake in Material

The adoption command checks that the receipt target names the selected
project mesh. It resolves the receipt source by its canonical mesh ID
in the same project and verifies both current meshes against the bake.
Padded adoption also verifies the input receipt, pixels and deterministic
derivative against that pair. This enables adoption of AO and complete
tangent-normal outputs on a single tile at `(0,0)`.

Changed `libs/application/src/material_texturing.cpp`, the help text in
`apps/desktop/main.cpp`, and the queue. Human approval, Material undo,
and the existing receipt formats are preserved. A changed or removed
source requires a new bake. No build or tests ran. Integration should
exercise valid pairs, changed or absent meshes, foreign or malformed
source identities, padding revalidation, and undo. Rollback restores the
self-bake scope check. Resolving a source by a display name was rejected.

## Project from a saved scene object

The saved UV inspector accepts a source scene object ID. The target is the
inspected object. BakeGraph uses the relative affine map from the two saved
world transforms to place the source in target-local coordinates. It maps
source normals with the inverse transpose. Ray distances and curvature use
target-local units. The source object can instance the same mesh asset as
the target. Singular, mirrored and ill-conditioned relative frames refuse.

Framed recipes encode the two object IDs and matrix as version 2. Version 1
mesh-local recipes retain their existing bytes and cook keys. The frame
affects the recipe and normal tile cache identity. CPU normal, AO, bent
normal, curvature, thickness and height paths use the mapped source. D3D12
normal, AO and bent-normal use mapped ray-worker inputs and still require
CPU parity and timestamp evidence.

Changed the desktop UV instrument and bake worker, `bake_graph.hpp/.cpp`,
`scalar_bake.cpp`, `curvature_bake.cpp`, Material adoption and the queue.
Desktop compilation, cache publication, final output publication and Material
adoption resolve the saved object frame again. The mesh digests, project
snapshot, create-only output and human-approved material edit stay required.
Standalone mesh-only callers can evaluate a supplied matrix. Project
consumers must verify its object binding before publishing or adopting it.

No build or tests ran. Integration should compare same-frame and changed-frame
recipes, shared-mesh instances, transformed parents, nonuniform scale,
mirror and stale frame refusal, cold and warm cache behavior, GPU parity and
padded adoption. Older binaries need an update to read version 2 recipes.
Rollback disables the desktop object-frame choice and keeps the legacy route.
The version 2 reader should remain available for any already emitted artifacts.
Silently transforming asset positions or accepting a mesh ID as a scene object
was rejected. Authored cage correspondence remains open.

## Use authored cage offsets for normal projection

The normal bake can use an existing saved vertex `vec3` layer on the inspected
target. Each value is a target-local offset from the corresponding stable
vertex. Per texel, the ray starts at the interpolated cage point, passes
through the target, and travels at most the configured half extent behind it.
Missing, malformed, inward, collapsed or out-of-range offsets refuse a bake.
The CPU reference and D3D12 normal worker use the same bounded rays.

Changed the desktop UV input and worker, BakeRecipe, the normal projection
kernel and ray worker, scalar recipe admission, and the queue. Version 3
records the selected layer and its SHA-256 over stable vertices and offsets.
Source validation, normal cache keys, padding and Material adoption carry
the cage identity through the existing receipt checks. Version 1 and 2
recipes retain their prior encodings. The desktop selects a saved layer.
The UV viewport can drag a reviewed guide tip to adjust its offset length.

No build or tests ran. Integration should cover mirrored UV charts, sparse
and non-finite layer values, cage edits after bake, normal baselines with
no cage, oblique rays and D3D12 parity. The cage checks the rays and vertex
offsets.
Rollback removes the desktop cage input and retains decoding for any version 3
artifacts already produced. Reusing target normal rays after a cage was
explicitly selected was rejected.

### Capture a cage from a modeled mesh

The UV instrument can review a cage object against the selected target.
The meshes must share stable vertex IDs, face IDs and corner order. The
capture maps cage positions into target-local space and measures each offset
against the target normal and the configured projection extent. Review shows
the count and offset range and indicates whether the layer will be replaced.
The UV viewport also draws the reviewed cage edges and sampled
offset guides in world space from the target vertices and candidate layer.
The panel reports how many guides and edges are shown. The overlay is
limited to 4,096 edges and 512 offsets and requires the same live project
revision and selected target as the review.
Offset scale adjusts the reviewed target-local displacement vectors before
validation. Changing the scale clears the current review. Apply binds the
scale and resulting layer to the digest. The default scale of 1 preserves
the modeled offsets, and the source cage mesh stays in its authored form.
The UV panel can also adjust individual stable target vertices. A reviewed
guide identifies its vertex and highlights it in the viewport. Each vertex
scale multiplies the overall scale before the same clearance checks. A
changed project or source/target binding drops the draft adjustments.
Individual controls and the combined layer share one review and undo.
Dragging a highlighted tip moves the guide preview along its projected
direction. Perspective drags convert the pointer distance back into a
world-space length using the guide endpoints' camera depths. Releasing
requests a new clearance review before replacing
the prior draft. Escape, capture loss and a changed view discard the drag.
Apply remains the only action that records a project edit.
Apply recomputes the candidate and checks the review digest before recording
the existing undoable mesh command. The bake field selects the captured
layer. Save and refresh the source inspection before baking.

Changed the application action and dispatch, material texturing application
code, the BakeGraph layer identifier, the desktop UV instrument and the
queue. The journal binds the source object and review digest. The edit keeps
the existing UVs and changes one vertex attribute layer. Project identity,
human Apply and locks on target mesh instances remain required. Cage offsets
reflect the object's placement at capture time. A later cage edit requires
another capture. No build or tests ran. Integration should verify matching
and changed topology, transformed or stale viewport overlays, locks, stale
review, replacement, save and undo, and normal bake parity.
The overlay can be reverted independently of cage capture and stored layers.
Rollback removes the capture action and retains the bake reader for saved
layers. Guessing correspondence by spatial proximity was rejected.

### Reject self-intersecting cage surfaces

Capture review and normal bake preparation build the displaced surface using
the same target face fans as the normal rays. A bounded sweep checks triangle
contacts using the boundary bridge's existing predicate. Shared vertices and
edges remain valid contacts. Crossings, overlapping faces, collapsed triangles
and exhausted contact budgets refuse with a diagnostic. Material adoption
also checks the current cage surface.

Changed the geometry contact declaration and implementation, BakeGraph,
desktop worker cancellation and Material adoption. The check carries no new
recipe fields. Cage builds can stop during offset capture and contact review.
Clearance between the cage and a separate high poly source remains part of
projection and visual review. Dense cages can exceed the shared contact
budget. No build or tests ran. Integration should cover valid shared
boundaries, self-touch, coplanar overlap, mirrored UVs, cancel, and imported
layers that bypass the desktop capture step. Rollback removes cage contact
admission and keeps the existing ray and digest checks. Ignoring contacts
between adjacent faces was rejected because they can overlap beyond their
shared edge.

### Check authored cage clearance against both bake surfaces

The displaced target fans now have to clear the undeformed target and,
before ray preparation, the source triangles transformed into target space.
The sweep compares separate input surfaces as independent geometry, even
when stable face and vertex IDs match. It reports both contact witnesses.
Capture refuses target contact before an offset layer can be adopted.
CPU and D3D12 normal work use the same admission logic. Rebinding a cached
tile, padding a normal map, reading or publishing a normal artifact, and
Material adoption recheck the geometry through the current recipe as well.
The recipe and artifact formats, project revision checks, and human Apply
boundary are preserved.

Changed the geometry contact header and `bridge.cpp`, BakeGraph's header
and implementation, the desktop bake workflow, Material adoption, and the
local queue. No build, device run or tests were added or run on this pass.
Integration should exercise a valid cage, point and edge contact, concave
target crossing, equal stable IDs, mirrored source placement, cancellation,
cache reuse and padded adoption. The sweep has bounded pair work, and dense
multi-tile bakes may repeat it. Disjoint surfaces can still leave parts of
the source outside the cage. Verify enclosure and projection coverage with
representative assets. Rollback removes the cross-surface checks and
retains the earlier cage self-contact and digest checks. Matching stable
IDs were rejected as evidence of legal contact across two surfaces. There
is no change to RegOS, IDA_Training, hidden_canopy_bot or Ask_IDA.

### Verify enclosure for closed authored cages

BakeGraph detects closed cages from the exact target topology. After contact
refusal, a bounded solid-angle calculation checks one witness per connected
component of the target and the transformed source. Even-odd winding supports
nested shells and detects an entire disconnected component outside the cage.
Numerically ambiguous winding or exhausted pair work refuses the candidate.
Open cages retain the clearance and ray coverage policy. Cache reuse,
padding, production publication and material adoption use the same check.

Changed the geometry contact header and `bridge.cpp`, `bake_graph.cpp` and
the local queue. The cage offset layer, stable IDs, frame and source identity,
and explicit Apply boundary remain the same. No builds, tests or device runs
were added or executed. Integration should exercise a valid closed cage,
both orientations, an inner cavity, a detached outside source island, an
inward cage disjoint from its target, an open patch, cancellation and a dense
scene that exhausts the budget. Per-tile checking can repeat pair work.
Rollback returns closed cages to contact-only validation. A bounding-box-only
containment check was rejected because a concave cage can bound an outside
component. Promotion remains pending. No RegOS, IDA_Training,
hidden_canopy_bot or Ask_IDA contracts changed.
