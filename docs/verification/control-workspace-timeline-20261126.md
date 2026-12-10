# Control workspace timeline

The native **Timeline** bottom panel opens an adopted control workspace
from the saved project. It shows the seven target, pole and mode tracks
supported by the current FK/IK evaluator. Enter an exact tick, scrub the
authored range, or select a key in the dope sheet. The selected track's
graph shows discrete holds. The pose diagram uses the evaluated joint
transforms and offers front and side views.

A detached workspace can be picked from disk, checked for canonical bytes
and reviewed against the named accepted rig. **Adopt reviewed workspace**
requires justification and uses the existing project history command.
An adopted workspace stays bound to its exact project and accepted rig.
At a positive tick, **Review FK to IK keys** runs the existing same-session
replay and exposes the match error. Acceptance requires separate human
input and a justification. Project revision changes clear pending reviews.
Undo and save use the current project command and journal.

## Move or remove the final matched key group

At the exact tick of the final matched FK-to-IK group, the Timeline offers
**Review move** and **Review removal**. Both review all seven keys together.
The application erases the group on a working copy, recreates the original
match, and checks every original curve digest. A move must stay after the
preceding keys, then re-evaluate the match at the destination. Removal
must restore the preceding FK pose. Commit replays the reviewed operation
and updates the workspace in one undoable human command with justification.

Changed `libs/application`'s review API and key admission, `libs/ui`'s
controller, and the desktop timeline. Arbitrary raw track edits and moves
across adjoining keys were rejected. The grouped edit deliberately supports
the terminal reproducible switch. Integration still needs native move and
erase, rejected partial and tampered groups, stale-workspace refusal, the
destination continuity check, and undo/redo plus save/reopen. Rollback can
remove the move and remove review paths while retaining inserted or edited
keys in the existing workspace format. No tests, builds or native sessions ran.

Changed `apps/desktop/studio_control_timeline.hpp`, `apps/desktop/main.cpp`,
`apps/desktop/CMakeLists.txt` and the local work queue. The UI can evaluate
one supported three-joint control chain. General curve edits and other rigs
still need source work. Very dense key markers can share a
pixel. Use the tick field to target an exact key. Scrubbing calls the
authoritative current-source evaluator and its native performance is
unverified. Direct project writes and evaluation against a detached draft
were rejected. Roll back the panel wiring and keep existing project and
journal records. No builds, tests or desktop interactions ran.

Integration checks should cover unchanged and stale adoption, wrong rigs,
invalid files, ticks before the first key, exact step boundaries, refusal
at occupied ticks, session or project replacement during review, and
accepted key undo/redo plus save/reopen.
