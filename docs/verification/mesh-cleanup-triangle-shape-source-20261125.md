# Mesh cleanup triangle-shape measurement — source handoff

The existing cleanup inspection now measures authored triangle faces using
`2 * sqrt(3) * |(b-a) cross (c-a)| / (|b-a|² + |c-a|² + |c-b|²)`.
The dimensionless score is one for an equilateral triangle and approaches
zero for a thin triangle. All edge vectors are divided by their common maximum
absolute component before evaluating the ratio. Unrepresentable differences,
zero or unrepresentable scaled areas, and non-finite results are reported as
unmeasurable instead of being assigned a numeric score. Measurements are
ordered by score and stable face ID; unmeasurable faces retain source order.

The Modify panel provides a user-adjustable score cutoff and clipped lists of
matching and unmeasurable faces. Selection uses the existing project and mesh
revision-bound face-selection action. The score is a measurement, not proof
of an error: intentional thin faces, differing units or visual requirements
are not automatically repaired. The report covers triangle faces only, not
triangulations of polygons. Mesh admission and its existing validation limits
still apply before the scan.

## Change ledger

- **Files:** `libs/application/include/carto/application/application.hpp`,
  `libs/application/src/application.cpp`, `apps/desktop/main.cpp`,
  `docs/roadmap.md`, the local work queue, and this handoff.
- **Capability gained:** a human can identify and select measured thin
  triangles within the existing bounded, source-bound cleanup report.
- **Boundary improved:** numeric failure is retained separately from a
  measured low score; sorting and filtering do not hide it as a good shape.
- **Governance preserved:** inspection remains read-only; selection is
  transient and revision-fenced. No topology, history, authorization, schema,
  audit, or human-approval path changes.
- **Tests added, updated, or run:** none; the user requested code only.
  **Not run:** builds, numerical and stale-snapshot tests, native interaction,
  and performance measurements. Integration owns these gates.
- **Risks:** source is uncompiled and unverified. Extending the public C++
  report changes its in-memory layout; consumers must rebuild together.
  Floating-point cancellation
  and underflow can make extreme geometries unmeasurable or affect scores;
  sorting up to the existing 100,000-element inspection bound adds time and
  memory. A report is a snapshot and cannot prove project state after changes.
- **Rollback:** remove the two report fields and shape type, measurement and
  sorting, panel controls, and these documentation notes together. Preserve
  unrelated worktree changes; no saved-project migration is involved.
- **Rejected:** automatically deleting or changing thin triangles, assigning
  unmeasurable cases a score, using a fixed threshold as a quality verdict,
  and pretending polygon fan triangles are authored triangle faces.
- **Cross-product impact:** the Cartographer application report and desktop
  consumer change together; other C++ consumers need a compatible rebuild.
  RegOS, IDA_Training, hidden_canopy_bot and Ask_IDA contracts are unchanged;
  no saved schema, dataset, training, deployment or promotion status is advanced.
- **Integration follow-up:** check known equilateral and thin triangles,
  translations and uniform scales, near-degenerate and extreme finite values,
  unmeasurable cases, score ordering and cutoff edges, polygons, large meshes,
  stale report selection, read-only history, and native panel interaction.
