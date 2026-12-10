# Native asset pipeline: scoped continuation

Status: **partial; production acceptance is not established**. This note records
the current changes in a checkout containing extensive independent work. It
does not certify that work or the six requested workstreams.

## Existing paths and changes

- Geometry: the existing Catmull–Clark reviewed-copy action calls the native
  subdivision kernel. It previously refused per-corner `color4` layers, including
  `gltf.color0` produced by the importer. The kernel now interpolates them per
  source face, preserving color discontinuities. Registered UVs and face material
  regions retain their existing transfer paths. Vertex-domain `color4` layers
  follow the same boundary and crease rules as the geometry. Unsupported discrete
  corner data still refuses. Components are interpolated as authored, without
  color-space conversion.
- Surface and quality: the existing normal-bake cage calls the surface
  self-contact checker. Shared stable vertex IDs are used to exempt topological
  contact. The checker now verifies that every occurrence of an ID has identical
  coordinates before that exemption, including when triangles are far apart.
  IDs on separate surfaces remain unrelated. This is input-integrity checking,
  not a general editor remediation tool.
- Asset construction and pipeline: the existing editor's reviewed mesh-copy,
  project history, `.carto`, and glTF routes are being exercised together by
  `cartographer_subdivision_editor_tests`. The subdivision command now includes
  source object, mesh and revision, settings, and an available reviewed result
  digest in its journal operation; this records provenance in history rather
  than adding a durable mesh-recipe schema or a non-destructive modifier. A missing batch-instancing command
  friendship and a missing retarget-source lambda terminator were repaired so
  the current checkout can build; they do not add new user-facing authority.
  The pre-existing source files contained unrelated active modifications, which
  were retained. The existing attribute-batch command was moved out of the
  anonymous namespace and made a document friend so its existing revision-checked
  transaction compiles. Friendship grants that named class access to all private
  document members; it does not make the mutation API public, but does add an
  internal trust boundary that requires the command's existing tests to pass.
  New control-workspace initialization now records SHA-256 of the validated
  coordinate policy in an explicitly versioned encoding. The encoding binds
  handedness, up and forward axes, winding, rotation representation, inverse
  bind space and the exact double-precision unit scale. Invalid winding now
  fails the existing policy validator. Historical digest records are unchanged
  and are not assumed to use this new encoding.
- Performance: `cartographer_subdivision_colors_bench` exercises a 32x32 quad
  grid with eight per-corner RGBA layers, one warmup and seven measured runs.
  A direct optimized build on Windows NT 10.0.26300, Intel64 family 6 model 158,
  reported median 121.354 ms (min 116.551, max 144.356) on this machine. This
  initial observation used different system conditions and is not a baseline.
  A same-session comparison of the pre-indexing and indexed kernels, both
  compiled with Clang `-O2` and linked against the same supporting libraries,
  alternated three seven-run samples: before medians 402.197, 397.891, 382.566 ms;
  after medians 357.483, 335.722, 346.996 ms. The median of sample medians is
  397.891 ms before and 346.996 ms after (about 12.8% lower). Each run returned
  the same FNV-64 checksum `13856775664023117061` over vertex coordinates and
  color components; this is a regression checksum, not a cryptographic proof.
  Sample ranges overlapped substantially and concurrent machine load was not
  controlled, so this is a local observation, not a guaranteed speedup, memory
  guarantee, or general large-mesh claim. A separate 50 ms Windows working-set
  sampling run observed maxima of 26,685,440 bytes before and 25,210,880 bytes
  after; those process-wide samples include fixture setup and can miss brief
  peaks, so they do not establish a memory reduction. The pre-indexing baseline is an
  intermediate local object file, not a committed source revision; the benchmark
  source reproduces current measurements but a clean checkout cannot recreate
  that particular baseline without reconstructing the intermediate change.

## Evidence and reproducibility

The subdivision fixture reproduced the corner-color refusal before the repair;
it then passed with independent hand-computed center and edge colors, alpha,
face-varying seams, two subdivision levels, exact repeated results, and refusal
of a discrete corner layer. It also exercises two independent UV sets and material-region
values alongside colors. A second fixture reproduced vertex-color refusal and
now checks the boundary rule, a closed cube against an analytic interior rule,
and a two-edge crease against an independently calculated weighted result. The
contact identity fixture reproduced acceptance of
inconsistent stable IDs before the repair. A direct build of the changed
kernel and fixture then passed valid shared-edge, invalid reused-ID,
intersecting triangles, a forged shared ID at an unrelated contact,
separate-surface identity and cancellation cases.

Native commands, from the checkout root with CMake, Ninja and a C++23 compiler:

