# glTF optical texture binding — code-only handoff

Branch `codex/gltf-precision-20261125` is based on Cartographer commit
`b84860b55a033b6ac63135690328bf1dfc613045`. This work shares that isolated
branch with the unintegrated precision and bake changes documented in
`gltf-16bit-source-handoff-20261125.md`.

## Changes and capability

- `libs/application/src/material_library.cpp` and `gltf_scene_import.cpp` now
  remap transmission, thickness and anisotropy texture and sampler IDs when
  importing into a project. Previously only five older slots were remapped;
  a temporary image ID could collide with an existing project texture, or an
  otherwise valid import could fail catalog validation.
- `libs/io/src/gltf_material_import.cpp` includes those slots when checking
  whether a primitive needs TEXCOORD_0 and recording its imported UV identity.
  It also applies `KHR_texture_transform.texCoord` before checking the
  supported effective stream. Effective UV0 is admitted even when the
  overridden base index differs; other effective streams still fail. The
  original base/override distinction is not represented by Cartographer's
  material binding, so the importer reports its loss and retains the source
  artifact for provenance.
- `libs/production/src/prepared_scene.cpp` includes the three optical slots in
  prepared material texture/sampler closures and linked-source ID remapping.
  Existing refusal of linked sampler state that cannot be carried remains.
- `libs/application/src/material_texturing.cpp`, `object_aging.cpp`,
  `application.cpp`, `libs/production/src/authoring_aging.cpp`, and
  `libs/d3d12/src/authoring_viewport.cpp` include the optical slots in UV,
  shared-resource, dependency-digest or texture-loading checks as applicable.
  The authoring material program and native viewport path now consume these
  optical maps as described below.
- `apps/desktop/main.cpp` exposes transmission, thickness and anisotropy
  texture bindings through the existing draft/review/commit path, including
  sampler, UV, transform and channel controls. The editor distinguishes the
  RGBA16 optical-map bake path from the explicitly unsupported RGBA8 path.
- `libs/agent/src/workbench.cpp` compares and counts all optical variant
  overrides and includes optical maps, resolved variants and graph texture
  samples when finding assets affected by a texture change. Unknown variant
  resolution or graph bindings are handled conservatively. `libs/ui/src/ui.cpp`
  reports the optical values and texture transitions in material and variant
  change detail instead of omitting them from review.
- `libs/production/src/authoring_material_surface.cpp` samples transmission R,
  thickness G, and anisotropy RG direction/B strength in the CPU material
  evaluator and emits all eleven map slots. `libs/d3d12/shaders/` and
  `libs/d3d12/src/{authoring_viewport,device}.cpp` carry and sample them in
  the optimized native surface/refraction path. Anisotropy tangents use the
  map's authored UV identity when a map is present. The CPU reference's
  lighting does not model these optical effects and explicitly reports that
  limit. The RGBA16 graph bake captures mapped optical texels before applying
  their material factors, and the glTF adapter writes those rasters with the
  original transmission, thickness and anisotropy factors and rotation when
  the factors are constant. This retains an authored map when its factor is
  zero. For graph-varying transmission or anisotropy, the final scalar/map
  product is baked into a linear optical raster with factor one; anisotropy
  direction and its material rotation remain separate. The legacy RGBA8 bake
  explicitly rejects either optical maps or graph-varying optical outputs.
- The bounded graph interpreter accepts transmission and anisotropy outputs
  and optical scalar/color parameters. Dynamic optical outputs are evaluated
  by the CPU and shader; the viewport conservatively treats a draw with a
  transmission output as potentially transmissive, even when the source
  scalar is zero. Other unsupported graph outputs remain explicit failures.
- Surface packet ABI v6 has eleven bindings, optical graph output registers in
  word 27, optical and clearcoat metadata in words 28–51, surface factors in
  words 52–53, and graph instructions starting at word 56. The native upload
  checks packet length, map metadata, opcode, output and register bounds. The
  surface pipeline moves four material factors into the program texture.
  Seventeen SRV tables plus one sampler and 45 root constants consume 63 of
  the D3D12 64-DWORD limit. Older transient v2/v3/v4/v5 packets
  are rejected by the new viewport/shader; all packet writers, embedded shader
  sources and native pipelines must be rebuilt and integrated together.

