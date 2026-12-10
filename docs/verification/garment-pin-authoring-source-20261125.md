# Garment pin authoring — source handoff

The Sculpt instrument can review an existing saved `GarmentAsset` for a single
selected vertex and submit a human add, update, or remove operation for its pin.
The initial target for a new pin is the source vertex's mesh-local position;
zero compliance is presented as a fixed pin. Target and compliance are authored
inputs, not a solved fit or a claim about physical behavior.

The same instrument can explicitly create an initial garment source for one
selected mesh. The user enters an identity, reviews the six authored fabric
values, and confirms the current mesh. Creation builds a source-bound single
panel covering the existing faces and uses the same human command/history path.
It refuses an existing garment or retained cloth receipt, stale selection or
mesh, invalid fabric, and locked shared instances. The displayed initial fabric
values are editable assumptions and are not asserted to be measurements.
The confirmation resets when values or the target snapshot change. Creation
does not run cloth, pause a simulation, or bake a result.

The instrument can review the saved fabric values on an existing garment,
display them alongside an editable draft, and submit a human-confirmed change.
The application validates all six values and rechecks the project and mesh
snapshot, garment digest, selection and shared-instance locks. Existing
panels, seams, pins and attachments are retained. An attached cloth rest-pose
receipt blocks edits until it is explicitly detached. Fabric values are
authored intent. The fabric editor does not run a simulation.
The review lists objects sharing the mesh in the saved project, including
hidden and locked instances, and disables application when a saved instance is
locked or the draft matches all six saved values. The saved list is not a
claim about externally changed live state; the application rechecks the live
source and locks when applying.

The saved review shows the attached cloth receipt digest and affected
instances. A separate human confirmation detaches that exact receipt by
`DetachGarmentClothReceiptAction`. It rechecks the project, mesh, garment and
receipt identities and all shared locks at commit. The configured mutation
journal records the detached digest. Undo restores the attachment, and
external bake files stay on disk. The project must be saved before a fresh
garment review.

The Sculpt instrument can also display saved garment constraints on the
selected instance. The overlay uses the reviewed garment and mesh binding
and the instance's viewport transform. It draws paired seam links, pin and
attachment bind targets, and capsule axes with radius marks through the
mesh. It hides when the saved selection or project is stale and discloses
its display limits. The overlay is source review and does not resolve
semantic targets or run cloth. Integration should inspect shared instances
with parent transforms, coincident pins and capsule endpoints, and stale
selection or source after an edit. Roll back by removing the desktop overlay,
its toggle, and its cached geometry from the saved garment review.

The overlay can also show exterior and shared borders from saved panel
membership. Interior edges between faces in the same panel are omitted.
Choose one named panel or show all panels. The source scan is capped at
65,536 mesh edges and each view draws up to 2,048 borders in edge order.
Verify interior edge suppression, shared borders in both focused views,
large sources, parent transforms, and selection refresh in native review.
Roll back the outline builder, focus control and draw call together.

The focused panel can show a flat layout from the saved mesh's active
editing UV set. The preview uses each face's own corner coordinates, so a
shared vertex can appear at different positions across a UV split. It
keeps the UV aspect ratio, uses the reviewed panel membership, and clears
when the focused panel or source review changes. Missing UVs, inconsistent
source identity, coincident coordinates and a panel above the 16,384-corner
preview limit produce a diagnostic. Native acceptance should cover split
UVs, out-of-tile coordinates, collapsed layouts, and stale source refusal.
The preview reads authored UVs and introduces no pattern or solver state.
Roll back the desktop pattern preview and its focused-panel button together.

The same saved-vertex review exposes add, update, and remove for a semantic
attachment in a version-2 garment. The author supplies an identity, unresolved
host target identity, bind point and compliance and confirms the intended edit.
For a new attachment the displayed initial bind point comes from the selected
source vertex; it is not evidence that the target exists or a fitted result.
The application rechecks the human source, project generation and revision,
exact vertex selection, mesh binding, garment digest and shared-instance locks.
Whole-garment validation rejects pin/attachment conflicts, duplicate identities,
invalid or out-of-range inputs, and incompatible vertex references. A retained
cloth receipt blocks changes. Version-1 sources refuse attachment edits rather
than being silently upgraded; existing data is not migrated or removed.

The instrument also reviews a saved face selection against the garment's
source-bound panel membership. A human can move a nonempty proper subset of one
panel into a new explicitly named panel. The original panel identity and its
remaining faces, other panels, seams, pins, attachments and fabric are retained.
The operation checks the exact face selection and garment digest again through
the same project command/history path; mixed panels, whole-panel moves, stale
sources, locked shared instances, invalid identities and retained cloth
receipts refuse. This changes authored face membership only: it does not cut the
mesh, create seams, demonstrate a pattern layout, or simulate a garment.

The original two-edge command authors a two-point seam correspondence between
disjoint source boundary edges. It uses an explicit second-edge reversal,
identity, and compliance. The application checks selection, source, digest,
mesh, locks and receipts and validates the revised garment through project
history. It does not infer correspondence, stitch geometry, or establish a
fitted or simulated garment.

