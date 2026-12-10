# UV degenerate-face selection: source handoff

The saved UV inspector retains sorted, unique face IDs for every compiled
triangle classified as degenerate by its existing absolute twice-area threshold
of 1e-12 UV units squared. A face is included if any of its triangles meets
that threshold. The report continues to count triangles separately, so a
multi-triangle face may contribute more than once to the triangle count but
once to the face set. Work and storage are bounded by the existing triangle
inspection limit.

The native UV instrument can select that face set through the existing
project-generation, project-revision, object, and mesh-revision checked batch
selection action. Empty or over-limit sets cannot be submitted. The selection
is ephemeral and does not change project data, journal, or undo history. The
sampled edge preview highlights affected faces yellow, with seam, overlap and
cross-tile colors taking precedence. Because the preview is sampled and degenerate
coordinates may coincide, it does not guarantee that each affected face is
visible. The threshold is an absolute numeric convention, not a scale-aware
quality metric or a repair.

No tests, builds, or native interaction were run. Integration should verify
single- and multi-triangle faces, repeated IDs, exact threshold boundaries,
zero-area and tiny valid UVs, selection limits, stale project and mesh inputs,
the unchanged prior selection after refusal, and native preview/selection.
UV authoring remains started and no acceptance is claimed.

Rollback: remove `degenerate_uv_faces` and its collection from
`apps/desktop/uv_inspector.hpp`, remove its selection, count, color and legend
from `apps/desktop/main.cpp`, and remove this handoff and its queue note. No
serialized data or durable project mutation was introduced. Automatic UV repair
and treating the sampled preview as complete were rejected.
