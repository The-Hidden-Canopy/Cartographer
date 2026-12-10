# Face extrusion attribute transfer — source continuation, 2026-11-25

Historical note: edge/corner layers now have an explicit opt-in cap/side
reset policy; the refusal below remains the default. See
`extrusion-cap-side-policy-source-20261125.md`.

Direct editor extrusion, project patch application and persistent replay now
use the same staged receipt-based attribute transfer. Supported vertex, face
and object layers are copied from the exact source topology using existing
provenance and transfer validation. Both numeric and discrete vertex values
are supported when their source mapping is unambiguous; copied vertex-reference
values retain their original referenced IDs. The operation does not infer a
new semantic reference to an extruded vertex.

Meshes with edge or corner attribute layers are refused. The current
extrusion receipt does not establish an unambiguous policy for new vertical
edges, and copied face-corner UVs would not define an intentional side-face
unwrap. This restriction preserves those authored values instead of silently
inventing them. Other non-mesh domains and ambiguous or incomplete provenance
remain subject to the existing transfer validation. The source mesh is not
replaced if the geometry, transfer, receipt or final payload validation fails.

The project owner still enforces mesh revision, ownership, patch and receipt
admission, while direct multi-face commands stage their candidates. Historical
patch encoding is unchanged. The knife, split and loop-cut attribute paths are
not changed by this continuation.

No tests, builds, data jobs, or native interaction were run, as requested.
Integration must check numeric and discrete vertex values, object/face layers,
vertex references, edge and UV refusal, multi-face atomicity, revision
exhaustion, project replay and receipt/digest equality, undo/redo, and native
interaction. A future explicit side-edge and UV policy is required before
those layers can be admitted. Rollback the new extrusion transfer helper and
its direct/project call sites, and remove this note and roadmap entry while
preserving other worktree changes.
