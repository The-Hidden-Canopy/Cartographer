# Garment panel reassignment: source handoff

The garment panel editor can move a bounded selection of source faces into an
existing panel, or merge an entire selected panel into an existing destination.
A merge requires an explicit human confirmation that the source panel identity
will be removed. The destination identity remains; references outside this
project may become stale. The existing new-panel split remains the default.
All selected faces must belong to one source panel, and the selection remains
bounded by `SelectFaceBatchAction::kMaxFaces` (including whole-panel merges).

The same reviewed selection can identify a panel for rename. Select any face
subset from that panel, enter an unused identity, and confirm the change to
the entire panel. The command preserves every assigned face and validates
the new identity against all garment records. The history attribution
records the old and new names. Downstream references to the old name may
need updating.

The saved garment viewport review also offers **Select panel faces** for
the focused panel. It resolves the panel from the current garment digest
and exact selected instance. A panel within the existing 65,536-face limit
replaces the live face selection in one operation, even when the overlay
omits outlines for a larger mesh. The common face batch path validates all
identities and binds the target once before replacing the selection.
It writes no project data. Verify exact panel membership, stale garment
and mesh refusal, missing and duplicate face IDs, preservation of the old
selection on refusal, and use of the selected panel for a whole-panel merge.
Roll back the named-panel selector and restore the prior generic face-batch
handler if needed.

The existing `SplitGarmentPanelAction` now carries an explicit existing-panel
mode and source-removal intent. The application rechecks human operation source,
project generation and revision, exact selection and mesh revision, garment
digest and namespace, and all shared-instance locks. A retained cloth rest-pose
receipt still blocks the edit. It validates the complete candidate garment and
records the change through the existing project history command. No cloth
simulation, measured fit, external-reference repair, or new serialization
version is implied.

Integration must cover subset movement and whole-panel merge, explicit removal
intent, empty/same/missing destination, mixed and stale selections, locked
shared instances, retained receipts, source and destination ordering, face
coverage and identity uniqueness, AI refusal, project replacement, no-op and
failure atomicity, undo/redo, save/reopen, and native input. The historical
new-panel split must retain its existing behavior. Verify rename from a
subset, global identity collisions, and preserved face and seam bindings.
No tests, builds, native
interaction, simulation, or persistence run was performed for this change.

To roll back rename alone, remove the action flag, rename application branch,
and desktop confirmation. The saved garment format is shared with existing
panels, so preserve authored project data and use undo to restore a
particular name.

Rollback the added action fields and application branch and the desktop
reassignment controls together; retain all authored garment records and undo
history. Rejected silently deleting a source panel without explicit whole-panel
intent, discarding cloth receipts, and treating external references as repaired.
