# Biological authoring boundary

`carto_biological` is the public source-authoring layer for the production-to-
biological continuation. It binds the same revision/digest discipline used by
Cartographer's existing production, scientific, kinematic, and representation
libraries into one bounded document without making Cartographer a biological
runtime.

The document contains:

- `FieldRecord` for orientation, density, strand, weave, feather, granular,
  tissue, skin, injury-overlay, morphology, and biomechanics fields. A field
  names its domain, coordinate frame, value representation, stable seed,
  sample count, coverage relationship, and content digest.
- `StructureRecord` for organism, anatomical, tissue, integument, appendage,
  garment, and surface identities. A structure may correspond to a public
  `KinematicGraph` joint only when the exact graph digest is present.
- `AttachmentRecord` for origin/insertion, containment, contact, overlay, and
  continuation relationships. It carries semantic anchors and evidence, not
  current pose or force state.
- `LayerRecord` for composable microstructure, strand, weave, feather,
  granular, anatomy, tissue, skin, organ, injury-overlay, growth, species, and
  biomechanics layers.
- `StageRecord` for authored morphology stages. It is not a game history or a
  current injury state.
- `RepresentationFamily` for hero, close, gameplay, crowd, and distant
  products. Each product retains a continuity identity and digest-bound
  correspondence to authored layers.

The canonical text format is deterministic and bounded. `validate()` checks
all local values, references, parent cycles, cross-layer correspondence, and
representation continuity. `canonical_digest()` is available only after that
validation succeeds. `verify_reimport_continuity()` rejects source identity
regressions and removal of previously authored identities. A prepared
publication is admitted only when its source and canonical authoring digest
still match the current document.

Schema 2 optionally carries an explicit `EllipsoidProxyProfile` per supported
structure. The clean-room `compile_ellipsoid_proxy()` operation emits an
editable closed mesh within a fixed tessellation budget, with a digest bound to
the exact canonical document and source identity/revision. Product validation
recompiles against the source and rejects stale or modified meshes. These are
coarse geometric proxies only; no anatomy is inferred from semantic labels or
opaque geometry digests, and compilation does not place geometry into a scene.
Schema 1 remains readable and migrates without generated profile data.

`ApplicationSession` admits source updates through a human-only, project-revision-
checked command with journal history and monotonic undo/redo revisions. Source
reads and proxy previews require the captured project revision; preview validates
the payload digest and returns a source-bound product without mutating project,
scene, or history state. The CONDITION workbench exposes a bounded morphology
panel to create or revise source records and preview their coarse proxy
wireframes. Native-authored source identity digests are computed from the
canonical serialized payload with the digest field cleared. Preview remains
non-committing. A separate human-only scene-materialization action requires the
same captured project revision, source revision, exact canonical payload digest,
structure identity, and proxy product digest returned by preview. It recompiles
the proxy before creating an editable scene mesh through the normal project
command/history path. The persisted instance receipt binds the exact source
snapshot, compiler product digest, scene object, and mesh asset. Duplicating an
instance preserves the same receipt lineage; undo/redo and `.carto` save/reopen
keep object and receipt changes atomic. Schema 26 requires its proxy receipt
table and refuses omission or tampering rather than reconstructing provenance.
The receipt describes the materialized base proxy. Subsequent SculptStack edits
remain separate project-authored data and do not rewrite the biological receipt.
The public viewport continues to show the base mesh; private evaluation is not
part of this public authoring contract.

`BiologicalProviderRequest` and `BiologicalProviderResult` bind an external
artifact to the exact authoring source identity, request digest, and a caller
output budget. `validate_biological_provider_result()` is read-only: a stale
source or mismatched request is refused, and an accepted artifact is not
attached to authored fields or published into the project. This establishes a
request/result contract only; it does not execute providers or render spatial
fields.
The artifact retrieval, digest check, and human-only apply boundary are defined
in `docs/architecture/biological-provider-handoff.md`.

`render_scalar_field_preview()` accepts only a content-addressed `CBF32LE1`
blob for a scalar statistical-shading field. The blob contains an exact sample
count and finite float32 values within the authored bounds. It produces a
bounded one-row grayscale raster in sample order, labelled
`DERIVED FIELD PREVIEW - indexed scalar samples; not spatial truth`. The result
binds the source revision, canonical authoring digest, field identity, blob
digest, pixels, and preview digest; validation recompiles against the current
document and exact blob. The operation does not write to the document, infer
sample positions, render geometry, or claim biological correctness. Missing,
stale, malformed, unsupported, non-finite, out-of-range, and over-budget data
are refused rather than replaced with fallback values.

## Layered fur textures

`bake_fur_coat_texture()` rasterizes authored UV strand paths for a dense
underfur layer and a separate guard-hair layer. Both layers bind to the same
surface owner and exact authoring digest. A path has explicit root and tip
widths and colors. The bake resolves overlapping segments of each path as
one strand, blends the strands back to front in stable ID order, then
composites guard hair over underfur and optional skin in linear light.
The three outputs use sRGB color bytes and straight linear alpha.

Supply UV paths already split at seams and a surface geometry digest
matching the owner record. The caller owns strand-to-chart placement and
the skin texture. The receipt binds the source, all strand inputs, optional
skin bytes and all three output textures. Extent, segment and texel-visit
limits reject oversized requests before publication. The CPU bake adds
color and coverage to the coat. Lighting, strand normals and physical
occlusion require downstream authoring or rendering work.

The source additions are `libs/biological/include/carto/biological/fur_coat_texture.hpp`,
`libs/biological/src/fur_coat_texture.cpp`, the biological CMake target,
and this ledger. The bake returns buffers through the public C++ API.
No tests, builds or visual runs
were performed. Integration should compare separate and composite
outputs, verify source pins, UV seams, opacity and color handling, and
exercise stale, degenerate and over-budget inputs. Remove the source
pair and target entry together for rollback. Combining both layers
into one source field and baking lighting into the color map were rejected.

The application can review and apply the composite through the material
catalog. Review binds the full output, project, mesh revision, region,
material revision and UV set. Apply requires a saved project, a human
action and a justification. It bakes again against the current source,
retains the strands, optional skin, justification and three textures as
managed blobs, then creates a material for the selected mesh region.
The original material stays available for other regions. All visible
instances of the mesh use its updated assignment, and a locked or hidden
instance blocks the edit. Opaque materials require an opaque composite.

