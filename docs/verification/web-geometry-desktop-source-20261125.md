# Web geometry desktop source handoff — 2026-11-25

The Surface Fidelity instrument can explicitly compile the current single selected object's authoring mesh and its real attributes into a local web geometry package. It reports the package digest and cluster/page counts. The CPU editor-camera and X/Z plan viewports draw conservative cluster bounds and, while Alt is held, list overlapping bounds candidates and their source-face counts. These are bounding-box candidates, not exact mesh hits or a selection operation. This path does not publish, admit, or mutate runtime, authoring, or renderer state.

The preview is tied to the project generation and revision, selection, object, mesh asset, and source mesh revision. A mismatch suppresses the overlay until recompilation. Cached projection is invalidated by the camera kind and pose, fractional viewport dimensions, or any world-transform component. Plan view uses the work-surface X/Z projection and a finite +Y depth interval fitted to the selected object's transformed bounds. Drawing and pointer coordinates are scaled between the actual viewport and the integer overlay extent. Agent preview, material viewport, kinematic preview, and active native edit modes suppress the overlay. The selected mesh compile is limited to 16,384 triangles and the overlay to 2,048 clusters. Camera clipping and depth ordering are diagnostic CPU conventions, not evidence of the GPU's depth buffer or a rendered frame.

The Surface Fidelity instrument can now explicitly derive page-interest
identities from its last projected overlay using the existing package-bound
planner. It displays the visible-cluster and unique-page counts and up to 16
page identities. A changed projection key, source, selection, conflicting
preview, or cleared compilation discards the plan. The planner revalidates the
package, revision and overlay diagnostics; it does not fetch, allocate, load,
admit or mark any page resident. The bounds remain conservative and the plan
describes the last CPU projection, not GPU visibility. Planning is an explicit
UI-thread action and can add latency within the existing package bounds.

An explicit capture control also freezes the next stationary Alt-hover's
complete bounds-candidate list. The user chooses a candidate in the instrument
to inspect its page identity and source-face IDs; no candidate is selected
automatically, and grouping-only bounds are labeled. Up to 2,048 candidates and
65,536 total face references are admitted; an over-budget result is refused as
a whole. The capture is cleared on a source or projection change, conflicting
preview, recompilation or explicit clear. Alt-drag remains camera pan. This is
not exact picking and does not change the authoring selection or load pages.
The explicitly chosen candidate now receives a distinct viewport bounds outline
while its capture key, package, object and source revision still match the
current projection. Group-only bounds have a separate label and color. The
outline is diagnostic; it does not prove visibility, choose a source face or
alter project selection. Native visual and clipping acceptance remain open.

When capturing candidates, the CPU viewport also resolves a projected source
face against the selected mesh's captured triangles. The candidate inspector
reports whether that face appears in the chosen cluster's provenance. A miss,
an ambiguous source-face tie, invalid render data, or a truncated triangle
cache is reported without inventing a face. The face observation is retained
only with the capture's existing source and projection key. During an armed
capture, plan view now gathers projected triangles from every authored mesh,
as the editor-camera path already does. The inspector compares the selected
mesh's source face against the frontmost captured authored mesh, and reports a
different front object, an ambiguous depth tie, or unavailable data explicitly.
Displayed linked-part triangles now enter a separate capture-only set with
their actual source identities and a separate 65,536-triangle bound. They do
not enter the project component-picking or sculpt cache. When the selected
mesh is frontmost among authored meshes, the inspector also compares its depth
with the nearest captured linked surface; an invalid or truncated linked set
reports an incomplete comparison. Source-face ambiguity within the linked set
does not manufacture a project face: its nearest depth is used only to report
front, behind, or a tie relative to the selected source face. The result is a capture-time observation,
not a continuously updated visibility measurement. The comparison is geometric CPU evidence:
it does not evaluate material transparency or establish GPU visibility. It
does not change selection, load pages, or perform a runtime pick. Capturing and
resolving the scene adds bounded UI-thread work, and the scene-wide cache limit
can suppress this diagnostic even when the selected mesh is within its own
limit.

