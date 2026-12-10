# UV directional density: source handoff

The saved UV inspector now retains the compiled source position of each bounded
triangle and offers an opt-in directional-density view. The analysis derives an
orthonormal basis on each source triangle and the singular values of its affine
map to pixel coordinates, using the user-supplied uniform tile width and height.
It reports the minimum and maximum principal density, the largest within-triangle
ratio and its face, and separate degenerate/otherwise unavailable counts. Equal
worst ratios use the lower face ID. Mesh-space units are the default in both
density views.

The report retains each measured face's maximum triangle ratio in stable face-ID
order. The expanded view accepts a finite threshold of at least one and can
select all measured faces at or above it through the existing project-generation,
project-revision, object and mesh-revision checked batch-selection action. A face
matches when any measured triangle reaches the threshold. If any triangles were
skipped, the view warns that the selection can be incomplete; they are never
treated as having a ratio below the threshold. Selection is ephemeral and does
not edit the mesh or project history.

The default read-only diagnostic assumes one resolution for all tiles. Filtering,
texture coverage, face quality, and non-affine interpolation are outside the
measurement. Mirroring alone preserves the directional ratio.
The existing UV-area threshold rejects very small triangles; non-finite and
some numerically unstable inputs are counted as unavailable. Other
ill-conditioned inputs may still produce inaccurate results. The calculation is only
performed while its panel is expanded and is bounded by the existing 65,536
triangle limit. No project, history, or asset state is mutated.

No tests, builds, or native interaction were run. Integration needs independent
reference comparisons for identity, rotations, mirrored UVs, non-square pixel
dimensions, anisotropy and shear; degenerate, ill-conditioned, non-finite and
extreme numeric cases; stale inspection fencing, maximum-size responsiveness,
nonuniform object-scale interpretation, threshold boundaries, multi-triangle
faces, stale selections and atomic batch selection. UV/UDIM authoring remains started.

Rollback: remove the directional report, captured positions and analysis from
`apps/desktop/uv_inspector.hpp`, remove its view in `apps/desktop/main.cpp`, and
revert the associated work-queue and documentation notes. Preserve the correction
that labels area-equivalent density as mesh-space if retaining that existing
analysis. No schema migration or durable data change was made.

## Scene-world measurement

**Measure in scene-world units** applies the selected object's composed scale
from the same saved scene snapshot as the UV report. It scales each edge before
deriving surface area and the orthonormal basis, so nonuniform scale follows
each triangle's orientation. Rigid rotation and translation leave both metrics
invariant. Missing, singular, and non-finite transforms make this mode
unavailable. The selected mode also determines directional threshold matches.

`apps/desktop/main.cpp` owns the snapshot and the measurement control.
`apps/desktop/uv_inspector.hpp` evaluates both metrics. The work queue and UV
series record the status. Both modes preserve the project and mesh revision
checks, selection admission, pixel assumption, and triangle work bound. The
calculation uses the scene's composed TRS and reports scene units. Inferring
texture dimensions or physical units from the object transform was rejected.

Builds, tests, and native interaction are deferred to integration. Acceptance
should compare a known mesh under uniform, reflected, nonuniform, and inherited
scales, confirm off-axis triangles and threshold selection, and exercise
unavailable scale and stale snapshots. Extreme scales can overflow the existing
triangle arithmetic. Roll back the scale capture, density arguments, and
measurement control together. The mesh-space analysis remains usable.

## Assigned base-color source measurement

**Use assigned base-color source dimensions** measures area and direction in
source texels. It resolves the canonical material region and its variant in the
same saved project used for UV inspection. The direct binding must explicitly
target the inspected UV set and resolve to saved source dimensions. The
directional calculation applies `diag(width, height) * rotation * scale` to UV
deltas. Area uses the magnitude of that mapping's determinant. Offset and pivot
cancel in both calculations. Both measurement spaces remain available.

Missing assignments, ambiguous region layers, graph-driven materials, absent or
unmeasured source metadata, and other UV sets contribute unavailable-triangle
counts. No numeric range is displayed for an empty measurement. Directional
selection still requires measured faces and uses the snapshot-bound batch
selection action. The path reads saved dimensions and does not decode source
bytes or evaluate filtering, wrapping, clamping, coverage, or mip selection.

Changed `apps/desktop/{main.cpp,uv_inspector.hpp}`,
`libs/application/{include/carto/application/viewport_appearance.hpp,src/viewport_appearance.cpp}`,
the UV series, work queue, and this handoff. The existing region resolver
exposes its resolved region ID. Capture caches the transform once per region.
Project, mesh, UV and selection checks are preserved, and no durable state is
written. Native responsiveness and extreme matrix precision remain open.

Tests, builds and native interaction were deferred. Integration should exercise
multiple region dimensions, variants that replace or remove a map, reflected
and rotated rectangular sources, graph bindings, ambiguous or missing regions,
unknown dimensions, stale snapshots, and large meshes. Roll back the source
capture, metrics, option and resolver field together. A nominal resolution for
missing assignments and an inferred graph texture were rejected.