The material path updates the application action and texturing source,
UI operation tracking, and the catalog's generated-texture lineage.
The package dependency collector uses that lineage to retain the input
and justification bytes. Undo restores the prior assignment and catalog;
an interrupted write can leave unreferenced blobs for normal cleanup.
The desktop Material panel opens a bounded `.cfur` file produced by
`encode_fur_coat_guides`. CFUR1 stores the canonical guide bytes retained
with the texture, including two ordered layer IDs, canvas extent, the
biological source and mesh snapshot digests, and the skin-pixel digest.
A skin-dependent file requires matching decoded sRGB RGBA8 pixels at the
same extent. CFUR1 review requires a unique project biological source and pins the selected
mesh, region, material and UV set. It also verifies that baking reproduces
the original guide bytes. The panel displays sampled underfur, guard hair
and composite UV views before the human can apply the result. Hovering an
overview shows a magnified crop of up to 25 by 25 baked texels and the
exact RGBA8 values at the pointer. The crop reads the selected layer
directly and does not resample or change the review.

The same Material panel can start a session-local artistic draft from the
selected mesh and UV set. The application checks the exact mesh digest and
coverage within tile 1001. Artists can also opt into two existing ordered fur
layers from the source selected in Biological authoring. Drag from root to tip to
author a tapered guide in either layer. The canvas can overlay a current UV
inspection and shows the latest guides in each layer. An optional matching-size
skin provides the base. A draft can explicitly take skin from the selected
direct material's saved color or base-color texture. Review validates the draft and uses the
human-only Apply action, which retains the exact guides and skin pixels in
the material's source lineage. A change to the mesh revision prevents
reuse of the draft.

CFUR2 records an artist-authored coat with an exact mesh snapshot and UV set,
two ordered compositing layers, paths and an optional skin digest. Its
biological source slot is empty. Opening a CFUR2 guide locks the recorded UV
set, and review must reproduce the guide digest against the current mesh.
The canvas provides an outline for manual chart placement. The in-progress
draft lives in the session until review and Apply.

The desktop keeps up to 512 pointer samples from one freehand guide and
reduces them to the existing 64-point guide limit. The root and release
point stay fixed. Reduction retains turns outside a one-pixel canvas
tolerance, including reversals along a straight path. A stroke exceeding
the fit budget or leaving the canvas is refused as a whole. An existing
review is invalidated only when a guide is added or removed.

This changes `apps/desktop/main.cpp` and `apps/desktop/studio_fur_guide_stroke.hpp`.
The canonical guide codec and human Apply gate stay in place. Pointer
sampling depends on UI frame rate, and the screen-space tolerance can
remove details at small canvas sizes. The UV outline and region mask still
provide chart and coverage checks. Integration should exercise short and
long strokes, tight turns, doubling back, release near the previous
sample, pointer cancellation, stale drafts, and review/Apply parity.
No tests or builds ran. Rollback restores the original desktop stroke
capture. Saved guide files remain readable.

**Keep guides on one UV chart** checks a new guide against the current
saved mesh inspection. It finds the root's chart, clips each fitted segment
against the inspected UV triangles, and checks that their intervals cover
the segment. A crossing through an unfilled gap or overlapping chart
refuses the whole guide. This also catches cuts across a concave boundary
introduced by stroke fitting. The Material canvas can run the existing
saved-project inspection for the coat's UV set.

This changes `apps/desktop/main.cpp` and `apps/desktop/studio_fur_guide_chart.hpp`.
The check is enabled by default when there is a current inspection and can
be turned off for manual editing. It covers the centerline. The bake's
existing coverage, overlap and human Apply checks still handle strand
width, imported guide files and material assignments. The release-time
check can scan every inspected triangle for each segment. Integration
should cover contiguous triangles, reversed UV winding, duplicated seams,
overlaps and gaps, near-edge endpoints, large UV sets and stale inspection.
No tests or builds ran. Rollback removes the chart control and helper.

**Save fur guides** writes the existing CFUR format once both draft layers
contain guides. The desktop stages and flushes a sibling file before replacing
the chosen destination through the file picker's overwrite flow. A `.cfur`
records the external skin digest when one is selected. The artist supplies those
pixels separately or reselects saved material skin when editing after reopen.
The file carries the guide inputs. Relief strength, gutter and other material
review settings remain part of Material review and Apply.

**Edit a copy on selected mesh** reuses the draft's existing application
validation. The selected mesh must reproduce the saved surface digest, and
biological guides must resolve to one matching authored source. CFUR2 also
requires its recorded UV set. The original file remains intact while editing.
Opening a file for ordinary review still pins its original bytes.

This changes `apps/desktop/main.cpp` and the work queue and documentation.
Both CFUR formats retain their existing bounds and serialization. The save
cannot checkpoint a single-layer draft, and an imported layer beyond the
desktop authoring limit must be shortened before appending. Integration
should cover save and overwrite failure, both formats, wrong mesh and source,
loaded skin with and without pixels, and stale draft export. No tests or
builds ran. Remove the save and editable-copy controls and the file writer to
roll back the change. The existing decoder still opens the exported files.

Using the saved material base color samples its managed texture on the coat
canvas with the material's transform, sampler, channel mapping, color
interpretation and base-color factor. The texture must use the coat UV set.
The bake stores straight sRGB RGBA8, with full skin alpha for opaque
materials. Review and Apply each use the same saved material basis.
Textured skin lineage retains the original texture, derived skin and the
receipt containing the reviewed output digests. A base color outside the
representable range is refused. Changing the capture resolution can move
the sampled mip level and alter fine texture detail.

The change updates the production material sampler, application fur review
and Apply, the Material control and the catalog's lineage reader. Native
integration still needs transformed textures, sampler/address modes, channel
and alpha handling, same-UV refusal, stale source, and package reopen checks.
For rollback, remove the material-skin capture path and keep its optional
lineage keys readable for existing applied coats.

**Compare coat on mesh** renders the original and reviewed materials together
from the admitted bake. The first comparison loads the saved textures and
stages the exact reviewed PNGs in a private scene copy. A new angle or
framing uses those same inputs and their prepared mips. Both views use the
same CPU camera, lighting, and display settings. Azimuth and elevation are adjustable.
Region framing tightens the composition around the selected faces while
keeping the rest of the scene available for occlusion. The viewer marks a
region hidden when its face IDs cover no pixels in that view. It refuses
when the selected region is hidden in both. The original single-view API
continues to frame the whole mesh and require a visible region.

Each 256 by 256 image is displayed as a sampled thumbnail. The two images
sit side by side in a wide Material panel and stack in a narrow one. They
show pixel-matched, magnified crops of both original renders when the
pointer is over either thumbnail. The crops use the render pixels directly
and mark the same sample. This hover view adds no render, project write,
or material change. Rollback removes the thumbnail hover and crop drawing.
Native visual acceptance and edge hover checks remain open. The images
use the editable pose and the CPU renderer's material limits. The reviewed
material and texture assignments exist only in memory and use the same
bindings as Apply. Rendering both views synchronously can take time in a
complex scene. This changes `apps/desktop/main.cpp`,
`libs/application/include/carto/application/application.hpp`,
`libs/application/src/material_texturing.cpp` and the work queue and
documentation. Integration should check camera/exposure parity, region and
whole-mesh framing, occlusion and alpha changes, retained maps, and absent
project or blob writes. No tests or builds ran. Rollback restores the
single-view Material control and removes the comparison API and framing
options.

