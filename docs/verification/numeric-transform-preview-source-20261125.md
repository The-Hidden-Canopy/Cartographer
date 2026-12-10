# Numeric transform viewport continuation — 2026-11-25

The bounded numeric expression parser now uses locale-independent decimal
conversion. A dot remains the decimal separator regardless of process locale;
unsupported numeric spellings and out-of-range conversions refuse rather than
depending on C library locale or silently underflowing. The command and preview
paths continue to share the parser. This is source-only and has not been built
or tested. Integration should cover decimal-dot and comma locales, signed and
exponent expressions, supported suffixes, overflow/underflow, and undo; the
change can be rolled back by restoring the conversion in `numeric_entry.cpp`
and its corresponding interface comment.

The current source also supports world/local axis rotation deltas and local-axis
or uniform scale factors in the same revision-bound modal. The viewport ghost
composes the candidate hierarchy using the captured local transforms. The modal
shows the original and candidate local quaternion or scale, and a scale scalar
may use `%` (for example, `50%` is a 0.5 factor and `+=10%` is 1.1). Percent
suffixes apply to scalar tokens, not parenthesized expressions; length, angle,
and generic unitless parsing do not accept them. A nonpositive or degenerate
scale still refuses. These source changes do not establish native interaction,
visual, undo or parent-transform acceptance. No tests or builds were run.
Rollback the `scale_factor` unit, parser suffix, scale resolver and modal
feedback together; existing plain factors remain supported. Changes touch
`libs/editor/include/carto/editor/numeric_entry.hpp`,
`libs/editor/src/numeric_entry.cpp`, `libs/editor/src/viewport_interaction.cpp`,
`apps/desktop/main.cpp`, the capability matrix and roadmap. The existing
generation/revision/selection/lock checks and inspector command remain the
mutation boundary; the numeric preview does not mutate the document.

The existing numeric world-axis move modal shows a labeled, read-only candidate origin marker and a line from the original origin in the CPU viewport. It also draws an uncommitted wireframe of visible mesh instances in the selected object's hierarchy, translating each by the same world-space delta. The source snapshot and every rendered instance must agree on identity, mesh revision and world transform. The preview is bounded to 10,000 scene objects, 512 hierarchy objects and 2,048 triangles in total. A missing, invalid, changed or over-budget source leaves the origin-only preview rather than showing a partial hierarchy. Hidden or non-mesh objects are not drawn, but their descendants remain eligible. The overlay is suppressed for a stale project generation or revision, changed selection, locked or missing target, invalid expression, agent/material/kinematic preview, or conflicting native edit. Existing plan and editor-camera projection paths supply positions; the origin marker requires a point in front of the editor camera.

The capture records project generation as well as revision. Confirmation checks the current single-object selection, generation, revision, workspace, and lock state, then uses the existing generation-fenced inspector command path. The normal command remains the sole authoring mutation and undo path. This prevents a numeric modal retained across a project replacement from acting on a coincidentally matching object ID and revision. Cancellation and invalid input do not submit a command.

The modal can now change its world-axis lock without discarding its expression or replacing its pinned source transform. The editor session refuses an axis change for an inactive or stale source and rejects invalid axes; the native UI also checks scene generation, selection, workspace and lock state before allowing the change. The expression is evaluated against the newly selected axis, so an absolute expression uses that axis's original world coordinate. Enter from the expression field requests the same guarded command as the button; Escape in the focused modal cancels, and the numeric modal suppresses the global shortcut router while open. The focus guard is intended to let a child popup dismiss independently, pending native acceptance. Keyboard confirmation uses the existing command path rather than directly writing project state.

Changed files: `apps/desktop/main.cpp`, `libs/editor/include/carto/editor/viewport_interaction.hpp`, `libs/editor/src/viewport_interaction.cpp`, `docs/roadmap.md`, and this handoff. The editor C++ interface gains a modal axis setter; no project schema or cross-product contract changed. Dataset, training, and promotion status are unchanged. This is source work only: no tests or builds were run, as instructed.

The numeric wireframe now clips edges to the view and checks three depth
samples per edge against the indexed authored scene. It excludes the moving
hierarchy at its original pose and keeps the origin marker if the scene depth
capture or candidate-check budget is insufficient. The wireframe uses one
million candidate checks and the existing geometry bounds. The sampled depth
check remains approximate and currently covers authored mesh occluders.

Integration needs native visual and input acceptance for Plan and editor-camera
projections, mixed front and hidden wire edges, near-plane and viewport clipping,
hierarchy exclusion, capture cutoff, axis switching, confirmation, and undo.
The overlay remains read-only and separate from picking. The depth continuation
changes `apps/desktop/main.cpp`, `libs/ui/include/carto/ui/ui.hpp`, and
`libs/ui/src/ui.cpp`. Revert those depth-query and overlay hunks to roll it
back while retaining the modal and existing confirmation. Builds and tests
remain pending integration.