The review surface now also accepts up to 512 selected edges forming exactly
two disjoint, open, unbranched boundary chains with equal vertex counts. Each
chain starts at its lower-ID endpoint; the chain with the lower starting ID is
shown first. The user sees all vertex pairs and explicitly chooses whether to
reverse the second chain. Branches, cycles, extra components, duplicates,
non-boundary edges, unequal chain lengths and stale selections refuse. A new
human command re-resolves the reviewed selection and retains the same digest,
mesh, shared-lock and receipt boundaries. The existing two-edge command remains
available. Pairing follows selected vertex order and does not resample uneven
edges, infer geometry correspondence, stitch mesh vertices, or prove a fit.

For existing seams whose two stored chains match the reviewed selection, the
instrument lists the matching identities and shows each stored vertex pairing.
A human can update compliance, reverse the second stored chain, or explicitly
remove the selected seam. Reversal previews every proposed target next to the
stored pair and requires confirmation. Chain membership matching accepts
reversed or swapped order and can return multiple seams with different
pairings. The command validates the whole garment so a reversal that duplicates
pairs already present in another seam is refused. The command rechecks the exact
selection, seam identity, garment digest, source binding, shared-instance locks
and retained-receipt boundary. Removal and updates use project history; no
mesh vertices are stitched or modified. Long stored seams that exceed the
512-edge review limit remain unavailable through this control.

Integration should verify reversal with and without a compliance change,
conflicting stored pairings, stale edge selection, undo and save/reopen.
Roll back the reversal flag, corresponding application branch and desktop
preview together. The seam serialization is shared with existing assets.

The saved constraints review can select a seam's two boundary chains by
identity. The application resolves the live garment and source mesh,
reconstructs the exact sorted edge selection, and verifies it reproduces
both stored chains. Missing or conflicting edges leave the prior selection
intact. The existing 512-edge review limit applies. Verify both pairing
directions, stale and locked selections, and reopening the seam editor
from the newly selected edges. Roll back the named selector and the
edge replacement path together.

The saved constraints review also lists pins and semantic attachments by
identity. Selecting an anchor resolves its exact authored vertex against the
current garment digest and source mesh and replaces the current vertex
selection. It preserves the project history and lets the existing vertex
review handle any subsequent edit. Native review should verify pin and
attachment identities, stale or locked sources, and the existing controls
after selection. Remove the named-anchor selector and its action together
for rollback.

The existing vertex review can convert a saved pin to a semantic attachment
or convert an attachment to a pin in one undoable command. Conversion keeps
the saved vertex, anchor identity, local position and compliance. A
pin-to-attachment conversion requires an authored target identity. The
reverse conversion removes that assignment after explicit review. The
application checks the current digest, vertex, format, shared-instance locks
and retained cloth receipt, then validates the whole candidate garment.
Native acceptance should cover both directions, invalid targets, stale
sources, legacy attachment refusal, undo and save/reopen. Roll back the
conversion control and command together.

Flat pattern review in `apps/desktop/main.cpp` distinguishes panel boundaries,
same-panel UV splits and continuous interior edges in the saved active UV set.
With a panel and a saved seam selected, **Review seam on flat panel** highlights
each saved chain where its exact mesh edges occur on the panel. Both UV copies
are retained at a split. Edges on other panels remain outside the view. The
review rechecks the saved garment and mesh digest scope and clears when the
reviewed selection changes. It makes no project mutation.

Native acceptance should verify a continuous interior edge, a UV split
between two faces of the same panel, both chains on one panel, a chain on
another panel, stale selection and the corner and seam limits. Coincident UVs
can obscure overlapping edges. Physical scale, seam allowances and fitting
still need their own authoring data. Roll back the layout classification and
seam overlay together. Source UVs and seam correspondences remain intact.
No build, tests or native interaction ran.

A click on a reviewed flat corner now selects the exact source mesh vertex.
`apps/desktop/main.cpp` forwards the face, vertex and captured identity to
`application.hpp` and `application.cpp`. The application rechecks the
human selection boundary, mesh revision, garment digest, and corner
membership in the saved panel before replacing the selection. The current
**Review saved garment vertex anchors** button opens its existing pin and
attachment workflow. The selection itself preserves project data.

Distinct vertices that overlap at the preview scale require a viewport
selection. Two UV copies of one source vertex remain selectable. Native
integration needs to check split corners, overlaid islands, stale sources,
locked targets and selection followed by an explicit anchor edit. No
builds, tests or native interaction ran. Remove the corner hit target and
its selection action together to roll back.

In `apps/desktop/main.cpp`, **Pick pin target from flat pattern** and
**Pick bind point from flat pattern** arm one subsequent corner click. The
draft uses that corner's saved mesh-local vertex position while keeping the
reviewed anchor and current selection. The panel and anchor must share the
current object, mesh and garment digest. Ambiguous corners stay unpicked.
Editing still uses the existing project command and receipt and lock checks.
Semantic attachment confirmation resets when the bind point changes.

