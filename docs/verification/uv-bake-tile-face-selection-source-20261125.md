# UV bake tile face selection — source continuation

The BakeGraph tile discovery now exposes its existing per-face tile assignment
as sorted face groups. The existing tile-only API delegates to that same
analysis, preserving the scheduler's range, complete-face, tile-count and
failure rules. The saved UV inspector consumes the groups and lets the user
select the faces admitted to one tile through the existing revision- and
object-bound transient selection action. No bake or project mutation is
performed by that selection.

Changed `libs/production/include/carto/production/bake_graph.hpp`,
`libs/production/src/bake_graph.cpp`, `apps/desktop/uv_inspector.hpp` and
`apps/desktop/main.cpp`. No tests, builds or native interactions were run.
Integration should compare the old and new tile-only results and errors,
including boundaries, multi-triangle faces, negative/out-of-range UVs, more
than 100 tiles, degenerate meshes, sorted/deduplicated face groups, and no
partial groups on failure. Verify each UI selection against the saved project,
stale/wrong-object refusal, maximum face count and unchanged history. This
adds temporary face-group storage to tile discovery; its performance is not
measured. A scheduled tile is a preflight result, not evidence of successful
bake, texture coverage, or GPU output. Roll back the shared group analysis and
the inspector/UI consumers together, keeping existing bake artifacts and
projects. Rejected duplicating the scheduler's boundary rules in the UI,
silently assigning crossing faces, and interpreting selected faces as baked.