## Evidence, risks and rollback

No build, tests, shader compilation, GPU execution or visual review was run,
per instruction. When authorized, validate import into a nonempty catalog
with deliberately colliding old IDs, distinct sampler/UV/transform settings,
variants, save/reload, undo/redo, scene geometry with absent UVs, and prepared
and linked closure remapping. Check effective UV override zero, nonzero,
missing and malformed cases and confirm diagnostics survive the application
receipt. Exercise optical-map editing, variant-only optical diffs, affected
asset attribution through variants and graphs, resource-sharing cleanup and
dependency invalidation before using aging or adoption against these materials.
Cover RGBA16 optical maps with nonidentity channels, UV transforms and samplers,
including zero factors and anisotropy rotation; check dynamic optical graph
outputs with and without source maps, zero source transmission, refraction-pass
classification, CPU/shader agreement, glTF export/reimport, memory-budget
rejection, malformed packet bounds, and explicit RGBA8 refusal.

Clearcoat texture bindings are now retained and native GPU execution has been
implemented in source but not run. UV1+ effective glTF material streams and independent per-slot UV
sets remain unsupported by this import profile. The new optical viewport
path and RGBA16 optical bake have not been compiled or run. The bake samples a
single UV tile and is a finite-resolution approximation, including for sampler
and transform behavior; it does not imply analytic or minification parity.
Refraction remains the existing bounded opaque-snapshot/environment approach,
and broader material parity and integration remain open.
The separate VANTA `codex/gltf-anisotropy-20261125` worktree now captures
optical texture bindings and clearcoat maps in source-material versions 8/9.
Its version 10 source capture also retains a separate glTF clearcoat normal,
including UV/sampler intent and authored normal scale. Its UV0 Studio graph,
material-program and Vulkan fragment source now carry a separate coat normal;
UV1 tangent frames and ray execution still refuse. That source has not been
built or exercised; Cartographer's separate clearcoat viewport source is also unverified.
It now contains source code for conservative dynamic-transmission routing in
the existing raster renderer and a versioned per-pixel thickness output,
guarded by new shader markers. Neither side has executed the RGBA16
optical bake through an actual Cartographer-to-VANTA import and render.

## Clearcoat interchange continuation
Cartographer source now records distinct clearcoat strength, roughness, and
tangent-normal bindings, with a separate signed normal scale. glTF import and
export carry these through the existing texture, sampler, UV, transform and
normal-convention machinery. The project catalog writes a V6 extension only
when these fields are authored; otherwise it retains the existing V5 encoding.
V1-V5 input is still accepted in source. The V5/V6 reader also temporarily
admits variants whose only overrides appear in trailing extension records,
then removes the placeholder and validates the completed variant. Material
source digests include a separate V6 domain only when those fields are authored.
Editor fields, workbench change detection, dependency collection and imported
texture ID remapping have been extended. These statements describe source
changes, not a verified round trip.

The CPU material path now samples clearcoat strength and roughness, decodes a
separate tangent-space coat normal, and carries that normal into direct and
environment lighting. Explicit material bakes include a separate coat-normal
raster, and glTF bake export can embed it. For ordinary strength and roughness
bindings the bake retains source factors, including zero, separately from the
sampled channels; graph-driven factors are rasterized with factor one. Bake
identity now incorporates the
CPU source factors and additional bindings; budget admission includes that
optional raster. The native GPU source now uses packet ABI v6 and includes
clearcoat strength, roughness, and independent normal sampling in direct and
environment lighting. Seventeen SRV tables, one sampler table and 45 root
constants cost 63 DWORDs; the packet validator rejects old versions and checks
map payload metadata, bounds and instruction references. Aging now retains
authored clearcoat texture identities and their factors, including constant
graph factors, in its derived material. Spatially varying clearcoat graph
outputs are rejected until generated output bindings can preserve them.
The older native GPU material ABI likewise rejects them. A glTF normal-map
rotation/scale remains rejected by the exporter; an inactive normal scale without a map is also rejected
because glTF has nowhere to preserve it. Importing a previously baked clearcoat
now retains its maps. The CPU, bake and GPU changes are source-only and have not been
executed. No build, tests, export/import execution, shader compilation or
visual validation was run for this change. V6 files cannot be read by older
Cartographer versions; retain the original source assets for rollback. Revert
the coordinated worktree changes together rather than reverting the catalog
version alone.

