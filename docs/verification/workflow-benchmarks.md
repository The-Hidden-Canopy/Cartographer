# Cartographer workflow benchmark ledger

This ledger is the evidence boundary for the gap-closure work. A
capability or file writer is not a closed professional workflow. Each row must
eventually have a reproducible fixture, exact acceptance steps, a regression
identifier, and a loss/diagnostic report.

## Benchmark projects

| Fixture id | Workflow | Required result | Current state |
| --- | --- | --- | --- |
| `CARTO-BENCH-03-RADIO` | Blender-class hard-surface radio | Boolean speaker cuts, arrayed vents, bevel, mirror, subdivision-ready controls, UV/material assignment, GLB export, reopen, undo/redo | Source includes closed Boolean copies, ordered multi-cutter subtraction, adjustable bores, two-axis vent placement, bounded closed edge bevels, independent mirror and crease-controlled subdivision. Full fixture acceptance remains open. |
| `CARTO-BENCH-03-BUILDING-KIT` | Modular architectural modeling | Measured wall/door/window/stair modules, hierarchy, snapping, repeated elements, UV/material assignment, GLB export | Measured panels support mixed through-openings. Measured stairs, parent-local arrays and reviewed position and orientation snapping are wired in source. The full native fixture and GLB acceptance remain open. |
| `CARTO-BENCH-04-RAILING` | Procedural lookdev | Curve path, spacing/height/profile parameters, editable graph, material assignment, baked export | Saved railing recipes can regenerate their graph members and recover their bake group with pinned materials after reopen. Standalone cubic curves can drive railing generation. Group bake retains materials and UVs, and the selected hierarchy can export on its own. Native workflow and export acceptance remain open. |
| `CARTO-BENCH-06-HUMANOID` | Maya-class animation slice | Skeleton, skinning, IK, walk/reach keys, animation layer, retarget, GLB/USD export | Native rig adoption, FK and IK keys, playback, layered retargeted clips, and sampled GLB and USDA export are wired in source. Fixture acceptance remains open. |
| `CARTO-BENCH-07-CLAMP` | Parametric CAD foundation | Constrained sketch, pad, pocket, holes, revolve/boolean, parameter edit, regeneration, broken-reference diagnostics | Native source supports relative driving dimensions, saved pads, pockets, through-holes and full or partial revolve. Fixture acceptance awaits integration. |

## Editable railing curve sampling

In **Railing from selected curve**, set **Rail samples per curve segment**
before reviewing or regenerating the railing. The top and bottom sweeps use
that resolution within the native station limit. Post spacing and straight
post geometry retain their existing controls. An over-budget curve refuses
before staged graph changes. The review and group bake bind the exact saved
sampling on both rail sweeps.

Geometry sweep parameters and the sweep builder, project recipe codec,
application member verification and desktop controls changed. The default
eight samples per segment still save the original railing-v1 recipe.
Custom sampling uses railing-v2. Returning to eight restores the earlier
encoding. Existing human review, journaled regeneration and material
binding checks own publication. No builds or tests ran. Integration should
exercise a curved rail at low and high detail, changed sweep digests, stable
post placement, custom settings after reopen, group bake, station-budget
refusal, stale or mismatched sweep samples, undo and legacy recipe parity.
Save at the default resolution or restore an earlier project before rolling
back the new control, codec and source validation. A silent sampling clamp
was rejected because it would change the requested geometry.

### Rail and post corner profiles

Set **Rail corner radius** and **Post corner radius** independently in the
railing recipe. A positive radius creates a rounded rectangular profile
with four segments per corner. Each radius must be smaller than half both
dimensions of its profile. Zero produces the original rectangle. The curve,
post spacing and material bindings use the existing sweep and graph paths.

The geometry profile builder, persisted railing recipe, group verifier and
desktop panel changed. Rounded recipes use railing-v3. Both radii at zero
restore the earlier applicable format. Group recovery checks the stored
profile and sampling against the recipe and existing sweep digests. No
builds or tests ran. Integration should cover rounded rails and square
posts, the reverse, two rounded profiles, exact-radius boundary refusal,
capped mesh and UV compilation, graph reopen, material recovery and Undo.
Set both radii to zero or restore an earlier saved recipe before rolling
back the codec and profile builder. Applying rounding only at bake time
was rejected because the editable graph would produce a different shape.

### Closed sweep and railing paths

**Closed loop** in the native sweep cap control joins the final span to the
first ring with shared vertices. The path must have an identical endpoint,
a continuous seam tangent, matching endpoint scale, and enough distinct
stations. The sweep distributes residual frame twist along the measured
path and preserves a UV seam in corner data. It refuses an open boundary.
Solid and hollow profiles use the same ring closure.

Railings generated from an exact closed path use loop sweeps for the two
rails and one post at the shared start and end. Existing source graph checks,
dimension and station budgets, staged regeneration and group bake still apply.
Changed the sweep type and mesh builder, desktop control and UI evidence
label. No builds or tests ran. Integration should cover a nonplanar loop,
solid and hollow sections, UV wrap, missing endpoint, mismatched tangents
or scales, rail group reopening and undo, and open-sweep byte compatibility.
Very wide profiles can still intersect themselves on tight curves. Roll back
by restoring an earlier open path and source before reverting the loop cap
mode and geometry. Coincident duplicate caps and duplicate seam posts were
rejected.

### Standalone curve authoring

In a saved standalone project, edit the cubic control points or use
**Closed curve preset** and **Use ellipse control points** in the curve
controls. Enter an independent curve ID and select **Commit standalone
curve**. The selected path is available to **Railing from selected curve**
and the sweep controls. The ellipse preset loads four editable cubic
segments with a shared seam endpoint. Their shape approximates an ellipse.

The application admits a human command against the current project
revision and records it in the project journal for Undo and Redo.
Curves pinned by a road or placed sweep need a separate identity for
standalone edits. The curve format and railing regeneration path are
unchanged. A synthetic road was rejected because it would add an
unrelated authored dependency.

Changed the desktop curve controls, application action and handler in
`application.hpp` and `application.cpp`, and this benchmark record.
No builds or tests ran. Native acceptance should cover invalid radii,
stale or nonhuman commands, Undo and Redo, closure, regeneration,
reopen and export of the resulting railing group. Roll back the action
and desktop controls together. Saved paths use the existing curve schema.

### Editing a closed railing path

The cubic editor moves the adjoining endpoint and both local handles
when you move a shared anchor. A closed path links its first and last
anchor. **Split selected segment at midpoint** subdivides a cubic while
preserving its shape to floating-point precision. **Add smooth closing
segment** extends an open draft with a new cubic along its two existing
endpoint tangent directions. Review the actual railing after the edit.
The closing segment can still intersect other parts of a tight route.

Replacing a saved standalone curve requires loading its current source.
Commit rechecks the loaded digest, even when the project has a new
revision or an Undo gave a different source the same revision number.
An independent ID creates a new curve. Switching projects clears loaded
curve provenance. Replacing without a loaded basis was rejected because
it could discard another edit. Road and sweep pins retain their existing
checks, and railing regeneration remains a separate human command.

Changed the desktop curve controls and the standalone action and handler.
No builds or tests ran. Native acceptance should cover shared anchor
moves including the seam, closing tangents, a degenerate or crossing
closure, exact subdivision, stale replacement, same-revision alternate
history, Undo, reopen and railing regeneration. Revert the desktop and
handler changes together. The saved curve format is unchanged.

### Continuous railing post spacing

Enable **Space posts over the whole curve** in **Railing from selected
curve**. One station sequence spans the entire base curve. The ends of
an open path are retained, and closed paths share one seam post. The
adaptive integration accounts for nonuniform motion along straight cubic
segments as well as curved geometry. A segment joint does not force a
post. A shape-preserving segment split can still shift computed positions
slightly because arc length is estimated numerically.

The option is saved in `railing-v4`. The prior per-segment spacing and
versions 1 through 3 remain available. Review and Apply use the same
post generator and retain the existing station and geometry budgets,
footprint checks, member revisions, material pins and undo history.
Existing downstream dependencies can still prevent retirement of a
post when regeneration reduces the count.

