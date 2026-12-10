# Triangle knife interior transfer: source handoff

The human knife tool can explicitly request triangle barycentric transfer for
new interior path vertices and face-local corners. The existing topology receipt
must identify the complete source triangle and its corners; checked geometric
weights feed the existing continuous attribute transfer. Discrete values retain
the existing unanimous-contributor rule, and a conflicting discrete layer
refuses. A non-triangle face refuses this policy even without attribute payload.
Normal-like vectors follow the existing component interpolation; this does not
claim semantic normal normalization or a new shading model.

The policy travels through preview and the project command into a version-2
knife patch. Undo/redo and project replay use that same policy. The default
continues to use the version-1 patch encoding and typed defaults at generated
continuous interior values. The version is explicit because changing old patch
behavior would invalidate historical mesh digests and replay. Existing edge
and corner seam provenance is retained, but the new path has not been accepted
against independent UV or shading fixtures.

Integration should cover a triangle with multiple interior points, independent
barycentric vertex and corner/UV values, both sides of a UV seam, a degenerate
or ill-conditioned triangle, conflicting discrete values, missing lineage,
non-triangle refusal without mutation, canonical version-1 and version-2
bytes, unknown policy/version refusal, undo/redo, save/reopen, and preview/apply
agreement through native input. Review large coordinates and finite output.
No tests, builds, native input or persistence runs were performed for this
continuation. Roll back the opt-in policy, version-2 codec and all its caller
bindings together; retain any version-2 records until migrated or supported by
the rollback target. Existing version-1 records must remain readable.
