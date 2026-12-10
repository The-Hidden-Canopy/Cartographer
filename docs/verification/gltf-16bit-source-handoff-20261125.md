# glTF 16-bit PNG source preservation — code-only handoff

Branch `codex/gltf-precision-20261125`, based on Cartographer
`b84860b55a033b6ac63135690328bf1dfc613045`. This is an isolated worktree;
the shared Cartographer checkout and the separate bake-cache worktree were not
changed by this slice.

Changed source files:

- `libs/assets/include/carto/assets/{texture_mip,texture_source}.hpp` and
  `libs/assets/src/{texture_decode,texture_mip,texture_source}.cpp`
- `libs/production/include/carto/production/{authoring_material,authoring_viewport}.hpp`
  plus `authoring_material_bake.hpp`, and
  `libs/production/src/{authoring_material_surface,authoring_material_bake}.cpp`
- `libs/gpu/include/carto/gpu/rhi.hpp`, `libs/device_cpu/src/cpu_device.cpp`,
  `libs/d3d12/include/carto/d3d12/texture_upload.hpp`,
  `libs/d3d12/src/{authoring_viewport,device,texture_upload}.cpp`, and
  `libs/d3d12/shaders/cartographer_authoring_surface.hlsl`
- `libs/io/include/carto/io/gltf_export.hpp` and
  `libs/io/src/{gltf_export,gltf_material,gltf_material_import}.cpp`
- `apps/cli/main.cpp`, `apps/desktop/main.cpp`, and
  `apps/desktop/interchange_export_options.hpp`

## Change and boundary

The authoring texture library inspects admitted source bytes before its
existing RGBA8 decode. It retains immutable, digest-bound source bytes for
16-bit PNGs under an additional 128 MiB per-library logical source budget;
resident-byte accounting includes that retention. Snapshots copy decoded
pixels and share only immutable encoded source bytes, checking digest and
budget accounting. Stale records are rejected by the source accessor.

The material program can derive and cache 16-bit UNORM mip chains for admitted
16-bit PNGs. Mips filter sRGB in linear light, renormalize normals and preserve
masked coverage when applicable. The CPU material evaluator samples those
mips directly. The optimized native path uploads them as RGBA16 UNORM; packet
ABI v5 carries high-precision and optical maps and optical graph outputs, with
sRGB decoded per texel before manual filtering. Earlier transient v2/v3/v4
packets are not accepted by the v5 viewport path. The new source files, shader, packet writer, RHI format and upload code must be integrated and
rebuilt together; no compatibility with a previously compiled shader is
asserted. Native material residency and staging retain their 256/320 MiB
defaults, with bounded request-level controls up to 1 GiB/1.5 GiB. These are
logical payload limits, not measured VRAM or a global peak-memory guarantee;
the texture library's separate 352 MiB derived-mip ceiling still applies.

For compatible identity-channel bindings, the glTF writer embeds the original
16-bit PNG bytes instead of exporting the quantized RGBA8 preview pixels.
Channel remapping and DirectX-to-glTF normal-green inversion use a separate
16-bit decode and encode path. It writes network-order RGBA16 PNG samples and
refuses embedded color metadata it cannot preserve. Identity bindings can
retain their original bytes. UV transforms and
sampler information continue through the existing writer. Existing embedded
image bounds apply to either path. The conversion admits at most 128 MiB of
decoded pixels and has a configurable, conservative temporary-work estimate
(default 1 GiB), separate from the library and output allocations. This is
an estimate, not a measurement or a global peak-memory guarantee.

The material importer accepts up to 64 MiB per image within its existing
64 MiB total encoded-image budget, replacing the previous 18 MiB per-image
limit; the overall glTF source package remains capped at 128 MiB. The original
encoded image is retained. Legacy 8-bit bake consumers remain quantized.

Explicit glTF graph bakes now default to RGBA16 PNG outputs; the existing
8-bit baking API and an explicit export option remain available. A separate
16-bit bake API accepts caller-selected texel and working-payload budgets,
up to 4096 square. Desktop's large-budget checkbox and the CLI's
`--large-graph-bake` opt into 128 million total texels, 1.75 GiB per-bake payloads,
and 320 MiB encoded images. This allowance excludes source texture caches and
encoding/export buffers. Encoded-image and JSON limits can still prevent multiple
4K materials from being emitted.
The single-tile bake is still a finite-resolution approximation. Export warns
when encoded images exceed the 64 MiB reimport budget or the complete output
exceeds the 128 MiB source budget; 4K exports may encounter either limit.
The RGBA16 bake also retains transmission, thickness and anisotropy maps as
separate linear rasters and carries their original constant factors, even when
a factor is zero. Graph-varying transmission and anisotropy are baked into
their rasters at factor one. Its conservative work estimate reserves space for
all three optical rasters. The legacy RGBA8 bake refuses these optical maps or
graph outputs instead of silently losing them.

