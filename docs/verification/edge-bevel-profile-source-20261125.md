# Bevel profile source handoff

The desktop edge-bevel control now accepts a finite profile in `[0, 1]` for
multi-segment edge bevels: zero uses the flat chord, 0.5 retains the existing
circular interpolation, and one produces a fuller curve. A one-segment bevel
has no intermediate profile points. Invalid profile values are rejected by
the geometry and persistent-patch boundaries. Unsupported topology and
attribute conditions continue to use the existing refusal path.

The vertex-bevel control also accepts a profile: zero indents the cap center,
0.5 preserves the existing planar cap, and one raises the center toward the
original vertex. Non-default profiles require multiple segments and a
measurable source height. A convex cap moves its center along the cap normal;
a concave cap uses one faceted center per deterministic cap triangle. The
centers retain their projected positions inside their source boundaries. These
limits are source behavior, not visual acceptance or evidence of global
intersection-free geometry.

The human tool action passes the value through the existing project command,
revision-bound mesh patch, topology receipt, and project replay. The dispatch
receipt includes the profile. Non-default profiles require a human source;
this does not add an AI mutation path. A default profile serializes to the
existing version-1 patch bytes and follows the existing point calculation.
Non-default profiles use a canonical version-2 patch containing `PROFILE`.

Changed source: `apps/desktop/main.cpp`, `libs/application/include/carto/application/application.hpp`,
`libs/application/src/application.cpp`, `libs/editor/include/carto/editor/command_bus.hpp`,
`libs/editor/include/carto/editor/tools.hpp`, `libs/editor/src/command_bus.cpp`,
`libs/editor/src/tools.cpp`, `libs/geometry/mesh/include/carto/geometry/mesh.hpp`,
`libs/geometry/mesh/src/mesh.cpp`, and `libs/project/src/project.cpp`. The
roadmap and this handoff describe the bounded continuation.

No tests or builds were run, per the task instruction. Source review does not
establish compilation, geometric quality, native UI behavior, patch replay, or
compatibility. Integration should cover profile endpoints and midpoint across
segment counts and supported geometries; convex and concave raised/indented cap
normals, single-segment and near-coplanar refusals; invalid/non-finite values; atomic rejection
and retained receipts; undo/redo; version-1 byte and mesh identity;
version-2 save/reopen and replay; and refusal of non-human non-default actions.
Visual acceptance and smoother non-convex vertex-bevel profiles remain open.

Vertex patches use the same default-version-1/non-default-version-2 approach.
Older Cartographer versions do not understand version-2 patch records, so a
project saved with a non-default profile may not open or replay there. The
feature changes the local project patch schema and dispatch receipt, not the
Vanta, RegOS, IDA_Training, hidden_canopy_bot, or Ask_IDA APIs. No dataset,
training, or promotion evidence is produced. Rollback is to revert this
continuation and restore a pre-version-2 project snapshot; retaining a project
containing version-2 patches while reverting the reader is not a safe rollback.
No migration, dependency installation, or deployment was performed. Broader
topology, smooth non-convex vertex profiles, automatic profile selection, and
unreviewed AI control were intentionally not added.
