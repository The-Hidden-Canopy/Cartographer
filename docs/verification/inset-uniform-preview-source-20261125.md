# Uniform-edge inset preview — source continuation

The native single-face inset preview now carries the selected edge-transfer
policy in its revision-bound `PreviewParameters`. The temporary mesh overlay
uses the same attribute-transfer function and policy as the eventual tool
command. A conflicting boundary or other transfer refusal leaves no current
overlay to confirm. Changing the policy or distance while the preview is open
rebuilds the candidate; the existing selection, project generation, revision,
lock and fresh-overlay checks remain on confirmation. Multi-face operations
continue through the existing direct, staged command path.

The overlay represents generated geometry only. It does not display the
transferred attribute values, prove native rendering fidelity, or replace the
persisted receipt. The policy is visible in the inspector and copied into the
project command and versioned patch. A missing policy in older preview callers
means the historical `refuse` default; an invalid policy or one attached to a
different preview kind is rejected. The compact controls cannot change the
policy while an inset preview is active, preventing them from changing its
meaning behind the preview surface.

Changed files: `libs/editor/include/carto/editor/preview_transaction.hpp`,
`libs/editor/src/preview_transaction.cpp`, `libs/application/src/application.cpp`,
`apps/desktop/main.cpp`, `docs/roadmap.md`, the inset-policy handoff, and this
document. Roll back these preview propagation and UI hunks together while
preserving the underlying versioned inset policy and other worktree changes.
The C++ preview parameter shape changes and needs a coordinated rebuild; no
persisted schema, external API, RegOS transition/audit/permission boundary,
IDA_Training data, hidden_canopy_bot or Ask_IDA contract changes here. Dataset,
training, and promotion evidence remain unchanged.

No tests or builds were run, per instruction. Integration needs to check
default and explicit policy preview/commit parity, conflicts and missing
lineage, policy changes while previewing, failed overlay regeneration,
Ctrl+Enter and fresh-marker gating, compact controls, selection/lock/project
replacement, revision staleness, multi-face direct mode, version-1/version-2
patch replay, undo/redo, and native visual behavior. These source changes are
unverified until integration.