The desktop orbit review keeps one admitted bake, the original texture
snapshot and a private coated scene with its own texture snapshot. Project
identity, path, generation and revision gate reuse on every comparison.
Camera changes preserve the exact input PNGs, while scene edits require a
new review. The existing digest-based API rebuilds and checks from live
sources. Apply also rechecks the source and review digest through the
existing human-admitted transaction and journal.

Changed the application review and comparison API, Material panel, and
authoring fixture. Source cases cover same-angle image parity against the
fresh path, a retained view after its admitted texture goes offline, and
refusal across sessions or after a project edit. Builds, tests, performance
and visual checks are pending. The comparison retains bounded texture
caches and a private scene until the review is dropped, so persistent
memory can increase. Revert the orbit review API and panel changes together
to restore the fresh comparison path. Trusting caller-supplied pixels was
rejected. Project, texture and published asset formats are preserved.

An optional **Strand relief strength** now derives tangent-space shading
from the strand bake. It accumulates the rounded profiles of underfur and
guard hair in layer order and converts their local slopes to a normal map.
At a region boundary the slope uses covered neighbors. Existing tangent
normals are sampled with their authored binding, scale and convention,
then combined with the detail. The relief map uses linear RGBA8 and
positive Y and appears in both the UV inspection and the mesh preview.
Apply binds the same relief and retains the source normal and sampled
base when present. A zero strength keeps prior bake bytes and bindings.

This changes the biological raster, production material sampler, fur
review and Apply, the preview panel and managed texture lineage. Guides
keep their existing CFUR byte layouts. The relief is a texture-scale
shading approximation. Strand silhouette, fiber-scale scattering and
physical occlusion remain separate tasks. Sampling and requantizing old
normals can change their finest detail. Integration needs tangent and
bitangent orientation checks on mirrored UVs, original-normal
compositing, mask boundaries, preview/Apply parity, retention and reopen.
Remove the relief controls, bake extension and bindings together for
rollback, preserving support for the lineage keys of applied coats.

**Separate strand relief by layer** gives underfur and guard hairs independent
strengths. The bake weights each layer's rounded profiles before computing
slopes. Guard-hair coverage still reduces the visible underfur contribution.
With both values zero, the original material normal stays in use. The shared
control keeps its prior calculation. Diffuse color, coverage, and roughness
use their existing paths.

The bake digest and retained receipt include both layer settings. The mesh
preview and human Apply use the same normal bytes and combine them with the
original sampled normal when present. Changed `apps/desktop/main.cpp`, the
biological fur request and raster, the application request and material
texturing implementation, the work queue and this handoff. The CFUR guide
layout is unchanged. The normal map remains quantized and approximates strand
relief. No builds, tests or visual checks ran. Integration should compare the
shared mode, isolated strengths, overlapping layer masks, zero strengths,
sampled base normals, gutter, reprojection and exact review/Apply parity.
Rollback removes the independent setting, tagged bake extension and receipt
entry. Applying extra height from hidden underfur was rejected.

**Layered fur roughness** lets guard hairs and underfur carry distinct
roughness values in the same reviewed UV material. The bake weights the
roughness by visible layer coverage, with guard hair in front. The original
material contributes in proportion to the skin visible beneath the fur.
Fur coverage has zero metallic contribution. The original material's
texture transforms, sampling, channel mapping and scalar factors supply the
base response. Preview and Apply use the same packed linear G/B texture,
including the UV gutter when enabled. The Roughness preview shows the
actual green channel in grayscale.

The review binds both controls, the original texture when present, and
the sampled base and produced texture hashes. Apply retains that evidence
in the existing catalog command and managed texture lineage. This changes
`apps/desktop/main.cpp`, `libs/application/include/carto/application/application.hpp`,
`libs/application/src/material_texturing.cpp`,
`libs/production/include/carto/production/authoring_material.hpp`,
`libs/production/src/authoring_material_surface.cpp`,
`libs/project/src/material_catalog.cpp` and the work queue and documentation.
The approximation linearly blends perceptual roughness and quantizes it
to eight bits. Fiber scattering and grazing-angle sheen require a separate
shading model. Integration should check uncovered skin, layer overlap,
transparent edges, transformed source maps, packed channels, staleness,
preview/Apply parity and package reopen. No tests or builds ran. Rollback
removes the optional controls and generated binding. Material history
can restore the original binding, and retained lineage keys remain readable.

**UV gutter** lets the artist extend the final composite and relief normal
by up to 64 texels outside the reviewed coverage. The same nearest covered
texel supplies both maps. The fill copies all channels, including opacity,
and stops at the tile border. Generated maps use a linear clamp-to-edge
sampler when the gutter is enabled. The original underfur and guard layers
keep their clipped pixels. The review digest and retained receipt bind the
radius, sampling policy, and final map hashes. The UV and on-mesh previews
use the same maps as Apply. Zero keeps the previous pixels and sampler.

The fill uses the existing CPU bake's fixed-order traversal. Coverage
remains based on texel centers. With a gutter enabled, the bake also
rasterizes nearby faces outside the reviewed region. Their uncovered
texels block gutter fill for the composite, relief, and packed roughness.
The selected region keeps its original pixels where the two masks overlap.
Tight packing, sub-texel features, repeating textures, and coarse mip
levels still need native filtering review.
Integration should check original typed-padding byte parity, tile borders,
deterministic ties, transparent edges, sampler reuse, stale review, undo,
package reopen and mesh preview/Apply agreement. No tests or builds ran.
Rollback removes the gutter control, review extension and sampler binding
and restores the typed traversal inline if the shared helper is removed.
Already adopted coats can be reverted through material history, and
existing generated maps and sampler records remain loadable.

The protected gutter carries a `fur-clamped-gutter-v2` review and receipt
marker. Existing v1 material bindings remain readable. Rollback restores
the previous gutter policy for new reviews. Regression cases cover a
neighbor crossing the tile border, protected texels, barrier traversal,
and malformed coverage. No builds or tests ran for this change.

Material review rasterizes the assigned faces into a binary UV coverage
image using the same texel centers and edge convention as CPU baking.
Underfur and guard hair are clipped to covered texels, and the skin remains
under the coat. The Material preview displays the exact coverage image.
Review rejects missing authored faces, overlaps between selected faces at
sampled texels, and guides that produce no visible fur in the selected
region. The review digest binds the result and the mask. Apply retains
the mask as a managed blob with the guide and skin bytes.

