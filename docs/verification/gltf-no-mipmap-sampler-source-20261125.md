# glTF base-level sampler intent: source handoff

Asset-intake continuation for source glTF `minFilter` 9728 and 9729. These
filters explicitly select base-level minification without mipmaps. Previously
the importer substituted nearest mip and only reported the difference in the
import receipt. The material catalog now records `SamplerFilter::none` for
mip selection, imports and re-exports the two original values, and limits this
enum value to the mip field. Older catalog versions retain their old meaning.

Catalog schema v6 preserves the new value. Cartographer's D3D12 scene sampler
clamps maximum LOD to zero. Its CPU authoring evaluator uses base-level
sampling with one tap, while its authoring GPU packet and embedded HLSL carry
the corresponding base-level and one-tap intent. The prepared VANTA decoder
and its registered intake path recognize v6, mapping no mip selection to a
base-level-only texture asset. Existing V1/V4/V5 VANTA decoders remain
registered. The existing compiled-material-artifact path may still reject
non-default sampler intent; no broader artifact support is claimed.

No tests, builds, or shaders were compiled or run. Integration must verify
old catalog reads and new save/reopen, glTF import/export for all six
minification values, invalid enum refusal, CPU/D3D12 base-level and derivative
behavior, shader packet compatibility, prepared publication and VANTA intake
with actual textures. All newly serialized catalogs use v6, even without the
new mode; older consumers will reject them. Cross-repository deployment must
therefore update and validate consumers before publishing v6 products.
Existing renderer limitations, including per-material sampler sharing and
other import losses, remain. Neither past approximate imports nor their
ephemeral loss receipts can be reconstructed automatically.

Rollback requires reverting the v6 catalog, glTF, rendering and VANTA decoder
changes together. A v6 document needs explicit conversion or an older saved
copy before an older reader can open it. Silently treating the new mode as a
mipmapped sampler was rejected. No project mutation authorization or journal
path was changed.
