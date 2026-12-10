# Mesh cleanup corner diagnostics — source continuation

The read-only cleanup scan now records face corners whose adjacent edge
directions cannot be classified for collinearity. It distinguishes coincident
consecutive positions from non-finite coordinate differences, separately for
the incoming and outgoing edge. Both conditions can be recorded on one corner.
Previously those cases were silently omitted from the collinear-corner list.

The Modify panel shows the source face and vertex IDs and uses the existing
revision-bound face-selection action. The inspection still validates the source
mesh first, so inputs rejected by mesh validation do not yield this report.
The finding is evidence of an unclassified corner, not authorization to merge,
delete, or repair topology. Source mesh budgets and the human review, command,
journal and undo paths are unchanged.

No tests, builds or native interaction were run, as requested. Integration must
check coincident incoming and outgoing edges, both conditions together, finite
extreme coordinates whose subtraction overflows, normal collinear and bent
corners, report determinism and limits, stale selection, and unchanged project
and journal bytes. Arithmetic classifications remain limited by floating-point
precision. Roll back the report type and field, scan branch, panel display and
this note together; the earlier scan will again omit these corners. Silently
calling them non-collinear or automatically changing the mesh was rejected.