Changed source: `apps/desktop/CMakeLists.txt`, `apps/desktop/main.cpp`, and `apps/desktop/studio_web_geometry_overlay.hpp`; this handoff and `docs/roadmap.md` record the partial list progress. These files also coexist with unrelated in-progress work in the worktree.

Integration remains open: native build and visual/input acceptance; plan/editor camera alignment, depth ordering, overlapping and empty captures, source-face ties, occlusion labeling, Alt-pan coexistence, provenance-budget refusal, negative/nonuniform transforms, fractional viewport resizing, page-interest and capture invalidation, and stale-selection cases; large-mesh responsiveness; rendered-viewport parity; downstream consumer import; and runtime admission. Compiling, pointer inspection and explicit page-interest planning run synchronously on the UI thread and can affect responsiveness within the stated bounds. Bounds can overlap or conservatively cover more area than the geometry. A successful local compile is not a runtime admission or a capability promotion.

The authored-mesh depth continuation changed `apps/desktop/main.cpp`, this
handoff and `docs/roadmap.md`. Integration also needs front and rear objects,
equal-depth cross-object and same-face ties, plan and perspective clipping,
linked parts, transparent materials, incomplete scene data, triangle-budget
refusal, selection/projection invalidation and repeated captures. No tests or
builds were run. Roll back only the expanded capture condition and its
scene-surface comparison to restore the selected-mesh-only diagnostic. Rejected
claiming that CPU depth order proves visible rendered pixels, and rejected
fabricating identity for linked-part surfaces. No project schema, authoring,
dataset, training or promotion state changed.

The linked-part depth continuation changes the same three files. Native
integration must additionally cover linked surfaces in front and behind, ties
across linked objects and with the selected face, linked source identity
refusal, near-plane clipping, a missing or invalid linked mesh, an exhausted
linked-triangle budget, and mixed authored/linked occluders. The separate
linked set can use additional UI-thread memory and comparison time up to its
bound. It describes only the displayed snapshot and does not establish source
freshness beyond that snapshot, opacity, or rendered-pixel visibility. No tests
or builds were run. Roll back the capture-only linked vector and comparison to
restore the authored-mesh-only depth diagnostic. Rejected inserting foreign
face IDs into editable project picking or treating a depth comparison as a
rendered visibility result. No schema, project mutation, dataset, training or
promotion change is claimed.

No tests or builds were run, per the task instruction. No deployment, migrations, or external service changes are involved. Rollback consists of removing only the web geometry desktop preview/overlay hunks, its desktop target link and header, and these roadmap/handoff entries; preserve unrelated changes in the dirty worktree. No dataset, training, or promotion status was changed.

## Page-interest package validation

The desktop's existing page-interest button now refuses truncated projections. The planner requires exactly one row per package cluster and checks each row's metadata before deriving the sorted page set. Downstream receivers can use `RuntimePageInterestPlan::validate_against` to check the package digest and revision, every requested cluster, and the exact page union. This makes omissions, extra pages, and stale package references detectable at the receiving boundary. Visibility comes from the caller's CPU projection. Residency, GPU visibility, and payload transfer remain separate integration gates.

Changed `libs/web_geometry/core/src/page_interest.cpp`, `libs/web_geometry/core/include/carto/web_geometry/page_interest.hpp`, `tests/web_geometry_tests.cpp`, the roadmap, and this handoff. The regression source covers accepted visible and empty projections, missing projection rows, wrong or stale plan contents, and mismatched overlay metadata. Builds and tests were deferred under the source-only directive. Validation does package integrity and membership work at the point of use, so a receiver should call it when the package or plan changes. Project state, package format, and page ownership are preserved. Roll back the planner and validator hunks with their fixtures and documentation. Accepting page IDs from caller metadata without deriving their cluster assignments was rejected.

## Headless package handoff