Changed the curve and sweep geometry libraries, railing recipe codec,
and desktop railing controls. No builds or tests ran. Native acceptance
should include uneven collinear cubics before and after a midpoint
split, a curved path near a spacing threshold, a closed loop,
overlapping footprints, and a regeneration that would retire a
referenced member. Check save/reopen, Undo and group bake on both the
old and new modes. To roll back the codec, turn off the option and
regenerate or restore an earlier recipe. Changing the spacing of
existing railings by default was rejected.

## Native autorig candidate review

The Sculpt controls accept a selected mesh vertex as an authored landmark.
The draft keeps the part hierarchy, semantic role, side, author and rationale.
It binds every anchor to the same object, mesh, and revision. Generate a
candidate set to compare the ranked skeletal alternatives, inspect mesh-local
joint positions and omitted parts, and lock exact authored anchors. Edits
preserve existing lock identities and require replanning before selection
or acceptance. A different project revision expires the draft.

Recording a review choice creates an in-session receipt for the exact
candidate and evidence. **Adopt and bind reviewed rig** requires a fresh
rig identity, a skin-weight layer ID, an explicit durable ID for each joint,
and a mesh-aligned rest-axis choice. Fixed joints are supported. For ball
joints, the entered symmetric angular limit drives the joint limits and its
rotation control. The preview IDs stay local to the review.

Preparation produces geodesic skin weights for the reviewed mesh and shows
the influenced vertex count and smoothing residual. The solver refuses
unreachable regions. A separate adoption command commits the exact prepared
bundle through project history. The operation records both the bundle digest
and the generation receipt digest. Limits, controls and skin weights use
the existing accepted-autorig bundle format.

- **Source and rollback** — The desktop review uses the existing
  `character/autorig_candidates` and new revision-bound reads in
  `application`. The adoption command lives in `application/autorig_adoption`
  and reuses the geodesic weight solver and accepted-bundle validator.
  Remove the panel, application routes and CMake entry to roll back the
  native path. Previously saved bundles retain their existing format.
- **Acceptance and risk** — No build or tests were run. Verify multiple
  authored alternatives, stale vertex selection, omitted parts, edited and
  locked anchors, failed replanning, and selection across project changes.
  Also verify missing and duplicate joint IDs, disconnected skin regions,
  attempted replacement of an accepted rig, undo/redo, and reopen.
  Weight generation runs on the owner thread and may take longer on dense
  meshes. Hinge and slider authoring and arbitrary rest frames retain
  separate source and integration work.

### Native IK/FK key authoring

Rig adoption can declare multiple independent two-bone chains with explicit
durable joints, target, pole and mode controls. Limbs may share rest-pose
ancestors. Overlapping limb subtrees and shared controls are refused. The
controls and chain pins are committed with the rig and weights. Preparation
reports the rest match or diagnostic for each mode control.

In a saved project, select the object bound to the accepted rig. **IK/FK
keys** can seed the project control workspace for a rig with bent limbs
and an identity scene transform within the native AutoRig joint budget.
The seven exact-tick step tracks for each limb start in FK with its solved
rest target and pole. Select the limb by its mode control ID. A one-limb
rig may omit the ID. Insertion, movement and removal affect the selected
group and require a reviewed, journaled commit. Sibling limb keys can share
a tick. Switch review and stored-key replay check
position, orientation and scale across the full hierarchy. The panel can
evaluate the authored pose at the entered tick. **Preview evaluated skin**
draws a sampled wireframe using the exact accepted binding and compiled
source mesh in the Sculpt viewport. It expires on a source revision change.

After a limb's matched FK-to-IK key, **Set IK target key** inserts or
replaces a complete target and pole group at an exact tick. **Copy evaluated
target and pole** loads the selected limb's authored values for editing.
Review reports the actual solved effector and residual. **Remove IK target
key** shows the pose after deleting the selected group. The limb's six
target and pole tracks can use step or linear interpolation. Existing
tracks retain their interpolation until explicitly changed. Linear review
solves the affected active IK span on its exact tick grid and refuses
unreachable targets and undefined bend planes. Each affected span is
limited to 480 tick intervals. Detached adoption checks linear tracks
within a shared budget of 481 ticks. Mode tracks stay stepped. Remove later
target groups before moving or removing the matched switch itself.

**Set FK pose key** adds or replaces a complete root, middle and effector
rotation group during the selected limb's FK span. The first edit adds
rest-local rotation tracks to the existing workspace. The three controls
must exclusively drive bounded ball joints. **Remove FK pose key** restores
the preceding hold while keeping the initial pose. A matched IK switch uses
the held FK pose as its solve basis. An FK edit that would affect an existing
switch is refused so that switch can be moved or removed and reviewed again.

**Preview reviewed skin** draws the staged key result before commit. That
wireframe is bound to the open review receipt and current rig, workspace
and mesh revisions. **Play authored skin** starts at the first common tick
and evaluates saved step and linear tracks on their exact timebase. Linear
preview samples the current authored tick up to about 30 times per second.
Stop leaves the current sample on screen. Source changes and Sculpt preview
cancel playback.

**Retarget pose** samples the source workspace at the entered tick. Select
an object bound to a distinct accepted rig, enter its identity and provide
explicit joint pairs. Rest compensation uses the two accepted skeletons
and the entered translation scale. The result displays on the destination
skin with mapped and unmapped joint counts. Destination joint limits and
mesh generations are checked, and mapped root motion is returned as a
proposal. The preview adds no saved tracks.

The application reuses the existing control workspace and key admission
rules. Missing bend planes, bounds outside the authored controls, or stale
rig and workspace evidence refuse. Nested-chain arbitration, continuous FK
rotation, retargeted clip authoring and animated export remain open. Source
changes touch rig adoption, application admission, the weight preview and
the native panel. Rollback can revert the full-hierarchy admission and
viewport preview together. Multi-limb workspaces require the newer editor
to change their keys. Authored records use the existing project formats.
No builds or tests were run. Integration should exercise siblings in
opposite modes, same-tick edits, out-of-order limb declarations, shared and
nested limb refusal, unreachable targets, invalid poles, an attempt to
overwrite a switch, same-tick keys on other limbs, removal back to the
preceding hold, accepted painted weights, stale reviews, undo and reopen.
Target-key authoring can be reverted separately by removing its application
review route and controls. Linear curves use the existing curve encoding.
Before rolling back to a step-only editor, convert linear limbs to Step
and save them with the newer editor.
Playback and staged skin review can also be reverted without changing
saved tracks. Check cancellation on changed source or competing Sculpt
preview, large tick origins, held samples, an unreachable intermediate
tick, a parallel pole, and a stale reviewed overlay.
Verify FK key replacement at the initial tick, joint bounds, old rest-only
workspaces, switch continuity from a rotated FK pose, and protection of
existing switch bases. Keep copies of projects before adding FK tracks
when rollback to an older editor is needed. Older editors refuse the new
FK track role.
The retarget preview can be rolled back independently by removing the
application read and desktop panel. Verify mismatched destination selection,
duplicate joint pairs, partial maps, different rest poses, root proposals,
out-of-limit poses, and stale skin after selection or revision changes.

Under **IK/FK keys**, **Animated GLB export** packages an inclusive range of
2 to 481 native ticks from the saved and adopted control workspace. The GLB
contains the accepted skeleton and painted or transferred weights, including
rigid vertices and UV seams. Skinned vertices use up to eight influences.
Translation and rotation samples are stepped at the authored tick rate to
preserve IK/FK switches. The file receipt identifies the original start tick,
timebase, rig and source document. The native projection requires identity
mesh bind, unit joint scales and an unsculpted accepted source mesh. A stale
snapshot or another accepted skin in the export scope fails before publication.

No builds or tests were run. Integration should open the GLB in a consumer,
compare exact sample ticks with native skin playback, and cover mixed IK/FK
limbs, painted weights, rigid vertices, secondary influences, UV seams,
source-axis conversion, stale workspace and pre-existing output preservation.
Roll back the animated export option, application preparation and desktop
control together. The workspace and project file formats are unchanged.

Under **IK/FK keys**, **Retarget animation** accepts an explicit source-to-destination
joint map and an inclusive tick interval. Preview evaluates a single pose on the
selected destination. **Export retargeted GLB** checks every tick against the
destination rig and limits, then exports its skeleton, accepted skin and pose
samples. It records the exact joint map, workspace and rig digests, unmapped
joints and maximum residuals. A mapped source root must pair with the destination
root. Root displacement is exported as proposal metadata outside the animation
channels. An absent or out-of-limit sample aborts the export.

