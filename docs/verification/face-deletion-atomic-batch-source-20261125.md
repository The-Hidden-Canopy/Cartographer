# Atomic attributed face-deletion batches — source handoff

The attribute-preserving multi-face path now stages a whole selected face set
on one candidate before transferring attributes. It removes up to 256 distinct
faces and at most 65,536 incident corners, optionally removes vertices orphaned
by those faces, rebuilds topology once, and produces one combined stable-ID
receipt. Attribute provenance and vertex references are checked against the
final surviving mesh. A reference on an element removed by the same batch no
longer causes an intermediate refusal; a surviving reference to a removed or
missing vertex still refuses the whole edit.

An explicit version-3 `FaceDeletionPatch` records sorted face IDs and the
preserve-survivors policy. Version 1 remains the legacy attribute-refusing
single-face form; version 2 remains the opt-in single-face form. The existing
project patch ledger, source/result digests, topology receipt, command history
and redo use one version-3 patch per affected mesh. The native preview and its
removed-value disclosure use the same batch transfer, so a reviewed candidate
does not depend on a different intermediate ordering. Human preview,
acknowledgment and existing shared/locked/stale-owner checks remain in place.

## Change ledger

- **Files:** geometry mesh header/implementation, mesh-attributes
  header/implementation, project patch replay/admission, editor command,
  application preview/disclosure, roadmap and local work queue, the two prior
  handoffs, and this handoff.
- **Capability gained:** explicitly reviewed attributed multi-face deletion
  can handle references on elements that are themselves removed in the same
  batch without losing surviving values or requiring a deletion order.
- **Boundary improved:** source IDs and batch size are bounded; missing,
  duplicate or stale faces and invalid final references refuse the candidate.
  Older single-face formats are not silently reinterpreted.
- **Governance preserved:** the batch is a staged project operation with one
  patch and topology receipt per mesh; human preview, loss disclosure,
  journaled commit, undo/redo and source/result binding stay on their existing
  owners. No agent authority is added.
- **Tests added, updated, or run:** none. **Not run:** tests, builds, native
  interaction, persistence and undo/redo, per the user's request.
- **Risks:** source and codec are uncompiled and unverified. Version-3 patches
  are unreadable to older consumers and must be coordinated before exchange.
  Batch and sequential revision counts differ by design; receipt identity,
  ordering, attribute provenance, rollback on late failure and UI parity need
  integration evidence. Copying and rebuilding large meshes can be expensive.
- **Rollback:** revert version-3 codec, atomic geometry/attribute batch,
  project/command and preview/disclosure wiring together. Preserve existing
  version-3 patch records until a compatible reader or reviewed migration is
  available; do not discard user project history or unrelated changes.
- **Rejected:** clearing references automatically, deleting unselected faces,
  forcing a guessed order for cyclic references, and changing version-1 or
  version-2 patch meaning.
- **Cross-product impact:** Cartographer project patch consumers need the new
  reader. RegOS, VANTA, IDA_Training, hidden_canopy_bot and Ask_IDA code,
  datasets, deployment and promotion state remain unchanged.
- **Integration follow-up:** compile and exercise cyclic references on removed
  elements, references on surviving elements, orphan policies, shared edges,
  all-face and maximum batches, invalid/duplicate IDs, source drift, version
  1/2/3 canonical bytes, receipt/digest and disclosure parity, journal failure,
  undo/redo, save/reopen, older-reader refusal and native acknowledgment.
