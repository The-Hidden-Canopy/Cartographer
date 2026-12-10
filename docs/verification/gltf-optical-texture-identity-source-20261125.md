# glTF optical texture identity continuation

## Stable keys in exported bindings

Cartographer writes a `cartographer_texture_key` inside the texture binding's
`extras` in glTF and GLB. Direct bindings use the project texture ID and the
channel and normal conversion. Baked bindings use the material ID, variant
and output slot. Encoded images are still deduplicated by bytes. Distinct
authored textures can therefore share an image until their pixels diverge.

The glTF reader accepts the extra on texture bindings. A new Cartographer
project created from an import allocates its own texture IDs. The export
keys track revisions from the same authoring project.

`libs/io/src/gltf_material.cpp` and `gltf_material_import.cpp` carry the
change. The material export fixture checks direct GLTF/GLB parity and the
baked anisotropy binding. Git checks ran. Builds, fixtures, visual review
and an end-to-end Cartographer-to-VANTA handoff await integration. Older
Cartographer readers with strict field lists may reject the extra.
Revert the writer and reader together and use the preceding Cartographer
pin to roll back.

The subsequent catalog-v7 continuation also applies these remapping and
ownership checks to clearcoat factor and roughness maps. See
`gltf-clearcoat-maps-v7-source-20261125.md` for the newer state.

Cartographer's glTF material importer already represents the transmission,
thickness, and anisotropy texture bindings, but its material-library and scene
adoption paths remapped only the five older texture slots. A temporary glTF
image or sampler identity could consequently resolve to an unrelated existing
project record when the numeric IDs overlapped. A missing record could instead
make the catalog invalid. Scene import also omitted those slots from its
textured-primitive UV check.

Both human-admitted import paths now remap all three optical texture and
sampler identities using their existing per-import maps. Scene parsing also
requires TEXCOORD_0 for a primitive textured only through one of these slots.
The existing source digest, staged document, ownership/license confirmation,
revision checks, and application command path remain in place.

The same binding set is included in linked-scene namespace remapping and in
aging source projection, input collection, and shared-texture checks. Bake
adoption checks optical-map UV identities along with the other material maps.
Linked preparation still refuses a sampler that its source closure cannot
carry; the new mapping does not grant authority to an unverified texture.

No tests, builds, shader compilation, or runtime executions were performed,
as requested. Integration should cover each optical map with overlapping old
and destination image/sampler IDs, deduplicated image sources, missing texture
and sampler mappings, scene primitives with and without UVs, linked-source
namespace collisions and missing closure, and aging variants referencing an
output texture. Verify no document, journal, or project revision changes on
refusal and verify saved/reopened provenance on success. VANTA's prepared
material decoder still explicitly refuses optical maps; this work does not
claim VANTA runtime support. Required clearcoat texture import remains open.

Rollback: revert the optical-slot additions in `material_library.cpp`,
`gltf_scene_import.cpp`, `gltf_material_import.cpp`, `prepared_scene.cpp`,
`object_aging.cpp`, `authoring_aging.cpp`, and `material_texturing.cpp`, along
with this handoff and its work-queue note. Accepting an unresolved or
same-numbered destination texture as the source texture was rejected.
