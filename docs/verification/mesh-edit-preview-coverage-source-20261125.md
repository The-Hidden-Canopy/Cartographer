# Mesh-edit preview coverage — source handoff

The modeling viewport previously enabled confirmation after drawing any one
candidate segment. A larger loop cut, knife cut, bevel, inset, extrusion, or
slide could therefore be applied while other candidate segments had never
appeared in the viewport. The current source tracks each candidate segment
shown across views of the same generation-, revision-, selection-, and
parameter-bound preview. Apply and Ctrl+Enter retain the existing requirement
for an overlay in the current or immediately preceding frame. The UI reports
how many segments have been shown and how many are currently visible.
Parameter updates clear accumulated coverage. Complete coverage is not a
mandatory gate: solid or enclosed geometry may never expose every segment.

Each segment must have both projected endpoints inside the viewport and pass
three bounded visibility samples before it is drawn and counted. The existing
depth-work budget includes all three samples. The samples reduce obvious
partial-occlusion mistakes but do not establish pixel-accurate visibility or
prove that a person inspected the segment. Plan view retains its existing
non-depth-tested behavior. A near-plane crossing, occlusion, incomplete hit
data, offscreen segment, or exhausted depth budget may require a different
view or prevent an overlay from appearing. The candidate remains uncommitted; existing
human command, undo, revision, and project-generation boundaries are unchanged.

No tests, builds, or native interaction were run. Integration should check
multi-view coverage, occluded and offscreen segments, camera movement, plan
and perspective modes, scene replacement, parameter and selection changes,
depth-budget limits, near-plane crossings, shortcut confirmation, cancel,
and undo. Rollback the mesh-preview coverage and sampling changes in
`apps/desktop/main.cpp` and the corresponding roadmap entry, preserving other
worktree changes.
