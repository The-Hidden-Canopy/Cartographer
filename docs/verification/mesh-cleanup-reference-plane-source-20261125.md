# Mesh cleanup reference-plane continuation — 2026-11-25

The read-only mesh-cleanup report previously marked an n-gon unmeasurable whenever its first three vertices were collinear, even when later vertices supplied a plane. The report now pairs the first nonzero edge from the first vertex with the later individually scaled edge producing the strongest finite cross product. It evaluates every remaining vertex against that deterministic plane, including vertices skipped while selecting it. Non-finite differences and faces without a measurable plane remain explicitly unmeasurable.

The scan stays linear in face corners and uses the existing bounded mesh inspection and revision/digest-bound report. It adds no topology mutation, repair approval, history, persistence or schema authority. The existing Modify panel displays the resulting report and its revision-fenced face selection.

## Integration and limits

Source only; no tests, builds or native interaction were run. Integration should check collinear leading corners followed by planar and nonplanar vertices, wholly collinear faces, coincident positions, extreme finite coordinates, non-finite subtraction, determinism under repeated inspection, source revision drift, panel selection and unchanged project/history bytes. The reference plane is deterministic and conditioned relative to the first nonzero edge, not a best-fit plane; ill-conditioned floating-point geometry can still be unmeasurable or sensitive near the arithmetic threshold. The residual is angular relative to the first vertex, not a metric distance or a repair tolerance.

## Change ledger

- Files: `libs/application/src/application.cpp`, `libs/application/include/carto/application/application.hpp`, this handoff, `docs/roadmap.md` and the local work queue note.
- Capability gained: leading collinear corners no longer by themselves hide a measurable nonplanar or planar n-gon from the existing inspection report.
- Invariants: findings remain bound to the existing project/mesh identity and digest; no repair, state transition, permission or human-approval boundary is changed.
- Tests/builds: none run or added, per request. Native and integration acceptance remain open.
- Risk: changing the chosen reference plane can change residuals and classifications near the threshold; the report remains a diagnostic, not proof of intended topology.
- Rollback: revert the reference-plane selection and comment, then remove this handoff and its roadmap/work-queue notes. That restores the prior first-three-corner limitation.
- Rejected: assuming a collinear first triple describes the entire polygon, silently classifying overflow as planar, and automatically triangulating or altering authored corners.