`cartographer_cli export-web-geometry <project.carto> <mesh-id> <new-package>` compiles the saved mesh and attributes in mesh-local space, derives provenance from the compiled mesh, and writes a create-only sidecar. It prints the mesh revision and package digest. `cartographer_cli inspect-web-geometry <package> <source-revision> <package-digest>` uses the receiver's expected basis and prints the verified admission receipt and package counts. Pin the digest from the trusted handoff, since unrelated meshes can share a revision number. Commands leave the project untouched. Native device allocation, installed game import, and residency still need their own application callers and acceptance.

The parser now applies consumer cluster, triangle, page and payload limits before the corresponding allocations. Runtime callers combine both sets of declared limits before decoding. An optional package pin remains additive for library consumers. The accepted package format and receipt encoding stay the same. The unrun regression source covers same-revision wrong-digest refusal and a truncated input whose declared cluster count exceeds the receiver's limit. Integration should exercise both CLI commands and refusals for stale source revision, wrong digest, malformed or oversized input and an existing output path. CPU compile and canonical verification allocate memory under the existing package limits. Roll back the CLI routes and target links, import budget and parser changes, and their fixtures and documentation together. Accepting a self-declared package revision or allocating up to the global ceiling despite a tighter sender-independent limit was rejected. No build or test was run.

## Page reads and Vanta intake

`read_runtime_pages` verifies the expected package digest, exact sorted page IDs and package integrity. It charges complete pages against the reader's encoded-byte and triangle-reference limits before decoding any page. The same page validator serves this path and the existing package writer and reader, so cluster order, face provenance and enclosing sphere checks apply consistently. The binary decoder refuses a cluster count that cannot fit in the payload before reserving space. A failed read returns no decoded pages.

Changed `libs/web_geometry/package/include/carto/web_geometry/package.hpp`, `libs/web_geometry/package/src/package.cpp`, `libs/web_geometry/package/src/page_payload.cpp`, the Web Geometry regression source, and these roadmap and handoff entries. Added source fixtures for exact-budget reads and wrong digests, absent or repeated IDs, undersized budgets and malformed rehashed bytes. Builds and tests were deferred. The API validates the entire package before materializing its selected pages, so receivers pay the CPU and memory cost of that validation. The package schema and project state remain unchanged. Roll back the selective read API and fixture, then restore the old wrapper around the existing page validator. Charging just the visible clusters of a requested page was rejected because physical reads include the whole page. The offline Vanta caller exercises the SDK boundary. Device residency and game import remain pending.

### Native VA mesh handoff

Vanta source `e1ef627319d` adds `--mesh-va OUTPUT.va` to its optional Web
Geometry intake tool. The command cooks source-ordered leaf positions,
normals and material slots through Vanta's existing mesh codec. The package
digest stays in the mesh name, and the tool reports the new file SHA-256
alongside the package and ordered-face digests. It publishes to a new file
after the exact revision, package and page checks succeed.

The native asset supports Vanta's ordinary VA source-import route. It
carries geometry and slot numbers. Bound materials, UVs, parent LOD data,
and runtime scene residency need additional integration. The build and
cross-repo reopen check were deferred.

### Native hierarchy trace

Vanta source `d0bdc92578e` adds `--device-trace` to the optional intake tool on
Vulkan builds. The device traverses a hierarchy built from admitted leaf
triangles. Existing CPU code intersects the candidate triangles and reports
the source face only when a full reference ray agrees. The adapter and
device edge digest identify the observed traversal when the command runs.

The Cartographer package and digest API stay unchanged. Builds and device
acceptance were deferred. This path owns temporary device buffers for one
ray. Frame ownership, persistent page residency and material bindings
remain open.

### Authored parent payloads

Cartographer validates that each representative parent references triangles
from its own descendant leaves and that those leaves agree with the parent's
material and semantic groups. The package schema and the compiler's selection
policy stay the same. Existing grouping-only nodes can span multiple groups.

Vanta source `4a99e9b0c1c` adds `--lod-trace` and `--device-lod-trace`. These
modes verify the full page set, lower the authored tree into the Vanta
runtime and use the projected-error budget to select parent representations.
Results identify representative traversal separately from canonical leaf
traversal. The float32 consumer checks each parent triangle against its
canonical descendant payload.