For Material relief, the same raster also labels the covered texels with
their connected UV chart. Authored seam marks and UV discontinuities
constrain chart connectivity. The relief gradient uses heights on the
same chart, so adjacent pixels from another chart do not introduce a
false ridge. The generated normal changes with the chart policy while the
guide bytes, base color and separate fur layers retain their encoding.
Review and Apply bind the same gradient policy. The chart pass requires
bounded, manifold UV topology with valid seam attributes. Old material
records remain readable. Rollback removes the optional chart labels and
returns new bakes to their previous gradient. No builds or tests ran.

The guide canvas uses tile 1001 when the UV set also has faces in other
tiles. Material review requires every compiled triangle of the selected
region to fit tile 1001 and refuses a region that would be only partly
covered. Other regions may use other tiles. The review still binds the
complete mesh snapshot and uses the same mask for preview and Apply.
Integration should check a multi-tile mesh with distinct regions and an
assignment spanning two tiles. No builds or tests ran. Rollback restores
the whole-mesh tile restriction and the previous face-mask admission.

This changes the production face-coverage raster, the optional mask in
the biological bake, Material review and Apply, the preview, and the
material-catalog lineage reader. CFUR1 and CFUR2 guide bytes remain
compatible and pure bakes without a coverage image keep their previous
behavior. An existing Material review must be regenerated against the
new mask. This mask uses texel centers, so it can clip very thin features
at low resolution. It does not add mip padding or detect overlap between
texel centers. Integration needs region selection and mismatch checks,
shared-edge and overlapping UV cases, coverage-layer review, clipped hair
over opaque skin, and retained-mask package reopen. Roll back the
mask-producing path and preview together. Retain the lineage reader for
coverage blobs on existing applied coats.

This continuation changes `apps/desktop/main.cpp`, the fur guide codec,
and the application request and review. The codec preserves the existing
CFUR1 byte layout, with its UV set pinned during review. Older CFUR readers
cannot open CFUR2. The overview can miss fine strands. The crop shows the
source texels but neither view simulates the material on a model. No tests
or builds were run. Integration needs native visual review on a target
mesh, crop boundary and pointer alignment checks, draft gesture cancellation,
different mesh and UV selection, guide and skin mismatch tests,
stale selection and project changes, shared material behavior, undo,
reopen and package retention. Roll back the desktop controls, optional
file pins and codec entry points together. Keep the original typed
application bake and the retained guide byte layout for existing projects.
The draft's additional source changes are the Material canvas,
`ApplicationSession::begin_fur_coat_guides`, and the shared fur layer
and surface validator. Roll those back together to remove draft authoring.
To remove only artist mode, roll back its desktop and application branches
and keep the CFUR2 decoder available for previously retained guides. The
sealed texture and exact skin bytes remain the material's durable inputs.

### Fur stream brush

**Paint fur streams** adds 2 to 32 candidate fibers from one root-to-tip
stroke on the selected layer. Fiber length and spread are in coat texels.
Roots are distributed along the stroke and each fiber follows the changing
tangent with varied length, width, drift and opacity. Accepted paths get
ordered strand IDs and save as ordinary CFUR guides. **Remove last stroke**
removes the batch during the draft session. Reopened guides retain their
paths and styles. Each saved fiber can be removed individually after reopen.

The brush requires a current saved UV inspection. It refuses a centerline
through a UV gap, seam or overlap with another chart. Fibers must fit the
same chart and tile, and the panel reports how many candidates were
accepted. Chart scans and guide capacity have explicit bounds. The
brush adds texture relief and color.

Changed source is `apps/desktop/main.cpp`,
`apps/desktop/studio_fur_guide_stroke.hpp` and
`apps/desktop/studio_fur_guide_chart.hpp`. A draft edit clears the previous
review and justification. The existing review, region mask, material
Apply and project history paths still govern publication. No tests or
builds ran. Integration should inspect curved strokes on a non-square
texture, seam and stacked charts, partial acceptance on narrow charts,
both layers, full guide budgets, batch removal, save and reopen, stale
review refusal, and coat appearance on the mesh. A brush that duplicated
the entire stroke for every fiber was rejected. Roll back the brush UI,
its draft stroke history, and its two helper changes together. Saved
strands still use the existing format.

#### Stream footprint clearance

Each stream fiber now checks its tapered raster footprint against nearby
triangles from other UV charts, including charts that share a material
region. The desktop check and rasterizer share the width-to-radius formula,
including the half-texel antialias ramp. Per segment, the width at its start
bounds the footprint before the triangle clearance check in coat texels.
The accepted subset still saves as ordinary CFUR guides and uses the
existing material-region coverage. Draft strokes with wide roots or sharp
turns can be refused conservatively. Downstream filtering and mip bleed
still depend on UV packing, and imported guides keep their existing path.

Changed files are `apps/desktop/main.cpp`,
`apps/desktop/studio_fur_guide_chart.hpp`,
`libs/biological/include/carto/biological/fur_coat_texture.hpp`,
`libs/biological/src/fur_coat_texture.cpp`, this document and the work
queue. The existing clearance work bound and review and Apply gates
still govern the result. No tests or builds ran. Integration should
cover a centerline that clears an adjacent chart while its root radius
touches it, a tapered tip that fits, non-square texture extents, seam
contact and degenerate triangles, and unchanged raster bytes for existing
guides. Roll back the stream-only argument and clearance calculation
together with the shared radius extraction. Rejected clipping fibers
silently or changing the saved guide format.

#### Edit guide knots

In Material, **Edit guides** selects any strand by layer and any
root-to-tip point by position in that strand. The UV canvas highlights the
selection and shows the proposed path under the pointer. Releasing inside
the canvas accepts a move only for the same draft selection and project
revision. A saved UV inspection supplies the original root chart. The
whole edited path and its tapered footprint must pass the existing chart
check, including adjacent chart clearance. A move replaces one path point
and clears the previous review and justification.

Source changes are in `apps/desktop/main.cpp` and
`apps/desktop/studio_fur_guide_chart.hpp`. Strand IDs, layer order, width,
color, stroke grouping and CFUR encoding are preserved. Publication still
uses explicit review and human Apply. The move can refuse a wide existing
guide near a seam, and an ambiguous old root needs to be repainted. Silent
clipping was rejected because it would change the requested strand. No
tests or builds ran. Integration should exercise root, shaft and tip moves
in both layers, reopening a draft, seam and stacked-chart refusal, pointer
release outside the canvas, selection or revision change during a move,
review invalidation and artifact reopen. Rollback removes the edit mode and
returns the extracted root lookup to the stream chart helper. Saved guide
files remain readable.

#### Restyle a guide in either coat layer

