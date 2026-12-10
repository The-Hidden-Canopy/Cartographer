# Authoring clearcoat and scene refraction: source continuation

The optimized authoring renderer no longer refuses a transmissive material
with clearcoat factor or roughness maps when scene refraction is enabled. The
surface shader uses t9/t10 for the maps and t11/t12 for the opaque-scene color
and depth snapshots. Source-level D3D12 graphics admission is extended to 13
sampled texture tables, with bounded root-parameter arrays and the existing
64-DWORD limit still enforced; compute's seven-texture cap is unchanged.

To fit, the primary light direction travels in texel 16 of the immutable
lighting texture. The aligned texture and upload grow from 256 to 512 bytes.
The surface material's masked-alpha cutoff moves into word 26 of its material
program, reducing the surface root constants to 48 DWORDs. The refraction
layout costs 48 constants + 13 texture tables + one sampler = 62 DWORDs. The
constant-material shader retains its previous root layout. Material program
ABI v4 identifies the new cutoff field; the surface shader rejects a different
packet version. Texture sampler, UV transform, channel and graph behavior
remain shared with the non-refractive authoring surface.

Changed files: `libs/d3d12/src/device.cpp`,
`libs/d3d12/src/authoring_viewport.cpp`,
`libs/d3d12/shaders/cartographer_authoring_pbr.hlsl`,
`libs/d3d12/shaders/cartographer_authoring_surface.hlsl`,
`libs/production/include/carto/production/authoring_material.hpp`,
`libs/production/src/authoring_material_surface.cpp`, `apps/desktop/main.cpp`,
the Cartographer work queue, and the prior clearcoat handoffs. No governed
project mutation, review, or approval path changed.

No tests, builds, shader compilation, or runtime execution were performed, as
requested. The new root layout, descriptor limits and resource lifetimes are
unverified. Integration must verify opaque, masked and transmissive draws;
mixed constant/surface pipelines; light direction updates and shadow cache;
all clearcoat map/sampler/graph combinations; scene-refraction snapshots;
ABI v4 rejection and cache invalidation; descriptor and root boundaries; and
CPU/GPU visual parity. VANTA map execution and clearcoat normal maps remain
open. Do not mix v3 packet/shader artifacts with v4.

Rollback the device bound, lighting packet, root constants, material packet,
shader registers and texture bindings as a unit, restoring the explicit
refraction refusal. Silently discarding maps to fit the old root layout was
rejected.

## Anisotropy maps in the authoring viewport (2026-11-27)

The CPU and D3D12 authoring paths resolve the assigned linear texture and use
its red and green channels for tangent direction and blue for strength. The
authored material angle rotates that direction. A near-neutral vector after
filtering disables the directional lobe. The map's UV identity supplies the
mesh tangent frame. Direct lighting uses the rotated GGX distribution and
environment lighting uses a bent lookup as a viewport approximation.

The read-only application preparation paths load the map through the existing
digest-verified texture library. Persisted material records, glTF exchange,
and the human Apply boundary are preserved. ABI v4 remains the format for
unmapped packets. Mapped packets use v5 with the extra map descriptor and the
shifted graph instructions. The D3D12 surface and refraction layout costs are
61 and 63 root DWORDs by inspection.

Changed `libs/render/{include/carto/render/material.hpp,src/material.cpp}`,
`libs/production/include/carto/production/authoring_material.hpp`,
`libs/production/src/{authoring_material_surface,authoring_material_bake,authoring_viewport}.cpp`,
`libs/d3d12/shaders/cartographer_authoring_{surface,pbr}.hlsl`,
`libs/d3d12/src/{authoring_viewport,device}.cpp`,
`libs/application/src/{application,material_texturing}.cpp`,
`tests/authoring_surface_tests.cpp`, this handoff, and the local work queue.

Source fixtures cover map direction and strength, non-default UVs, missing
pixels, neutral filtering, graph instruction relocation, and rejection by the
six-map bake. Tests, builds, DXC and visual acceptance were deferred per the
source-only instruction. Device descriptor rebinding, mixed mapped and legacy
draws, cancellation at mip transitions, and CPU and native image agreement
remain integration risks. Fur strand direction baking and Vanta runtime
integration remain outstanding.

Rollback the v5 packet and the sampled anisotropy path together, including
the loader, D3D12 root layout and refraction registers, and CPU shading.
Preserve the existing persisted map and glTF representation. Rejected
options were baking highlights into base color and silently dropping the
direction map from the six-map bake.