## Not finished or verified

No build, test, shader compilation, GPU execution, or visual review was run,
per instruction. This code has not been compiled or exercised. The existing
legacy 8-bit bake and aging APIs still emit RGBA8, and other render paths have
not been converted to the new native authoring material packet. The 16-bit converter refuses
invalid sample layouts, malformed transparency keys and PNG color metadata;
identity passthrough retains original metadata. Project-local source blobs must remain
available, or the supplied texture library must have admitted the source.
The default embedded image limits can reject large 16-bit PNGs; increasing
them requires a corresponding memory review. Neither image metadata handling
nor cross-engine color/precision parity has been validated by this change.

When testing is authorized, cover exact 16-bit sample values for grayscale,
RGB, RGBA, alpha and transparency-key PNGs; identity and nonidentity mappings,
DirectX and glTF normal conventions, color metadata refusal, PNG endian and
DEFLATE correctness, exact 16-bit graph-bake pixels and optical-map factors,
zero-factor retention, UV/sampler behavior, explicit 8-bit optical-map refusal,
8-bit bake regressions,
large-bake budget boundaries and failure atomicity, color/normal/alpha mip filtering and CPU/GPU sampling
parity, v2/v3/v4 rejection and v5 packet/shader agreement, upload pitch and staging bounds, and
the 18–64 MiB import boundary, as well as
source/revision mismatch, empty/missing and over-budget sources, snapshot and
replacement accounting, byte-identical export and reimport, 8-bit regressions,
and actual Cartographer-to-VANTA import and rendering. Measure peak memory
including encoded data, decoded pixels, derived mips and output base64. Verify
the final integrated sources and current renderer rather than relying on any
earlier build.

No World/Atlas authority, governed state transitions, or audit paths changed.
Roll back by reverting the changes on this isolated branch. Rejected: silently
re-encoding 16-bit input as 8-bit, treating source-byte preservation as a
high-precision viewport, or editing concurrent shared-checkout work.

## Sequential 4K import budget follow-up

The glTF material importer now separates the logical output size of one
validation decode from cumulative decode work. Images are validated one at a
time: the default single-image RGBA8 output bound is 64 MiB, and the default
aggregate work bound is 1 GiB rather than the former 256 MiB. Callers may
lower either bound; total work is capped at 4 GiB. The static-scene dialog
exposes the work limit, and its preflight and independently validated human
application action pass the same value. Failure reports the required and
allowed logical byte counts. Imported material results expose logical peak
single-image output and cumulative work for callers; these are not measured
process or GPU memory.

Scene image staging now shares the importer's 64 MiB encoded-image limit,
instead of rejecting individual images above 32 MiB after successful preflight.
The 64 MiB aggregate encoded-image limit, 128 MiB source/package limit, 4K
dimension/pixel limits, codec and color-metadata refusals, and content digest
checks remain. Source/package buffers, codec scratch, 16-bit and mip allocations,
repeated preflight/action decoding, and later renderer residency are outside the
logical decode counters. No claim of measured peak memory or 4K round-trip
success follows from this change. The modified public C++ import signature and
action structure require rebuilding dependent code before integration.

No build or test was run. Before integration, update the existing fifth-4K
rejection expectation in `tests/gltf_scene_import_tests.cpp`: the old 256 MiB
work limit is intentionally superseded. Exercise custom limits, malformed and
oversized images, five or more compressed 4K maps, preflight/action agreement,
32–64 MiB staging, encoded/source ceilings and real peak memory. Confirm old
material imports and governed human authorization remain unchanged. Roll back
this follow-up by reverting its IO limit/counter changes and the associated
application, UI and desktop propagation together; do not discard unrelated
work in this dirty worktree. Rejected: counting sequential outputs as resident
simultaneously, skipping validation decodes, widening encoded/source limits
without a memory review, and interpreting logical work as measured memory.

## Lossless PNG row prediction for exported maps

The glTF PNG encoder now selects among the five standard reversible PNG row
filters before the existing bounded fixed-Huffman/stored DEFLATE encoder.
Selection uses a bounded sample of each row, and filtering proceeds backwards
in the existing raw buffer to avoid allocating another full image. This applies
to generated RGBA8 and RGBA16 images and graph-bake outputs; identity 16-bit
source passthrough remains byte-identical. The intent is to reduce the encoded
size of spatially coherent 4K maps without quantizing their samples, but the
heuristic can choose a larger stream and no compression or memory measurement
has been performed. Existing image/source limits and explicit diagnostics still
apply. Output PNG bytes and content digests change for generated images.