**Selected guide width and color** stages the root and tip widths, opacity,
and linear RGB endpoints of the selected underfur or guard-hair strand.
**Update selected guide** validates the staged values. Width changes also
require the current saved UV inspection and clearance for the full tapered
footprint. Color and opacity edits can be accepted from the bound draft
without a chart inspection because they do not change strand geometry.
Rejection and discard leave the accepted guide and current review intact.
A successful update clears the reviewed bake and justification.

Changed `apps/desktop/main.cpp`,
`libs/biological/{include/carto/biological/fur_coat_texture.hpp,src/fur_coat_texture.cpp}`,
the work queue and this handoff. The existing codec supplies the width limit.
Strand IDs, order, paths, stroke grouping, CFUR encoding, and human review
and publication remain in place. Width changes can refuse old guides with
ambiguous roots or footprints that cross into adjacent charts. No tests,
builds or visual interaction ran. Integration should check both layers,
reopened guides, independent color edits, non-square texture extents,
invalid tapers and non-finite controls, chart refusal, discard, selection
changes, rebake and CFUR reopen. Rollback removes the style draft and controls
and returns the width constant to the codec implementation. Silent width
clipping and editing the published material directly were rejected.

#### Remove an individual draft guide

**Remove selected guide from draft** removes one strand in the active layer.
Surviving guides keep their IDs and order. For newly painted strokes, the
draft updates the group size so a later **Remove last stroke** still removes
the correct fibers. Reopened CFUR guides have no saved stroke membership and
remain individually removable. A successful removal clears the prior bake
review, justification, knot move and staged style for that guide.

Changed `apps/desktop/main.cpp`, `apps/desktop/studio_fur_guide_stroke.hpp`,
the work queue and this handoff. Changes affect the editable draft; the
saved guides and applied material still use their existing publication paths.
Tests, builds and native interaction were deferred. Integration should check
single and multi-fiber strokes, mixed imported and locally painted guides,
first and last removal, subsequent stroke removal and same-layer repaint.
No draft undo stack was added. Rollback removes the selected-guide action
and group accounting helper. Dropping the entire containing stroke or
renumbering surviving fibers was rejected.

#### Preserve painted strokes in editable guide files

Save writes CFUR3 when either coat layer has painted stroke groups. The
file records the existing source mode and each layer's ordered group sizes.
These cover a suffix of its strand list, so imported fibers keep their
positions and identities. Reopening restores groups before the draft can
be edited. **Remove last stroke** removes the saved group and individual
guide removal updates the group without renumbering its other fibers.

Changed `fur_coat_texture.hpp/.cpp`, desktop `main.cpp` and the local queue.
The decoder still accepts CFUR1 and CFUR2, and bake lineage keeps its canonical
strand-only encoding. Revision checks, exact UV source binding, the guide file
size limit, transactional save and reviewed Apply remain in place. Existing
older Cartographer versions require the CFUR3 reader to open newly grouped
files. No builds, tests or native interaction were added or run. Integration
should cover both guide modes, mixed imported and painted fibers, uneven
layer groups, editing and re-saving, invalid suffix lengths and truncated
files. Rollback disables CFUR3 writes while retaining reads for existing
saved drafts. Inferring strokes from adjacent strand IDs was rejected because
the same ID sequence can describe several distinct gestures. RegOS,
IDA_Training, hidden_canopy_bot and Ask_IDA are outside the changed contracts.

Tail deletion clears the pending knot, style and gesture state. Within an
open draft each repaint uses fresh strand IDs, even when the layer was
emptied. The next edit session starts from the IDs in its saved source.
This is a desktop change in `apps/desktop/main.cpp` with no codec change.
Integration should remove a saved tail group, repaint, and verify that
the removed IDs and pending edits do not reappear. No build or tests ran.
Rollback restores the previous draft ID allocation and edit-state handling.

#### Undo and redo accepted guide edits

The guide canvas can undo and redo an accepted paint stroke, guide or stroke
removal, knot move, or style update. History keeps the edited layer's strand
order, style and stroke groups. Restoring an edit focuses its layer and
clears the stale bake review and pending canvas edits. New edits clear redo.
Strand ID allocation continues forward even when an edit is undone.

Changed desktop `main.cpp` and `studio_fur_guide_stroke.hpp`. The session
keeps up to 32 snapshots and 32 MiB of copied guide data in each direction.
Oldest snapshots expire when a limit is reached. Guide files and Material
publication use the existing paths. No build, tests or native interaction ran.
Integration should undo across layers, redo grouping and styles, repaint after
undo, refuse an invalid edit while redo is available, and reopen a saved draft.
Large layers increase snapshot cost. Rollback removes the history and canvas
controls. Saving editor history in CFUR was rejected because the file already
preserves the accepted guide groups. RegOS, IDA_Training, hidden_canopy_bot and
Ask_IDA are outside the changed contracts.

#### Confine baked fur to each guide's UV chart

The Material review resolves each guide root against the selected region's
compiled UV triangles. Underfur and guard hair contribute color and relief
only on their root chart. Guides can taper out at a seam, and the same rule
applies to reopened guide files. The review refuses roots on multiple charts
or outside the selected region. It never guesses the chart from a nearby
texel. Existing guide bytes and published maps keep their formats.

Changed BakeGraph coverage and its tests, the biological fur rasterizer and
its tests, and the Material review and publication path. Chart assignments
use the existing raster work limit. The new receipt binds the chart policy
and output digest through the usual reviewed Apply action. No builds, tests
or native previews ran. Integration should review both layers on adjacent
islands, a shared chart edge, roots outside the selected region, old guide
reopen, and exact saved receipt and texture readback. Existing drafts with an
ambiguous root need a knot edit before rebaking. Rollback restores material-wide
coverage while retaining the existing receipt readers. Nearest-texel chart
inference was rejected because it can select the wrong side of a seam.

#### Publish 16-bit fur color and coverage

The coat baker keeps 16-bit sRGB color and straight alpha from its floating
underfur, guard hair and skin composite. The UV gutter copies those same
16-bit samples. Review binds the PNG digest, preview admits those bytes,
and Apply publishes them with both independent layer PNGs. Faint fibers
can survive below one RGBA8 alpha code. Skin sampling and compatibility
are described below.

Changed the biological rasterizer, Material review and Apply, and the
shared PNG writer entry point. The source fixture exercises a faint coat,
stale review refusal, human Apply and exact byte readback after reopen.
No builds, tests or rendered checks ran. Additional raster buffers and
PNG encoding increase review cost within the existing canvas limit.
Source edits and adoption still use the existing reviewed transaction.
Saved TGA coats and CFUR files remain readable. To roll back, revert the
review and publication change together. Scaling existing 8-bit samples to
16 bits would have kept the lost alpha values at zero and was rejected.
No new RegOS, IDA_Training, hidden_canopy_bot or Ask_IDA contract is involved.