This is a source handoff. Builds, tests and runtime acceptance were
deferred. Parent selection is approximate, and persistent residency and
material-bound frame integration remain open.

### Source-bound device pages

The SDK's `read_runtime_pages_for_interest` checks the receiver's package
pin and the plan's exact cluster-to-page mapping before reading whole
pages under the byte and triangle budgets. Desktop projected-page inspection
uses this entry point. Explicit page-ID reads remain available.

Vanta source `08cb0efee52` adds an owner for packed device buffers and binds
each lease to its geometry source and exact route. The owner retains pages
after a route's fence signals. Application frame dispatch and persistent
page use in the triangle shader remain integration work. The package schema
is unchanged. Builds and tests were deferred.

### Retained-page triangle trace

Full package export and consumer admission now compare decoded position and
normal values for each representative alias and its source leaf triangle.
Selective SDK reads keep their existing page budgets and package pins.

Vanta source `c89b3d5c063` binds retained page buffers directly in
`--device-lod-trace`. The shader intersects routed triangles on the GPU,
and the host verifies slot coverage and canonical triangle identity before
returning the closest hit. The offline caller checks the result against the
CPU route. Game-frame material binding and native acceptance remain open.
No builds or tests ran for this handoff.

### Material-bound frame visibility

Vanta source `85d306880ac` adds an opt-in retained-page primary pass to its
still renderer. It derives exact triangle pages from the compiled scene and
returns the admitted instance and source triangle to FrameExecutor for
material resolution. The frame can reuse page buffers across batches while
the scene revision stays current. Masked candidate traversal remains on the
existing material-aware path.

The Cartographer package and its representative geometry contract remain
unchanged. The standalone intake still owns the authored hierarchy modes.
Interactive game presentation and direct use of the authored hierarchy in
FrameExecutor remain open. Builds and tests were deferred.

## Desktop projected page inspection

The existing **Inspect projected page interest** action now reads the complete requested pages through the package decoder. The inspector shows projected clusters separately from the CPU-decoded cluster and triangle counts. The package, revision and projection gates already used by the inspector control the displayed result. A failed decode clears the last result and displays the refusal. Geometry arrays are released after counting, leaving the current plan and its counts in the UI. The action reads at most 8 MiB and 32,768 triangle references from the currently compiled package. Camera movement and render frames do not trigger decoding. The operation is read-only and spends bounded CPU time on the UI thread. Device residency, rendered visibility, and exact pointer hits remain open.

Changed `apps/desktop/main.cpp`, `apps/desktop/CMakeLists.txt`, the roadmap, and this handoff. No tests or builds were run. Native acceptance still needs a nonempty projection, a projection with no pages, budget refusal, and invalidation after a camera, selection, or source change. Roll back the inspector read and count hunks and its package-library link to restore plan-only inspection. Loading on every camera update and treating CPU decode as GPU residency were rejected.

## Decoded candidate pointer inspection

An armed bounds capture retains the pointer and the clip projection for the same object, revision and view. In Surface Fidelity, **Check triangles at captured pointer** reads the chosen candidate's exact page and checks only that cluster's decoded triangles. It intersects in homogeneous coordinates and clips the hit, so a triangle crossing the near plane can contribute inside the visible range. Results identify the source face and triangle, report a miss, or expose a depth tie between different faces without choosing one. Grouping-only candidates still have no triangle check. The capture is discarded on view, project, selection or preview changes. The check works on CPU coverage of the chosen representation. Other objects, material coverage and device visibility remain outside this result.

Changed `apps/desktop/main.cpp`, `apps/desktop/studio_web_geometry_overlay.hpp`, the package `page_payload.hpp` and `page_payload.cpp`, `tests/web_geometry_tests.cpp`, the roadmap and this handoff. Authored cases cover a near-plane crossing, the nearer face winning, distinct equal-depth faces and a fully clipped triangle. Builds and tests were deferred. Bounded page decode and triangle projection run only on explicit action and can add UI-thread latency. The check changes no project or selection authority. Native acceptance should exercise plan and perspective views, transformed objects, budget refusal, current capture invalidation and ambiguous projected depth. Roll back the triangle sampler and the inspector's capture, decode and result hunks with their fixtures. Treating a cluster's bounds or source-face membership as a triangle hit was rejected.