```powershell
cmake -S . -B build/codex-asset-pipeline-20261202 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCARTO_BUILD_TESTS=ON -DCARTO_BUILD_CLI=OFF -DCARTO_BUILD_DESKTOP=OFF -DCARTO_ENABLE_D3D12=OFF -DCARTO_ENABLE_VULKAN=OFF
cmake --build build/codex-asset-pipeline-20261202 --target cartographer_subdivision_color_tests cartographer_surface_contact_identity_tests cartographer_coordinate_policy_digest_tests cartographer_subdivision_editor_tests -j 3
ctest --test-dir build/codex-asset-pipeline-20261202 -R '^cartographer_(subdivision_color|surface_contact_identity|coordinate_policy_digest|subdivision_editor)_tests$' --output-on-failure
cmake -S . -B build/codex-asset-pipeline-20261202 -DCARTO_BUILD_BENCHMARKS=ON
cmake --build build/codex-asset-pipeline-20261202 --target cartographer_subdivision_colors_bench
& build/codex-asset-pipeline-20261202/benchmarks/cartographer_subdivision_colors_bench.exe
# Windows, with a D3D12 build and an installed paired Windows SDK DXC:
cmake --build build/codex-asset-pipeline-20261202 --target cartographer_d3d12_compiler_pair_tests
ctest --test-dir build/codex-asset-pipeline-20261202 -R '^cartographer_d3d12_compiler_pair_tests$' --output-on-failure
```

The application build exposed active character code referring to the removed
`CharacterDefinition::coordinates` field. A new, explicitly versioned digest
of the actual validated coordinate policy now supplies that field's replacement;
a focused test matched a separately computed SHA-256 vector and checked changed
fields and invalid policies. Existing historical digest records remain opaque
and are not retroactively verified by this change. The application library
rebuilt, and the registered editor round-trip test passed for both vertex and
corner colors: reviewed copy, stale-action refusal, undo/redo, `.carto`
save/reopen, and GLB export/reimport. The digest and editor tests passed again
after a final incremental relink. The isolated build also passed subdivision
color, surface-contact identity, curve path, procedural sweep, sign-geometry,
bake-graph and character-foundation tests. These are headless checks; no desktop
interaction, GPU pixels, complex production asset,
independent DCC comparison, D3D12 run, or comprehensive workstream acceptance
has been verified. Full native UV/color interchange, other topology operators,
layers, baking, rigging, non-destructive modifier coverage, asset provenance,
and large-mesh memory/performance remain to be tested and improved.

After adding the journal-lineage assertion, the subdivision editor test was
rebuilt and passed again. The rebuilt `cartographer_application_ik_fk_key_acceptance_tests`
also passed, including preparation of a real control workspace and comparison
of its stored digest with the validated rig coordinate policy.
The rebuilt existing `cartographer_texturing_workflow_tests` passed as well.
Its headless fixture covers generated UVs, texture import and material setup,
AO and normal baking and reviewed adoption, undo/redo, save/reopen, package and
glTF/GLB paths, and CPU-rendered pixel comparisons. The saved before/after bake
and normal-bake/normal-roundtrip images were visually inspected after lossless
conversion from PPM to PNG: the simple textured block remains visible, and the
normal-map reimport looks alike at the saved resolution. This inspection does
not establish perceptual bake correctness, GPU viewport behavior, interactive
desktop behavior, or production-scale asset coverage.

The initial `cartographer_application_tests` run stopped at a stale expectation
that all multi-vertex bevels were rejected. The kernel and capability matrix
support bounded multi-vertex edits, including polygon faces left by earlier
cuts. The revised test checks eight hand-derived vertex positions for two
adjacent tetrahedron corners, grouped undo/redo and patch count. A separate
large-width case checks rejection without a partial project mutation. The next
run passed those checks and the previously unreached batch-history tests, then
stopped at the nonplanar-face diagnostic's numeric expectation. The documented
strongest-cross-product reference plane gives 0.5 for that fixture, rather than
the older 0.70–0.71 expectation. Its extreme finite-coordinate case also exposed
nonzero components underflowing to zero during normalization; the scan now
reports those cases as unmeasurable. The rebuilt application suite passed the
planarity case and later reached an extrusion test that expected a face-domain
integer layer to be unsupported. The current attribute-transfer path supports
that domain. The extrusion and inset negative fixtures now use edge layers
without the required explicit policy, while the poke fixture uses conflicting
discrete vertex values for a generated point. These fixtures passed their
atomic refusal checks. A separate
`cartographer_adjacent_bevel_reference_tests` passed with checks for closed
edges, Euler counts, planar outward faces, convexity and the analytically
calculated volume. It also confirms that the first large cut succeeds and the
second is refused, matching the application atomicity fixture.