#### Publish 16-bit fur material data

Fur review and Apply also share the exact linear RGBA16 PNGs for relief
normals, metallic-roughness, occlusion and strand direction. The baker samples
effective base maps at 16 bits using their existing channel mappings,
samplers and transforms. Roughness and occlusion use the 16-bit layer
coverage, and gutters copy the same high-precision pixels. The receipt binds
the reviewed PNGs and the archived effective base samples. Thumbnails use
8-bit display pixels. Existing guide files and saved 8-bit coats remain valid.

Changed the material sampler, fur rasterizer, occlusion reducer, review,
publication and the saved-coat fixture. Source cases cover faint relief and
occlusion, sub-byte direction strength, linear bindings, stale review refusal
and exact save/reopen bytes. Tests, builds, and rendered inspection remain
pending. Extra buffers and encoding time stay within the existing canvas
limits. Revert the review and Apply changes together to restore the prior
8-bit output path. Widening already-quantized data and sampling color maps as
linear data were rejected. Adoption still uses the existing human-reviewed
project transaction. No cross-product schema or promotion changes occurred.

#### Preserve skin precision and reopen painted guides

Fur review samples saved base color at 16 bits using the authored sampler,
UV transform, swizzle and factor. Imported 16-bit PNGs keep straight color and
alpha through the coat composite and the roughness weights. Apply archives
the exact sampled skin as PNG. CFUR records the digest of the decoded skin
samples, using big-endian sample bytes for RGBA16. An older guide can still
request the earlier RGBA8 decode of the same PNG by its exact digest. A
different extent or digest refuses. Painted guide review carries the saved
group counts so it can reproduce the original CFUR3 bytes.

Changed the desktop skin loader and guide review, material sampling and
Apply, biological bake and digest handling, and the save/reopen fixture.
The fixture covers dark skin samples, legacy digest matching, foreign digest
refusal, exact painted-guide replay and archived skin bytes. No tests,
builds or rendered checks ran. Holding and encoding high-precision skin
costs extra memory and time within the existing canvas limit. Existing
CFUR layouts, TGA skin and the human review and Apply transaction are
preserved. Revert the loader, review and publication changes together to
return to 8-bit sampling, and retain this revision for opening any new
16-bit skin-bound guide. Implicitly widening old samples or disregarding the
saved stroke groups was rejected.

#### Bake layered ambient occlusion

Fur Material can bake an ambient-occlusion map from the same underfur and
guard-hair coverage used for the coat color. Each layer has a separate
strength. A one-texel tent footprint softens the occlusion on the guide's
UV chart. Guard-hair coverage weights the underfur contribution at the
overlap. The result multiplies the effective skin occlusion sampled with
the source material's mapping, transform, sampler and strength. The
material reads the result through its existing ambient lighting path.

The preview includes the exact grayscale map and compares it on the mesh.
The reviewed Apply stores the map, sampled base, strengths, and source and
output digests with the existing project and material revision checks,
human justification, managed blobs, and catalog journal. Padding follows
the same reviewed face gutters as the other coat maps. Guide files and
texture formats retain their existing readers. The layer controls are
opt-in.

Changed the biological fur coverage API and rasterizer, production
authoring material sampler, application material review and publication
path, desktop Fur Material panel, the biological and authoring surface
fixtures, and the two ledgers. Source cases cover independent layer
strengths, preserved sampled base AO, chart boundaries, malformed inputs,
and source texture mapping. Builds, tests, desktop previews and Vanta
import were deferred. Integration should review visible indirect-light
changes, same-chart softness, gutter and mip boundaries, stale review
refusal, source digest and texture reopen, and native render parity.

The effect depends on texel density and the scene's ambient lighting.
The footprint models local coverage, so indirect darkening needs an
on-model check at the chosen texture resolution. Rollback uses the
existing material history to restore the previous assignment. Source
rollback removes the optional controls and baking path, and the
published maps remain ordinary material textures. Baking occlusion into
albedo was rejected because it would also darken directly lit fibers.

#### Bake a full 2K fur canvas

Fur guides, skin admission, and 16-bit color and material sampling now
accept 2,048 × 2,048. The strand rasterizer scans a conservative band on
each row and charges those candidates against the existing 32 million
visit budget. Layer order, actual distance tests and UV chart clipping are
preserved. Coat preview admits all generated PNGs in one snapshot, and the
authoring cache can retain 256 MiB of encoded high-precision sources.
The decoded-pixel and mip-cache limits retain their previous values.

The mesh tangent raster now accepts the full canvas when strand-aligned
highlights are enabled. Its four-float frames have a 64 MiB ceiling and
keep the existing triangle and raster work limits. Coverage reports an
allocation failure without publishing a result. The application releases
the tangent frames after the biological bake, and the bake releases the
direction accumulator after compositing. Frame interpolation, UV chart
boundaries and the reviewed texture inputs keep their existing behavior.

Changed fur rasterization and canvas limits, the source cache and preview
admission, and their regression fixtures. Source cases cover a 2K diagonal
coat, off-axis and past-tip pixels, 2K skin sampling, oversize refusal and
atomic multi-map snapshot admission. The tangent fixture covers the same
sheared frame at 2K, clear texels outside the region and refusal above the
tangent budget. Tests, builds, performance and visual inspection are
pending. A 2K square has four times the texels of a 1K square. It can
increase review time and memory, especially with every map enabled.
Revert both 2K commits together to restore the 1K limits. Saved 2K
guides require a reader with the new limits. Increasing the candidate
budget and substituting a simpler tangent frame were rejected. The human
review and Apply path and source schemas are preserved.

#### Bake strand-aligned highlights

**Strand-aligned highlights** in Fur Material gives underfur and guard hair
independent anisotropy strengths. The rasterizer takes the direction of the
strand segment that contributed each hit. It projects the UV derivative into
the viewport's mesh tangent frame at the texel, which accounts for stretched,
sheared, and mirrored charts. The existing root-chart restrictions and layer
order determine which hits contribute.

Each visible strand adds an axis weighted by coverage and strength. Opposite
directions reinforce the same axis. Equally strong orthogonal layers cancel
their directional stretch at the overlap. The uncovered portion of the
material keeps the resolved skin direction and strength. A mapped skin source
uses its authored sampler, mapping, rotation, and scalar strength. Scalar
skin anisotropy requires its original UV0 frame.

The result is linear RG direction and B strength. It supports the same UV
gutter as the other fur maps. The desktop exposes exact texel values and
on-mesh comparison. Human Apply publishes the same reviewed bytes through the
existing material transaction. Its receipt binds the layer settings, final
map, and resolved skin inputs. Disabling the feature preserves prior guide
identities and bake keys.