## Local studio-light continuation
The CPU reference and native shader source now include bounded point, spot,
and rectangular area-light evaluation, within a four-active-light total.
Area lights use one-sided midpoint integration, defaulting to 4x4 samples;
the viewport request and desktop control select 1x1, 2x2, or 4x4. Area
intensity is interpreted as linear radiance and point/spot intensity as
radiant intensity, with a finite smooth range cutoff. The transient GPU
lighting texture grew from 16 to 40 float4 words; local-light transforms are
refreshed for live previews, and their data contributes to the temporal
lighting identity. When shadows are enabled, a local light authored to cast
shadows fails explicitly: point, spot and area shadow maps are not implemented.
Existing single-shadowed-directional GPU limits remain. The sixteen-sample
area integration is an approximation, not a measured convergence or visual
acceptance result. No performance, memory, shader or GPU behavior has been
measured or run. The existing color-temperature and intermittent-state
restrictions still apply.
Rollback by reverting this isolated branch's changes together. No governed
state transition, authorization or audit path was changed; imported document
publication continues through its existing command and provenance paths. The
workbench now attributes more affected assets to texture changes, but does not
grant new mutation authority.
Rejected: allowing source IDs to alias existing project records, hiding the
UV override distinction, or claiming execution and tests that did not occur.

## Normal channel interchange continuation
The glTF exporter now accepts normal-map channel mappings that are signed
permutations of X and Y while keeping positive Z. The existing RGBA8/RGBA16
conversion writes the mapping and DirectX-to-glTF green convention into the
embedded image. Keeping Z fixed preserves the source mip generator's +Z
fallback for a cancelling normal vector. Duplicate/constant/alpha-sourced
normal components, Z remapping, and rotated or scaled normal UV transforms
continue to fail explicitly; they need a normal-frame-aware bake. Integer
quantization and the target importer's mip algorithm can still cause small
differences. The exporter also uses overflow-safe image-budget arithmetic.

These are source changes only. No builds, tests, glTF round trips, GPU or
visual checks were run. When permitted, check positive/inverted/swapped XY,
DirectX and OpenGL conventions, both normal and clearcoat slots, 8/16-bit
textures, degenerate mip inputs, sampler filtering and byte-budget rejection.

## Disabled mipmap sampler continuation
glTF `NEAREST` and `LINEAR` minification now retain disabled-mipmap intent
instead of being substituted with nearest-mip filtering. Material catalog V7
encodes that distinct sampler value; catalogs without it still write V5 or V6,
and V1-V6 remain readable in source. Sampler change detection already compares
the mip field. CPU sampling and the native viewport packet/shader source use
the base level and the selected minification or magnification filter without
anisotropic multi-taps for this mode. The other native scene path sets maximum
LOD to zero. glTF export emits the corresponding 9728 or 9729 filter and the
UI labels the sampler as disabled. This preserves the setting, not necessarily
identical hardware minification behavior or baked-source detail.

The authoring packet is now ABI V7 with a new sampler bit; its writer, native
validator and HLSL header check changed together. V6 and older transient
packets are refused. Projects containing this sampler value need a V7-capable
Cartographer reader; older projects remain readable. No builds, tests, shader
compilation, native execution or round trips were run. When permitted, verify
legacy catalog compatibility and digest stability, save/reload and undo,
glTF and VANTA reimport, both filter modes at magnifying/minifying footprints,
CPU/GPU agreement, native hardware LOD clamping, packet bounds and stale-shader
rejection. Roll back the catalog, importer/exporter, packet and shader changes
together; retain source glTFs and projects until V7 integration is verified.

