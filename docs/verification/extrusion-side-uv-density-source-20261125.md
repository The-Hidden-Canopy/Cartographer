# Extrusion side UV density — source continuation

The explicit side-UV projection now accepts a user-authored positive density
in UV units per local mesh unit. Each independent side rectangle's width is
its source-edge length times that density and its height is extrusion distance
times density. Cap UVs stay copied, other side attributes use the previously
disclosed resets, and existing seam layers mark side boundaries. The input is
bounded to 1e-9 through 1e9; non-finite, non-positive, over-bound, overflowed
or underflowed projections refuse before publishing. A non-default density is
not accepted with a non-projection policy.

One UV unit per local mesh unit continues to produce canonical version-4
patches with the previous behavior and bytes. Other densities produce
version-5 patches carrying the exact scale. Versions 1–4 retain their existing
semantics and legacy locale behavior; version 5 uses the classic locale for
numeric encoding. Older readers cannot read version 5. The scale travels through the
native control, preview, direct and project commands, patch replay and
undo/redo. Preview displays geometry rather than UV values. Local mesh units
do not include object/world scale, and the tool does not infer material texel
density or pack UV islands.

Changed files: geometry mesh policy/codec, mesh attribute transfer, editor
commands/tools/preview, application preview/commit, project replay/apply,
desktop extrusion control, roadmap and this handoff. No tests or builds were
run, per instruction. Integration must cover values at and outside both
bounds, zero/negative/non-finite and numeric overflow/underflow, canonical
version-4 versus version-5 bytes and old-reader refusal, UV dimensions and
winding, every UV set and missing sets, seams, preview/commit parity, policy
switching, multi-face atomicity, save/reopen, undo/redo and native UI. No
RegOS, IDA_Training, hidden_canopy_bot or Ask_IDA contract changed; no dataset,
training, deployment or promotion claim is made.

Rollback: remove the density control and propagation and the version-5 codec,
keeping fixed-density version-4 behavior. Export or convert version-5 patches
with a compatible reader first. Rejected silently changing old patch behavior,
guessing density from material data, and claiming the geometry overlay verifies
the projected UV layout.
