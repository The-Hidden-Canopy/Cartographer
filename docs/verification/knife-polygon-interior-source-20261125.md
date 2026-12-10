# Polygon knife interior transfer — source handoff

The human knife tool now offers a separate polygon-piecewise interior policy.
For source faces of 3–64 vertices, continuous vertex and face-local corner
attributes are interpolated from the exact triangles produced by the source
mesh compiler. Each generated interior element must carry the complete
source-face provenance and resolve to a nondegenerate source triangle. A point
covered by two triangles can also use their common edge when the two stable
vertex identities agree and direct edge projection reproduces the stored point
exactly. Its weights are computed from those two source vertices and their
face-local corners. Other overlapping coverage, near-edge ambiguity, absent
lineage, out-of-triangle points, invalid topology and the mesh-size limits
refuse the staged edit. Discrete attributes still require agreement across the
complete source face; corner data remains face-local and no seam is averaged.

The existing preview, command and project patch route carries this policy as
version 3. Version 1 keeps typed defaults and version 2 keeps its triangle-only
barycentric meaning. The geometry-only path applies the same source size and
face bounds but has no attributes to interpolate. This does not claim
normal-vector normalization, semantic interpolation, native input acceptance,
or compatibility with older readers of version-3 patches.

Changed `apps/desktop/main.cpp`, the geometry mesh header and codec,
`libs/editor/src/preview_transaction.cpp`, and the mesh-attribute transfer
header and implementation. Preview and persistence continue through the
existing revision-bound, human-authorized project command; no external
authority, dataset, training or promotion state changes.

No tests, builds, native gestures or replay runs were performed, as requested.
Integration must cover convex and concave polygons, source compiler fan and
ear-clipped cases, exact and near shared diagonals, three-way and overlapping
triangles, UV seams,
mixed numeric and conflicting discrete layers, large or degenerate geometry,
no-partial-mutation refusal, geometry-only meshes, stale revisions, version
1/2/3 canonical bytes, undo/redo and save/reopen. The policy compiles a bounded
source mesh synchronously, so latency and memory require native assessment.

Rollback the polygon policy, version-3 codec, preview and desktop binding,
and transfer implementation together, preserving existing version-1/2 code
and unrelated worktree changes. Version-3 records must be retained until a
rollback target can read them or a reviewed migration exists; never silently
reinterpret them as an older policy.
