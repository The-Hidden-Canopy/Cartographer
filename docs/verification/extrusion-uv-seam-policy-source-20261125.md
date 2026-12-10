# Extrusion side UV seam policy — source continuation

Later continuation: a separate version-4 option projects side UV rectangles
instead of resetting UV corners. Version 3 below remains available with its
original zero-side-UV semantics. See
`extrusion-side-uv-projection-source-20261125.md`.

The native extrusion option now chooses the explicit version-3
`cap_source_sides_default_mark_seams` policy. It retains the version-2 cap
copy and side reset, and marks the original boundary, cap boundary and vertical
edges as seams in each existing UV set's seam layer. Marking can change an
existing boundary edge's authored seam flag; this is part of the labeled
option. Other edge layers retain the version-2 behavior. No missing seam layer
is invented, and a conflicting non-boolean/non-edge seam layer refuses the
candidate. Side UVs are still zero and require an intentional unwrap; seam
marks do not prove a useful unwrap.

The new policy has its own canonical version-3 patch so already-authored
version-2 patches preserve their earlier behavior. Version 1 remains the
default refusal; version 2 still resets sides without changing seam flags.
Older readers cannot read version 3. Project apply/replay, the editor command,
and geometry preview carry the same policy. The patch records the policy;
topology receipts do not enumerate changed values on preserved edges.

Changed files: mesh policy/codec, attribute transfer and public comment,
preview validation, desktop extrusion control, roadmap and this handoff.
No tests or builds were run, per instruction. Integration must exercise absent,
valid and malformed seam layers; multiple UV sets; boundary/cap/vertical
identity; changed existing flags and unrelated edge preservation; zero side
UVs; late failure atomicity; preview/commit and undo/redo; version-1 and
version-2 replay stability; version-3 round trips and old-reader refusal; and
native UI. Dataset, training, promotion and other products are unchanged.

Rollback: remove the native selection, version-3 codec and seam-marking branch
together; retain version-1/version-2 behavior. First convert any version-3
patches with a compatible reader. Rejected inventing missing seam layers,
silently changing version-2 replay semantics, and describing zero UVs as an
unwrap.
