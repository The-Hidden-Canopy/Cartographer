# Authoring clearcoat texture execution: source continuation

**Superseded in part:** the subsequent refraction continuation removes the
scene-refraction refusal and advances the shader packet to ABI v4. See
`authoring-clearcoat-refraction-source-20261125.md`; the v3 layout and
refraction limit described below record the earlier source state.

The authoring material program admits independent clearcoat and clearcoat
roughness bindings, sharing its existing bounded texture source, UV transform,
sampler, channel mapping, filtering, mip, and graph machinery. CPU evaluation
multiplies the red clearcoat and green roughness channels by the corresponding
factors, then removes sampled bindings from the evaluated material. A graph
output already dependent on texture sampling follows the existing explicit-map
rule and does not get an additional implicit multiplication for that output.
Graph baking and saved-project texture collection include both maps.

The shader packet advances from ABI v2 to v3: the original map and optical
fields retain their positions, two map descriptors occupy words 28–35, and
instructions begin at word 36. The bounded D3D12 surface and shadow shaders
bind two additional textures at t9/t10 and use the same per-slot sampler and
channel semantics. Cached packet identities include the new words and texture
artifacts. Ordinary environment-only transmission may use those maps, but
scene refraction with a mapped transmissive material is explicitly refused:
its snapshot already occupies t9/t10 and the 64-DWORD root limit is reached.
The legacy native material ABI and unsampled PBR/environment reference
functions still refuse clearcoat maps. VANTA's material decoder continues to
refuse them, and clearcoat normal maps are not represented.

This is source work only. No tests, builds, shader compilation, or runtime
execution were performed, as requested. Integration must verify CPU/GPU parity
for map channels, transforms, UV identity, nearest/linear/no-mip sampling,
graph outputs, unbound and missing maps, shadow and cache behavior, packet ABI
v3, graph-bake round trips, descriptor limits and the refraction rejection.
Do not infer native performance, rendering parity, or deployment readiness.

Changed files: `libs/production/include/carto/production/authoring_material.hpp`,
`libs/production/src/authoring_material_surface.cpp`,
`libs/d3d12/shaders/cartographer_authoring_surface.hlsl`,
`libs/d3d12/src/authoring_viewport.cpp`, `libs/application/src/application.cpp`,
`libs/io/src/gltf_material.cpp`, `apps/desktop/main.cpp`, the intake work queue,
and the clearcoat v7 handoff. Restore packet, shader, descriptor and loader
changes together to roll back; old ABI-v2 shader/cache artifacts cannot be
mixed with ABI-v3 packets. Silently dropping maps during refraction was rejected.