Integration should compare the retargeted GLB with destination previews through
a mode switch, cover partial maps and invalid root pairings, and confirm that
the root stays at rest during playback while the proposal is retained. Roll
back the retarget-specific animation option and desktop action together, keeping
the source-rig GLB route and single-pose preview available.

Review a retargeted interval, enter a clip name and an authoring reason, then
choose **Save reviewed clip to project**. A saved clip can reopen, preview an
exact tick on its destination skin, trim its interval, or export as a GLB. Save
and trim each run as one human, journaled project command. Trim preserves the
original bake receipt and slices the separate root proposal to the kept ticks.
Preview and export recheck the destination rig and joint limits. Later edits to
the source tracks leave the stored samples and their original evidence available.

Projects with saved clips use schema 42. Projects with no saved clips write the
same schema 41 format. Older builds require a pre-clip project revision to reopen
a clip-bearing project. The export contains a clip digest and the original bake
interval so consumers can distinguish a trimmed clip from its source bake.

No build or tests ran. Integration should check save and reopen, undo and redo,
trim boundaries and stale revisions, foreign project records, changed destination
rigs, exact preview and GLB parity, operation without a journal, and invalid root
channels or source evidence. Roll back the save and trim commands, codec and
schema-42 reader together after preserving or undoing clip-bearing revisions.