Integration should verify cross-panel picks on the same mesh, an ambiguous
corner, cancellation and selection changes, and that only an explicit
apply changes the project. The picked target is a source coordinate.
Physical fit and private solver playback remain open. Rollback removes the
two picker controls and draft mode, keeping authored anchor records.
No builds, tests or native interaction ran.

`cartographer_cli inspect-garment <project.carto> <mesh-id>` reports the
validated garment and mesh digests, their revisions and the project
namespace. An optional `--expect-sha256 <garment-digest>` refuses a changed
garment. The output includes the held cloth receipt digest when present.
It describes the attachment in the project, with verification of derived
bake artifacts reserved for the producer and consumer.

The reader in `libs/production/include/carto/production/garment_asset.hpp`
and `libs/production/src/garment_asset.cpp` checks the canonical source
and exact mesh binding. Both `apps/cli/main.cpp` and the saved garment
review in `apps/desktop/main.cpp` use it. The read creates no project
changes and retains compatibility with garment formats v1 and v2.
An operator can use the printed identities to pin the source supplied to
a separate fitting tool.

Integration should verify matching and stale digests, a changed mesh, missing
garment, both formats and a retained receipt. Rollback removes the CLI
command and restores the prior desktop reader. The project codec and
records remain intact. Accepting detached serialized garment bytes without
checking their bound mesh was rejected. No builds, tests, or solver runs.

For an explicit legacy format upgrade, open **Edit garment fabric**, review
the saved version 1 source and affected instances, then confirm **Upgrade
garment source format**. The application
rechecks the current selection, project and mesh revisions, source digest,
shared-instance locks and retained cloth receipt. One project history command
uses the existing version 2 codec with an empty attachment list. It preserves
the mesh and all authored fields. Undo restores the version 1 bytes and digest.
The command leaves any detached bake files on disk.

Source files changed are `apps/desktop/main.cpp`,
`libs/application/include/carto/application/application.hpp`,
`libs/application/src/application.cpp` and `libs/ui/src/ui.cpp`. Integration needs to
verify version 1 to version 2 save/reopen, undo and redo, subsequent attachment
authoring, and refusal for stale review, locked instances, retained receipts
and repeated upgrades. No build, tests or native interaction ran. The new
digest requires consumers to review the updated source. Roll back the command
and desktop controls together, retaining saved version 2 sources. Automatic
conversion on load was rejected to keep existing source identities stable.

The application rechecks the project generation and revision, selected object
and vertex, mesh revision, garment digest, project namespace, mesh binding,
and all shared-instance locks. It validates the existing and revised garment
against the current mesh, including pin identity and attachment conflicts.
Changes go through `ReplaceProjectDocumentCommand` and the normal application
command, history, and configured journal path. An attached cloth rest-pose
receipt blocks the pin edit. The saved-source UI refreshes only on request
and rejects a stale selection or project snapshot. It requires saving again
after an accepted edit.

No tests, builds, native interaction, or cloth simulation were run. Integration
must verify source creation and pin creation/update/removal, existing fabric
edits and no-op/invalid values, affected-instance display and lock handling, reviewed fabric and
snapshot confirmation, panel split membership and identity preservation,
attachment creation/update/removal, host-target non-resolution, conflicting
pins and identities, legacy-format refusal and unchanged existing records,
both seam pairings, multi-edge chain order, reversed selection, branches,
cycles, unequal lengths, duplicate/adjacent/internal edges, identity collisions,
multiple matching seams with different pairings, compliance edits and removals,
and unchanged source on rejected seam edits,
mixed/whole-panel refusal, no-op handling, source/identity bounds,
shared locked instances, AI refusal, missing or stale digest and mesh,
same-revision project replacement, attachment conflict, receipt refusal,
exact-digest detachment, unconfirmed detachment refusal and shared locks,
unchanged bake files, restored attachment on undo and edits after save,
transaction/journal failure atomicity, undo/redo and save/reopen, UI refresh,
and native input behavior. Existing proof predates this change. Full garment
patterning, fitting, simulation, and visual acceptance
remain open; no source or capability promotion is claimed.

For a receipt-detachment-only rollback, remove the action, document method,
application handler, UI operation classification and detachment controls.
Existing stored receipts use the original format.

Rollback for the broader garment changes: remove `CreateGarmentSourceAction`, `SetGarmentFabricAction`, `SetGarmentPinAction`,
`SetGarmentAttachmentAction`, and
`SplitGarmentPanelAction`, `AddGarmentSeamAction`, `AddGarmentSeamChainsAction`,
and `EditGarmentSeamAction`,
their dispatch and application handlers,
the UI operation classification, and the desktop garment-pin capture and
controls; remove the chain-selection header, source and CMake entry, the queue
notes and this handoff. Do not remove authored
garment data or retained receipts. Rejected silently replacing a stale garment,
discarding a receipt, and inferring a body target or simulated fit.