Changed the biological coat request and rasterizer, production face coverage
and material sampler, application fur request and review/publication, desktop
Fur Material panel, `tests/{biological_authoring,bake_graph,authoring_surface}_tests.cpp`,
and the two ledgers. Source fixtures cover opposite and crossed axes, preserved
skin, rotation into the mesh frame, rejection of a singular frame, and an
existing material map's angle and strength.

Builds, tests, shader execution, and rendered review were deferred. Integration
still needs a native and CPU side-by-side on the wolf, actual mip and seam
behavior, save/reopen and glTF round trip, and Vanta material admission. The
map carries one blended axis per texel. Fine crossings and sign changes can
lose highlight strength after filtering. Material history restores the prior
assignment. Source rollback removes the optional bake, tangent raster and UI
wiring, preserving the standard material reading path for published maps.
Baking highlight color into the coat and treating UV axes as surface axes were
rejected.

#### Preserve fur direction at smaller mip levels

The authoring material uses a dedicated linear mip semantic for an RG/B
anisotropy binding with the original channel order. Mip construction averages
the strength-weighted, doubled-angle axes. Opposite directions reinforce one
axis, perpendicular directions reduce its coherence, and pixels with no stable
direction contribute zero strength. Alpha is averaged independently. Level
zero and the original source digest still bind the authored pixels.

The mip algorithm and semantic travel together in the derived artifact and
cache key. Canonical RGBA8 and RGBA16 fur maps now use axis-aware mips. Mapped
authoring samples apply the channel mapping to each tap, blend the
strength-weighted axis through bilinear and trilinear filtering, and decode
the resulting angle modulo pi. The CPU fur raster and D3D12 preview use the
same math. Arbitrary channel swizzles still use ordinary stored mips, so changing
orientations can weaken highlights between stored samples on that path.
Explicit graph texture reads retain their raw-channel interpretation.

The D3D12 saved-scene renderer packs signed two-component moments into the
four bytes of its derived linear upload. Its sampler interpolates both
components before the shader resolves the lobe. Request and texture cache
identities advance to v43 and v7. The authored texture, glTF representation,
sampler settings, and material packet layout keep their existing formats.
Coverage preservation for the separate masked base-color map retains its
own policy.

Changed `libs/assets/include/carto/assets/{texture,texture_mip}.hpp`,
`libs/assets/src/texture_mip.cpp`, `libs/production/src/authoring_material_surface.cpp`,
`tests/texture_source_tests.cpp`, and the ledgers. The source fixture covers
opposite and crossed axes, an odd trailing texel, unchanged level zero, and
serialization. Builds, tests and rendered inspection were deferred. Compare
the wolf at varying distance and grazing angles after integration. Source
rollback restores ordinary data sampling and rebuilds affected mip caches.
Storing highlight color in the base-color texture was rejected.

The filtering continuation changes the authoring sampler, native upload and
shaders, RGBA16 reducer, and existing authoring, texture and saved-scene
fixtures. It covers reversal, perpendicular cancellation, sparse strength,
and cache refresh. Source and Git diff reviewed. Native shader compilation,
GPU interpolation precision, distance transitions and on-model review
remain for integration. Revert the v43 upload and shader together, then
restore the authoring sampler and RGBA16 reducer to recover the earlier
filter. Direct RGB averaging was rejected because equal reversed strands
could erase a coherent highlight.

At odd extents the 8-bit and 16-bit direction reducers now split source
texels by their overlap with each mip footprint. Each output accumulates
the strength-weighted axis and averages alpha independently. Cartographer
and VANTA's prepared importer use the same footprint boundaries. The exact
base pixels remain available for recooking. New Cartographer chains use
the v2 direction algorithm identity and verified v1 chains stay readable.

Changed the mip contract, reducer and source fixtures. Cases cover
fractional strength and separate alpha in all four neighbors of a 5-by-5
center strand, direction cancellation and the legacy RGBA8 digest.
Builds, tests and visual comparisons remain pending. Rebuilt mips can
shift highlights on odd extents, and cached v1 chains retain their prior
appearance until recooked. Rollback restores the prior reducer and
recooks from the original maps. Assigning each odd-boundary strand to one
footprint was rejected. Source maps and material bindings keep their
existing formats.

#### Keep cutout color stable as fur recedes

Masked-color mip v2 weights RGB by the uncorrected coverage of admitted
texels. Fractional overlap shares odd-size border texels between adjacent
footprints. Color reduction carries unquantized coverage so a sparse strand
keeps contributing below one alpha code. After filtering the full chain the
cooker adjusts each level's alpha against the material cutoff. Source pixels,
source digest and the serialized artifact layout stay intact. The reader still
admits verified v1 masked-color artifacts. New content uses the v2 identity
and digest.

The authoring surface uses v2 for masked color. Saved-scene RGBA8 textures
derive a view for each distinct effective cutoff used by a visible mask.
Opaque, blended, and level-zero bindings share the ordinary view. Runtime
vertex opacity and interpolation can change coverage relative to the
texture-only estimate.

Prepared scene exports carry the verified source texture bytes and material
policy. Vanta's prepared consumer now allocates separate derived texture views
for incompatible mask factors and cutoffs. Continuous bindings use the
ordinary chain. Both paths start from the same verified source texture bytes.
Prepared imports also carry the producer's base opacity, normal scale and
packed occlusion strength. Cross-engine render and reopen evidence remains
pending.

The native saved-scene loader compares coverage at the GPU's float precision.
This keeps a texel eligible when two distinct authored doubles narrow to the
same cutoff comparison in the shader. The code and boundary fixture live in
`libs/d3d12/src/scene_texture_views.hpp` and
`tests/d3d12_scene_renderer_tests.cpp`. Retain the verified source bytes and
render identity. To roll back the comparison, restore the prior threshold
calculation and regenerate the affected mips. The source fixture and native
render remain unrun. Applying the exact double calculation to the GPU-bound
texture was rejected because it could disagree with the admitted shader values.

Changed `libs/assets/include/carto/assets/texture_mip.hpp`,
`libs/assets/src/texture_mip.cpp`, `libs/d3d12/src/project_scene_textures.cpp`,
`tests/{texture_source,d3d12_scene_renderer}_tests.cpp` and the ledgers. Fixture
source covers unbiased tail color, sub-quantization coverage, odd footprints,
legacy artifact admission and a mixed saved-scene binding. Build, test
execution and visual checks are deferred. Inspect fur at multiple distances
and compare shared bindings after integration. To roll back, restore the v1
cook and saved-scene selection, then regenerate affected v2 derived artifacts.
Feeding corrected alpha into the next level and changing continuous RGB on
shared saved textures were rejected.