## Inactive material fields and occlusion continuation
glTF export now writes authored alpha cutoff even outside MASK mode, and emits
standard clearcoat/emissive-strength extensions when needed to retain inactive
roughness or zero-emission strength. HDR emissive color normalization, normal
scale without a normal map, and occlusion strength without an occlusion map
produce explicit loss diagnostics. The CPU material evaluator returns a neutral
AO multiplier when no AO map is bound, matching the native shader; the original
strength remains in the source material. These changes have not been built,
tested, exported or visually evaluated. When authorized, verify reimport of
dormant factors, extension defaults, HDR warnings and sampled versus unmapped
AO on CPU and GPU. Roll back these changes as a unit, retaining source materials
and existing concurrent work.
Texture export also reports when pivot folding, channel/convention conversion
or a texture-interpretation override preserves the sampled result but cannot
restore the original binding metadata on reimport. Those diagnostics describe
the standard glTF output and do not establish visual equivalence.

## Two-UV glTF interchange continuation
The source exporter now maps up to two material UV identities to TEXCOORD_0/1,
selects the normal-map tangent identity first, and compiles geometry with both
corner streams in seam splitting. It validates float32 narrowing for each and
records the original identities in material extras. Material and scene import
map those streams back into separate corner layers. Differing base/coat normal
tangent domains, more than two UVs, incomplete or incompatible primitive
layouts, and mixed tangent bases remain explicit refusals. No build, test, export/reimport or GPU
execution was performed. Validate source identity, both UV channels and seam
splits, mixed primitive refusal, normal/tangent orientation, variants, external
glTF UV1, old single-UV files and VANTA import when authorized. Roll back the
material writer, mesh exporter, importer and their contracts together.

## Two-UV authoring viewport continuation
Direct material bindings now select one of two authored UV identities in the
CPU evaluator and native authoring shader. The CPU rasterizer interpolates and
derives each stream separately; the GPU packet uses ABI v9 and a per-map UV
flag, while the private authoring vertex grows to 76 bytes. Packet validation,
the surface and shadow shaders, and direct/refraction vertex layouts changed
together. Tangent-dependent maps select the primary UV where available; an
anisotropic draw can swap the two material streams around its tangent stream.
Graph scalar parameters `uv1.u` and `uv1.v` access the second stream and its
derivatives; texture nodes keep their explicit coordinate inputs and authored
texture/UV binding. These parameters require a second material UV binding.
The primary identity is chosen from base normal, clearcoat normal, anisotropy
map, then the first bound slot; the other bound identity is secondary. Changing
these bindings can therefore change which authored identity a relative graph
parameter addresses. The editor displays the parameter names.
Single-tile material bakes refuse two-UV programs, and combinations requiring
a third tangent/material stream remain explicit failures. This is source-only and untested: rebuild all
packet producers and shaders when authorized, then validate ABI rejection,
different UV transforms and derivatives, graph parameter save/reopen and inputs,
masked shadows, anisotropy, direct and
refractive rendering, old single-UV behavior and P5200 performance. Roll back
the CPU, packet, native vertex and shader changes together while preserving
the separate interchange work.

## Prepared mesh UV identity continuation
Render-mesh artifact version 5 records the source identities of its first two
UV streams in addition to the existing additional-stream identities. A zero
identity means unknown, so legacy v1-v4 artifacts remain readable without
inventing a mapping. New compiled meshes attach their selected UV identities;
validation rejects duplicate identities and identities without a corresponding
stream. VANTA has a matching v5 decoder in the separate integration worktree.
The paired VANTA source resolves material UV identities against assigned meshes
and routes supported graph-backed maps to their matching stream. It rejects
unidentified streams, conflicting layouts for a shared material, UV1 blended
coverage, and UV1 tangent-space maps. Masked UV1/transform support requires the
alpha-aware VANTA shadow shaders when shadows are active; see the VANTA handoff
for details. Older consumers do not understand v5. No builds, tests or actual
bridge imports were run; check version bounds, truncation, legacy reads,
unknown IDs, stream order, graph sampling, content digests and mixed consumers
when authorized. Roll back the artifact
writer and VANTA v5 decoder together and retain earlier source products.