**Animation export** and **Retarget animation** can write `.usda` for a source
interval, reviewed retarget, or saved clip. The exporter shares the validated
mesh/skin projection with GLB and writes the selected hierarchy with an OpenUSD
`SkelRoot`, parent-first joints, rest and bind transforms, weighted meshes, and
a `SkelAnimation`. The layer preserves exact authored tick samples and adds a
guard sample just before each transition for readers that interpolate. It
preserves root-motion proposals as metadata. Supported constant preview
surfaces, vertex colors and source material slots are included. Textures and
extended material graphs remain in the project. [UsdSkel schema](https://openusd.org/release/api/_usd_skel__schema_overview.html) · [Time sample guard guidance](https://openusd.org/release/api/class_usd_time_code.html) · [Preview Surface inputs](https://openusd.org/dev/spec_usdpreviewsurface.html)

No builds, tests or USD consumer checks ran. Integration should compare native
skin poses with the parsed layer, cover rigged and static children, parent
rotation, depth-ordered joint IDs, painted weights, rigid vertices, UV seams,
constant material bindings and mid-tick holds, and confirm that failed writes
leave existing exports intact. Roll back the USDA output route and desktop
buttons together. Saved clip and GLB formats stay compatible.

**Animation layers** in the saved retarget clip inspector stack ordered override
and additive poses with weight, mute, exact tick windows and optional joint
masks. A layer pins the source clip's base recording, its accepted destination
rig and its timebase. Additive layers use an explicit reference tick. When
trimming cuts into a layer, the source start advances with the target start.
Preview, GLB and USDA evaluate the same stack. Edits use the human-authored
project journal with a justification and expected project and clip revisions.
The baker's original samples, evidence and separate root-motion proposal are
preserved. A source trim can make a layer stale until the author refreshes or
disables it. Clips with no layers keep the original record bytes. A project
with layered records requires a reader with clip codec v2 support.

No builds or tests ran for the layer work. Integration should reopen a layered
clip and compare native preview with both exports, including order effects,
partial weights, additive-reference poses, masks, trims and undo/redo. Check
stale source, locked destination, wrong rig, joint-limit, root and missing
justification refusals. To roll back, remove the layers through the inspector
or restore a pre-layer project revision before reverting the codec and editor
changes. The source selection uses baked poses directly and avoids recursive
evaluation or flattening layer edits into historic retarget evidence.

Layer source changes span `libs/project/include/carto/project/retarget_clip.hpp`,
`libs/project/src/retarget_clip.cpp`, the project document API and implementation,
the application session API and `ik_fk_key_admission.cpp`, and
`apps/desktop/main.cpp`. The benchmark ledger and local work queue record the
remaining fixture acceptance. No shared RegOS, IDA or bot contract changed.

## Dimensioned sketch pad

Under Model tools, **Dimensioned sketch solids** creates an editable mesh from
a rectangle or C-clamp profile. Width, height and wall position drive the
shared horizontal and vertical axes. Pad depth is centered on local Z.
Optional UVs use two projected cap charts and a perimeter strip.

In a saved standalone project, **Keep driving dimensions** stores the recipe
with the existing content-addressed evaluation graph. Select the pad, load
its dimensions, change an axis coordinate or pad depth, and choose **Review
sketch regeneration**. The viewport outlines the proposed solid over the
accepted mesh. **Apply reviewed sketch solid** revalidates the project,
recipe, source mesh and proposed mesh digest, then commits the shape and
recipe under the existing object and mesh asset IDs. Review also seals
the canonical recipe digest, including cut order. Changes to the number
of axes or the outline references require both reviewed digests to Apply.
Undo and redo restore
both. Copies report a missing recipe, and direct mesh edits report a stale mesh.

In **Axis table**, insert a driving axis between two solved neighbours.
The draft places it at their midpoint and shifts its existing index
references with the original axes. Removal requires an unused axis. Outline
corners, offset and midpoint dimensions, cut center and size references, and
the revolve axis all participate in this check. **Outline corners** lets
the user set each corner's X and Y axes, change its order, and insert or
remove a corner. Fix new or moved corners so the requested closed outline
is orthogonal and non-intersecting before applying the review.

**Freeze references and remove axis** keeps the current solved values of
dependent dimensions, cut centers and sizes, and the revolve axis before
removing the selected draft axis. A referenced outline corner blocks
removal and the message identifies which corner to edit. The operation
checks the remaining solved coordinates and the draft profile before
accepting the change.

Use **Move cut earlier** or **Move cut later** to change the sequence in
the draft. Changing the order clears the existing review. Review now
includes the failing cut's diagnostic context when regeneration refuses.

The desktop controls and project sketch recipe carry these draft edits.
The existing codec, mesh digest fence, preview and journaled Apply still own
publication. No builds or tests ran. Integration should insert an axis
before each reference kind, remove an unreferenced axis, refuse referenced
plain removal, freeze mixed references, refuse a referenced outline corner,
and review an expanded outline, crossed edge and duplicate corner.
Verify revised outlines and cut order after reopening and undo. Verify
that an older preview cannot apply when the recipe changes, including
two recipes that happen to generate the same mesh. Roll back the draft
controls and review gate together. The saved axis, corner, and cut order
formats require no migration. Using the mesh digest alone was rejected
because distinct recipes can create identical geometry.

**Relative dimensions** under the X and Y axis controls drive an axis from
another axis on the same coordinate using a signed offset in metres. Change
the anchor coordinate and all dependent axes follow. The editor shows solved
coordinates and reports missing references, multiple drivers, cycles and
ordering or clearance errors. **Add midpoint** drives a third axis from
two ordered anchor axes plus a signed offset. The initial offset keeps the
current coordinate. Set it to zero for an exact center. Either anchor can
have its own driver. Midpoint recipes use `dimensions-v2`. Offset-only recipes
continue to use `dimensions-v1`. Pad, cut and revolve regeneration read the
same solved axes. Removing a valid dimension retains the axis at its resolved
coordinate. Saved recipes without relative dimensions keep their original
bytes. Recipes carrying dimensions require a reader that supports the new
optional section.

The loaded recipe exposes **Pocket and hole features**. Add a rectangular
or round blind pocket, round through-hole, or rectangular through-slot. Set its center and dimensions in the
sketch plane, and regenerate. **Pocket entry face** defaults to local +Z
and also supports local -Z. The recipe stores cut order and replays it when
any upstream pad dimension changes. Regeneration refuses cuts crossing the
outline, overlapping in three dimensions, or leaving too little stock.
Opposite-face pockets can share a footprint when the gap between their
floors exceeds 0.0001 m. A round through-hole defaults to 32 sides.
Round footprints use a conservative disk clearance against other cuts and
the orthogonal outline. Two diagonal bores can pass when the gap between
their circles exceeds 0.0001 m, even when their bounding boxes overlap.
The same check measures the gap to a rectangular cutter's nearest corner
or edge. Topology and component selections may change when cuts are replayed.

**Reference X axis** and **Reference Y axis** bind each pocket or hole center
coordinate independently to a solved sketch axis and a signed offset. A cut
can follow an upstream relative dimension on one axis while retaining a fixed
coordinate on the other. Switching a valid reference or removing it retains
the current center. Regeneration reruns outline, clearance and overlap checks
using the solved center. Saved absolute-only cuts retain their original recipe
bytes. Anchored cuts use `cuts-v2` and require a compatible reader.

Drive pocket width from two X axes, pocket height from two Y axes, or hole
diameter from two X axes. The cut size is the solved distance plus a signed
offset. Removing a valid driver freezes the current size. The geometry uses
the solved dimensions for both clearance and cutting, and rejects missing or
reversed axes and nonpositive or out-of-range sizes. Recipes with size drivers
use `cuts-v3`. Disable the drivers and regenerate to save fixed sizes in the
earlier recipe format. Native fixture acceptance is pending integration.

**Keep remaining stock at floor** preserves the material between the pocket
floor and the opposite pad face when pad depth changes. Switching back to
fixed cut depth retains the current solved cut. The solver requires at
least 0.0001 m of cut depth and stock. All-upper recipes with a driven floor
use `cuts-v4`. Any lower entry uses `cuts-v5` and requires a compatible reader.
Returning every entry to local +Z and regenerating saves the earlier
applicable recipe version for projects without slots.

**Add slot** creates a rectangular opening through both faces. Its center
and its X and Y spans use the same optional sketch axis references as a
pocket. The slot must clear the outline and every other cutter. Review
and Apply share the same solved dimensions and Boolean result. Recipes
with any slot use `cuts-v6`. Removing the last slot and regenerating
returns to the applicable earlier version.

**Bore sides** sets each round through-hole to 12–96 sides. Regeneration
uses that count in the cutter mesh and checks clearance against the true
circle at every resolution. Changing the count invalidates a pending
review. Any nondefault count uses `cuts-v7`, which also carries mixed
slots, pocket entry faces and sketch references. Restoring every bore to
32 sides returns to the earlier applicable recipe format.

Bore resolution changes are in `primitives.hpp/.cpp`,
`evaluation_sketch_pad.cpp` and desktop `main.cpp`. Native acceptance
should cover both bounds, budgets on mixed cuts, invalid saved values,
preview parity, undo and reopen. No builds or tests ran. Roll back with
32-side recipes before reverting the codec and cutter together. Automatic
resolution reduction on Boolean budget failure was rejected because it
would change the reviewed and saved shape.

**Add round pocket** creates a circular blind cut with a flat floor. The
diameter can follow two X axes, and **Bore sides** controls its resolution.
Entry from either face and remaining-stock depth use the existing pocket
controls. A round pocket uses `cuts-v8`, which can also store the other
cut types. Clearance checks use the full circle, and the floor uses the
solved pad depth.

The round pocket changes the geometry primitives, sketch recipe codec
and desktop controls. Review, Apply, and regeneration use the same cutter.
No builds or tests ran. Integration should cover both entry faces, driven
diameter and floor stock, mixed cuts, cutter budgets, v1–v7 byte parity,
undo, and reopen. Remove round pockets and regenerate before reverting
the cutter and codec together. A through-hole followed by a separate floor
was rejected because the resulting stock would have a different topology.

Slot source changes are in geometry `primitives.hpp/.cpp`, the sketch
pad codec and desktop `main.cpp`. Integration should verify both exits,
a slot driven by two axis spans, collisions with upper/lower pockets,
legacy recipe parity, preview digest, undo and reopen. No builds or tests
ran. Roll back by removing slots or restoring the earlier recipe before
reverting geometry, codec and UI together. A blind pocket with its floor
removed was rejected in favor of a full-depth cutter with its own recipe.

Pocket entry changes are in `geometry/primitives.hpp/.cpp`,
`project/evaluation_sketch_pad.cpp` and desktop `main.cpp`. The existing
review and journaled Apply flow owns the shape change. No builds or tests
ran. Integration should verify mirrored floors, overlapping footprints on
opposite faces with sufficient stock, clearance at the 0.0001 m boundary,
through-hole intersections, unchanged earlier recipe bytes, preview parity,
undo and reopen. Rollback restores the upper-entry codec and cutter. Save a
+Z recipe first if older readers need to edit it. A second independent cutter
path and a recipe version bump for upper-only pockets were rejected.

**Revolve** sweeps the same sketch around a local Y-parallel axis at the
entered X coordinate. A full turn closes the seam, and a partial turn adds
planar end caps. Axis vertices are shared. Profiles may touch the axis or
sit wholly on either side. The solver refuses profiles that cross it, sweep
segments below geometric resolution, and a residual gap too small to keep
the partial end caps distinct. A saved revolve regenerates when its sketch,
axis position, angle, or segment count changes.

**Reference a sketch X axis** drives the revolve axis from a solved X coordinate
and a signed offset. Creation and regeneration use the same solver. Reassigning
or removing a valid reference retains the current axis position. The geometry
still rejects a crossing axis, invalid sweep resolution or missing reference.
Saved absolute-axis recipes retain `revolve-v1`. Relative axes use `revolve-v2`
and require a compatible reader.

The preview uses the same preparation path as Apply for pads, pockets, holes
and revolves. It draws up to 4,096 candidate edges in World space and lists
how many of the candidate's edges are in the preview. Draft or source changes
expire the review. Preview source changes are in `primitives.hpp`,
`application.hpp`, `material_texturing.cpp` and desktop `main.cpp`. No builds
or tests ran. Integration should compare reviewed and applied geometry under
a parent transform, exercise oversized wireframes, invalid cuts and axes,
a changed draft, altered candidate digest and stale graph, and verify undo and
reopen. Roll back the viewport review and optional candidate pin together.
A separate preview solver and an automatic commit after preview were rejected.

- **Boundary** — The geometry solver accepts one bounded orthogonal outline
  and reports missing axis references, duplicate corners, nonorthogonal or
  redundant edges, and intersections. The application requires a human
  action on the same project generation and revision. Static creation uses
  the standard mesh-object command. Saved creation and regeneration reuse
  the journaled evaluation graph publication path. A stale or foreign mesh
  digest, shared mesh, locked source, or existing rig/garment/sculpt/aging
  attachment prevents replacement.
- **Source and rollback** — Remove the sketch solver and pad API from
  `geometry/primitives`, the action and routing from `application` and `ui`,
  the `project/evaluation_sketch_pad` codec and CMake entry, and the desktop
  controls. The mesh remains in the standard editable mesh format, and the
  saved graph can retain the typed recipe as an opaque node in an older build.
- **Risk and acceptance** — The existing mesh triangulator sets the final
  admissible precision for very thin or large profiles. Integration should
  exercise the concave cap and inner walls, the opposite winding, stale
  actions, broken axis references, crossing and touching edges, UVs, and
  undo/redo. Verify Save As, reopen, graph blob loss, duplicate or modified
  recipes, direct mesh edits, and locked/shared binding refusals. No build
  or tests were run during source work. Verify pocket floor depth, through-
  hole exits, disjoint cut replay, changed pad clearance, UV transfer, and
  undo/redo of cut additions and removal.
- **Scope decision** — The pad reuses Cartographer's closed mesh and UV
  pipeline. Same-outline regeneration keeps the sketch corner references and
  preserves the UV setting. Internal pockets and holes reuse the closed
  mesh boolean kernel. The recipe codec reads earlier cut-free pads.
  Rollback to that codec retains the baked mesh, with recipe edits unavailable
  on assets carrying newer features. Revolve is a sampled editable solid
  with optional UVs. Exact B-Rep and a general constraint solver remain
  separate work.

### Proportional sketch dimensions

After adding a midpoint dimension, set **Anchor fraction** to place its
driven axis at that fraction between the two solved anchors, plus the
signed offset. For example, 0.25 with zero offset keeps the axis one
quarter of the way from the first anchor as either anchor moves. Pads,
pockets, slots, hole placement and revolves use the same solved axes.

Fractions require two ordered anchors and must be strictly between zero
and one. At 0.5 the editor saves the existing midpoint form. The
dependency solver retains its cycle, duplicate-driver and clearance
checks. Insertion and unused-axis removal retain both references. The
existing preview and journaled Apply still own admission and history.

Changed `primitives.hpp`, `primitives.cpp`,
`evaluation_sketch_pad.cpp` and the native sketch editor. Non-midpoint
fractions save as `dimensions-v3` and require a compatible reader.
Offset-only and midpoint-only recipes keep their earlier encodings.
No builds or tests ran. Acceptance should vary either anchor, drive
one anchor indirectly, cross an adjacent axis, and check that invalid
and cyclic edits preserve the prior result. Also verify round trips,
undo and regeneration of a referenced cut and revolve. Roll back by
restoring a prior recipe or converting each fraction to an offset or
midpoint before reverting. Flattening the relation to a fixed authored
coordinate was rejected.

### Clamp fixture for integration

1. In a saved standalone project create a C-clamp pad with width 0.12 m,
   height 0.16 m, wall 0.025 m, and depth 0.04 m. Keep the dimensions and UVs.
2. Add a pocket at (0.0125, 0.065) m with width 0.01 m, height 0.02 m, and
   depth 0.01 m. Add a 0.012 m through-hole at (0.0125, 0.12) m. After
   regeneration, the pocket floor should be at local Z = 0.01 m, while the
   hole should exit both faces.
3. Change the second X axis to 0.008 m. Regeneration should report the
   invalid cut clearance and preserve the accepted mesh and recipe. Restore
   the wall coordinate, save, reopen, and verify recipe editing and undo/redo.
4. Create a saved rectangle revolve for the clamp's pressure disk with width
   0.02 m, height 0.01 m, axis X = 0, and 48 segments. Verify a closed full
   turn. Edit the sweep to 120 degrees and verify the two end caps. Apply
   local X = 0.01 m as the axis and verify the crossing refusal.
5. Add a 0.025 m offset from the first X axis to the wall axis. Edit the first
   axis and verify the wall follows while the remaining free axis stays fixed.
   Reopen and undo/redo the edit. Exercise chained and negative offsets and
   confirm duplicate drivers, cycles, crossed axes and stale draft revisions
   leave the accepted recipe and mesh intact.
6. With the 0.04 m pad and 0.01 m pocket from step 2, enable **Keep thickness
   beneath pocket**. Increase the pad depth to 0.05 m. The cut should deepen
   to 0.02 m and leave 0.03 m below its floor. Reopen the saved project, then
   reduce the pad depth to 0.03 m and verify regeneration refuses to remove
   the cut while preserving the accepted mesh and recipe.

7. Add a midpoint dimension to a clamp axis, then drive one of its anchors
   from another axis. Verify pad, revolve and attached cuts use the same
   solved coordinate. Press a referenced axis across its neighbour and
   form a cycle via the second anchor. Both edits should fail review.
   Remove a midpoint, save, reopen and undo to check both recipe versions.

Midpoint source changes touch the geometry solver and public dimension type,
the sketch pad codec and the desktop controls. Review and Apply use the
same solved dependency graph. No builds or tests ran. Readers predating
the midpoint extension require an earlier recipe. Remove the midpoint or
restore a prior project revision before reverting geometry, codec and UI
together. Baking the midpoint coordinate back into the authored axes on
each solve was rejected because it loses the declared relation.

Round clearance changes are in the geometry primitives header and solver.
The preview, saved recipe validation and Boolean build use the same cut
ordering and accepted dimensions. The recipe format and journaled Apply
continue to use their existing contracts. No builds or tests ran.
Integration should exercise diagonal round pairs, circle-to-slot corners,
tangency, the minimum clearance and a bore near a concave outline vertex.
Rollback restores the rectangular footprint clearance guard. A shape whose
only admitted path uses the new clearance needs a wider gap to regenerate
under the earlier guard. Accepting the inscribed polygon without a
conservative circular margin was rejected.

The relative dimension changes touch `primitives.hpp`, `primitives.cpp`,
`evaluation_sketch_pad.cpp`, `material_texturing.cpp` and the sketch controls
in `apps/desktop/main.cpp`. Regeneration continues through the existing
journaled recipe and mesh publication. Chained edits can move an outer edge
into an existing cut and will fail the original clearance checks. The solver
supports signed linear offsets for orthogonal profiles. General geometric
constraint solving and arbitrary curved sketches remain separate work. No
build or tests ran in this pass. Roll back by removing relative dimensions
or restoring a prior project revision before reverting solver, codec and
editor together.

Cut anchors extend those same files through the regenerated mesh's existing
human command, source pins and undo history. Verify that shifting a driving
axis translates one cut without moving fixed cuts, that removing an anchor
freezes the current center, and that missing axes and cut collisions leave the
accepted recipe and mesh in place. Check save/reopen and undo/redo with mixed
fixed and anchored cuts. Builds and tests were deferred. Remove anchors or
restore the pre-anchor project revision before rolling back the geometry,
recipe codec and desktop changes together. Storing duplicated fixed and
referenced coordinates was rejected.

Revolve references extend the geometry options, recipe codec and desktop axis
editor while using the existing human revision and mesh-digest checks for
regeneration. Verify a moved driven axis, a profile touching the axis, signed
offsets that cross the outline, and save/reopen with full and partial sweeps.
Check that detaching the reference freezes the axis and that a refused solve
preserves the accepted mesh and recipe. No builds or tests ran. Remove the
reference or restore the prior project before reverting the codec and solver.

## Radio solid Boolean copies

Set the closed target mesh in **Solid Boolean copy**, select a second closed
mesh, then choose subtraction, union, or intersection. The command creates an
editable sibling and journals both object and mesh identities, operand
revisions, the operation and the region assignment. A nonzero second-operand
region requires an existing assignment on the target. The kernel clips the
solid boundaries, welds and stitches the result, interpolates target UVs,
projects UVs onto faces contributed by the second solid and preserves supported
target material regions and edge flags. New angular joins receive crease marks.

- **Source** — `libs/geometry/mesh/{CMakeLists.txt,src/boolean.cpp,include/carto/geometry/boolean.hpp}`,
  `libs/application/{src/application.cpp,include/carto/application/application.hpp}`,
  `libs/ui/src/ui.cpp` and `apps/desktop/main.cpp`.
- **Boundary** — one human-authored, undoable command creates the asset
  and sibling. The operation admits static solids with planar faces and
  known attribute transfer rules. The kernel refuses stale or unsupported
  operands at the corresponding application or geometry boundary.
- **Integration** — builds, tests and visual checks were skipped in the
  code-only pass. Verify a cylinder cutting through a box in front, side
  and section views, plus transformed and reflected cutters, a contained
  cavity, corner UV discontinuities, material export, undo/redo, and
  union of overlapping or disjoint parts, and intersection of partially
  overlapping or contained volumes. Confirm bounds and outward winding for
  reflected operands and refusal for open shells, stale selection, point-only
  contacts, empty results and unchanged target volumes. Narrow intersections
  may exhaust the numeric tolerance or fragment budget.
  Self-intersection detection and CAD solids are outside this kernel.
- **Rollback** — undo the copy command. To remove the source capability,
  revert the typed action and desktop control together with the kernel.
- **Rejected** — destructively replacing either operand. The second operand
  supplies geometry under the declared target region and UV policy. Unsupported
  target attributes and open output fail before publication.

### Ordered multi-cutter subtraction

In **Solid Boolean copy**, set the target, choose **Subtract**, and add
selected mesh instances to the ordered cutter list. **Review queued
cutters** stages two to sixteen cuts. **Create reviewed Boolean copy**
publishes one editable sibling. Cutter instances can share a mesh asset and each keeps its
composed transform. The chosen target material region applies to every
new cut. All targets and cutter mesh revisions are checked before the
first kernel pass.

The application stages intermediate solids in memory. A stale,
duplicate, protected, unchanged or unsupported operand aborts the
whole copy and identifies the failed step. Publication occurs once
through the existing human command and includes the ordered cutter
identities and revisions in the journal. It carries the target's
material assignments, parent and local pose. Undo removes the result
as one operation.

Changed the Boolean application action and admission, desktop controls
and benchmark record. The existing kernel's topology and work budget
applies to each step. Many or overlapping cuts can exhaust it or make a
later cut unchanged. No builds or tests ran. Acceptance should subtract
a shared-mesh vent array, confirm prior cut regions and UVs remain
intact, force a late failure, and verify reopen, Undo/Redo and GLB
export. Roll back by undoing the operation or reverting the batch
extension. Intermediate objects and automatic skipping of failed cuts
were rejected.

### Boolean viewport review

**Review Boolean copy** and **Review queued cutters** draw the generated
mesh's edges in the live model viewport. The panel reports face count
and how many of the edges fit the 4,096-edge overlay budget. The overlay
is a wire preview and can show edges behind the source. Neither operand
nor the editable scene is changed by review.

The preview pins the ordered operands, target project revision and
exact result mesh digest. Changing the target, cutter list, operation,
region or project expires it. **Create reviewed Boolean copy** reuses
the same kernel, checks the digest, then publishes through the existing
human command. Batch commands require a matching digest. Existing
single-operand callers retain their direct route.

Changed the application action and preparation path and native viewport
and Boolean controls. No builds or tests ran. Acceptance should compare
the overlay and resulting mesh, cover projected and clipped edges and
large edge counts, change a cutter before Apply, verify reflection and
region transfer and exercise journaling and Undo/Redo. For rollback
revert the review wiring and digest requirement together. Computing a
separate low-fidelity proxy for approval was rejected.

## Evidence required per fixture

1. Start from a clean local project and record the source revision.
2. Complete the workflow without another authoring application.
3. Save, close, reopen, and compare the declared source/result digests.
4. Exercise undo/redo and one invalid or stale operation.
5. Export through a declared interchange profile and record preserved,
   converted, approximated, and dropped semantics.
6. Record diagnostics and performance separately from correctness.

## Radio and building-kit instance arrays

In Modify, select a mesh object and choose **Review instance array**, then
**Place instance array**. Row and column counts include the source. Each
step vector uses the direct parent's axes, or scene axes for a root object.
Copies share the source mesh, retain its orientation and scale, and stay
beside it in the hierarchy. The viewport marks each proposed placement.
It also draws the displayed mesh bounds for up to 128 placements when those
bounds are available.

Choose **Radial** for an arc or a full ring. Enter the orbit axis and
the center offset from the selected source in the other two axes. Positive
sweeps follow the right-hand rule. A full 360-degree sweep spaces copies
without repeating the source at the end. A partial sweep includes its
endpoint. **Rotate copies along the orbit** applies the same parent-local
rotation to each copy's orientation. A nonuniformly scaled parent can turn
the circle into an ellipse in scene space.

- **Files** — native controls in `apps/desktop/main.cpp`, snapshot admission
  and placement in `libs/ui/include/carto/ui/ui.hpp` and `libs/ui/src/ui.cpp`,
  action review in `libs/application/include/carto/application/application.hpp`
  and `libs/application/src/application.cpp`, and batch transaction in
  `libs/editor/include/carto/editor/command_bus.hpp` and
  `libs/editor/src/command_bus.cpp`.
- **Boundary** — only a current human action can extend the batch into a
  hierarchy. One journaled command carries the mutation, and its operation
  receipt identifies the source and affected parent. The editor refuses
  hidden or locked ancestors, coincident cells and bounded
  placement violations before inserting instances. Review and placement
  use the same position plan and distinct-cell check. Changing the source,
  project revision, dimensions or step vectors clears the pending review.
  Undo, redo and command refusal preserve the whole batch boundary.
- **Integration** — no build, tests, native run or GLB export was performed
  during the source-only pass. Verify a non-square array beneath a rotated
  parent with nonuniform scale, and compare reviewed placements with the
  committed world transforms. Check radial sweeps in both directions,
  arc endpoints, full rings, retained and orbit-following orientations,
  coincident offsets, unactioned review,
  the protected and stale paths, journal replay, undo/redo, reopen and
  scoped GLB export. The overlay uses bounds as a spacing aid and does
  not resolve collisions. Large arrays still use the per-instance command
  path, so authoring latency also needs review.
- **Rollback** — revert the native array action and its editor/UI wiring
  as one change. A placed array remains ordinary shared-mesh scene instances
  and can be undone as one action. The review-only changes in the desktop,
  UI and editor files listed above can be reverted on their own, restoring
  the immediate placement button. For radial-only rollback, remove the
  pattern controls and planner and the optional editor rotation together.
  Already placed arrays use the ordinary scene instance format.
- **Rejected** — cloning mesh assets for each cell or rebuilding the parent
  hierarchy. The existing sibling command preserves shared mesh identity
  and the authored parent transforms. The ring planner avoids seeding
  the last cell at the same angle as the source.

## Preparing Boolean faces for editing

Enable **Merge compatible coplanar faces** before reviewing a Boolean copy.
After the final cutter, the candidate tries up to 64 bounded dissolves in
stable edge order. Each merge needs compatible face and corner data and
usable triangulation. Material boundaries, marked edges, and incompatible
UVs stay in place. The preview reports how many edges were removed. Apply
checks the reviewed mesh digest and publishes one mesh copy through the
existing command.

The change is in the Boolean copy action, application preparation, mesh
kernel, and desktop review controls. Cleanup can remove triangulation
edges that raise bevel endpoint valence. Closed bevels accept straight
boundary runs away from the selected corners when the edited faces still
triangulate cleanly. Complex corner fans and incompatible seams can still
require manual work. No builds or tests ran. Integration should cover mixed
cuts, holes, material and UV boundaries, budget limits, preview parity,
and a downstream bevel. Undo the published copy to roll back the authored
mesh. The option defaults off. Whole-plane merges were rejected because
a planar region can contain holes or authored boundaries.

## Closed edge bevels

Enable **Keep shell closed** in the edge bevel controls. Each end of the
strip replaces a corner in its neighboring face, so both end profiles
share their edges with those faces. On closed meshes with 4–64 incident
faces at an endpoint, the bevel splits both adjacent support edges and
adds a cap. It checks that the fan is connected and convex and rejects a
cap that leaves or overlaps a supporting plane. The four shortened support edges
retain each source edge's crease and UV seam flags. A sharp flag on the
selected edge is consumed by the bevel, and new profile edges start smooth.
With **Set bevel material region**, assign the strip an existing region ID
from the mesh even if the two sides carry different regions. Neighboring
faces keep their values. **Separate bevel UV island** handles an existing
UV seam by keeping each neighboring face in its own chart and marking the
new boundaries. Each existing UV set gets one continuous strip island and,
when present, separate cap islands in tile rows above its existing charts.
The operation refuses when neighboring UV weights cannot be proved.
Disconnected or concave fans, coplanar cap overlap, and incompatible non-UV
attribute data remain outside this mode.

The change spans the mesh kernel and patch codec, `mesh_attributes` transfer
entry point, project replay, editor commands, application preview and desktop
controls. Closed ends alone use bevel patch v3. An explicit material
region alone uses v4. The separate UV island uses v5 with an optional
material region. Earlier patches retain their bytes and behavior. These
options require a human action.
No builds or tests ran. Integration should verify flat and rounded profiles,
convex high-valence fans and rejected concave or disconnected fans, mixed
support marks, separate cap islands, multiple UV sets, preview parity,
undo, reopen, and a downstream Boolean on the resulting closed mesh.
Projects with a constrained atlas may need repacking.

For rollback, undo higher-valence bevels or restore an earlier project
before reverting the endpoint and UV code together. A single cap placed
over an untouched supporting face was rejected because it would create
overlapping surfaces.

## Panels with circular or rectangular openings

In **Tools → Measured panel**, enter the exterior width, height and
thickness, the opening center in panel-local X/Y, and the opening dimensions.
Placement creates a new editable object. The opening goes through the full
thickness on local Z. A circular opening uses the entered radius and side
count, with up to four extra vertices at the outer rectangle’s corner rays.
Optional UV charts cover the front, back, exterior edge and opening wall.
Leave the UV option off when planning a topology edit with the current
bevel tool.

- **Files** — panel generation in
  `libs/geometry/mesh/include/carto/geometry/primitives.hpp` and
  `libs/geometry/mesh/src/primitives.cpp`, project command wiring in
  `libs/application/include/carto/application/application.hpp` and
  `libs/application/src/application.cpp`, operation tracking in
  `libs/ui/src/ui.cpp`, and controls in `apps/desktop/main.cpp`.
- **Boundary** — a human action bound to the current project generation and
  revision creates one journaled mesh object. The generator checks overlap
  with panel edges, mesh closure and compile admission before mutation.
- **Integration** — no build, tests, viewport review, or export ran during the
  code-only pass. Verify offset circular and rectangular openings, matching
  dimensions on both faces, opening-wall normals and all four UV charts.
  Exercise near-edge refusal, stale review, undo/redo, reopen and scoped GLB.
- **Rollback** — revert the generator and action/UI wiring together. An
  authored panel is an ordinary editable mesh and uses the existing undo
  and package contracts.
- **Rejected** — a transparent face or inset with a back cap would leave the
  hole solid. The panel uses shared edge topology throughout its thickness.

**Add through-opening** adds editable circular or rectangular apertures to
any panel type, including doorways. Up to seven extra openings share one
closed panel. The generator checks the footprint of every cut against panel
edges, the primary opening, the doorway and earlier cuts. Extra circles use
8 to 96 sides. Optional UVs give each enclosed cut wall its own padded strip.
Dense combinations can hit the existing Boolean work limits before reaching
the opening count limit. A failure rejects the entire create action.

Multi-opening changes are in `apps/desktop/main.cpp`, the geometry
`primitives` and `boolean` headers and sources, and the create receipt label
in `libs/application/src/application.cpp`. The feature reuses the human-only
exact-revision create action and one mesh creation receipt. Integration still
needs mixed apertures and doorway offsets, topology and UV seam checks,
rejection without a partial object, undo/reopen, and GLB review. The full
workflow benchmarks still need acceptance. Rollback can undo the created
panel or remove the additional opening controls, generator, and UV projection
hook. Separate intersecting solids and shared cut-wall UVs were rejected.

## Measured walls, doorways and solid stairs

**Tools → Measured panel** has solid wall and doorway choices. A doorway's
width and height are clear measurements from the panel base. Its local-X
offset preserves explicit jamb and lintel thickness. **Tools → Solid stair
flight** uses measured width, riser height, tread depth and a bounded step
count. The underside starts at local Y=0, each step rises along Y, and the
flight runs along local +Z. **Add landing** extends the selected tread's full
horizontal run while keeping the riser count and height fixed. A flight can
have up to eight landings on distinct steps, including the top step. The
displayed rise and run use the geometry validator. Straight flights have UV
charts for the two profile faces and the continuous outer perimeter. Group
and repeat the resulting objects through the existing hierarchy array command.

**Flight direction** can turn the upper flight by 90 degrees toward local
−X or +X. Set **Turn after riser** to a step before the last. With no
explicit landing at that step, the tool reserves at least one flight
width. A longer measured landing fits the upper flight along its far
edge. The developed run includes all tread and landing lengths. The
turn, landing and flights share a closed shell, with separate UV charts
for the top, underside and walls. Railings remain separate modules.

- **Files** — geometry in `libs/geometry/mesh/include/carto/geometry/primitives.hpp`
  and `libs/geometry/mesh/src/primitives.cpp`, human action admission in
  `libs/application/include/carto/application/application.hpp` and
  `libs/application/src/application.cpp`, native controls in
  `apps/desktop/main.cpp`, and UI operation tracking in `libs/ui/src/ui.cpp`.
- **Boundary** — the current human project generation and revision own
  each creation. Cap seams use shared vertices and paired edges. Wall
  faces cover the exposed perimeter and changes in tread elevation.
  Closed topology and geometry compile
  admission precede the single journaled edit.
- **Integration** — no build, tests, viewport inspection, or export ran
  during the source-only pass. Check clear doorway dimensions and an
  unobstructed threshold, a single-step and a multi-step flight, total rise
  and run, rim normals and UV seams, invalid geometry refusal, save/reopen,
  undo/redo, native snapping and selected-hierarchy GLB export. Compare
  intermediate and top landing lengths and confirm repeated step indices,
  nonpositive extensions and out-of-range runs refuse without creating an
  object. Check both turn directions, a first-riser turn, a long landing,
  a landing shorter than the flight width, welded corners, tread and riser
  normals, and texture seams. The corner joins the upper flight at full
  width and requires either a matching depth or enough extra run to avoid
  a thin cap strip.
- **Rollback** — undo an authored object or revert the generators and their
  action/UI wiring together. Saved modules use the ordinary editable mesh
  contract.
- **Rejected** — overlapping boxes would leave internal faces and separate
  seams. Landing extensions follow the same cap and perimeter as the flight.
  The landing and turn source changes are in the geometry header and
  generator and desktop controls. Roll those edits back together or undo
  the created mesh.

## Snap measured modules by their geometry

In **Modify → Snap module anchors**, select one vertex, edge or face on the
moving module and set its anchor. Select a component on another object,
review the connecting line and world offset, then apply. A vertex uses its
own position, an edge uses its midpoint, and a face uses the mean of its
authored vertices. The default snap translates the moving object in world
space. **Align edge or face orientation** also rotates two edges onto parallel
lines or two planar faces onto opposing normals. The application computes the
rotation from scaled geometry and recomputes the translation to keep the
anchors coincident. An exact face half-turn uses the longest authored boundary
edge as its axis. The review shows the translation and angle. The moving
object keeps its scale and parent.

- **Files** — geometry and admission in
  `libs/application/include/carto/application/application.hpp` and
  `libs/application/src/application.cpp`, native capture, guide and review
  in `apps/desktop/main.cpp`, and UI operation tracking in `libs/ui/src/ui.cpp`.
  Saved mate encoding is in `evaluation_module_mate.hpp/.cpp` and the
  project target. Application graph publication is in `material_texturing.cpp`.
- **Boundary** — the human edit rechecks the project generation and
  revision, both mesh identities and revisions, visibility, moving
  hierarchy locks and the computed world placement. Orientation snaps also
  verify the recomposed directions, including reflected and nonuniform scales.
  Face center and boundary direction pins each face and one authored edge,
  aligns the opposing normals and edge directions, and verifies both after
  parent-space conversion. A selected edge must belong to the pinned face.
  Face edge contact uses the same orientation checks and snaps by the two
  chosen edge midpoints. It supports modules whose face widths or center
  offsets differ. Unequal edge lengths share a midpoint and direction.
  **Attach moving module to target** is an opt-in face-edge contact action.
  It preserves the reviewed world placement and scale and makes the moving
  module a child of the target. The saved hierarchy carries that placement
  when the target moves. Attaching requires an unlocked target hierarchy.
  In a saved standalone project, **Save mate for geometry changes** records
  both face and boundary-edge references in the same journaled operation.
  After a position edit, select the attached object and choose **Review saved
  mate**. The current geometry drives the proposed placement and viewport
  guides. Applying the review makes the alignment an undoable edit.
  An exchanged mesh, different parent, or changed directed face boundary
  requires a new mate. Geometry edits leave the pose as last accepted until
  the user applies a new review.
  Select the shared target in Object mode and choose **Review child mates**
  to recalculate all saved mates targeting it. The review lists aligned and
  moving modules and shows the moving, proposed and target edges. **Apply
  child mates** revalidates the reviewed revision and commits the changed
  placements in one undoable operation. The saved recipes determine the
  scope. A stale or locked child, broken boundary, shared-project session or
  more than 64 saved mates refuses the batch before placement. Only changed,
  mated child transforms are written.
  Enable **Include nested mates** to solve the saved attachment tree. The
  preview stages each parent pose before solving its children. Viewport guides
  use the original moving edge and the staged target and proposed edges. A
  child that inherits the staged placement is identified in the list. The
  operation follows saved mate links, requires an acyclic branch, and applies
  all reviewed local changes through the same journal entry.
  To detach later, select the parented mesh in Object mode and use
  **Detach module (keep world pose)**. It becomes a root with the same world
  translation, rotation and scale. The selected object's descendants remain
  under it. The command checks the expected parent and the existing hierarchy
  locks again before committing. A saved mate is removed in the same command.
  The live viewport draws the current, proposed and target edge segments
  directly from the reviewed world endpoints. If a segment crosses behind
  the active camera it can be hidden by the projection guard.
  A fixed target may be locked. Mixed element kinds, degenerate directions,
  nonplanar faces and a target inside the moving hierarchy refuse orientation
  snaps. The project records one undoable transform.
- **Integration** — no tests, builds, viewport review or export ran during
  the code-only pass. Verify modular corner and edge alignment under
  rotated, reflected or nonuniformly scaled parents, an opposed edge pair,
  a 180-degree face snap, target-side contact, locked-target use, locked-child
  refusal, stale review, undo/redo, save/reopen and scoped GLB export.
  Exercise an in-plane-only rotation with already coincident face centers,
  then try an unrelated edge on the same mesh. Check the three edge guides in
  the live viewport and confirm a project change expires the review. Compare
  face-center alignment with edge contact on different-width panels and
  check that both edge midpoints coincide only when requested.
  For attachment, check already-mated poses, movement of the target after
  save/reopen, protected target ancestors, cycle refusal, and undo/redo of
  both pose and parent. For detachment, use a nested, reflected and scaled
  target and verify the whole subtree remains in place. Check stale parent
  refusal, locked ancestors and descendants, and detach undo/redo. For saved
  mates, move an edge while preserving the face boundary, reopen the project,
  and review and apply the new placement. Verify an unrelated topology edit
  that preserves the selected face, a reversed winding, edge replacement,
  stale project review, and detachment with recipe removal and undo.
  For grouped refresh, use two valid direct child mates on the same target
  and an unmated child. After a dimension change, review the target, apply
  both placements, and check one-step undo/redo and reopen. Include a no-op
  child, locked descendant, stale revision, missing graph blob, duplicate
  or invalid recipe, separately reparented child, agent-originated dispatch
  and a failed journal publication. Confirm the batch applies no placements
  after a refusal. No builds or tests ran for this source change.
  For nested review, solve a root with two sibling modules and a grandchild
  on one of them. Verify inherited motion for the already-aligned grandchild,
  combined local correction for a misaligned grandchild, a locked descendant,
  cyclic or stale recipe, and the 64-mate cap. Compare the final viewport
  against the staged guides and check one-step undo, redo and reopen.
- **Rollback** — one Undo restores the original module pose and, for an
  attachment or detachment, its previous parent and saved mate. Revert the
  action, recipe, graph publication and UI additions together for source rollback. There is
  no package migration.
  Grouped refresh adds target lookup to `evaluation_module_mate.hpp/.cpp`,
  shared anchor resolution in `material_texturing.cpp`, the batch review and
  application command in `application.hpp/.cpp`, and desktop and UI routing
  in `apps/desktop/main.cpp` and `libs/ui/src/ui.cpp`. Roll back these additions
  together. Applied poses can be reverted with one Undo. The synchronous
  graph load and repeated child solve can add review latency. Partial refresh,
  automatic writes after geometry edits and implicit descendant solving were
  rejected. No file format or shared product contract changed.
  Nested refresh extends the same project resolver, application solver,
  desktop review and work queue. The synchronous preview copies the scene
  hierarchy and solves staged attachments. Roll back the nested checkbox,
  parent-first enumeration and staging together. Resolving descendants from
  live parent poses during a batch was rejected.
- **Rejected for twist alignment** — inferring a boundary direction from the
  longest edge would leave symmetric modules without an authored orientation.
- **Rejected** — snapping the object origins would lose the authored contact
  point. Orientation changes require the explicit mode and reviewed result.

## Mirror editable hard-surface parts

In **Modify → Mirror mesh copy**, select a static part, choose a local
axis and enter the plane coordinate. **Review mirrored copy** shows a
wireframe under the current source transform. **Create mirrored copy**
creates an editable sibling with its own mesh. It reflects the vertices,
reverses face winding, reflects authored corner normals and remaps UVs to matching
corners. Material regions retain their assignments within their existing
mesh scopes. The sibling inherits the source pose and parent.

- **Files** — mirrored geometry and payload transfer in
  `libs/geometry/mesh/include/carto/geometry/primitives.hpp` and
  `libs/geometry/mesh/src/primitives.cpp`. Human transaction admission
  is in `libs/application/include/carto/application/application.hpp` and
  `libs/application/src/application.cpp`. The controls and UI operation
  tracking use `apps/desktop/main.cpp` and `libs/ui/src/ui.cpp`.
- **Boundary** — the action binds the exact project and mesh revisions.
  The source and parent chain must be visible and unlocked. The validated
  copy, parent binding and permitted material assignments commit together
  as one undoable project edit.
- **Integration** — no builds, tests, viewport inspection, or export ran
  during the source-only pass. Verify asymmetric geometry under a
  transformed parent, winding, normal-map handedness, preserved UV and
  material assignments, stale refusal, scoped variant refusal, undo/redo,
  reopen, and GLB export. The tool creates an independent baked copy.
  Attribute types with an unknown transfer rule and the supported rig,
  garment, sculpt and aging attachment guards refuse.
- **Rollback** — one undo removes the sibling and its new mesh and
  assignments. Revert the copy action and geometry/desktop wiring
  together for source rollback.
- **Rejected** — applying a negative scene scale would leave the authored
  mesh shared, and granting a new mesh permission to use a restricted
  material variant would exceed the existing scope.

## Subdivide editable hard-surface parts

In **Modify → Subdivide mesh copy**, select a static control mesh and choose
one to three Catmull–Clark levels. **Shape with marked sharp edges** treats
existing sharp-edge marks as creases. Boundary edges follow the subdivision
boundary rule. Choose **Review subdivided copy** to see the generated
wireframe and its face and edge counts before creating it. The result is a
new editable quad mesh beside the source within the existing hierarchy.
The source and the sibling begin at the same pose.

Face material regions extend to their child quads. UVs are interpolated
within each source face, and UV seam flags and sharp marks follow the split
edges. The new mesh derives its normals from the subdivided surface.

- **Files** — geometry and limits in
  `libs/geometry/mesh/include/carto/geometry/subdivision.hpp`,
  `libs/geometry/mesh/src/subdivision.cpp` and the geometry target.
  The journaled copy path uses `libs/application/include/carto/application/application.hpp`
  and `libs/application/src/application.cpp`. Native controls and operation
  tracking use `apps/desktop/main.cpp` and `libs/ui/src/ui.cpp`.
- **Boundary** — the human action binds the exact project and source mesh
  revisions. Disconnected vertex fans, unsupported transfer rules and
  topology or attribute budget excess refuse before mutation. Source copy
  attachment checks and material-variant scope checks are shared with mirror.
- **Integration** — builds, tests, viewport checks and export were skipped
  per the code-only instruction. Verify smooth and marked edges, material
  region and UV seam transport, multi-level results, disconnected-fan and
  budget refusal, save/reopen, undo/redo and GLB. This is a baked sibling
  mesh with bounded level counts. It does not establish a parametric link
  back to the source or perform subdivision-surface collision repair.
- **Rollback** — undo removes the new sibling and its material assignments.
  Revert the kernel, action and controls together to remove subdivision
  while keeping the shared mirror workflow.
- **Rejected** — flattening marked creases or dropping unrecognized
  payloads silently on the copied mesh.

The mirror and subdivision desktop reviews carry a canonical digest of the
complete generated mesh into the existing human-only copy action. Options,
source selection, or project generation or revision changes invalidate the
viewport review. The guide draws up to 4,096 edges and reports the full
count. Material scope and project admission still run at creation. Rebuilding
the candidate for Create may add latency on dense control meshes.

Review changes are in `apps/desktop/main.cpp`, the application header and
source, and the two workflow ledgers. Boolean review reuses the same wireframe
builder. Integration still needs exact product digest comparison, stale and
protected source refusal, review without a write, single Undo, scoped
materials, transformed parents, and preview latency. Roll back the review
controls, optional digest checks and shared wireframe helper together.
Rendering a coarse mesh and treating it as the committed result was rejected.

## Current Wave 0 result

The repository now contains compile-tested structural contracts for the
evaluation graph, bounded candidate scheduler, stale-result publication gate,
domain-specific attribute cardinality, per-domain topology transfer, polygon
kernel stable-ID provenance, package-level graph snapshot persistence, and
revisioned document/journal/checkpoint graph-reference binding. These
contracts are not a claim that
any benchmark project is complete. No benchmark
executable was run in this pass, and no GPU/runtime evidence is represented
here.
