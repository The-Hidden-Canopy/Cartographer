# Accepted skin weight review — source handoff

The Sculpt Tools instrument can inspect a saved accepted autorig by identity on
one selected visible mesh. It asks the application for the current validated
accepted bundle, compares its digest with the saved record, validates that
bundle against the saved mesh, and compiles the source mesh to map stable
vertex IDs to the binding's canonical vertex indices. The inspector shows the
selected vertex's joint influences and lets the user choose an accepted joint
ID for a sampled point overlay. Blue denotes no influence for that joint, red
denotes one, and grey denotes a vertex absent from the binding. The overlay
uses at most 4,096 source points, clamps display color only, and draws through
surfaces. It is not a continuous or occlusion-correct heatmap.

The instrument can run one explicit brush stamp against a private copy of the
reviewed binding and compare vertex influences or sampled overlay with the
accepted source. Add, set and smooth use the existing headless paint kernel;
smooth affects all influences in the radius. The preview checks the returned
input and output binding digests and rejects a no-op. It refuses layers with
lock or mask digests because their contents are not available here. Changing
the project, selection, joint or brush parameters invalidates the candidate.
The candidate and paint receipt are disposable and cannot be saved or applied.

The review refuses dirty, stale or mismatched saved source and checks project
generation, revision, path, object, mesh and selection before display. It does
not display the points over evaluated sculpt previews, agent previews or an
active transform drag. The saved rig's external provenance remains an
assertion; internal digest checks are not source authentication. Preview makes
an in-memory paint result and receipt; no durable binding or receipt mutation,
deformation or runtime pose is performed.
The existing transferred-weight receipt is preserved rather than relabeled as
authored paint.

Source continuation (2026-11-25): an unadmitted single-stamp candidate now
contains the resulting binding, original paint receipt, accepted-rig digest,
source geometry digest and mesh revision. Its bounded decoder requires exact
framing, structural consistency and canonical reserialization. Its separate
source check compares independently supplied rig, mesh, graph and input binding
and replays the stamp; callers must independently resolve and authorize the
accepted rig, since a matching supplied digest is not authentication. The
preview constructs this record after the existing saved-source review. Before
display it re-resolves the accepted rig, reloads the saved project, verifies
the stored record, selected mesh and current source, and replays the stamp
against the freshly resolved binding and graph. It rechecks the live selection
after replay. The preview stays disposable until explicitly applied.
Only one unconstrained, non-no-op stamp is representable. The paint kernel now
rejects unknown operation/falloff values and unsafe mesh indices, and will not
add a locked absent influence. These are source changes, not demonstrated
runtime behavior.

The nested skin-binding, graph, joint-limit, paint receipt and weight-transfer
codecs now explicitly use the classic C++ numeric locale. The accepted rig
reader and painted candidate replay both depend on those records. Classic
format bytes retain their existing layout, versions and digest inputs.
Noncanonical numeric separators or grouping produced under a different
locale require a reviewed conversion before reuse.

The locale continuation changes `libs/kinematic/src/skin.cpp`, `graph.cpp`,
`limits.cpp`, and `libs/weights/src/paint.cpp`, `transfer.cpp` and
`transfer_record.cpp`. Integration needs matching digests under decimal-comma
and digit-grouping locales, classic fixture round trips, and paint replay
against a reopened accepted rig. No process-global locale override or
automatic rewrite of old bytes was added. Revert these stream locale settings
together to restore the original behavior.

## Apply a reviewed weight stamp

**Apply reviewed weight stamp** uses the existing human project command and
undo/redo path. It rechecks the project and accepted-rig revisions, the
selected source vertex, the stamp center and every instance sharing the
mesh. Locked instances, stale inputs and unresolved weight constraints
refuse the operation. The project prepares the resulting binding by
replaying the candidate against the current accepted source, then stages
the updated record through the accepted-rig revision check.

Accepted AutoRig bundle v3, inside project schema 41, stores the effective
painted binding and an ordered chain of stamp receipts. The original
transferred binding and receipt and any IK/FK data stay in the bundle.
New reviews show the effective binding and later stamps start from it.
Reconfiguration and historical IK/FK clear keep the painted weights.
Ordinary autorig replacement refuses a painted bundle. Cold decoding
checks the receipt chain, source and final binding identity, and joint
references. The new stamp is re-executed at admission. Reopening checks
the stored history and current mesh without re-executing older stamps.

Source changes cover `apps/desktop/main.cpp`, application and UI dispatch,
and `libs/project/include/carto/project/accepted_autorig.hpp`,
`libs/project/src/project.cpp` and `libs/project/src/transaction.cpp`.
Bundle v1 and v2 keep their format. Older builds may refuse a v3 project.
A rollback must retain the v3 reader or use a reviewed pre-paint revision
while preserving v3 files. Rewriting the transfer receipt and silently
dropping weights during rig replacement were rejected.

Integration needs repeated stamps, save/reopen, undo/redo, stale selection,
locked instances, reference and chain tampering, legacy bundles, IK/FK
edits, and large source and history limits. Posed deformation acceptance
remains open. No build, tests or native interaction ran.

## Pick a viewport stamp

