# Inverse skin method expansion: source handoff

INV-003/004 can now expand explicitly supplied, source-bound skin binding and
pose seeds into the requested linear-blend and/or dual-quaternion method
variants, then pass them directly to the existing hypothesis search. The
combined result retains the exact candidates for human review and a later
source-bound lock/rerun. Identities and ordering are deterministic; duplicate
methods or identities, mismatched source bindings, malformed candidates and
candidate, vertex, influence or transform budget overflow fail without a
partial set. Candidate evaluation failures and the Pareto alternatives remain
in the existing search result. Search-record validation also refuses a rejected
candidate in the reported Pareto frontier.

This does not infer a skeleton, pose, weights, anatomy, or a winning method;
the caller must supply all seed data and select any accepted candidate. It does
not change a project or establish a rig, real-world deformation, runtime
behavior, or unseen-creature recovery. The bounded candidate list copies its
inputs, so it still has nontrivial memory cost within the documented limits.

No tests or builds were run. Integration should cover method-order independence,
empty/duplicate/over-budget inputs, cross-source seeds, invalid or non-rigid
poses, retained failed evaluations, Pareto ambiguity, malformed frontier
records, source changes, human locking and rerun, and memory pressure. Rollback
removes the expansion/search wrapper and its limits, plus the frontier validation
change if needed; preserve the prior explicit search and unrelated worktree
changes. Native review and unknown-rig generation remain open.

## Explicit joint-translation alternatives

A further source-only helper expands caller-specified finite, distinct offsets
for one supplied joint in the `JointPoseSet` world-pose frame and combines them
with the requested skinning methods. The search wrapper retains every exact
candidate, comparison and failed evaluation for review and rerun. Duplicate
resulting translations, absent joints and candidate/influence/pose budgets
refuse the whole proposal. Offset order is caller supplied and forms part of
the generated candidate identity; it is not a ranking or inference. The
helper copies bounded intermediate seeds and candidates, so peak memory is
larger than the final candidate list alone.

No project/native caller or authoritative mapping between observed mesh
vertices and skin-binding indices has been established. The caller supplies
and attests the positions, frame, offsets, rig, binding and observed
correspondence; a low error does not establish a correct or unique rig. No
tests or builds were run. Integration must also cover missing joints, distinct
offsets that round to the same translation, nonfinite/overflowing coordinates,
budget exhaustion, stale observations, failure retention and candidate
lock/rerun. Rollback removes the translation expansion and search wrapper
without changing the pre-existing explicit search or user data.
