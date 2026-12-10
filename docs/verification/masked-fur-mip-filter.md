# Masked fur mip filtering, 2026-11-16

A synthetic red fiber over invisible white texels reproduced a rendering
defect: ordinary mip filtering dropped every texel below the material's mask
cutoff and mixed the hidden matte color into the remaining fiber. The initial
regression failed with `minified masked fur lost all coverage` before the
production repair. The ear studies also exposed a separate authoring problem:
their underlying material carried photographed shading. That is being replaced
with a native geometry-baked coat; this filter repair does not establish final
art quality.

## Repair ledger

- Files changed: `libs/assets/include/carto/assets/texture_mip.hpp`,
  `libs/assets/src/texture_mip.cpp`,
  `libs/production/include/carto/production/authoring_material.hpp`,
  `libs/production/src/authoring_material_surface.cpp`,
  `tests/authoring_surface_tests.cpp`, `tests/CMakeLists.txt`, and this ledger.
- Capability gained: direct masked base-color textures retain minified fiber
  coverage and filter color from accepted fibers. Invisible matte colors no
  longer bleed into those mip levels. Level-zero pixels and source bytes are
  retained exactly.
- Boundary improved: the cache distinguishes opaque, masked and different
  effective cutoff derivations. Material alpha factors are included in that
  cutoff. A wholly rejected material gains no invented visible coverage.
- Preserved: ordinary opaque/data/normal mip generation, work budgets, immutable
  source/program snapshots, authored catalogs, graph-bound alpha behavior,
  source digests/revisions, state transitions and journal paths. No permission,
  org-scope or human-approval authority changes.
- Tests: source texture, authoring material, texture snapshot, two-sided
  CPU/GPU shading, preview return/layout and preview sampling suites passed.
  The affected authoring-surface suite passed after its native matte-color
  fixture explicitly set F0 to zero, separating matte color from a white
  specular lobe. Its CPU and D3D12 checks exercise minification, shading,
  opaque -> masked -> opaque cache reuse, cutoff/factor differences, fully
  transparent inputs, graph boundaries, source immutability, artifact
  serialization and invalid normal-map/zero-cutoff requests.
- Not run: full repository suite and graphical Condition gameplay. Verification
  covers the changed derived texture/material contract, not a complete fur
  shader, all lighting conditions, anatomy, animation or production art approval.
- Risks: changed minification appearance for direct masked color maps. The
  new derived algorithm identity, `carto.rgba8-mip.masked-color-box.v1`, is
  explicit; older readers reject it. Project serialization is unchanged.
- Rollback: revert this commit and rebuild static consumers. Saved PNGs,
  material source and projects need no migration. Derived mip caches can be
  regenerated under the previous algorithm.
- Rejected: modifying source alpha/RGB bytes, forcing every graph into a
  guessed alpha predicate, widening all fibers, raising budgets, disabling
  mipmapping or treating a green test as photorealistic art acceptance.

## Contract and impact trace

`AuthoringTextureLibrary::prepare` accepts an optional nonzero effective
8-bit masked-color cutoff. Existing source callers keep the default behavior;
static consumers must rebuild. The asset mip options gain an opt-in masked
color filter. Its first reduction classifies the source mask, excludes rejected
RGB, and preserves coverage; later reductions filter color with alpha weights.
The source level stays unchanged. Only direct material bindings with a known
constant alpha factor opt in. Graph-bound alpha, zero cutoffs and fully rejected
materials retain their previous path.

Direct impact is Cartographer derived authoring mips and their CPU/native GPU
consumers. Condition must consume the rebuilt Cartographer pin. No RegOS,
IDA_Training, hidden_canopy_bot or Ask_IDA source, API or dataset changes. No
database migration or deployment script. The ordinary mip algorithm remains
available and unchanged; there is a new recognized derived-artifact algorithm,
not a new project schema. Existing broader GPU parity tolerance failure remains
outside this repair and unresolved. Interactive canvas reuse, final fur
appearance and game performance require their own evidence.

