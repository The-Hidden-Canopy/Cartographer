# Explicit extrusion cap/side policy — source continuation

Later continuation: the native option now uses version 3,
`cap_source_sides_default_mark_seams`. In addition to the version-2 behavior
below, it marks the original boundary, cap boundary and vertical edges as
seams in each existing, correctly typed UV seam layer. This deliberately may
change existing boundary seam values; the option warns before execution. It
does not create a missing seam layer or claim that absent seam data is false.
An incompatible existing seam layer refuses the staged operation. Version-2
patches retain their original semantics and bytes. See
`extrusion-uv-seam-policy-source-20261125.md`.

The explicit `cap_source_sides_default` extrusion option admits edge and corner layers. Each cap edge copies the corresponding source boundary edge; each cap corner copies its corresponding source face corner. New vertical edges and all new side-face corners receive the attribute system's typed defaults: zero numeric/vector/color values and IDs, and false booleans. Side UV corners therefore become zero; this is an explicit reset, not an unwrap or inferred source data. Existing elements and the previously supported vertex/face/object transfer retain their existing behavior.

The staged operation checks source and destination topology for 3–64 boundary vertices, one cap, one correctly connected side per boundary edge, one cap edge and vertical edge per boundary element, and complete source-corner lineage. It records exact cap-edge ancestry and both adjacent boundary-edge IDs for each defaulted vertical edge. Side corners retain their source-corner lineage despite their explicitly reset values. Ambiguous or incomplete correspondence and stale copied vertex-ID references refuse before the candidate mesh is published. The version-2 policy records the same checked lineage for geometry-only meshes. Default extrusion still refuses edge/corner layers and retains canonical version-1 patch bytes.

The explicit option uses canonical extrusion patch version 2; older readers cannot open projects containing those patches. It is carried through direct and project commands, patch replay, and preview/commit. The extrusion instrument labels the reset and updates the geometry preview when the policy changes; it does not display transferred attributes. No project migration or live World mutation was performed.

Changed files: geometry mesh policy/codec, mesh attribute transfer, project patch apply/replay, editor commands/tools and preview parameters, application preview/commit, desktop extrusion instrument, roadmap and this handoff. No tests or builds were run, per instruction. Integration must cover all edge/corner types, zeroed UV sides, cap seams and mixed values, vertex-reference refusal, geometry-only and edge-only/corner-only payloads, topology ambiguity, boundaries of 3/64/over-64, adjacent/multi-face rollback, stale revisions, preview/commit parity, policy changes and cancellation, undo/redo and project reopen, version-1 bytes, version-2 replay and old-reader refusal, and native UI acceptance. RegOS, IDA_Training, hidden_canopy_bot and Ask_IDA contracts are unchanged; no dataset, training or promotion claim is made.

Rollback: remove the UI option, preview and command propagation, project replay/apply propagation, transfer policy and version-2 codec together. Export or convert any version-2 extrusion patches with a compatible reader before removing support; older readers cannot read them. Preserve unrelated worktree changes. Rejected silently inventing a side unwrap, selecting an arbitrary adjacent edge value, enabling resets by default, and treating geometry preview as attribute visualization.
