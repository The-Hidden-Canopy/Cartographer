# Discrete topology attribute transfer — source continuation

Historical note: the inset edge-layer refusal described below is now narrowed
only for the explicit [uniform boundary policy](inset-uniform-edge-policy-source-20261125.md).
The knife now also preserves unanimous discrete values at generated interior
points when the complete source face supplies their lineage. Continuous
interior values retain their existing defaults.

The shared receipt-based transfer path for edge split, knife cut, midpoint loop
cut and face inset now permits a discrete vertex or corner value when every
source named for that destination carries exactly the same authored value.
The transfer uses the existing duplicate mode only after proving agreement;
it does not choose a majority, nearest endpoint, or a value based on weight.
Per-face corner provenance remains separate, so values on opposite sides of a
seam are not compared or combined. Numeric layers retain their existing
position-weighted interpolation.

Missing provenance, an invalidated/generated vertex or corner, a conflicting
source value, an invalid source layer, or an out-of-range source index rejects
the staged edit. Vertex-ID values must refer to a vertex present in both the
source and resulting geometry, except the existing zero sentinel. This avoids
turning a formerly dangling reference into an accidental match to a new ID.
Generated edge policy, inset edge-layer refusal, UV bindings, the topology
receipt, owner checks, and the project command and patch paths are unchanged.
The separate face-extrusion transfer path is not modified.

Changed files: `libs/mesh_attributes/src/provenance.cpp`,
`libs/mesh_attributes/include/carto/mesh_attributes/provenance.hpp`,
`docs/roadmap.md`, and this handoff. Earlier edge-split, loop-cut and inset
handoffs describe the prior refusal policy and are marked historical. Revert
the discrete policy branch, its early source validation and header/roadmap
text together to restore the prior blanket refusal; preserve other work in
those files. No persisted schema, external API, World mutation, RegOS audit or
permission path, or cross-product contract changed. Dataset, training and
promotion evidence are unchanged.

No tests or builds were run, per instruction. Integration needs equal and
conflicting bool/integer/string/object/vertex-ID layers; source and destination
vertex-reference validity; zero sentinel; corner seams; missing and malformed
lineage; explicitly invalidated interior geometry; single-source and
multi-source destinations; mixed numeric/discrete layers; non-midpoint split,
loop cut, knife and inset; no-partial-publication on refusal; persistent patch
digest/replay and undo; native workflow; and historical patch compatibility.
These behaviors are source-only and unverified until integration.
