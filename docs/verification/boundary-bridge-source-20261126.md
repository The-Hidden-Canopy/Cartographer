# Bridge boundary loops

In Model Modify, select one edge on each of two boundary loops on
the same static mesh. Use **Review bridge** to display the generated
panel outlines. Inspect the outlines, then select **Create bridged
copy** to commit a sibling. Automatic alignment ranks offsets by
summed connector length squared and compiles up to four pairings
that pass the local panel checks. Manual
alignment uses the offset relative to the seed edges.

The bridge accepts disjoint closed loops with 3–256 edges each.
Equal-count loops use quads. **Allow triangles for unequal loops**
enables a mixed strip with triangles and quads that consumes every
rim edge without adding source vertices. A bounded monotone search
matches the two sampled boundaries. Automatic mode tries at most
24 seams for unequal rings. It reverses both source boundary windings
at the rims and verifies that exactly those two boundaries close.
Registered UV sets keep their existing corner values and
receive an arc-length strip chart with rim and closure seams. Source
edge marks and material regions transfer. The user chooses the bridge
material region and can mark both rims sharp.

**Check visible scene meshes** includes nearby editable mesh instances in
the surface-contact check. Locked objects with visible hierarchies count.
The check uses the existing World transforms and the compiled triangle
surfaces in the bridge's local frame. Only the new panels are checked
against other objects. They cannot claim shared topology merely because
vertex or face IDs match. Automatic alignment can try another pairing
within the same contact budget when a panel hits a scene triangle. A
refusal identifies the bridge face, scene object and obstacle face.

The option defaults off. Turning it on changes the reviewed digest and
uses the existing project revision fence for scene changes. Review and
the human Apply path recompute the same scope and native triangle check.
The check covers surface contact in the editable mesh geometry. Volume
containment, deformed poses and procedural surfaces require other checks.
Large scenes can reach the object, hierarchy, geometry or pair limits.
Integration should cover alternate routes, hidden ancestors, locked
obstacles, moved objects, nonuniform transforms, coincident separate rims,
surface-only containment behavior and scope changes after review.

- **Files** — `libs/geometry/mesh/{CMakeLists.txt,src/bridge.cpp,include/carto/geometry/bridge.hpp}`,
  `libs/application`, `libs/ui/src/ui.cpp`, `apps/desktop/main.cpp`,
  this handoff, and the local queue.
- **Boundary** — the human route binds the two selected edge identities,
  source mesh and project revision. Review computes a candidate digest
  without mutating the project. The apply command rebuilds the candidate
  and checks the digest before creating a sibling through
  the existing material-scope, journal and undo path. Source layers
  without a transfer rule refuse. Crossed connectors and degenerate or
  folded panels refuse. The collision check compares compiled bridge
  triangles with the source and other new panels, admitting only
  contact at a shared vertex or edge. Automatic alignment can try
  another pairing within a shared contact budget. The wire review
  can show occluded panels. The scene scope is recorded by the review option.
- **Integration** — builds, tests and native checks were skipped.
  Check opposed open rings with equal and unequal counts, opt-in
  refusal, seeded offset and auto alignment under rotated seed
  selection, exact preservation of other open boundaries, mixed
  panel winding and its separate arc-length UVs, nonplanar quads, material
  inheritance, preview/apply digest parity, stale or changed options,
  shared-vertex refusals, and single undo/redo
  with save/reopen and GLB round-trip. Check a bridge passing through
  an existing face, coplanar overlap, legitimate rim joins, a rejected
  nearest pairing with a clear alternate, and collision budget refusal.
  Very close contacts can be refused at the numeric tolerance.
- **Rollback** — undo the sibling creation or revert the native action
  and bridge kernel together. There is no project-format migration.
- **Rejected** — welding the source boundaries, guessing a transfer
  rule for unknown layers, or splitting rings to make unequal counts match.

## Compiled triangles and alignment review

Review now shows both rim sizes and the offset chosen by the geometry
kernel. **Use resolved offset for manual alignment** copies that offset
into the manual setting and clears the pending review. The next Review
uses the existing explicit-offset path and validates it again.

The application retains the triangles of the final attributed compile
for the reviewed panels, keyed by generated face ID. The viewport uses
that same tessellation to
measure its projected panel coverage. **Show filled triangles through
the scene** adds a translucent X-ray overlay of the compiled faces and
their divisions. It defaults off. Coverage still requires each panel
to project in bounds. Depth occlusion can differ from this overlay.

