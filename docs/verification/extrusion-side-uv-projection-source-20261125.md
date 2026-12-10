# Extrusion side UV projection — source continuation

Later continuation: the native option now supports an explicit UV density;
the fixed one-unit behavior below remains the version-4 default. See
`extrusion-side-uv-density-source-20261125.md`.

The explicit version-4 `cap_source_sides_project_uv_mark_seams` policy adds a
bounded side UV projection to the existing extrusion cap/side transfer. It
requires at least one existing UV set. For every named UV set, each side face
gets an independent rectangle: U runs from zero to its source edge length, V
runs from zero to the extrusion distance, both at one UV unit per local mesh
unit. The cap retains its source-corner UVs. The policy does not infer material
scale or continuity, pack islands, create UV sets or claim a texture is ready.

Existing UV seam layers mark the original boundary, cap boundary and vertical
edges as seams, including previously unmarked original boundary edges. Missing
seam layers remain absent. Non-UV side corners and ordinary vertical edge
layers receive typed zero/false defaults as in version 3. An incompatible UV
or seam layer, non-finite or degenerate side projection, missing set, stale
reference or incomplete topology correspondence refuses the staged edit.
Native controls identify the scale, side isolation and reset behavior. Preview
shows geometry, not UV coordinates or seam values.

Version-1, version-2 and version-3 extrusion patches retain their previous
serialization and behavior; the new option records version 4. Older readers
cannot read version-4 patches. The same option is carried through preview,
command, project patch and replay; there is no migration. The patch identifies
the policy, while topology receipts do not enumerate changed values on
preserved seam edges. Source changes are in mesh policy/codec, attribute
transfer, preview validation, desktop control, roadmap and this handoff.

No tests or builds were run, per instruction. Integration must check triangles
and polygons, winding, per-face dimensions and orientation, large/tiny geometry,
multiple UV sets and absent sets, mixed cap UVs, non-UV corner preservation and
resets, missing/malformed seam layers, parent object scale, adjacent and batch
edits, late-failure atomicity, preview/commit and undo/redo, replay of versions
1–4, old-reader refusal and native inspection. No RegOS, IDA_Training,
hidden_canopy_bot or Ask_IDA contract changed; no dataset, training, deployment
or promotion claim is made.

Rollback: remove the version-4 choice, projection branch, preview acceptance
and codec together, retaining versions 1–3. First export or convert projects
containing version-4 patches with a compatible reader. Rejected silently
creating UV sets, reinterpreting older patches, copying a collapsed side UV as
an unwrap, and claiming the geometry overlay verifies texture mapping.