Dataset progress: none. Training progress: none. Capability progress: tested
masked-fiber minification and cache separation. Promotion progress: art remains
experimental; no game asset has been admitted by this repair.

## RGBA16 coverage continuation

High-precision masked color uses the same fractional-area filter as RGBA8.
Odd footprints share edge samples in proportion to their overlap. The
reducer carries floating coverage between levels and corrects the final
cutoff codes after reduction, keeping those corrections out of RGB weighting.
Level zero retains the exact encoded source pixels. Masked RGBA16 derivations
have the `carto.rgba16-mip.masked-color-box.v2` digest tag. Ordinary RGBA16,
anisotropy and the RGBA8 artifact format keep their existing identities.

Changed `libs/assets/src/texture_mip.cpp` and `tests/texture_source_tests.cpp`.
The new fixture covers equally weighted colors, a shared odd-width sample,
and two fibers below a single terminal alpha code. Tests, builds and native
visual checks are pending. The reducer holds temporary coverage for two
adjacent levels and releases it before hashing the derived chain. Revert the
reducer and regenerate derived mips to roll back. Altering the PNG source and
using cutoff-corrected alpha as a color weight were rejected.

## Saved-scene RGBA16 color continuation

Saved-scene D3D12 rendering now retains 16-bit PNG base-color and emissive
sources through mip generation. Base-color views bind the effective cutoff
at the source bit depth and continue recooking when evaluated graph opacity
changes the cutoff. Every view uses the same encoded level-zero bytes. The
native upload linearizes sRGB RGB into RGBA32F for filtering and preserves
normalized alpha on either side of a cutoff. The capture and texture cache
digests include the new artifact identity. The scene texture budget charges
the expanded GPU size. Profiled images remain subject to the codec's existing
refusal.

Changed the RGBA16 mip interface and reducer, D3D12 scene loader, view
selection, upload, renderer, saved-project validation and regression fixture.
The fixture covers an encoded dark color below one RGBA8 code, adjacent
alphas at the cutoff, opaque sharing, rehashed foreign base pixels and a graph
that removes coverage. Builds, fixture execution, GPU inspection and timing
are pending. RGBA32F uses four times the GPU bytes of RGBA8, so an existing
large scene can reach its current budget sooner. Source images, project
serialization, shader layout and artifact schemas retain their formats.
Rollback restores the previous scene loader, view-key width and upload path.
Narrowing alpha, filtering encoded sRGB on the GPU, and raising the scene
budget were rejected. No RegOS, IDA_Training, hidden_canopy_bot, Ask_IDA,
dataset, training or promotion changes are part of this work.

## Saved-scene RGBA16 data and strand directions

Normals, metallic-roughness, occlusion and anisotropy now use the same
verified 16-bit PNG admission. Linear data uploads as UNORM16. Strand
directions retain their original RG/B samples through axis-coherent mips,
then pack directly into the existing signed moment texture. Reversed axes
reinforce and hardware filtering sees the same representation as before.
The scene budget charges the larger of the retained chain and native
texture. GPU moment texture size, shaders and binding layouts retain their
existing formats.

Changed the D3D12 loader, semantic admission, upload builder, shared moment
packer and saved-scene fixture. The fixture exercises neighboring UNORM16
codes, sub-RGBA8 strand strength, reversed axes, linear normal and packed
material data, and refusal of a direction texture rehashed as a normal.
Builds, fixture execution, GPU cost and visual checks are pending. Linear
RGBA16 data uses twice the GPU bytes of RGBA8. Full-resolution PNG decode
uses the existing size and metadata rules. Revert the linear-data loader
and scene upload changes together to restore the previous path. Using
sRGB for data and quantizing raw direction to 8 bits before packing were
rejected. No project migration or cross-product contract change is required.
