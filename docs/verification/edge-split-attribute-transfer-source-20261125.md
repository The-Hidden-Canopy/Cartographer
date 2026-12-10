# Edge split attribute transfer — source continuation, 2026-11-25

Historical note: the blanket discrete-layer refusal below has been narrowed by
the later [discrete transfer continuation](discrete-topology-transfer-source-20261125.md).

The project and direct editor edge-split paths now use the existing
receipt-based attribute-transfer machinery. For an attributed mesh, the
operation stages a copy, splits its geometry, derives source identities and
position weights from the topology receipt, transfers attributes, and only
then replaces the candidate mesh. New vertex and face-local corner values are
interpolated with geometric weights; split edge attributes are duplicated
from their source. Existing face/object values and UV set bindings use the
same transfer policy already used by the knife-cut path. Corner interpolation
uses the two corners belonging to each incident face, preserving independent
UV seam values rather than averaging across the seam.

Unsupported discrete vertex/corner layers, incompatible domains, invalid
lineage, degenerate geometry, revision exhaustion or failed attribute
validation reject the candidate without publishing a partial edit. Direct
and project-bound multi-edge commands retain their existing staging, owner
checks and batch limits. Persistent edge-split patch replay uses the same
transfer routine as initial publication, so the recorded result digest binds
the attributed result. Unattributed meshes continue through the same geometry
operation. Knife cuts share the extracted implementation; their policy is
unchanged.

No tests, builds, native interaction, or data jobs were run, as requested.
The change is source-only and remains open for integration. Required evidence
includes non-midpoint interpolation, seams with distinct incident-corner UVs,
boundary and interior edges, invalid/discrete layers, repeated and adjacent
splits, atomic failure, topology receipt revisions, project serialization and
replay, undo/redo, mesh ownership and native interaction. Other topology edits
still have their own attribute-transfer restrictions; this change does not
claim general transfer support or automatic inference for discrete data.

Rollback the edge-split call-site changes in `project.cpp` and `command_bus.cpp`,
then remove the split wrapper and restore the knife-only helper in
`mesh_attributes`. Restore the related roadmap text. Preserve unrelated
worktree changes and existing patch/receipt history; no schema migration was
introduced.