## Prepared-scene material and UV closure
Scoped preparation now retains bound material graphs, their pinned revisions,
digests, persistent inputs, and every graph-referenced texture source. Stale
graph pins fail rather than being silently rebound. The scalar lookdev package
does not support graphs and now reports that limitation instead of presenting
the scalar material as the graph result. VANTA's decoder retains and performs
bounded structural validation of graph nodes and pinned inputs, but its
runtime material admission rejects them until graph lowering is implemented.

Mesh preparation collects UV identities used by assigned materials, resolved
variants and output-reachable graph texture nodes, as well as the profile's
active and optional lightmap sets. When normal maps agree on one UV set and
tangents are requested, that set becomes primary and the active set is retained;
the operation reports the change. Additional sets are serialized up to the
artifact bound with a destination-support warning. Missing sets and profiles
that suppress required UVs fail explicitly. Consumers with one tangent frame
must still refuse normal maps needing a different frame; VANTA currently refuses
artifacts with more than two UV streams. Relative graph UV parameters and
multiple material-specific tangent frames need further integration work.

The prepared catalog product now advertises the version actually serialized
(5, 6 or 7), including linked-scene replacement and dependency paths, instead
of always advertising the maximum schema version. Preparation operation
identity was bumped to version 2 because the derived closure changed. These
are source-only changes: no builds, tests, export/import or GPU execution were
run. Before integration, check graph pin/input and texture closure, mixed UV
and normal assignments, linked product paths, all three catalog versions and
legacy readers. Roll back the catalog closure, UV selection, version metadata
and operation identity together while preserving concurrent work.

## Graph-only UV and anisotropy tangent preparation
Mesh preparation also considers the anisotropy map when choosing the primary
tangent UV. It retains texture UV identities from disconnected graph nodes,
because the authoring surface compiler visits all nodes, and includes the
default UV identity when graph-only `uv.u` or `uv.v` parameters need it.
Missing or profile-disabled UVs continue to fail explicitly. Preparation
operation identity is now version 3 because these inputs can change derived
mesh products. This is unbuilt and untested. Before integration check mixed
normal/anisotropy UVs, disconnected nodes, graph-only UVs, profile rejection,
legacy cache identity and VANTA's single-tangent-frame limits. Roll back the
UV/tangent selection and operation identity together. Rejected: assuming an
anisotropy map uses whichever tangent stream happens to be active.

## Persistent graph inputs in authoring materials
The static material resolver and dynamic authoring surface compiler now use
saved graph parameter and surface inputs when supplied. Explicit named inputs
take precedence over built-in material parameters and UV names; missing named
inputs retain the existing built-in behavior, while missing or mistyped
surface inputs fail explicitly. Dynamic bound inputs lower to existing packet
constant instructions, so the CPU evaluator, viewport packet and bake use
the same captured values without a new shader ABI. Preparation does not
require a mesh UV for a graph-only UV parameter that is explicitly bound.

No builds, tests, save/reload, viewport execution or bakes were run. Before
integration check input editing/history, stale pins, built-in overrides, bound
UVs, missing surface data, source variant behavior, packet and bake digests,
recompilation after edits and offline-render agreement. Roll back both
authoring evaluators and the graph-only UV selection adjustment together.
Rejected: silently ignoring a saved graph input or inventing missing surface
data.

## Transformed normal-map tangent frames

