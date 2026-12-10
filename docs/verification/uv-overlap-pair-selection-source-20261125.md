# UV overlap pair selection — source continuation

The bounded UV inspector now retains its unique, sorted observed inter-face
overlap pairs in addition to the existing face set and pair count. The native
instrument presents a clipped list of those pairs; choosing one selects its two
faces through the existing project-generation, project-revision, mesh-revision
and object-bound selection action. Selection remains transient and does not
edit the mesh or write project history. This also permits selecting one pair
when the full overlap face set exceeds the selection limit.

The pair list is limited by the existing one-million-check scan budget. If the
scan is capped, the UI explicitly labels every listed pair as an observed
result and the list as incomplete; it does not imply that absent pairs are
clear. Pair overlap remains the inspector's existing positive-area triangle
criterion and tolerance, not a new packing or bake acceptance claim.

Changed `apps/desktop/uv_inspector.hpp` and `apps/desktop/main.cpp`. No tests,
builds or native interactions were run. Integration should verify pair
deduplication across multiple triangles, deterministic order, capped scan
labeling, empty and maximum lists, picking each face pair, stale project/mesh
and wrong-object refusal, and unchanged document and undo history. Retaining
the pairs increases peak memory by up to the existing bounded scan result size;
responsiveness and allocation behavior remain unmeasured. Roll back the added
report member, assignment and pair-selection UI together. Rejected treating a
partial scan as complete, altering UV coordinates, and batching every face to
work around the selection limit.

## Select connected groups of overlapping islands

The report now distinguishes observed overlap pairs within an island from
pairs connecting different islands. It groups the latter transitively.
When island A overlaps B and B overlaps C, their group includes all three.
The desktop lists each group's participating island count, full face
count and distinct observed cross-island face-pair count. Selecting a
group includes complete islands and uses the same revision-bound transient
face selection. A group over the limit refuses as a whole. Individual
pair selection stays available.

Grouping uses only the existing bounded overlap scan. Capped reports can
omit island links or split a connected conflict across several displayed
groups. The report preserves that qualification. Grouping adds
per-island storage and a pass over the observed face pairs.

Changed files are `apps/desktop/uv_inspector.hpp`,
`apps/desktop/main.cpp`, this handoff and the local work queue. The scan
tolerance, project format, UV values and history retain their existing
paths. No tests or builds ran. Integration should cover transitive
overlaps, repeated triangles from one face pair, an island overlapping
itself, a capped scan, a group above the selection limit, and stale or
wrong-object selection refusal. Roll back the report members, grouping
and selection controls together. Rejected automatic UV repacking and
partial selection of an oversized chart group.