#### Separate mip views in native saved scenes

The native renderer binds the source texture ID and effective cutoff together.
The render graph, shadow pass and color pass resolve the same key. Scene
preparation can replace mip views after resolving graph opacity from the
validated level-zero image. A positive cutoff selects a cutout view and zero
selects ordinary color. A fully discarded mask can use any admitted view of
its bound source. Explicit single-texture caller inputs retain their existing
selection contract. Different views must share a verified source digest and
exact level zero. Missing, duplicate, unused and mismatched views fail closed.
The view key participates in the request and texture-cache identities.

Changed `libs/assets/{include/carto/assets/texture_mip.hpp,src/texture_mip.cpp}`,
`libs/d3d12/include/carto/d3d12/scene_renderer.hpp`,
`libs/d3d12/src/{scene_texture_views.hpp,project_scene_textures.cpp,project_scene_renderer.cpp,scene_renderer.cpp}`,
`tests/d3d12_scene_renderer_tests.cpp` and the work ledgers. The code retains
the saved project, source blob, compiled material and mip artifact formats.
The existing texture count and byte limits apply to derived views. Shared
textures can consume more memory when several active cutoffs require copies.
The fixtures cover opaque and masked sharing, two distinct masks, graph
opacity, level-zero sampling, missing and stale views, and native depth at a
forced mip. Builds and all fixtures remain unrun under the source-only
instruction. Native shadow and beauty capture acceptance remains pending.
Rollback restores the one-view loader and routing together, then recreates
the derived texture cache. Reusing an arbitrary cutoff and rewriting source
alpha were rejected. RegOS, IDA Training, Hidden Canopy Bot, Ask IDA, dataset,
training and promotion have no changes at this boundary.


#### Preserve the fur highlight frame in glTF

The RGBA16 material bake writes transmission, thickness and anisotropy
through the declared optical map array. The integrated baker still contained
a writer for two removed RGBA8 output members. Removing that writer restores
the declared bake paths. The RGBA8 path still refuses optical maps that
require the RGBA16 bake.

glTF and GLB export now require tangents for scalar, directly mapped and
baked anisotropy. Scalar anisotropy uses authored UV0, matching the Cartographer
viewport. A direction map uses its bound tangent UV set. The tangent set is
emitted as TEXCOORD_0. If a bake samples a different UV set, its maps keep
those coordinates through TEXCOORD_1. Base normals, clearcoat normals and
anisotropy must agree on the tangent UV set. A missing or invalid tangent
stream refuses export before publication.

Changed `libs/production/src/authoring_material_bake.cpp` and the glTF material
and mesh exporters in `libs/io/src`, plus this handoff and the roadmap. Git
checks passed. Builds, tests, rendering and reimport were deferred. Integration
should exercise scalar anisotropy with a second color UV set, directly mapped
fur, a texture-driven RGBA16 bake, a mirrored tangent chart, absent or
degenerate UV0, and conflicting tangent requirements. Saved projects and
material sources retain their existing formats. Export can now refuse a scene
that previously wrote anisotropy without the required frame. Roll back the
tangent projection separately from the obsolete bake-writer removal. Using
the color texture's UV axis as the fur axis was rejected.


#### Native saved-scene fur highlights

The D3D12 saved-scene renderer now loads the authored RG direction and B
strength map with the axis-preserving mip filter. The material map carries
its sampler and UV transform. Authored scalar anisotropy uses UV0. Mapped
anisotropy uses its own authored tangent UV set. Each object still needs
one shared tangent UV stream for normal and anisotropy maps. The normal map
uses its affine-derived frame. The shader transports the raw strand axes
with their original chart handedness to the mapped shading normal. Directional, point and
spot specular use the same direct KHR anisotropy kernel. Where a filtered
axis cancels, its strength falls to zero.

The saved-scene adapter keeps the shared five-map material artifact and
binds the sixth map locally. The artifact retains the full source digest.
The scene shader layout and mesh cache have new derived version identities.
The default shader path and existing signed graph anisotropy remain
available. Combining signed graph and authored anisotropy in a draw,
nonstandard direction channels, singular normal transforms and a conflicting
tangent UV stream fail explicitly.

For a signed graph material, the HDR base specular blend uses the same
sign-dependent roughness axes and Smith denominator floor as its analytic
lighting. It uses the same bounded panorama sample set as authored glTF
anisotropy and mixes with isotropic split-sum by the absolute signed strength.
Zero remains on the default path. Diffuse-only inputs still produce no
environment specular. The explicit correlated-Smith diagnostic stays
direct-only. The signed HDR change touches the scene shader, renderer,
algorithm identity and one existing admission fixture. Revert v40 to restore
the previous signed environment boundary. Direct-light acceptance precedes
this change. No builds, tests or visual comparisons ran for v40.

The authored base layer uses 32 deterministic, quadrant-symmetric GGX
samples of the retained HDR panorama, following Vanta's directional sampling
path. It shares the direct-light tangent frame, rotation and Smith visibility.
The sample set stays invariant under strand-axis reversal. Samples touching
packed diffuse SH use the existing mip-one fallback. Zero strength or
cancelled directions use the isotropic split-sum path, as does clearcoat.
The existing environment source and color-space checks still apply. Integration
needs a directional panorama to verify highlight orientation and axis reversal,
and a uniform panorama to quantify energy and grazing error. GPU cost and
rendered appearance are pending. Revert v39 to restore v38 environment admission
and shading.

Files changed are the D3D12 scene shader and renderer, saved-project texture
and mesh preparation, the private material slot table, and these handoff
notes. Git checks passed. No build, tests or rendered inspection ran.
Integration should cover an applied fur coat with both normal conventions,
a mirrored chart and a nondefault sampler, axis cancellation over distance,
directional and local lights, an incompatible environment and mip source,
and a default scene with the new descriptor layout. The pipeline uses
the existing 64-DWORD root signature and 16-attribute limits in full.
Roll back the native renderer, shader and loader together to restore the
prior layout. Reusing the normal-map convention sign as the fur chart
handedness was rejected. Project and published texture formats are intact.

## Ownership boundary

Cartographer owns the authored records and prepared-product evidence. A private
consumer may lower a prepared product into its own execution representation,
but the public library does not contain provider handles, worker endpoints,
runtime pose, frame buffers, telemetry, health, damage history, or authority to
mutate game state. A faster or cheaper representation never becomes source
truth merely because it was selected for execution.

The library is intentionally a contract and provenance layer. It does not
claim a biological solver, medical simulation, GPU execution, downstream consumer admission,
or rendered-pixel equivalence. The ellipsoid product remains a coarse proxy.
The public project format preserves source-bound authoring records but does not
claim anatomical fidelity, medical correctness, or acceptance by a downstream
runtime.