The authoring CPU evaluator and viewport shader now orient base and clearcoat
normal samples using the inverse UV Jacobian, including rotation and reflected
scales. They reject singular or badly conditioned transforms rather than
inventing a tangent direction. The CPU bake identity is version 3 and packets
with normal maps carry a new semantic identity domain so previous cached results
cannot masquerade as results from the changed tangent convention. Packet layout
is unchanged. The companion VANTA worktree implements the corresponding material
binding, ray and shader path and clearcoat graph lowering.

This uses the available normalized mesh tangent frame; it does not manufacture
independent tangent frames for multiple UV sets or reconstruct the original UV
metric. No builds, shader compilation, tests, bakes, imports or GPU execution
were run. Before integration verify rotated and reflected patterns, normal Y
conventions, mirrored geometry, nonuniform scales, multiple UV sets, degenerate
transforms, cache invalidation and CPU/GPU/VANTA parity. Roll back the CPU and
both authoring shader changes together and restore explicit bridge refusal if
the convention cannot be validated. Rejected: transforming coordinates while
silently leaving normal directions in the old tangent frame.

## Transformed clearcoat normals and explicit export bake

The authoring compiler no longer blocks every rotated or scaled clearcoat
normal map: its existing CPU and shader paths already apply the normal UV
frame. Both base and clearcoat normal transforms now receive the existing
double-precision determinant check before compilation. GPU packet creation
also checks the narrowed float32 frame for underflow or a lost determinant,
and refuses it before publishing the packet. Normal maps using different UV
identities still require separate tangent frames and remain explicitly refused.

When the caller has explicitly enabled material baking, glTF export now uses
the existing high-precision or legacy bake path for a direct base/clearcoat
normal binding whose rotation, scale or channel mapping cannot be projected
under the conservative direct-export profile. Desktop and CLI describe this
additional use of the opt-in. The result is an approximation over one UV tile;
the export reports loss of editable transform and channel intent, and retains
the existing bake warning about resolution, sampling and mip behavior.
Two-UV bakes, singular normal frames, unrepresentable source data, and the
existing RGBA8 optical-map limit still fail explicitly. Direct export remains
strict because general glTF consumers may not apply the same tangent-frame
convention to transformed normal textures.

Changed for this entry: libs/production/src/authoring_material_surface.cpp,
libs/io/src/gltf_material.cpp, libs/io/include/carto/io/gltf_export.hpp,
apps/desktop/main.cpp and apps/cli/main.cpp. Existing dirty changes were kept.
Rollback the compiler guard adjustment, float32 frame validation, opt-in bake
selection and UI/help text together, without reverting surrounding work.
Rejected: silently exporting transformed normals as though every glTF consumer
shared Cartographer's tangent convention, or enabling lossy baking without
the caller's explicit bake option. No builds, tests, shader compilation, bake,
export/import, or GPU execution were run per instruction. Before integration,
cover clearcoat and base normal rotations, reflection, normal convention and
channel mappings, float underflow/determinant boundaries, map/graph variants,
UV and sampler limits, RGBA8/16 baking, glTF round trips and VANTA visual
agreement. The implementation and visual parity remain unverified.

## Higher-detail HDR lighting tier

Radiance HDR import now offers an explicit ultra tier retaining up to a
1024x512 solid-angle-filtered linear source grid. Presentation catalog v8
stores grids above 512x256; existing v5-v7 serialization is retained for
smaller grids, and older readers should reject v8. The v8 catalog has a 64 MiB
serialized bound; full project and journal limits still apply separately and
may reject a large edit. No existing project is migrated by this source change.

The existing seven-level environment atlas can now be compiled at 1024 pixels
wide, with the same dynamic atlas-coordinate shader layout. Source size selects
the default; a viewport request and desktop control can select another tier.
The new request budget bounds logical atlas bytes, estimated prefilter sample
work, and native replacement's old atlas plus candidate and upload payload.
The default 1024-wide atlas payload is 18,071,552 bytes (about 17.2 MiB).
These are logical limits, not measured GPU allocation, total CPU memory or
frame time; source pixels, serialized catalog copies, driver overhead, and
other renderer resources remain outside those numbers. Source upsampling does
not recreate detail absent from the imported grid. The CPU prefilter remains
synchronous and may take substantial time at the new tier.

