# Unreferenced vertex removal — kernel source continuation

The editable-mesh kernel now accepts an explicit bounded set of already
unreferenced vertex IDs. It checks the source mesh and incident-face index,
rejects missing, duplicate, referenced or over-budget IDs and, at the raw
kernel boundary, attached attribute payloads; it removes the vertices on a
rollback-capable candidate.
It rebuilds and validates topology, advances the mesh revision, and returns the
existing topology identity-delta receipt. A separate canonical, locale-neutral
patch format carries an expected revision and IDs; its mesh-level apply method
refuses stale revisions.

Source continuation: project patch recognition, digest- and revision-bound
replay and the existing topology receipt ledger now support the patch. The
application stages an immutable, session-bound, single-use review, recomputes
the source and result before a human-only commit, requires a valid nonblank
UTF-8 justification, and submits the candidate through the existing journaled
project command. The Modify panel lets the operator choose a contiguous batch
from the ascending-ID diagnostic report or select individual reported IDs, up
to the 16,384-vertex bound. It displays every reviewed ID and source/result
digests and requires a separate apply or discard action. Individual selection
is transient and clears on report refresh or project revision change. After an
apply the operator must rescan: report positions may change. A smaller batch
can also fit the attribute-disclosure budget.
Shared, locked, hidden and stale sources retain the existing cleanup refusals.
The project document format has no version bump, but old readers do not
recognize this new patch; the panel warns before commit.

The application and project replay now use a separate attribute-aware adapter.
It preserves surviving vertex, edge, face, corner and supported object values
through exact one-source stable-ID provenance and keeps UV-set metadata. A
surviving vertex-reference value that points to a removed or missing vertex
refuses the whole candidate; values belonging to removed vertices disappear
with those vertices. Individual selection can put noncontiguous related
vertices in one review, but references from outside the selection can still
prevent removal. No automatic reference clearing or remapping is performed;
reference groups larger than the review bound remain unsupported.
The read-only cleanup report now records incoming vertex-reference attributes
that target reported orphan vertices. An explicit desktop action expands the
individual selection through transitive incoming references from other orphan
vertices. Cycles are handled by stable ID. References from surviving vertices
or other attribute domains refuse expansion and identify the blocker; groups
larger than the 16,384-vertex review cap also refuse without changing
the selection. The scan is bounded to one million reference values, 65,536
records and 8 MiB of copied layer IDs. If any bound is reached, the report is
labeled incomplete and expansion is disabled; manual review still uses the
authoritative transfer checks. The panel shows a bounded sample of incoming
references. Expansion changes transient selection only; human review,
justification, journal, undo and replay are still required.
The refusal identifies the layer, source vertex or domain value index, and the
missing or targeted vertex to help the operator understand the dependency.
Unsupported nonempty attribute domains remain refused.
The review includes each removed vertex-layer value and its type and layer ID,
bounded to 65,536 values, so the operator can inspect this loss before apply.
Existing orphan vertices may be intentional authored data. This source wiring
does not prove the journal, undo/redo, save/reopen, or native UI paths have
executed correctly.

No tests or builds were run, as requested. Integration must verify stable IDs
and receipt contents, canonical bytes under non-default locales, stale and
malformed patches, reference and attribute refusals, empty/maximum budgets,
all-vertex removal, failed topology/receipt rollback, and unchanged input on
failure. Integration must additionally verify all retained attribute domains,
UVs, vertex references on removed and surviving elements, disclosure of removed
values, oversized review refusal and attribute-transfer atomicity. Verify batch
limits, input clamping, individual selection and clearing, report invalidation
and rescan after each commit, as well as cross-batch reference diagnostics and
horizontal access to long value displays.
Verify the project revision/digest-fenced patch
ledger, human review and justification, journal rollback and retry, undo/redo,
save/reopen and actual UI. Older consumers will not recognize projects carrying
the new patch; coordinate compatibility before publication. Roll back the
attribute adapter, application, UI, project ledger, patch and mesh methods together, preserving
any projects already carrying the new patch through a verified migration or
compatible reader. Deleting a face to reach unrelated orphan vertices, bypassing human
review, and silently dropping attributes were rejected.

The dependency continuation changes
`libs/application/include/carto/application/application.hpp`,
`libs/application/src/application.cpp`, `apps/desktop/main.cpp`, this handoff,
and the roadmap. No tests or builds were run. Integration must cover chains,
cycles, self-references, non-orphan and non-vertex blockers, scan and review
limits, large layer IDs, incomplete-report labeling, atomic selection on
refusal, stale reports, and the subsequent review/commit/undo/reopen path.
Scanning and displaying references adds bounded CPU work and memory; no latency
measurement is claimed. Roll back the report fields, scan, and desktop controls
together; preserve the existing reviewed removal, project data and journal.
No shared RegOS/IDA/bot/Ask_IDA contract, dataset, training or promotion state
changed.

## Larger dependency groups

The kernel, existing reviewed project command and desktop selection can now
handle up to 16,384 vertices in one removal. A group must still fit the mesh,
reference-scan, attribute-disclosure, project-ledger and journal budgets;
there is no implicit splitting of a dependency cycle. A patch of at most 4,096
vertices retains the exact version-1 serialization. A larger patch uses version
2, with a 512 KiB serialized-size limit. The reader accepts canonical versions
1 and 2, and rejects oversized version-1 and noncanonical version-2 payloads.
Existing project patch and topology receipt paths continue to carry the edit;
no project document version is bumped. The review warns that earlier readers
of the version-1 patch cannot replay a version-2 edit. Existing projects are
not rewritten or migrated by this change.

This continuation changed `libs/geometry/mesh/include/carto/geometry/mesh.hpp`,
`libs/geometry/mesh/src/mesh.cpp`, `apps/desktop/main.cpp`, this handoff and
the roadmap. No tests, builds or native interaction were run. Integration must
cover version-1 byte stability and legacy reads, 4,096/4,097/16,384 boundaries,
oversized or noncanonical version-2 input, maximum-width IDs, attribute and
disclosure budgets, dependency cycles, atomic failure, journal/undo/reopen,
and older-reader refusal. Larger reviews and source copies consume more memory
and UI time; no responsiveness measurement is claimed. Roll back the version-2
reader, writer and limit together only after preserving or migrating any
projects already containing version-2 patches; older code cannot replay them.
Rejected silently enlarging the version-1 contract and splitting a cyclic
reference group into invalid partial edits.

## Review layer-identity budget

The review now preflights a separate 8 MiB aggregate limit for copied
attribute-layer ID bytes, in addition to the existing 65,536-value limit.
Layer IDs are copied for every disclosed vertex value, so a small number of
very long IDs could otherwise amplify memory far beyond the source size. The
check refuses before constructing or committing a review; the desktop advises
reducing the batch. It does not rename layers or drop disclosure. Changed
`libs/application/src/application.cpp`, `apps/desktop/main.cpp`, and this
handoff. No tests or builds were run. Integration needs exact/over-limit IDs,
multiple layers, empty layers, overflow-scale counts, review retry, and the
unchanged human commit path. Roll back the preflight and UI wording together
to restore the earlier behavior and its memory-amplification risk.
