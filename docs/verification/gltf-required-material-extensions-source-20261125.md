# glTF material extension admission: source handoff

**Superseded in part:** the later catalog-v7 continuation preserves clearcoat
factor and roughness maps; only clearcoat normal maps remain unrepresented.
See `gltf-clearcoat-maps-v7-source-20261125.md`. The notes below describe the
earlier source state and its original integration scope.

Asset-intake continuation for the existing bounded glTF material/scene
importers. Required extension declarations must now also appear in the used
extension list, and duplicate declarations are refused. A material requiring
`KHR_materials_specular` or `KHR_materials_clearcoat` is refused if the
specific source data would otherwise be dropped as an unsupported tint or
texture. The same unsupported data in an optional extension retains the
existing explicit loss receipt; representable required scalar fields still
follow the existing import path.

Explicit `KHR_materials_volume.attenuationDistance` must be positive. An
omitted distance remains the existing no-attenuation representation. Specular
factor and color components must be within [0,1] before any approximation.
The graph-bake export warning now says that its required clearcoat textures
cannot be reimported; the base-level-only sampler is no longer listed as a
loss after the separate catalog-v6 sampler continuation.

No tests or builds were run. Integration must cover required versus optional
losses, required/used declaration mismatch and duplicates, valid scalar-only
extensions, zero/negative/omitted attenuation distance, invalid specular
factors, and graph-bake export/reimport. Current limitations are explicit:
Cartographer still cannot preserve clearcoat textures or colored specular, and
its own graph-bake exports that require those clearcoat textures cannot be
reimported without extending that representation. Existing already-imported
approximate data cannot be reconstructed. Roll back this admission change and
the matching export warning together. Inventing a supported required extension
or interpreting invalid zero distance as infinite was rejected. No application
mutation, journal or authorization path was added.
