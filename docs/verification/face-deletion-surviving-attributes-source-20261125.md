# Face deletion with surviving attributes — source handoff

Face deletion previously refused any attached attribute payload. A separate,
explicit `preserve_surviving_attributes` policy now stages the geometry edit,
derives exact stable-ID provenance for surviving mesh-domain elements, and
transfers their existing values and UV-set metadata. Values on removed faces,
corners, edges and optionally orphaned vertices are removed with those
elements. Any surviving vertex-ID attribute that points to a removed or
missing vertex refuses the entire candidate. Unknown domains, incomplete
identity mappings, invalidation and transfer failures also refuse without
changing the input mesh.

The opt-in serializes as `FaceDeletionPatch` version 2 with an explicit
`preserve_survivors` policy. The default remains version 1 and retains its
existing attribute refusal. Project patch admission, digest-bound replay,
topology receipts and redo carry the selected policy. A Model-workspace human
can choose it in the face-deletion preview; preview geometry uses the same
attribute-aware operation. The UI warns that removed elements lose their own
values and that older readers cannot replay the new patch. The application
refuses this opt-in outside a human preview commit; direct invocation, agent
invocation and repeat/adjust-last cannot bypass a fresh preview.

The preview now also has a bounded, digest-bound inventory of deleted values;
see `face-deletion-attribute-disclosure-source-20261125.md`. A subsequent
version-3 atomic batch removes selected faces together before evaluating
surviving references; see `face-deletion-atomic-batch-source-20261125.md`.
No automatic attribute remapping or reference clearing is performed.

## Change ledger

- **Files:** geometry mesh header/codec, mesh-attributes header/implementation,
  project patch replay/admission, editor command/tool/preview sources and
  headers, application source/header, `apps/desktop/main.cpp`, the roadmap,
  local work queue, and this handoff.
- **Capability gained:** a human can request a face-deletion preview that
  preserves supported surviving attribute and UV values rather than refusing
  all attributed meshes.
- **Boundary improved:** dangling surviving vertex references and ambiguous
  or unsupported provenance refuse instead of being silently remapped or
  dropped. Version 1 remains distinct from the new opt-in format.
- **Governance preserved:** the operation stays revision/digest bound and
  routes through the existing human preview, project command, patch and
  journal owners. It does not grant an agent a new mutation path or skip the
  existing human confirmation surface.
- **Tests added, updated, or run:** none. **Not run:** tests, builds,
  save/reopen, undo/redo and native interaction, per the user request.
- **Risks:** all source is uncompiled and unverified. Version-2 patches cannot
  be replayed by older readers; consumers and project exchange need a
  coordinated upgrade. The new disclosure and atomic batch are unverified,
  and references from truly surviving elements still block removal.
  Attribute transfer, receipt revisions, preview/commit parity and journal
  rollback require integration evidence.
- **Rollback:** remove the opt-in through UI, application, tool, command,
  project replay, codec and attribute adapter together. Preserve existing
  version-2 patch records until a compatible reader or reviewed migration is
  available; preserve unrelated worktree changes.
- **Rejected:** changing version-1 patch interpretation, silently discarding
  surviving values, clearing dangling references automatically, and allowing
  agent or direct-tool use to stand in for human preview.
- **Cross-product impact:** Cartographer project patch consumers must handle
  version 2. RegOS, VANTA, IDA_Training, hidden_canopy_bot and Ask_IDA code and
  datasets are unchanged; no deployment or promotion status is advanced.
- **Integration follow-up:** compile and exercise supported domains, UV seams,
  deleted and surviving vertex references, orphan policies, multi-face order,
  all-face deletion, refusal atomicity, old/new canonical patch bytes, stale
  revision/digest, human-only preview, direct/agent/repeat refusal, journal
  failure, redo, save/reopen, and older-reader compatibility.
