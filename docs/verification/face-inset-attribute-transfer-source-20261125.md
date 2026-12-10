# Face inset attribute transfer — source continuation, 2026-11-25

Historical note: the blanket discrete-layer refusal below has been narrowed by
the later [discrete transfer continuation](discrete-topology-transfer-source-20261125.md).
The edge-layer refusal below is also narrowed only when the user explicitly
selects the [uniform boundary policy](inset-uniform-edge-policy-source-20261125.md).

Direct editor insets, project patches and persistent replay now use the
receipt-based attribute-transfer path. Each new inset vertex and face-local
corner names three neighboring source identities. The transfer computes
explicit barycentric weights from their source positions and the destination
position; it does not use equal weights or extrapolate outside that triangle.
Numeric vertex/corner attributes use those weights. Face and object attributes
follow the existing receipt-based duplication policy, and UV set bindings are
retained when their face-corner values pass the same transfer.

This is a local triangular interpolation policy, not proof that an arbitrary
non-affine polygon UV layout is identical to a renderer's triangulation.
Degenerate or ambiguous source triangles, destination points outside the
triangle, discrete vertex/corner attributes, and edge attribute layers are
refused. Edge lineage for the newly generated inset edges does not establish a
general semantic mapping, so no default edge value is silently presented as
authored. Existing topology, UV and payload validation must all pass before
the staged mesh is installed.

The project path retains its revision, owner, patch and receipt boundaries;
no schema migration was introduced. No tests, builds, data jobs, or native
interaction were run, as requested. Integration must check unequal triangle
weights, different inset distances and polygon shapes, UV seams and non-affine
UVs, out-of-triangle refusal, invalid/discrete layers, edge-layer refusal,
batch atomicity, revision exhaustion, undo/redo, project serialization and
replay, and native interaction. Rollback the inset weighting helper and its
wrapper/call sites, preserving prior knife, split, loop-cut and extrusion
work, then remove this note and the corresponding roadmap entry.
