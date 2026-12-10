# Explicit inset edge policy — source continuation

Historical note: the single-face policy now has a source-level geometry
preview; see [the preview continuation](inset-uniform-preview-source-20261125.md).

Face inset now has an explicit `uniform_boundary` edge-transfer option. It is
off by default. When selected, every edge attribute layer must have the same
value on all 3–64 boundary edges of the source face. Those unanimous values are
copied to newly created inset edges; conflicting values, incomplete boundary
lineage and stale vertex-ID references reject the staged operation. Existing
edges retain their own values. The generated-edge receipt records the complete
set of source boundary edge IDs instead of the geometry kernel's arbitrary
single-edge heuristic. This is an explicit authoring policy, not a claim that
the generated edge was independently authored with that value.

The native inset controls expose the opt-in and explain that it applies without
a visual preview. The selected-face command, bounded batch and project patch
path carry the policy; project replay reads the recorded policy. Default
`refuse` patches retain canonical version-1 bytes. The opt-in writes a version-2
patch, and the current parser accepts both canonical forms. Older binaries do
not understand version 2, so projects containing those patches require a
coordinated upgrade. No existing patch is rewritten or migrated by this code.
Undo/redo and project publication remain under their existing owner, revision,
receipt and digest boundaries. Scene or World state is not mutated directly.

Changed files: `libs/geometry/mesh/include/carto/geometry/mesh.hpp`,
`libs/geometry/mesh/src/mesh.cpp`,
`libs/mesh_attributes/include/carto/mesh_attributes/provenance.hpp`,
`libs/mesh_attributes/src/provenance.cpp`, `libs/project/src/project.cpp`,
`libs/editor/include/carto/editor/command_bus.hpp`,
`libs/editor/src/command_bus.cpp`, `libs/editor/include/carto/editor/tools.hpp`,
`libs/editor/src/tools.cpp`, `apps/desktop/main.cpp`, the roadmap and this
handoff. Roll back the native option, command argument, project replay/apply
propagation, transfer policy and version-2 codec together; preserve other
worktree changes. A project that already contains a version-2 patch must first
be handled by a compatible reader; reverting the code alone would make that
patch unreadable. RegOS, IDA_Training, hidden_canopy_bot and Ask_IDA contracts,
dataset/training progress, and promotion evidence are unchanged.

No tests or builds were run, per instruction. Integration must check canonical
v1/v2 parsing and rejection of noncanonical/unknown versions, older-reader
failure, all attribute types, equal and conflicting boundaries, seams, empty
and malformed provenance, 3/64/65-edge limits, vertex references, explicit
versus default policy, multi-face atomicity, live selection and lock checks,
receipt size and lineage, patch replay/digest, undo/redo, preview/direct mode
and native click-through. This source does not establish runtime acceptance.