## Decoded triangle outline

A verified hit retains the decoded triangle's outline after clipping it in homogeneous coordinates to the capture's frustum. The native overlay draws that polygon as a cyan outline inside the existing cluster selection. The outline follows the selected cluster and capture key. Misses, ambiguous results and failed inspections clear it. Draw calls reuse the inspected polygon and perform no page decode. This is an inspection overlay. It has no material, scene occlusion, GPU visibility or edit authority.

Changed `apps/desktop/main.cpp`, the package `page_payload.hpp` and `page_payload.cpp`, `tests/web_geometry_tests.cpp`, the roadmap and this handoff. The regression fixture checks that the near-clipped hit produces a finite viewport-bounded outline. No build, test or native visual check ran. Integration should cover the outline at the near plane and viewport borders, camera changes, empty and tied hits, and changing the selected cluster. Roll back the outline projection, capture field, draw hunks and fixture to restore text-only hit inspection. Projecting unclipped corners across the near plane was rejected because it can produce invalid or misleading overlays.

## Authored hierarchy in the Vanta still frame

Vanta source `d869bc9a6e6` accepts a pinned Web Geometry package for an explicit
mesh in the Vulkan still renderer. Pair a package with the native VA mesh
produced by Vanta from those same pages, or a glTF mesh with matching triangle
order and material slots. The frame uses the authored page layout for verified
leaf visibility and resolves each hit through its existing instance materials.
Representative LOD stays on the separate authored trace path.

Cartographer now also requires the child table to have one entry per non-root
cluster and every flat triangle-reference entry to belong to exactly one
cluster range. A representative can repeat the source triangle ID in its own
entry. Sharing a physical slice with a leaf or hiding unused entries is
refused. The current compiler emits separate contiguous runs and the package
schema is unchanged. Hand-authored older sidecars with padding or overlapping
runs will need re-exporting.

Changed `libs/web_geometry/core/src/types.cpp`, the roadmap and this handoff.
Builds and tests were deferred. Integration should cover a compiled package
with parent references, overlapping and appended unused entries, and a
pinned Vanta frame with adjacent material slots. Revert the validation and
these docs to restore the previous admission rule. Dropping extra references
during intake was rejected because it would alter the admitted package.
Interactive Condition admission remains open.

## Desktop package export

In Surface Fidelity, compile Web Geometry for one selected mesh in a saved
project. **Save Web Geometry package** writes the exact inspected representation
as a new `.carto-webgeom` file. **Copy package pin** provides its mesh revision
and SHA-256 in Vanta's argument order. A project, revision, mesh or selection
change while choosing the destination cancels export. The export only writes the
derived sidecar.

The headless CLI and desktop use the same bounded serializer and create-only
publisher. The publisher stages and closes the file before placing it at the
chosen destination. An existing file wins even if it appears after the initial
path check. Canonical package bytes, digests and reads use the classic numeric
locale. Files previously emitted under that locale keep their original wire
encoding. Windows uses a same-volume move. Other platforms need a filesystem
with hard-link support.

Vanta source `4e2e9f0e176` reports the primary traversal path from frame receipts.
The still summary separates CPU, retained-page Vulkan and other device passes.
Each still uses the requested samples per pixel, including a shorter final pass.

Changed the desktop and CLI callers, Web Geometry compiler and canonical types,
and the package codec and export helper. No builds, tests or visual checks ran.
Integration should cover desktop and CLI export parity, an existing target,
concurrent export to one path, a stale selection after the dialog, a nondefault
numeric locale, and Vanta intake using the copied pin. Roll back the export
commit to restore the CLI-only handoff and the previous locale behavior. Reusing
the CLI's check-then-rename writer was rejected because a concurrent writer can
claim the destination after the existence check.
