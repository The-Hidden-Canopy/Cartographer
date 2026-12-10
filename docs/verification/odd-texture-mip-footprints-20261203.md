# Odd-sized RGBA8 mip footprints

Status: focused native filtering improvement; full asset-pipeline acceptance is
not established.

The ordinary RGBA8 reducer previously partitioned odd extents into integer
sample groups. For a five-pixel row, the two destination texels consumed two
and three source texels respectively. A bright center pixel therefore affected
only one side; the terminal mip also inherited the unequal group weighting.
The reducer now uses the exact overlap between each source pixel and each
destination footprint for linear and sRGB color, alpha, normal vectors, and
anisotropy axes. Existing masked-color coverage filtering keeps its established
fractional footprints and coverage-correction behavior.

For a five-pixel linear row with a white, opaque center pixel and four black,
transparent pixels, the independent box-filter reference is `51, 51` in both
destination color and alpha channels, with a terminal value of `51`. Before
the fix, the new regression test failed on the two-pixel level. It passes with
the corrected implementation. Additional fixtures check a transposed column,
a 5-by-3 impulse, linear-light sRGB filtering, normal-map symmetry,
anisotropy coherence, deterministic recooking, and existing masked filtering.
An independent area-integral reference also checks every width and height
from 1 through 9, excluding the already-terminal 1-by-1 case, against the
first generated mip with a one-code-value tolerance.

The ordinary and anisotropy reducer identifiers have advanced to version 2.
Version 1 artifacts remain digest-validated and readable; explicit recooking
uses version 2. The D3D12 ordinary coverage view also admits the legacy
ordinary identifier, while preserving the existing masked-view restrictions.
Source image bytes and level zero are unchanged.

Reproduce the headless texture checks:

```powershell
cmake -S . -B build/codex-odd-mip-20261203 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCARTO_BUILD_TESTS=ON -DCARTO_BUILD_CLI=OFF -DCARTO_BUILD_DESKTOP=OFF -DCARTO_ENABLE_VULKAN=OFF -DCARTO_ENABLE_D3D12=OFF
cmake --build build/codex-odd-mip-20261203 --target cartographer_texture_source_tests cartographer_texture_channel_pack_tests cartographer_texture_atlas_tests cartographer_texture_paint_tests cartographer_png_decode_tests cartographer_texture_image_decoder_sprint2_tests -j 2
ctest --test-dir build/codex-odd-mip-20261203 --output-on-failure -R '^cartographer_(texture_source|texture_channel_pack|texture_atlas|texture_paint|png_decode|texture_image_decoder_sprint2)_tests$'
```

The regression test was observed failing before the reducer change. All six
listed native test executables passed after it. This is a numerical and
persistence check; it is not a visual inspection or a performance benchmark.

The full `cartographer_d3d12_scene_renderer_tests` suite also passed in a
separate D3D12-enabled build, including the legacy ordinary-view fixture and
native GPU checks on an NVIDIA Quadro P5200 (257.13 seconds for that run).
Those checks do not visually inspect the odd-sized mip result in the desktop.
The existing `cartographer_texturing_workflow_tests` also passed in that build
(9.40 seconds). Its end-to-end fixture exercises the surrounding texturing
workflow; it does not independently verify the odd-sized mip change.

```powershell
cmake -S . -B build/codex-odd-mip-d3d-20261203 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCARTO_BUILD_TESTS=ON -DCARTO_BUILD_CLI=OFF -DCARTO_BUILD_DESKTOP=OFF -DCARTO_ENABLE_VULKAN=OFF -DCARTO_ENABLE_D3D12=ON
cmake --build build/codex-odd-mip-d3d-20261203 --target cartographer_d3d12_scene_renderer_tests cartographer_texturing_workflow_tests -j 3
ctest --test-dir build/codex-odd-mip-d3d-20261203 --output-on-failure -R '^cartographer_(d3d12_scene_renderer|texturing_workflow)_tests$'
```
