# glTF clearcoat maps: catalog v7 source continuation

`StandardMaterial` and material variant overrides now retain independent
clearcoat-factor and clearcoat-roughness texture bindings. Catalog v7 writes
these in separate material and variant sections, validates their references,
and reads v1–v6 as well as v7. Explicit variant unbinding remains distinct
from an absent override. v5/v6 variant deserialization now stages an initially
empty legacy override until its optical extension is read; duplicate optical
or clearcoat extension records are refused.

The bounded glTF material/scene import preserves `clearcoatTexture` (R) and
`clearcoatRoughnessTexture` (G), including image, sampler, UV and supported
transform. glTF export writes the two slots independently, including the shared
RG texture produced by graph baking. The authoring program now supplies the
sampled inputs to explicit graph baking. Application import remaps those image and
sampler IDs, linked-scene intake enforces its source closure, and Workbench
review/digests/ownership checks include the new references. The desktop source
editor exposes the slots. Existing
human approval, source provenance and project command paths are unchanged.

Files changed for this continuation:

- Cartographer `libs/render/include/carto/render/material.hpp`,
  `libs/render/src/material.cpp` and `libs/render/src/gpu_abi.cpp`.
- `libs/project/include/carto/project/material_catalog.hpp` and
  `libs/project/src/material_catalog.cpp`.
- `libs/io/src/gltf_material_import.cpp` and `libs/io/src/gltf_material.cpp`.
- `libs/application/src/material_library.cpp`, `gltf_scene_import.cpp`,
  `object_aging.cpp` and `material_texturing.cpp`.
- `libs/production/src/prepared_scene.cpp`, `authoring_aging.cpp`,
  `authoring_environment.cpp`, `authoring_material_surface.cpp` and
  `material_artifact.cpp`.
- `libs/agent/src/workbench.cpp`, `libs/ui/src/ui.cpp` and
  `apps/desktop/main.cpp`.
- `docs/CARTOGRAPHER_WORK_QUEUE.local.md` and the glTF extension, optical
  texture, and current clearcoat handoffs in `docs/verification/`.
- VANTA `include/vanta/interchange/cartographer_prepared_material_catalog.hpp`,
  `cartographer_prepared_scene_realization.hpp`, and
  `src/cartographer_prepared_material_catalog.cpp`,
  `cartographer_prepared_material_import.cpp`, `cartographer_prepared_scene_intake.cpp`.

The subsequent authoring-surface continuation samples clearcoat maps in its
CPU program and bounded D3D12 surface, shadow and scene-refraction shaders.
The shader packet is now ABI v4; see
`authoring-clearcoat-refraction-source-20261125.md`. The
legacy native PBR ABI and unsampled PBR reference still refuse these maps.
Required `clearcoatNormalTexture` is refused, and optional normal texture loss
is reported. VANTA's v7 decoder retains clearcoat bindings and variant
overrides, and its material-import adapter now stages supported bindings as
material programs. Direct scalar admission still refuses maps. The runtime
path is unverified; no rendered result is claimed. See VANTA's
`docs/CARTOGRAPHER_CLEARCOAT_RUNTIME_SOURCE_20261125.md`.

The format change is global: newly serialized catalogs are v7 even when the
new sections are empty. Older deployed Cartographer and VANTA binaries cannot
read them. Coordinated deployment of both updated consumers is required; do
not publish v7 products to old installations. Existing v1–v6 reader support
is source-level only until integration verifies it.

No tests, builds, shader compilation, or runtime execution were performed, as
requested. Integration must verify v1–v7 round trips; v5/v6 optical-only and
v7 clearcoat-only overrides; duplicate, missing, dangling and invalid records;
mapped/unmapped and variant-clear semantics; overlapping image/sampler IDs;
UVs and transforms; graph-bake export/reimport, graph/map combinations,
CPU/GPU parity, scene refraction, and legacy native renderer refusal;
Workbench receipts; trusted VANTA v7 registration, binding retention,
runtime-map staging and shader refusal; and old-consumer deployment boundaries. Also check texture filtering,
channel interpretation, source lineage, and atomic failure under hostile data.

Rollback all v7 schema, map slots, glTF, editor/review, rendering guards and
VANTA decoder changes together, restoring v6 as the writer. Existing v7 files
must first be preserved or migrated by an explicitly verified process: reverting
the code cannot read them. Discarding source maps or pretending that either
renderer samples them was rejected.