**Pick viewport stamp vertex** arms one click in the Sculpt viewport. The
click selects a visible vertex of the reviewed source and runs the same
stamp preview as **Preview weight stamp**. Foreground project and linked
surfaces participate in depth checks. Ambiguous picks, stale frames and
oversized captures leave the project intact. Each newly projected geometry
frame rebuilds its pick geometry, including after camera or pan changes.
The preview remains in memory until **Apply reviewed weight stamp**.

This source change is in `apps/desktop/main.cpp`. It supports one click per
stamp. Continuous drag painting is still open.
Integration should verify perspective and orthographic views, linked
occlusion, a camera move without a project revision change, repeated
frames, cancellation and a preview followed by explicit apply. Rollback
removes the armed picker and retains the selected-vertex preview and
accepted records. Picking against old projected geometry was rejected.
No builds, tests or native interaction ran.

## Inspect accepted weights in a rig pose

In Sculpt, set travel for individual authored hinges and sliders, then
choose **Preview pose**. Each control samples its saved limits. Other
joints keep their local rest transform and inherit ancestor motion. An
empty control list previews the rest mesh. The CPU preview uses the
current accepted binding, including applied paint. It transforms each
influenced vertex through the inverse rest and posed joint frames, blends
the displacement by weight, and returns mesh-local coordinates. Rigid
and unaffected vertices stay at rest.

The viewport draws a sampled wireframe over the source and reports the
maximum evaluated mesh-local displacement. The tool rechecks the accepted
rig digest and source revision and refuses unsupported joints, invalid
bindings and singular transforms. The preview leaves the project and its
history intact. Runtime deformation and native visual acceptance remain
open. Existing chain-preview callers retain authored lower-limit sampling.

Changed `apps/desktop/main.cpp`, `libs/weights/CMakeLists.txt` and the new
`libs/weights/include/carto/weights/pose_preview.hpp` and
`libs/weights/src/pose_preview.cpp`, plus `libs/kinematic`'s chain pose
preview header and implementation. Integration needs a rest-pose match,
combined parent hinge and child slider travel, mixed influences, moved and
scaled bind frames, absent joints, authored limits, stale-source refusal
and native wireframe review. Non-uniform joint scale follows the existing
TRS convention and needs native comparison. Rollback restores the single
hinge display and removes the chain skin preview, keeping accepted weights.
The preview only accepts travel on hinges and sliders. No builds or tests ran.

## Preview and apply a viewport weight stroke

In Sculpt, review the saved accepted rig in vertex selection mode. Choose
**Draw viewport weight stroke**, then drag over visible vertices of the
reviewed mesh. Release to preview the sampled weights and choose **Apply
reviewed weight stroke** to admit the edit. The gesture keeps the chosen
brush and camera, samples up to 32 centers, drops consecutive repeats, and
cancels on lost capture, stale source or budget overflow. Samples resolve
through the existing source and linked depth checks. Fast passes may miss
vertices because the tool samples input frames at visible source vertices.

Apply re-resolves the exact rig, projects each recorded vertex into its
source mesh position, replays every stamp and compares its receipt digest.
It then makes one human-authorized project command. Version 3 retains the
ordered binding digest chain of changed stamps using the existing receipt
layout. Earlier paint, transfer and IK/FK data stay part of the rig record.

Changed `apps/desktop/main.cpp`, the application action and UI admission
list, `libs/project`'s accepted-autorig preparation, and `libs/weights`'s
brush kernel interface. Rollback removes the stroke gesture and its source
action. Existing version 3 records can still read the resulting stamp
history. Per-frame writes and release-to-apply were rejected. Verify actual
button release, capture loss, detached windows, occluded picks, a no-op
followed by a changed stamp, replay refusal, undo/redo and save/reopen.
No tests, builds or native interactions ran.

No tests, builds, native interaction or visual acceptance were run. Integration
must verify the vertex-index mapping on save/reopen, noncontiguous IDs, rigid
vertices and zero/positive weights, all selection modes, shared objects,
same-revision project replacement, stale graph/mesh and saved-record refusal,
sample cap, screen clipping, preview suppression, camera and transform changes,
paint add/set/smooth parity, invalid/no-op stamps, absent joints, rigid vertices,
locks/masks refusal, preview invalidation, digest matching, native UI input and
unchanged project/history. Candidate integration must additionally verify
bounded/malformed decoding, replay tampering, mesh/graph/rig/input mismatch,
locked absent influences, invalid mesh indices, locale independence and
persistence/admission authorization. The preview synchronously reloads the
project, recompiles the source mesh and replays the stamp; it may be expensive
on large projects or meshes. No responsiveness evidence exists. The actual
native paint gesture, undo/redo and validation of the saved edited binding
and receipt lineage remain integration work.

Rollback: remove `SkinWeightReview`, the review and paint-preview controls,
the direct `carto_weights` desktop link, sampled overlay and
associated local queue entry. Preserve accepted rigs, weight bindings and
transfer receipts. Rejected: rewriting a transfer receipt to claim painting,
inferring a selected joint, and presenting sampled through-surface points as a
fully evaluated heatmap or physical result.

Candidate rollback: remove the paint-record source and header, its weights
library entry and preview integration, and revert the paint-kernel validation
and lock changes independently. Do not remove prior transferred records or
other in-progress desktop work.

Replay-integration rollback: remove `replay_skin_weight_candidate` and its
call from the desktop preview, returning to the previous structural candidate
check. Keep existing project data and transfer records. This gives up the
fresh-source replay check and should not be interpreted as admission.