Changed for this entry: libs/assets/{include/carto/assets/hdr_environment.hpp,
src/hdr_environment.cpp}, libs/project/{include/carto/project/presentation_catalog.hpp,
src/presentation_catalog.cpp,src/project.cpp}, libs/production/{include/carto/production/
authoring_environment.hpp,include/carto/production/authoring_viewport.hpp,
src/authoring_environment.cpp,src/authoring_viewport.cpp},
libs/d3d12/src/authoring_viewport.cpp, apps/desktop/main.cpp and
apps/cli/authoring_review.cpp. Existing dirty work was preserved. Roll back
the tier, v8 parsing/writing and size bounds, derived-atlas budgets, quality
selection and UI together, while retaining any saved v8 data until it is
explicitly converted with a compatible reader. Rejected: silently downsampling
an explicitly selected higher tier or claiming logical bytes are driver
measurements. No builds, tests, import/save/reload, shader compilation, GPU
execution, or visual review were run per instruction. Before integration,
check v5-v8 compatibility and round trips, journal and project size rejection,
streaming/non-streaming RGBE decode and color parity, atlas sample/work and
replacement budgets, quality switching/caching, GPU upload layout, memory and
wall time on the target device, and matched reflection captures. This is
unverified source work.

## Durable journal limits for large presentation edits

The journal append path now checks the projected file size, including the
header and record newline, and the next entry count under its existing writer
lock before creating the uncertainty marker or writing a record. Previously an
append could succeed while pushing the file or entry count beyond the same
reader's configured limit, making subsequent mutation and recovery reads fail.
An over-limit append now returns a diagnostic and the existing application
command rollback path remains responsible for restoring the edit.

The application journal snapshot allowance now follows the configured project
text limit, with separate bounded space for the attribution envelope and the
hex-encoded record overhead. Its file budget remains at least 1 GiB and rises
when an explicitly larger project text cap requires room for two maximum-size
records. Mutations and initial journal snapshots refuse a serialized document
larger than the project reader's configured limit. This corrects the earlier
handoff's 64 MiB journal suggestion: the application previously configured a
128 MiB payload, while the journal library's default is 64 MiB.

Changed for this entry: `libs/journal/src/journal.cpp`,
`libs/application/src/application.cpp` and this handoff. The existing journal
format, attribution, revision and hash chain are unchanged. A full journal is
now rejected before an unreadable record is appended; no automatic truncation,
compaction or history deletion was added. Large configured limits can still
consume substantial memory because the journal reader and writer materialize
records and history, and the separate source-blob inventory retains its lower
history scan bound. Roll back the append admission and application limit
calculation together if necessary; preserve all existing journal files.
Rejected: bypassing durable journaling, silently truncating history, or
raising the payload without accounting for its hex envelope and reader limit.
No builds, tests, save/reload, recovery or runtime execution were run per
instruction. Before integration, exercise exact byte/entry boundaries, header
and newline accounting, append rollback, recovery, concurrent writer leases,
all supported project-size configurations, old journals, large HDR edits,
memory peaks and the bounded source-blob inventory. This is unverified source.

The same source pass also adds a schema-specific presentation catalog size
check at `ProjectDocument::set_presentation_catalog`. The selected limit
matches the writer's environment-height version choice and the reader's
8/16/64 MiB bounds. This prevents a structurally valid but oversized catalog
from being published into a project that its reader would refuse. It changes
`libs/project/include/carto/project/presentation_catalog.hpp`,
`libs/project/src/presentation_catalog.cpp` and `libs/project/src/project.cpp`;
roll back the exposed limit helper and setter admission together if required.
The check serializes the catalog and is not a measured peak-memory bound.
No tests, builds or save/reload execution were run. Verify each version's
boundary, history/undo behavior and existing catalog compatibility before
integration.
