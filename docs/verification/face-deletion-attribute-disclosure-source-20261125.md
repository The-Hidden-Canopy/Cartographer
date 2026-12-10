# Face-deletion attribute disclosure — source handoff

An attribute-preserving face-deletion preview now derives a bounded inventory
of values removed by the exact staged patch sequence. For each affected mesh,
the application reuses the existing session, project, selection, owner and
preview checks; it applies the same candidate operation, gathers removed
stable vertex/edge/face/corner IDs from the receipts, and maps those IDs to
the source attribute layers. Each item identifies object, mesh, domain,
element ID, layer, type and original value. The report carries source and
candidate mesh digests and refuses an incomplete mapping or more than 65,536
values. It is read-only and does not itself approve a mutation.

The native Model preview displays the inventory and requires a separate
acknowledgment before either the Apply button or Ctrl+Enter can commit. A
parameter change clears the report and acknowledgment. Before applying, the
desktop recomputes the report and compares mesh identities, source/result
digests and count; a mismatch requires another review. The application commit
also recomputes the bounded disclosure before routing the existing human
preview through the project patch and journal. Programmatic human preview
commit remains governed by the existing `HumanActionAdmission` API; the
checkbox is a desktop interaction boundary, not an independent identity or
authorization provider.

The inventory describes values on removed elements. It does not promise that
the geometry change is appropriate, validate downstream visual output, or
enumerate external references outside the mesh. Version-2 face-deletion patches
still require a compatible reader. The later atomic multi-face policy checks
references against final surviving elements; see
`face-deletion-atomic-batch-source-20261125.md`.

## Change ledger

- **Files:** `libs/application/include/carto/application/application.hpp`,
  `libs/application/src/application.cpp`, `apps/desktop/main.cpp`,
  `docs/roadmap.md`, the local work queue, the preceding face-deletion handoff,
  and this handoff.
- **Capability gained:** a human can inspect the exact source values scheduled
  for removal before confirming an attribute-preserving face deletion.
- **Boundary improved:** incomplete or oversized disclosures refuse; a stale
  candidate or changed preview cannot reuse the desktop acknowledgment.
- **Governance preserved:** reporting is read-only; project changes remain in
  the existing human preview, revision-bound patch, receipt and journal path.
  The display does not authorize agents or change project permissions.
- **Tests added, updated, or run:** none. **Not run:** tests, builds, native
  interaction, undo/redo, save/reopen and accessibility review, per request.
- **Risks:** source is uncompiled and unverified. Recomputing full candidates
  at preview and commit can be expensive; large disclosures refuse at the
  value budget. The checkbox records an acknowledgment, not proof that every
  value was read. UI truncation of displayed digests does not replace the full
  digest comparison. Older readers cannot replay version-2 patches.
- **Rollback:** remove the application impact types/method, preview commit
  check and desktop report/acknowledgment together. Keep the underlying opt-in
  deletion policy and unrelated worktree changes. Existing version-2 records
  need a compatible reader or reviewed migration.
- **Rejected:** treating a generic warning as a value inventory, showing stale
  candidate values after a parameter change, and treating an acknowledgment
  as project authorization or a reason to change attribute values.
- **Cross-product impact:** Cartographer application and desktop only; no
  RegOS, VANTA, IDA_Training, hidden_canopy_bot, Ask_IDA, dataset, training,
  deployment or promotion state changes.
- **Integration follow-up:** cover every supported domain and value type,
  exact IDs and deleted values, no attributes, multiple faces and owners,
  size limits, source/result drift, failed candidate/receipt handling, checkbox
  reset and Ctrl+Enter, stale selection, direct human API behavior, visual
  scrolling/accessibility, undo/redo, reopen and older-reader compatibility.