Changed for this entry: `libs/io/src/gltf_material.cpp` and this handoff. No
build, test, export, import, independent PNG decode or visual execution was
run. Before integration, compare decoded RGBA8/RGBA16 samples bit-for-bit for
all filters, first rows/columns, odd and large dimensions, both DEFLATE paths,
intermediate 16-bit values, channel/normal conversions and independent PNG
consumers; measure size, CPU time and peak memory on representative 4K maps.
Roll back the row-filter helper and its invocation together while preserving
the existing encoder and all unrelated work. Rejected: reducing texture
precision to fit a budget, changing source passthrough, or claiming every map
will compress better.

## Original PNG/JPEG export continuation

For an identity-channel PNG or JPEG binding whose normal convention needs no
conversion, the glTF writer now attempts to read the original project-local
content-addressed blob, verify its digest, format and dimensions, and embed its
original bytes and media type when no color-encoding metadata is present. The
existing library admission and canonical-path checks still apply. This avoids
unnecessary recompression of eligible 8-bit sources and allows JPEG bytes to
remain JPEG; the existing 16-bit PNG passthrough is unchanged. With only a
decoded library or an unavailable original, export retains its existing
decoded-PNG fallback and reports source-byte loss. Re-encoding a JPEG reports
the missing original JPEG bytes. An admitted source's color-metadata flag is
now exposed by the library and the writer reports when conversion omits it.
Nonidentity channel or normal conversion continues to generate PNG output.

Byte preservation is not proof of cross-decoder or color-management parity,
particularly for JPEG, nor of identical consumer mip generation. The original
source read can add one encoded-image allocation and a second blob read; the
existing source and embedded-image budgets are unchanged. Unsupported paths
and missing managed files do not gain filesystem authority. Changed for this
entry: `libs/production/include/carto/production/authoring_material.hpp`,
`libs/production/src/authoring_material_surface.cpp`,
`libs/io/src/gltf_material.cpp`, and this handoff. Roll back the source-read
helper, conditional passthrough, metadata diagnostics and library accessor
together; preserve the earlier 16-bit and PNG-filter work. Rejected: silently
discarding source color metadata, trusting an unverified file path, and
pretending a decoded PNG retains the original JPEG bytes.

No build, tests, export/reimport, native execution, or image comparison was
run. Before integration, inspect 8/16-bit PNG and JPEG source byte identity,
alpha and grayscale expansion, metadata-bearing files, unavailable and changed
blobs, supplied-library-only exports, normal/channel conversions, media types,
duplicate-image IDs, budget failures, consumer decoder behavior and memory.

## Portable sample decode

The exact PNG decoder now reconstructs native RGBA16 samples in
`libs/assets/src/texture_image_decoder.cpp` using the existing bounded DEFLATE
reader and two scanline buffers. PNG filters and Adam7 placement preserve
grayscale, color and straight alpha codes, including valid transparency
keys and hidden RGB. The decoder retains the 128 MiB RGBA16 payload ceiling,
source digest, still-image and color metadata restrictions, and PNG and
DEFLATE checksums. The non-Windows RGBA8 adapter in
`libs/assets/src/texture_decode.cpp` uses those exact samples to supply a
quantized preview for untagged 16-bit PNGs. Existing Windows RGBA8 previews
keep their codec path and saved fur-resource digest behavior. Both public
texture decoder headers describe the updated capability. No governed
transition, audit, permission or human-approval contract changes.

`tests/texture_source_tests.cpp` covers bytewise filters, Adam7 placement,
alpha and transparency, malformed keys and the portable preview's source
binding. Git whitespace checks ran. Builds, tests and visual review were
deferred per the code-only instruction. Portable preview work can use both
the RGBA16 raster and its RGBA8 copy at peak, and decoder throughput remains
unmeasured. Roll back by reverting this decoder change and restoring the
previous consumer pin. The change keeps the existing Windows RGBA8 path and
leaves general PNG/JPEG codec replacement outside its scope.

## Transparency source admission

`libs/assets/src/texture_source.cpp` validates transparency layout and
order before a source reaches any Cartographer texture codec. Grayscale and
RGB accept one correctly sized key. Indexed sources bind their alpha table
to a preceding palette. Explicit-alpha formats keep their own channel.
The RGBA16 decoder reads the admitted key and retains exact comparison at
source precision. CRCs, source digest binding and mip budgets remain part
of the existing admission contract.

`tests/texture_source_tests.cpp` covers malformed, duplicate and misplaced
keys, incompatible intrinsic alpha and indexed palette bounds. Git checks
ran. Builds, codec tests and appearance review were deferred per the
code-only instruction. Previously tolerated invalid sources now fail at
inspection. Reverting this admission follow-up and restoring the previous
consumer pin restores the earlier inspection behavior.
