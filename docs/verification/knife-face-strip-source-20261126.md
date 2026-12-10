# Knife cuts across a face strip

In Model Modify, select two to sixteen connected faces on one unshared
static mesh. **Knife across faces** lists eligible edges of the two end
faces. The route starts at the lower-ID end face. Choose an entry and
exit edge and set the default crossing fraction from each edge's stable
first endpoint. Expand **Individual crossings** to place the entry,
shared, and exit crossings independently. Changes discard preview
coverage and require a fresh **Review strip cut**.

With those faces selected, **Knife stroke** also accepts a freehand
gesture in either direction. Start and end on the visible inside of
opposite end-face edges, within four pixels of the edge. Pass through
each shared edge once, away from its vertices. The gesture projects
crossings using the current camera and retains interior waypoints per
face. Release stages the cut in the same **Knife across faces** review.
The overlay draws the actual connectors retained by staged topology.
Inspect all segments before applying.

The application binds the project generation and revision, owner, mesh
revision, and complete selection. It derives a single open chain from
shared edges, then stages the existing attribute-aware knife patch for
each face. The next cut must connect to the same generated vertex ID,
and each connector must survive the final mesh. A later refusal discards
the candidate. Apply commits one journaled, undoable project command.
The patch and receipt ledger retains each face's topology lineage.
No serialized format changed.

- **Changed files** — `apps/desktop/main.cpp`, the action, review and
  admission in `libs/application`, viewport sampling and operation
  admission in `libs/ui`, the roadmap, this handoff and the local queue.
- **Scope** — straight and freehand legs across one unbranched selected
  strip. The existing mesh attribute policies govern each face patch.
  Use polygon piecewise for attributed interior points on non-triangles.
  Branches, cycles, repeated crossings, clipped projections, shared or
  evaluated-only meshes, hidden and locked parents, and stale sources
  are outside admission.
  Pixel coverage samples each leg along its length and can accrue
  across views during the same review.
- **Integration** — no builds, tests, persistence round-trips, or UI runs
  in this pass. Check planar and folded strips, common vertex IDs after
  crossing a UV seam, curved gestures in both directions, fast strokes
  crossing several edges between pointer samples, a vertex or double
  crossing, invalid later faces, asymmetric crossings, a nearer
  occluder, selection changes, and single undo/redo.
  Verify the per-face patch chain through save, reopen, and journal
  recovery. Large patch ledgers may make explicit review slower.
- **Rollback** — undo the composite command. Revert the native controls,
  action and strip staging together. The existing per-face patch reader
  can retain saved strip lineage.
- **Rejected** — separate live face commands that could leave half a cut,
  drawing only the requested positions as outcome evidence, and
  extending the single-face agent tool to cross-face mutation.