The isolated Vulkan desktop configuration succeeded using the local SDK. Its
first compile found missing scope for an existing color conversion and a
retarget panel referring to an unrelated weight-solver constant. The desktop
source now shares the same color conversion across panels and caps the retarget
rows at the intended 1,024 or the validated map limit, whichever is lower.
The Vulkan desktop then built and opened the saved textured test project in the
native window. In that build the work surface explicitly reported that textures
were shown as base-color factors, and the Rendered viewport control reported
that a render-preview build was required. The separate-device D3D12 readback
preview build initially failed at runtime because automatic compiler selection
picked an installed DXC without a neighboring validator before trying a complete
Windows SDK pair. A focused test reproduced that failure before the fix. The
loader now searches automatic candidates for a loadable compiler/validator pair;
a successfully loaded explicit override remains authoritative and an incomplete
override still fails visibly. The rebuilt compiler-pair test passed, as did the
12 selected native geometry, application, character, bake and texturing tests.
In the rebuilt desktop, the empty scene produced a GPU readback and the expected
missing-light warning. Opening the saved textured fixture, framing it, and
switching between front and perspective views produced completed GPU readbacks
with the red-and-blue texture visible. This visual check covers one simple mesh
and does not independently verify individual PBR channels, interactive paint,
or complex production assets.
The broader D3D12 executable passed its indexed draw and texture-readback cases,
then its UV-bake fixture failed project admission because it declared only a
custom bake layer, not the canonical material-slot layer required for material
assignment. The fixture now declares both, and the rebuilt full D3D12 test
executable passed on the NVIDIA Quadro P5200 (158.47 seconds in this run).

After the revised attribute tests, the application suite reached its long-path
recovery inventory test. A standalone reproduction returned `unable to
enumerate neighboring project files`. A Windows filesystem probe showed that
`weakly_canonical` removed the extended-length prefix from a 349-character
input path; enumeration of the resulting 345-character ordinary path failed.
The probe successfully enumerated the same directory after restoring the prefix.
The inventory now restores the native I/O prefix after canonicalization. The
targeted long-path recovery/inventory test and the full application test executable
both passed after rebuilding with the fix. The executable includes the material,
UV, history and source-blob tests that were previously beyond the failures.

Rollback only the changes in this continuation after preserving other active
work. Do not reset the shared checkout or discard the independently modified
retarget/project files.

## Change ledger

- Subdivision: `libs/geometry/mesh/src/subdivision.cpp` and
  `libs/geometry/mesh/include/carto/geometry/subdivision.hpp`.
- Bake contact input validation: `libs/geometry/mesh/src/bridge.cpp`.
- Mesh cleanup and long-path inventory fixes:
  `libs/application/src/application.cpp`.
- Desktop compile integration: `apps/desktop/main.cpp`.
- GPU shader compiler selection: `libs/d3d12/src/device.cpp` and
  `tests/d3d12_compiler_pair_tests.cpp`; `tests/d3d12_tests.cpp` has the
  narrowly adjusted UV-bake fixture and already contained independent edits.
- Coordinate-policy digest and rig integration:
  `libs/character/include/carto/character/coordinate.hpp`,
  `libs/character/src/coordinate.cpp`, `libs/character/src/rig_record.cpp`, and
  `libs/application/src/ik_fk_key_admission.cpp`.
- Existing application/editor build integration and copy lineage:
  `libs/application/src/application.cpp`,
  `libs/application/include/carto/application/application.hpp`,
  `libs/application/src/material_texturing.cpp`, `libs/editor/src/tools.cpp`,
  `libs/project/include/carto/project/project.hpp`, and the previously untracked
  `libs/project/src/retarget_clip.cpp` (one missing lambda terminator only).
  Several of these already contained independent changes.
- Focused tests: `tests/subdivision_color_tests.cpp`,
  `tests/surface_contact_identity_tests.cpp`,
  `tests/coordinate_policy_digest_tests.cpp`, `tests/subdivision_editor_tests.cpp`,
  `tests/adjacent_bevel_reference_tests.cpp`, `tests/face_region_extrusion_tests.cpp`,
  `tests/long_path_recovery_inventory_tests.cpp`, `tests/application_tests.cpp`,
  `tests/application_ik_fk_key_acceptance_tests.cpp`, and `tests/CMakeLists.txt`.
- Benchmark: `benchmarks/subdivision_colors.cpp` and `benchmarks/CMakeLists.txt`.

The work retained existing command admission, reviewed-copy and journal paths;
it did not convert historical coordinate digests, grant users new permissions,
or introduce a persistent subdivision modifier. The named command friendships
are a broader internal C++ access boundary, and the application suite failure
leaves part of their regression coverage unverified. Rollback must selectively
reverse these hunks after inspecting the mixed working tree, not replace whole
files that contain independent work.
