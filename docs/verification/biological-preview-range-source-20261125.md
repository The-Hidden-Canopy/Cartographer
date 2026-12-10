# Biological field preview range correction: source handoff

`FieldRecord` permits any ordered, finite double bounds. Subtracting a large
negative minimum from a large positive maximum can therefore overflow even
though both bounds and the decoded float sample are finite. The previous
normalization could produce a misleading grayscale value, or a non-finite
intermediate before conversion to an integer.

The scalar preview now uses the existing expression when the range is finite,
and halves the endpoints and sample before subtracting when the range
overflows. Non-finite normalized results fail closed. Equal endpoints retain
their existing midpoint convention. The input digest, source, bounds, pixel
budget, and non-spatial preview label remain in force; no authored document or
publication is changed. A corrected extreme-range preview can have a different
derived digest from a previously generated one.

No tests or builds were run. The earlier preview tests predate this change.
Integration should independently cover large asymmetric and symmetric finite
bounds, equal and narrow ranges, endpoints and midpoint, out-of-range and
non-finite samples, exact digest binding, and deterministic output. This change
does not establish biological accuracy or close the family authoring gate.

Rollback: restore the previous normalization expression in
`libs/biological/src/field_visualization.cpp` and remove this note and its queue
entry. Doing so restores the extreme-range overflow risk. Rejected silently
clamping invalid normalization and presenting the indexed strip as spatial data.
