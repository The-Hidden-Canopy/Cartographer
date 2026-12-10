# Source comparison to mesh reimport review — source continuation

For a mesh source whose explicitly selected file differs from its registered
digest, the asset browser now offers **Review compared mesh**. The operator
chooses a file again; the existing OBJ/PLY/STL source-specific preview stages
and parses it, and the resulting candidate source digest must equal the earlier
comparison. The source identity, generation, registered digest and saved
project binding must still match. Re-selecting a byte-identical file does not
prove it is the original external file. No source path from the comparison is
persisted or reused automatically.

The reimport preview rechecks project generation, revision, saved path and
source/artifact/mesh binding after parsing and before returning a review. The
review now carries the saved project path; Apply and the existing staged
import scope checks require that path and the same bound mesh/counts as well
as the existing source and candidate digests. The desktop discards reviews
and omits pending-blob protection when the saved project path changes.
Actual reimport still requires the separate explicit Apply action and the
existing journaled, undoable project command; the new shortcut does not
automatically apply changes.

## Change ledger

- **Files:** `apps/desktop/main.cpp`, `libs/ui/include/carto/ui/ui.hpp`,
  `libs/ui/src/ui.cpp`, `docs/roadmap.md`, the local work queue, and this note.
- **Capability gained:** a user can carry a compared changed-source digest
  into the existing mesh review and avoid applying a review from another
  project path or changed source binding.
- **Boundary improved:** a different selected file, source generation or
  digest, project save-as, changed mesh binding, and changes during parsing
  refuse or invalidate the review. Candidate bytes and geometry remain
  rechecked by the existing apply path.
- **Governance preserved:** source comparison is read-only; preview uses the
  existing temporary staging/cleanup path; Apply remains an explicit human,
  journaled project action with existing undo/redo. No external path is stored
  in the project and no AI/provider mutation authority is added.
- **Tests added, updated or run:** none. **Not run:** tests, builds, native
  interaction and save/reopen, as requested.
- **Risks:** source is uncompiled and unverified. Preview remains synchronous
  and may block the desktop on large files; temporary staging can fail, and
  filesystem/project changes between checks are not an atomic transaction.
  Existing code constructing `SourceMeshReimportReview` manually must supply
  its saved path or Apply refuses. Source-file SHA-256 equality is byte
  evidence, not origin identity or a live watch.
- **Rollback:** reverse the shortcut, path/mesh binding additions and related
  documentation/queue notes, preserving the prior separate compare and
  source-specific reimport workflows and unrelated worktree changes.
- **Rejected:** remembering the selected external path after comparison,
  automatic reimport, accepting a changed candidate after comparison, and
  inferring source identity from matching bytes.
- **Follow-up:** validate matching/different re-selection, cancellation,
  wrong importer, save-as before/during review, source and mesh changes during
  parsing, candidate drift before Apply, failure cleanup, undo/redo, reopen and
  native responsiveness in integration.
- **Cross-product impact:** Cartographer source only; RegOS, IDA Training,
  hidden_canopy_bot and Ask_IDA contracts, datasets and deployment unchanged.