Changed files are `libs/geometry/mesh/include/carto/geometry/bridge.hpp`,
`libs/geometry/mesh/src/bridge.cpp`,
`libs/application/include/carto/application/application.hpp`,
`libs/application/src/application.cpp`, `apps/desktop/main.cpp`, the
local queue and this handoff. The option changes presentation only.
Existing action digests, topology and contact rules, sibling creation,
journal and undo continue to govern Apply. No project format changed.

No tests or builds ran. Integration should cover the compiled diagonal
of a nonplanar quad, mixed panels, reflected views, cropped and edge-on
panels, a collision-driven auto offset, copying it to manual, changed
seed order, preview/apply parity, and undo/reopen. The preview retains
bounded additional mesh data. Roll back realization evidence and its
viewer together. Guessed quad diagonals and creating a copy after an
offset change without reviewing it were rejected.

## Match the UV strip to the bridge proportions

**Match UV strip proportions** sizes the bridge chart from the mean rim
perimeter and the mean length of the realized cross-rim edges in mesh space.
The longer UV axis spans one tile unit. The shorter axis follows that ratio.
Automatic mode can try another pairing within its existing budget if the
result would produce a collapsed panel. Review reports the exact extent
and Apply checks the mesh digest. Meshes without registered UV sets receive
no strip. Existing corner UVs, rim seams, and source topology are preserved.

Changed `libs/geometry/mesh/{src/bridge.cpp,include/carto/geometry/bridge.hpp}`,
the application review and header, `apps/desktop/main.cpp`, the work queue and
this handoff. This is a strip-level proportion and can leave individual
panels stretched. The current chart origin can overlap existing islands.
Tests, builds and native interaction were deferred. Integration should check
long and short bridges, unequal rims, mirrored and nonuniform object scale,
small UV triangles, automatic retry, exact review/Apply parity and save/reopen.
Roll back the option, chart resize and review extent as one change. Moving or
rescaling the source charts to make room for the bridge was rejected.

## Place the bridge strip in an empty tile

The optional empty-tile placement finds the first standard tile from
1001 to 1100 whose interior is untouched by source face UV bounds in
every registered set. It scans at most one million source corner
observations. Face boxes that cross tile boundaries reserve every
touched interior. An occupied or unavailable range refuses the
candidate. The bridge strip receives a fixed UV inset and keeps its
chosen aspect. Review reports the destination and Apply regenerates
the digest-bound mesh through the existing journaled copy action.

Changed the bridge kernel and options, the application review and header,
`apps/desktop/main.cpp`, the work queue and this handoff. Existing
coordinates are preserved. Face bounds can conservatively exclude a
tile that actual face coverage would leave empty. The inset does not
guarantee filtering clearance at a particular bake resolution or change
texture address behavior. Tests, builds and interaction were deferred.
Integration should verify occupied and fully empty cases, multiple UV
sets, cross-tile and boundary-only source coverage, collapsed panels,
full occupancy, exact review and Apply, undo and reopen. Rollback removes
the option, scan, placement and reported tile. Reusing overlapping tiles
or moving existing UVs was rejected.

## Inspect the generated bridge UV strip before Apply

The bridge review pairs compiled triangle indices with the generated face
corners in the attributed candidate. The render UV set supplies the payload
when available. Otherwise the lowest registered set ID supplies it. All
registered sets receive the same strip coordinates. The desktop displays the
triangle edges in the destination tile, including the compiled quad diagonals.
The preview is absent on a source with no registered sets.

Changed `bridge.hpp`, `bridge.cpp`, the application review and header,
`apps/desktop/main.cpp`, the work queue and this handoff. Review remains
read-only and Apply retains the existing basis, digest, journal and undo checks.
The canvas shows only generated strip edges. Occlusion, source overlap in the
default tile and bake-resolution padding cannot be judged from it. Builds,
tests and visual checks were deferred. Integration should compare the canvas
to exported corner data for mixed panels and both tile-placement modes, and
check missing UV sets, out-of-date review, and packing/lightmap tile controls.
Rollback removes the review payload and canvas entry and restores the canvas
helper to its previous callers. Reconstructing the triangles from panel
outlines was rejected because that would assume a diagonal.
