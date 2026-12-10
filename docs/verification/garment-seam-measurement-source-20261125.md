# Garment seam measurement — source continuation

The Sculpt garment review can measure both saved chains of a named seam and
report their mesh-local lengths and the maximum distance between corresponding
vertices. The calculation reads the saved source on request, validates the
project revision, object/mesh binding, garment digest and source mesh digest,
and rechecks the current selection before showing a result. Changing the
selected seam or refreshing the review clears the measurement. Missing,
non-finite, over-budget or numerically unrepresentable input refuses.

This is a read-only authored-source diagnostic. It uses saved mesh positions
and does not apply scene transforms, infer material units, solve cloth, or
claim a fit. It does not alter the garment, project, selection, or history.
The result is limited to the existing maximum chain size. `apps/desktop/main.cpp`
contains the source changes. No tests, builds, native interactions or
simulations were run.

Integration should check matching and different-length chains, reversed
pairing, coincident vertices, large finite and overflow cases, missing/stale
source or selection, same-revision content drift, changed seam selection and
unchanged project/history. Native responsiveness with maximum chains is
unmeasured. Roll back the measurement helper, saved-source loader and review
controls together. Rejected deriving physical fit, guessing units or changing
authored seams from a measurement.
