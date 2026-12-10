# Agent Workbench optical material review continuation

Material catalog variants include transmission, volume, and anisotropy fields,
but Workbench's override comparison and count only covered earlier fields.
Consequently a detailed variant review could omit the changed fields even
though the catalog digest changed. Its affected-asset receipt also checked
only the five original base-material texture slots and did not include changes
to assigned variants, samplers, graph bindings, or graph source identities.

The structured diff now compares and counts all current optical variant
overrides, including explicit texture unbindings. The UI's material and
variant review text includes before/after values for optical textures and
variant factors. Affected-asset receipts use both before and after catalogs;
they include optical base/variant bindings, assigned changed variants,
samplers, graph bindings, and graph identities. Texture source changes also
inspect assigned graph texture-sample nodes. If an assignment or graph cannot
be resolved while attribution is being checked, its mesh is conservatively
included rather than asserted unrelated.

This only changes review and receipt attribution. It does not authorize or
execute an agent mutation, change the project command path, or substitute a
renderer result. Existing human review and acceptance requirements apply.

No tests, builds, or runtime execution were performed, as requested. Integration
must check each added optical field, explicit map clearing, unchanged records,
shared assets, variant-only references, graph-only texture references,
sampler and graph edits, removed records, stale/invalid bindings, and receipt
digests. Rendering or state-mutation success is not claimed. Clearcoat texture
import and VANTA optical-map execution remain separate open work.

Rollback the changes in `libs/agent/src/workbench.cpp` and `libs/ui/src/ui.cpp`
along with this handoff and its queue entry. Omitting unresolved dependencies
or reporting a partial dependency list as complete was rejected.
