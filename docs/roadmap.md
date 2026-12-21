# Roadmap

Boundary bridging continuation (2026-11-26; source only): Model Modify
creates an editable quad bridge between two same-size boundary loops.
Integration remains open; see `docs/verification/boundary-bridge-source-20261126.md`.

Face-strip knife continuation (2026-11-26; source only): Model Modify
receives freehand gestures and reviews connected cuts across selected
faces using the persistent single-face patch kernel. Integration remains open; see
`docs/verification/knife-face-strip-source-20261126.md`.

Source comparison/reimport continuation (2026-11-26; source only): a changed
mesh comparison can lead to a separate candidate review only if reselected
bytes match the compared digest. Review and Apply now bind the saved project
path and recheck source/mesh state. Integration remains open; see
`docs/verification/source-comparison-reimport-binding-20261126.md`.

Source comparison continuation (source only): the asset browser can compare
an explicitly selected file with a registered source digest without changing
the project. The original path remains untracked and the result is one file
read, not a live watch. Incremental bounded hashing exposes byte progress and
can detect some metadata changes; it does not prove an atomic file snapshot.
Integration remains open; see
`docs/verification/source-file-comparison-source-20261125.md`.

Atomic face-deletion continuation (source only): the explicit attributed
multi-face policy now stages one version-3 patch per mesh and checks vertex
references against final survivors. Preview and loss disclosure use the same
batch; integration and reader compatibility remain open. See
`docs/verification/face-deletion-atomic-batch-source-20261125.md`.

Face-deletion review continuation (source only): the Model preview now lists
bounded removed attribute values and requires a desktop acknowledgment before
applying. Source/result digests are rechecked; native and integration
acceptance remain open. See
`docs/verification/face-deletion-attribute-disclosure-source-20261125.md`.

Face-deletion attribute continuation (source only): an explicit human Model
preview can request stable-ID preservation of supported surviving values.
Version-2 patches carry the choice; version 1 retains its prior behavior.
Integration and older-reader compatibility remain open; see
`docs/verification/face-deletion-surviving-attributes-source-20261125.md`.

Mesh-cleanup triangle-shape continuation (source only): the existing bounded,
revision-bound report measures authored triangle faces and the Modify panel
lets an operator filter and select them for inspection. Unmeasurable cases
remain explicit; this does not repair or assess intended geometry. Integration
and native acceptance remain open; see
`docs/verification/mesh-cleanup-triangle-shape-source-20261125.md`.

Moved-source review continuation (source only): the desktop now hashes a
candidate without staging it. Explicit Apply rechecks the candidate and saved
project binding before the existing digest-verified staging and journaled
relink path. The legacy staging helper remains available for existing callers.
Integration and native acceptance remain open; see
`docs/verification/source-asset-registry.md`.

Garment panel reassignment continuation (source only): selected faces can move
to an existing panel; a whole-panel merge requires explicit confirmation that
the source identity is removed. Project history, stale-source, shared-lock and
retained-cloth-receipt boundaries remain in force. External references may
become stale. See `docs/verification/garment-panel-reassignment-source-20261125.md`.

Garment collision authoring continuation (source only): a human can review,
add, update or remove an existing garment's mesh-local collision capsules
through the revision-bound project history. Retained cloth receipts and locked
shared instances still refuse edits. No simulation or fit is implied. See
`docs/verification/garment-collision-authoring-source-20261125.md`.

Knife interior attribute continuation (source only): an explicit triangle-only
policy derives barycentric weights from exact face-local vertex and corner
lineage. The human knife preview, project patch, redo and replay carry the
choice; the historical default retains version-1 patch encoding. Unsupported
polygons refuse. Integration, native interaction and persistence acceptance
remain open; see `docs/verification/knife-triangle-interior-source-20261125.md`.

Inverse-skin continuation (source only): explicitly supplied binding/pose seeds
can now be expanded into bounded LBS/DQS variants and routed through the existing
review search while retaining failed candidates and Pareto alternatives. This
does not infer an unknown rig or establish runtime acceptance. See
`docs/verification/inverse-skin-method-expansion-20261125.md`.

Mesh-cleanup planarity continuation (source only): deterministic reference-plane
selection now looks past collinear leading corners and keeps unmeasurable cases
explicit. Integration remains open. See
`docs/verification/mesh-cleanup-reference-plane-source-20261125.md`.

Extrusion UV density continuation (source only): explicit per-local-unit UV
density flows through preview and version-5 patch replay; the historical
unit-density projection retains version-4 bytes. Integration remains open.
See `docs/verification/extrusion-side-uv-density-source-20261125.md`.

Extrusion UV projection continuation (source only): an explicit version-4
policy projects each side as an independent rectangle in each existing UV set,
preserving the cap and marking existing seam layers. Native and integration
acceptance remain open. See
`docs/verification/extrusion-side-uv-projection-source-20261125.md`.

Extrusion UV seam continuation (source only): the explicit version-3 side
reset also marks existing UV seam layers around the side surfaces; version-2
patch behavior remains unchanged. Side UVs still require an unwrap. See
`docs/verification/extrusion-uv-seam-policy-source-20261125.md`.

Extrusion side-attribute continuation (source only): an explicit cap/side
policy copies corresponding cap edge and corner values and resets new side
corners and vertical edges, including side UVs. Version-2 patches and the
preview carry the choice; integration remains open. See
`docs/verification/extrusion-cap-side-policy-source-20261125.md`.

Inset edge continuation (source only): an explicit ring/spoke policy copies
mixed boundary edge values to corresponding inner-ring edges and assigns typed
defaults to new spokes. It uses staged topology correspondence and version-3
patch replay; preview and native controls carry the choice. Integration and
backward-compatibility acceptance remain open. See
`docs/verification/inset-ring-spoke-policy-source-20261125.md`.

Integration verification (2026-11-12): the continuations below for:

- float32 geometry/UV fidelity and mirrored UV tangent domains
- saved-scene graph opacity, sheen and anisotropy (including normal maps)
- exact-neutral physical outputs
- single-evaluation and explicit-UV-domain material baking

were built together on main with the drafting grid, XYZ move/snapping, orthographic picking
and export handoff. They passed the full headless CTest suite, 228 of 228, including the
native D3D12 scene-renderer cases on a local GPU. Earlier notes below that call these
cases unbuilt or unrun predate that run. Interactive native-window and visual acceptance,
and target-consumer glTF/GLB import, remain open.

This sequence follows the specification's 0.1-to-1.0 staging. A milestone is
not complete because a type or stub exists; it requires a workflow, invariant
tests, persistence coverage, diagnostics, and an honest capability entry.

## 0.1 - current foundation

Source continuation (2026-11-25): the edge-split commands now stage up to 64
selected edges in stable order. The project-bound tool supports distinct mesh
owners, records
each existing persistent split patch and topology receipt, and publishes only
after the entire candidate validates. Undo restores each source mesh once;
redo replays the revision-bound patch chain. The desktop edge controls expose
the bounded batch. This source change has not been built or tested; integration
must verify adjacent-edge identity, attribute transfer/refusal, undo/redo, persistence,
and native input before acceptance. The direct single-mesh command uses a
staged snapshot rather than project receipts; shared-instance restrictions
remain in force.

Edge-split attribute continuation (source only): receipt-based weighted
vertex and per-face corner transfer now reaches the direct command, project
patch and durable replay; unsupported discrete interpolation still refuses.
Native and persistence acceptance remain open; see
`docs/verification/edge-split-attribute-transfer-source-20261125.md`.

Loop-cut attribute continuation (source only): project patches and replay
now transfer supported midpoint/corner values and invalidate connector-edge
attributes; source receipt lineage is retained. Integration and native
acceptance remain open; see
`docs/verification/loop-cut-attribute-transfer-source-20261125.md`.

Extrusion attribute continuation (source only): direct and project extrusion
copy supported vertex, face and object layers through receipt-based transfer.
Edge/corner layers still require an explicit side-surface policy; integration
remains open. See `docs/verification/face-extrusion-attribute-transfer-source-20261125.md`.

Inset attribute continuation (source only): receipt-bound local triangle
weights transfer supported vertex and corner values through direct commands,
project patches and replay. Edge layers and unsafe interpolation refuse;
native and persistence acceptance remain open. See
`docs/verification/face-inset-attribute-transfer-source-20261125.md`.

Source continuation (2026-11-25): direct single-mesh face inset stages up to
64 selected faces in stable order and publishes only after all insets succeed.
Direct edge and vertex bevel commands likewise stage up to 64 selected
components, using the requested width, segment count and profile. Batch
undo/redo refuses a changed mesh revision. Existing project-backed paths
continue to use persistent patch receipts; direct snapshots do not add project
receipts. These direct-path changes have not been built or tested; integration
must verify adjacent components, unsupported attribute/profile refusal, late
failure, stale history and undo/redo before acceptance.

Roadmap correction: the later work queue and current project source already
include bounded multi-edge dissolve, object-grouped component selection,
selection-ordered two-vertex merge, and supported vertex/corner attribute
transfer for project welds. These do not imply arbitrary dissolve, unrestricted
attribute transfer, or native visual acceptance. See the modeling entries in
the [work queue](CARTOGRAPHER_WORK_QUEUE.local.md) for their historical evidence.

- [ ] validate glTF/GLB float32 geometry orientation and large-coordinate admission: the 2026-11-12 integrated build and headless suite are recorded above; target-consumer import and visual acceptance remain pending ([scope and evidence](verification/gltf-float32-geometry-fidelity.md))

- [ ] validate glTF/GLB float32 UV preservation using the shared orientation gate: the 2026-11-12 integrated build and headless suite are recorded above; target-consumer import and visual acceptance remain pending ([scope and evidence](verification/gltf-float32-uv-fidelity.md))

- [ ] validate native PBR float32 geometry/UV orientation preservation: the 2026-11-12 integrated headless suite includes local D3D12 scene-renderer cases; interactive native-window and visual acceptance remain pending ([scope and evidence](verification/pbr-float32-fidelity.md))

- [ ] validate mirrored-UV generated tangent-domain preservation: the 2026-11-12 integrated build and headless suite are recorded above; normal-map visual acceptance remains pending ([scope and evidence](verification/mirrored-uv-tangent-domains.md))

- [ ] Accept source-only signed saved-scene anisotropy: explicit UV0 tangents,
  zero-preserving specular mixture, source/cache identity and direct-light
  reference/axis/persistence checks. The bounded UV0 normal-map continuation
  adds shortest-rotation shading frames and both conventions. The newer HDR
  path blends the isotropic split-sum result with bounded directional sampling.
  Rotated and reflected normal maps derive a separate shading frame from
  the shared authored UV set. Visual, energy and GPU cost acceptance remain
  open. The earlier direct-light build and headless suite are recorded above.
  See
  [the normal-map handoff](verification/saved-scene-anisotropic-normal-20261112.md)
  and [the original handoff](verification/saved-scene-anisotropy-20261112.md).


- [ ] Accept D3D12 saved-scene authored fur reflections. The shader sources
  apply the authored strand frame to direct lighting and to bounded GGX
  sampling of retained HDR radiance. The authoring and saved-scene source now
  preserve a coherent axis through sampler interpolation. Verify zero strength,
  rotated and reversed axes, mirrored tangent charts, SH patch fallback, energy
  and GPU cost.
  See [the saved-scene fur notes](architecture/biological-authoring.md#native-saved-scene-fur-highlights).

- [ ] Accept the glTF/GLB fur tangent handoff in Vanta. Source export requires a
  tangent frame for scalar, directly mapped and baked anisotropy, and carries
  a separate bake UV set when needed. See [fur highlight export](architecture/biological-authoring.md#preserve-the-fur-highlight-frame-in-gltf).


- [ ] Accept native saved-scene fur highlights. The direct-light D3D12 path
  carries the authored direction map, tangent frame and axis-preserving mips.
  Native saved-scene views retain RGBA16 cutout coverage, linear material
  data and strand directions through the
  [high-precision upload path](verification/masked-fur-mip-filter.md#saved-scene-rgba16-color-continuation).
  Native rendering and visual acceptance are pending. See [saved-scene fur highlights](architecture/biological-authoring.md#native-saved-scene-fur-highlights).

- [ ] Accept saved-scene sheen: the scalar Charlie/Neubelt base-layer mixture
  now includes bounded panorama lighting. Confirm directional and uniform
  HDR response, weight and metallic boundaries, clearcoat layering, stale
  environment refusal, cloth appearance and GPU cost. Independent sheen
  roughness/color textures remain open. The earlier direct-light build and
  headless suite are recorded above. See
  [the handoff](verification/saved-scene-sheen-20261112.md#panorama-lighting-continuation).

- [ ] Accept the source-only saved-scene graph opacity continuation: independent
  alpha/opacity bounds, multiplicative coverage, unchanged authored alpha mode
  and cutoff, saved-project replay and native masked/blended parity. The
  integrated headless suite and local D3D12 cases are recorded above;
  interactive visual acceptance remains open. See
  [the handoff](verification/saved-scene-graph-opacity-20261112.md).

- [x] projection-aware Front/Right surface and edge picking preserves affine source anchors and foreground ordering while retaining perspective reciprocal interpolation and existing source-admission gates

- [x] Top/Front/Right orthographic views feed saved-scene preview with preserved projection/scale, source-bound invalidation, bounded camera admission, conservative transformed-source depth fitting for Top, and independent authored-camera selection; CPU request integration and desktop compilation verified, native pixel acceptance still open

- [x] create-only application saves protect CLI mesh imports from replacing existing projects or orphan journals under the shared writer lease
- [x] repeatable headless CLI preparation acceptance for saved profiles, all four scopes, immutable replay, namespace/rollback refusal, relocation, and tamper detection; CPU bake suites remain independently runnable in D3D12 builds
- [x] native vertex merge controls use per-object cardinality for target/center weld and merge-by-distance; existing command validation remains authoritative for geometry and shared assets

- [x] CMake target graph and headless build
- [x] double-precision scene objects and cycle-safe hierarchy
- [x] editable polygon mesh with stable IDs and topology validation
- [x] persistent EdgeId/HalfEdgeId/CornerId records with deterministic face-boundary traversal
- [x] revision-bound atomic vertex MeshPatch with inverse generation
- [x] deterministic compiled mesh, normals, bounds, and source revisions
- [x] reversible transform command and history boundary
- [x] bounded root-level mesh instancing with shared asset identity, explicit local placement, and reversible history
- [x] heterogeneous production receipt/admission contract with stale-source and budget fail-closed checks
- [x] bounded production cook graph with deterministic ordering and minimal downstream invalidation
- [x] content-addressed derived-byte publish/read binding with stale-read rejection
- [x] versioned project format with atomic save/load
- [x] v6 project format with v1/v2/v3/v4/v5 compatibility, explicit meters/right-handed/Y-up contract, optional graph reference, bounded project-bound topology receipt lineage, generic scientific model records, and validated per-mesh attribute/UV persistence
- [x] v7 project format with v1-v6 readability, five provider-neutral world primitives, deterministic nested persistence, journaled replacement, and dangling authoring-binding rejection
- [x] v8 project format with v1-v7 readability and durable material, texture, sampler, variant, and material-region assignment authoring truth
- [x] v9 project format with v1-v8 migration and a durable source namespace that prevents same-name projects from colliding at destination mappings
- [x] v15 project format with v1-v14 compatibility, digest-bound engineering and CONDITION sidecars, and transactional camera/light source presentation records
- [x] v16 project format with v1-v15 compatibility and journaled, monotonic-revision curve-path source records
- [x] v17 project format with v1-v16 compatibility and journaled road-source semantics bound to exact curve revisions
- [x] v20 project format with v1-v19 compatibility and monotonic curve/road source tombstones across native undo/redo
- [x] native CONDITION road authoring for one cubic segment, revision-bound centerline/road updates, journaled command history, stale-snapshot refusal, and safe source-pair undo/redo
- [x] fixture-backed source-authoring vertical slices for CONDITION and DV012 engineering, with project-command history, native workspace projections, and admitted package handoffs
- [x] neutral preparation v1 with saved profiles, explicit asset/selection/assembly/scene scope, scoped material and texture closure, deterministic envelopes, cancellation, atomic compare-and-swap publication, CLI/desktop routing, and last-valid recovery
- [x] OBJ import/export with explicit feature-loss warnings
- [x] bounded ASCII PLY and binary/ASCII STL interchange with explicit feature-loss warnings
- [x] bounded glTF export profile with explicit feature-loss warnings
- [x] bounded uppercase-IUPAC FASTA sequence-genome exchange with explicit metadata/variant loss reporting and journaled CLI import
- [x] bounded VCF variant exchange with reference-digest, assembly, sample, one-based-coordinate, and provenance gates plus journaled CLI import
- [x] bounded GFF3 sequence-annotation exchange with reference-digest, explicit coordinate conversion, stable feature identity, escaped attributes, and journaled CLI import
- [x] bounded BED6 sequence-annotation exchange with reference-digest, native interval preservation, stable name identity, explicit score conversion, and journaled CLI import
- [x] bounded GTF 2.2 sequence-annotation exchange with reference-digest, quoted-attribute validation, explicit coordinate conversion, stable feature identity, and journaled CLI import
- [x] bounded morphology landmark-set exchange with structure-graph digest binding, stable ownership/coordinate frames, provenance gates, and journaled CLI import
- [x] public SculptStack authoring contract with durable layered strokes, surface constraints, masks/symmetry, parent-cycle rejection, topology-lineage publication receipts, and deterministic round-trip evidence
- [x] public GarmentAsset authoring contract with fabric intent, panels, seams, pins, cloth constraints, representation references, and digest-bound reference-drape receipts
- [x] deterministic box/plane primitives and reversible primitive/vertex editing commands
- [x] atomic single-face extrusion with reversible topology history
- [x] ephemeral object/vertex/face selection with context validation
- [x] validated single-face selection-to-tool adapter
- [x] explicit tool registry dispatching commands through editor history
- [x] project-bound tool context routing selected components to the owning mesh asset
- [x] project-bound selected-vertex position editing with topology-safe rollback
- [x] headless application/session boundary for the first authoring vertical slice
- [x] validated ephemeral workspace/pane state with a required viewport
- [x] stable compiled vertex/face identity mapping for future viewport picking
- [x] backend-neutral generational GPU handles, deferred submission retirement, render-graph validation, and offscreen viewport planning
- [x] backend-neutral device contract, semantic command IR, CPU reference execution/raster acceptance, and RGBA32F texture sampling
- [x] deterministic CPU PBR/HDR, shadow-PCF, and temporal-history reference contracts
- [x] GPU preparation ABI, explicit vertex layouts, canonical render pass plan, packaged native shader sources, and bounded D3D12 execution evidence
- [x] precision-role kernel contracts, local evidence receipts, artifact identity, explicit fallback boundaries, and bounded native receipt validation
- [x] evaluation graph identity/DAG validation, deterministic digest, cache key, and stale-publication gate
- [x] bounded versioned evaluation-graph serialization with hostile-input rejection
- [x] domain-specific attribute layers with explicit topology-transfer policy
- [x] stable-ID topology provenance adapter with revision-bound receipt mapping and explicit created/deleted mappings
- [x] workflow benchmark ledger with honest per-domain closure status
- [x] bounded worker-backed evaluation scheduler with unpublished candidate receipts
- [x] scheduler priorities, cancellation and device-submission jobs; background sculpt preview evaluation
- [x] vendor-neutral web geometry C1-C5 slice: deterministic leaf clustering, root hierarchy, revision-bound FaceId provenance, bounded runtime-page payloads, package reader/writer, and structural corruption tests
- [x] web geometry evaluation-graph publication and downstream-closed incremental invalidation with cluster/page dirty identities
- [x] web geometry read-only cluster diagnostics snapshots with explicit grouping-only warnings and package-bound conservative error receipts for editor/problem consumers
- [x] web geometry backend-neutral cluster-overlay projection math with explicit matrix conventions, clipping, viewport bounds, and fail-closed non-finite handling
- [x] web geometry deterministic package-bound page-interest planning from visible overlay identities without residency mutation
- [x] public surface-fidelity first milestone: revision-bound SurfaceDomain, bounded differential/frequency analysis, geometry-only baseline, geometry-derived NDF, directional visibility closure, CPU radiometric envelopes, appearance admission, representation tree, and derived downstream consumer fidelity package
- [x] native Surface Fidelity workbench instrument: explicit triangle-budget preview, appearance admission readout, revision-bound ghost overlay, and stale-preview invalidation without authoring mutation
- [x] public surface process contracts: explicit migration receipts, material stratigraphy/depth exposure, deterministic weathering state, manufacturing history, contact graph, semantic edge profiles, and material-derived geometry intent without authored-topology mutation
- [x] standalone surface workflow tranche: deterministic candidate planning, append-only evidence reuse, face/edge/material/process/semantic invalidation, and scene-wide fidelity budget selection
- [x] bounded native surface graph spectrum reference: revision-bound domain graph, mass-normalized Laplacian, deterministic low modes, signal coefficients, and CPU acceptance/benchmark receipts
- [x] bounded equal-bin surface distribution metrics: normalized weights, Jensen-Shannon, Fisher-Rao, Wasserstein/EMD, and capped Sinkhorn receipts with explicit support matching
- [x] bounded constrained QEM candidate compiler: plane quadrics, protected domain boundaries, deterministic collapse receipts, exact target admission, and output topology validation
- [x] QEM-to-distribution normal closure receipt: area-weighted source/candidate normal histograms, correlated distribution metrics, area residual, and revision-bound validation
- [x] bounded geometric visibility closure: explicit hemisphere rays, source/candidate occlusion histograms, average visibility residual, and fail-closed receipt validation
- [x] public perceptual evidence tranche: source-anchored residual/base records, protected role maps, visual feature recall, measured cost-quality frontiers, and certification-aware budget selection
- [ ] private algorithmic representation and continuity work remains outside the public build boundary and requires separate release review
- [x] next-level polygon representation inheritance with deterministic
  view/material/constraint/fracture policy execution and bounded fracture
  geometry materialization; downstream consumer/runtime admission remains
  out-of-repo
- [x] backend-neutral surface-identity buffer planning and revision-bound CPU temporal-history rejection; native shader binding and GPU acceptance remain deferred
- [ ] web geometry downstream consumer import admission, native overlay rendering/pointer integration, and native runtime admission
  - A verified decoded triangle can now be outlined in the native viewport after pointer inspection. The outline clips to the captured view and follows the same capture lifetime as the face result. See [decoded triangle outline](verification/web-geometry-desktop-source-20261125.md#decoded-triangle-outline).
  - A captured bounds candidate with a payload now supports a CPU triangle check at the exact captured pointer and projection. The result identifies the decoded face and triangle or reports a miss or depth tie. See [decoded candidate pointer inspection](verification/web-geometry-desktop-source-20261125.md#decoded-candidate-pointer-inspection).
  - The native Surface Fidelity inspector now decodes the current projection's requested pages on demand and reports verified CPU geometry counts. See [desktop projected page inspection](verification/web-geometry-desktop-source-20261125.md#desktop-projected-page-inspection).
  - The package SDK now decodes an explicit page set against its expected digest and whole-page budget. Vanta's optional intake tool validates the leaf mesh and can publish a native VA geometry asset from the verified pages. GPU residency and game-scene admission remain pending. Projected-page reads now validate the exact page-interest plan at the SDK boundary. See [page reads and Vanta intake](verification/web-geometry-desktop-source-20261125.md#page-reads-and-vanta-intake).
  - Vanta's optional Vulkan intake mode calculates the leaf hierarchy candidates on the device and resolves the source face on the CPU. Frame ownership and sustained device residency remain open. See [native hierarchy trace](verification/web-geometry-desktop-source-20261125.md#native-hierarchy-trace).
  - Vanta's still renderer can opt into retained-page primary visibility with the frame's original material bindings. This path uses the compiled scene's exact triangles. See [material-bound frame visibility](verification/web-geometry-desktop-source-20261125.md#material-bound-frame-visibility).
  - Surface Fidelity can save the inspected mesh's Web Geometry package and copy its revision and SHA-256 for Vanta. The CLI shares the create-only export path. See [desktop package export](verification/web-geometry-desktop-source-20261125.md#desktop-package-export).
  - Vanta's optional still renderer can bind a pinned authored package to an exact glTF or native VA mesh. Cartographer now rejects overlapping and unused flat triangle reference ranges. See [authored hierarchy in the Vanta still frame](verification/web-geometry-desktop-source-20261125.md#authored-hierarchy-in-the-vanta-still-frame).
  - Cartographer checks that representative parents reuse triangles from their own homogeneous descendant subtree. Full-package admission also compares the aliased position and normal payloads against their source triangles. Vanta's authored LOD trace consumes those pages through an explicit error policy. See [authored parent payloads](verification/web-geometry-desktop-source-20261125.md#authored-parent-payloads).
  - The headless CLI can export one authored mesh and admit the derived package against an expected revision and content digest. The existing consumer and runtime gates apply their limits before allocating the corresponding section tables. See [headless package handoff](verification/web-geometry-desktop-source-20261125.md#headless-package-handoff).
  - Page-interest planning now requires a complete cluster projection. A receiver can verify the plan's exact cluster-to-page mapping against the current package before using it as an I/O hint. Native residency and rendered visibility remain integration work. See [page-interest package validation](verification/web-geometry-desktop-source-20261125.md#page-interest-package-validation).
  - Source progress: the desktop bounds capture can relate a selected-mesh CPU projected face to captured candidate provenance and compare it with captured authored and linked mesh depth. Linked source IDs stay out of project picking. Ambiguity, incomplete data and the lack of GPU/material visibility are explicit. Integration and native acceptance are still open; see [desktop source handoff](verification/web-geometry-desktop-source-20261125.md).
  - Desktop source offers an explicit, bounded local compile of one selected mesh, a read-only CPU editor-camera/plan-view cluster-bounds overlay with Alt-hover candidates, explicit capture and inspection of all bounded candidates and their source-face IDs, a distinct outline for the explicitly chosen current candidate, and package-bound page-interest inspection for the last projection. This is diagnostic source integration, not exact geometry picking or runtime admission; native acceptance, rendered-viewport parity, and downstream/runtime integration remain open. See `docs/verification/web-geometry-desktop-source-20261125.md`.
- [x] project-package graph reference binding, journal/checkpoint preservation, polygon topology-provenance adapter, v5 scientific-model and v5 project-bound topology receipt persistence
- [x] opt-in Windows D3D12 adapter/resource boundary and native identity smoke acceptance
- [x] bounded D3D12 native acceptance tranche: runtime DXIL suite, offscreen sampled-material PBR into an HDR target, HDR-to-display tone-map execution/readback, shadow-depth execution/readback, temporal resolve over current/history/motion inputs, storage-texture compute dispatch/readback, deferred descriptor/resource lifetime, typed DXGI back-buffer import, resize/present, desktop launch smoke, and an 8K temporal dispatch with bounded probe readback on the Quadro P5200
- [x] D3D12 native timestamp capture, queue-aware compute shader states, in-flight command-context reuse, and a warmed ontology-identified temporal-kernel stress benchmark with separate GPU/host timing receipts; invariant temporal bindings are hoisted out of batched dispatch loops after same-adapter A/B measurement
- [ ] D3D12 production backend with full render-graph parity (PBR/HDR/IBL/shadow/temporal execution, final presentation integration, input/DPI workflow, and GPU performance/8K frame evidence remain)
- [x] SHA-256 content-addressed blob store with atomic publication and integrity verification
- [x] append-only revision-bound journal with hash chain, verification, replay callback, content-addressed checkpoints, and staged transaction publication
- [x] authority-preserving `carto_ui` foundation with design tokens, density/theme/operator/workspace state, operation/problems projections, shortcut routing, and bounded local preferences
- [x] canonical workspace registry with validated availability, future-workspace reasons, and workspace-specific default layouts
- [x] full docking, named workspace arrangements (Studio legacy, Scene, Review) with per-arrangement bounded atomic layout persistence, OS-level viewport and instrument tear-out, and offscreen platform-window recovery (desktop source integration; native visual/click-through/DPI/resize acceptance, clean-machine packaging, and workspace registry integration evidence remain pending)
- [ ] Vulkan resource backend and viewport (optional source path present; SDK/GPU acceptance pending)
- [x] directory project package layout, human-readable manifest boundary, and optional document-bound graph snapshot reference (the SQLite database, migrations, integrity scan, and cache separation are now covered by the line below)
- [x] content-addressed evaluation-graph snapshot reference in the package manifest
- [x] SQLite WAL authoring database, migrations, integrity scanner, and cache separation
- [x] read-only startup recovery inspection plus explicit human recovery of the latest verified snapshot-bearing journal entry
- [x] explicit desktop recovery action with dirty-session discard decision over the verified snapshot-envelope replay path
- [x] automatic startup recovery and crash-injection acceptance
- [x] bounded opaque C ABI smoke surface with a C compiler/linker fixture
- [x] opt-in shared-library packaging for the bounded C ABI with explicit platform symbol visibility
- [x] bounded ABI range negotiation; C++/Python/C# bindings remain deferred
- [x] capability provider lifecycle/resolve foundation
- [x] sandbox-default bounded plugin envelope foundation with fail-closed
  permission and manifest-capability admission
- [x] host-side neutral plugin result admission bound to request identity,
  bounded object payloads, and optional source revisions
- [x] host-side plugin execution-budget contract with bounded wall/CPU/output
  declarations and result-size enforcement
- [ ] Marketplace publication integration for Cartographer plugins. The
  read-only package inspection binds publisher, host-approved signing key,
  archive digest and target compatibility. A source-only CLI candidate caller
  now exercises the inspector with a caller-supplied key; the desktop Modify
  instrument also exposes a read-only conditional inspection of captured
  bytes. Marketplace authority,
  production caller wiring and acceptance remain pending. See
  [plugin architecture](architecture/plugins.md) and
  [desktop source handoff](verification/plugin-publication-candidate-desktop-20261125.md).
- [x] built-in provider registration beyond the OBJ gate (OBJ import/export, PLY
  import/export, STL import/export, and glTF/glb export all pass through the
  lifecycle-gated registry), isolated provider process execution with runtime
  wall/CPU/output budget enforcement (Windows; crash/resource containment only,
  no filesystem/network sandbox); detached bounded triangle-mesh validation,
  result framing, installed-package preparation, and journaled human review of
  unverified geometry and a local capture review UI with a bounded multi-view
  wireframe schematic are present in source;
  production orchestration, authenticated provenance, and native acceptance remain pending
  ([source handoff](verification/plugin-geometry-source-20261125.md))
- [x] generic scientific substrate with typed entity IDs, regions, boundaries,
  interfaces, fields, studies, results, parameters, probes, provenance,
  deterministic serialization, and journaled `.carto` admission
- [x] bounded morphology structure/attachment/landmark/growth-domain graph, with
  field-linked direction/rate/anisotropy/stage bounds, and semantic
  functional-genome records with deterministic gene/module/neural-value and
  source/lineage/program-identity diff, optional source-digest/lineage identity,
  and persistence; cross-domain acceptance fixtures cover human-organ,
  plant-root, insect-limb, and vascular-tree archetypes without domain-specific
  runtime semantics
- [x] bounded developmental stages/instructions, evidence-bearing traces with
  optional tissue assignment and parameter-value evidence, and generation-checked
  lineage/mutation/recombination receipts with cross-reference
  validation, including a 100-generation mutation-lineage acceptance fixture, plus
  deterministic planned-vs-observed timeline, instruction-impact projections,
  and source-level developmental-program diffs for stage/instruction/module changes
- [x] bounded morphometric observations, shape signatures, and explicit
  structure-to-structure comparisons with finite/range/reference validation,
  plus deterministic fail-closed bilateral landmark, explicit correspondence,
  rigid/scale-normalized/principal-axis alignment, signature-comparison previews,
  and CPU-only landmark measurement previews for distance, segment length, arc
  length, angle, branch angle, ratio, planar polygon area, explicit tetrahedron
  volume, centroid, bounding dimensions, and deterministic principal axes with
  explicit ownership/frame/cardinality validation, planarity/non-degeneracy
  rejection, eigenvalue-gap rejection, and zero-denominator rejection; explicit
  shared-frame surface metadata deltas report displacement, normal displacement,
  curvature, thickness, and normal-angle differences without inferring surfaces;
  explicit lineage-to-signature bindings now produce a deterministic bounded
  CPU evolutionary-morphospace projection with raw/unit-box normalization and
  parent trajectories, including recombination parents, without statistical
  fitting or provider execution
- [x] bounded revision-bound Cartesian parameter-sweep previews with canonical
  axis ordering, authored-bound enforcement, fixed-parameter carry-through,
  deterministic case expansion, and case-count safety caps; sweep planning
  remains separate from provider/solver execution
- [x] bounded sequence-genome contigs and explicit variants with uppercase IUPAC,
  coordinate/reference matching, digest, and provenance validation
- [x] bounded provider-neutral FASTA, VCF, GFF3, BED6, GTF 2.2, and rooted
  single-parent Newick exchange surfaces with explicit coordinate/identity
  envelopes, preservation dispositions, strict fail-closed parsing, and
  journaled CLI admission; Newick rejects reticulation and does not replace
  native lineage identity
- [x] bounded anatomy ontology-table exchange preserving namespace/accession,
  term hierarchy, labels, categories, definitions, ontology version, and source
  release with strict schema/provenance gates and journaled CLI admission;
  ontology terms remain semantic authoring data
- [x] bounded anatomy terms, tissue/organ categories, structure-bound parts,
  ontology version/source-release metadata, typed tissue regions with
  stage/developmental/physical metadata and geometry bindings, partonomy, and
  typed relations with cycle/reference validation
- [x] bounded anatomy-provider publication bindings with semantic IDs,
  laterality, source project revision, geometry/license lineage, local edits,
  typed part/structure validation, and an explicit source/digest-bound
  authoring candidate gate plus a deterministic provider-neutral candidate
  envelope and CLI export/inspect path
- [x] bounded scientific replay capsules with source revision, provider/solver,
  seeds, parameter references, external dataset digests, expected output
  digests, and explicit provenance
- [x] bounded field-visualization descriptors with finite display bounds,
  palette/stage intent, field/region reference validation, and derived
  CPU-only scalar sample-to-color, vector glyph, slice-plane,
  marching-squares contour, bounded marching-tetrahedra isosurface,
  bounded front-to-back volume projection, single-probe readout, and bounded
  2D streamline previews
- [x] bounded provider-import lineage receipts with source/provider identity,
  admitted/considered counts, warnings, feature-loss notes, explicit
  preserved/converted/ignored/unsupported/ambiguous/repaired dispositions,
  v1-compatible nested decoding, and provenance
- [x] provider-neutral functional-genome exchange envelope binding one source
  preservation receipt to a canonical semantic digest, with fail-closed
  tamper and sequence-genome substitution checks, plus stable-ID guarded gene
  replacement/removal for re-exported authoring edits and journaled CLI
  import/inspect/edit/export workflow
- [x] bounded phenotype-capability derivations with forward/reverse typed links
  to morphology, genome, developmental instructions, and development traces,
  plus derived forward/reverse trace queries
- [x] bounded gene-regulatory edges and spatial-expression records with typed
  gene, stage, structure, region, and field targets
- [ ] provider execution, rendered field visualization, and external biology provider / downstream consumer
  execution handoff
  - Source continuation: the biological desktop instrument can inspect a
    digest-matched scalar sample blob as a bounded, indexed grayscale strip
    with original values on hover. This is not a spatial field renderer or
    provider execution; native acceptance remains open. See
    `docs/verification/biological-field-desktop-source-20261125.md`.
- [x] stable object/vertex/edge/face selection identity through the editor, application snapshot, headless UI, and source-wired viewport picker (native acceptance pending)
- [x] backend-neutral revision-bound viewport hit, box selection, and drag-session contract with explicit cancellation and stale-revision rejection (native picker and device acceptance pending)
- [x] bounded native frontend/application routes for selection conversion/expansion/shortest path, root-mesh instance batches, exact-byte source relinking, and human lightmap UV candidates; live-source and project-generation admission for viewport decals ([repair ledger](verification/frontend-backend-wiring.md); shared UI/backend tests and desktop compilation, native click-through acceptance pending)
- [x] viewport-first studio design refresh from the supplied attachment, with unified native theme/density, responsive shared chrome bounds, scene/asset filtering, and grouped Inspector ([design ledger](verification/frontend-design.md); broader multi-monitor/device/DPI acceptance remains open)
- [x] native world-axis move integration: independent X/Y/Z projected handles keep Front X/Y and Right Y/Z editable when the hidden axis collapses; Y read-only preview, grid and spatial geometry snapping route through the existing undoable transform command, while Plan retains elevation-independent X/Z snapping (focused CPU coverage and desktop build; native pointer/pixel acceptance remains pending; no project schema change)
- [x] viewport workspace tranche: named dock arrangements that keep the viewport central and substantially larger in Scene and Review while Studio keeps the legacy proportions and persisted layout untouched, per-arrangement bounded atomic INI persistence beside the legacy file, a separate bounded atomic marker/view-settings preference, 3D Perspective / Top (Plan X/Z) / Front (X/Y) / Right (Z/Y) named views through the existing editor and plan cameras with per-view pose retention, and Shaded/Structure/Depth plus full-color/monochrome display modes labeled as CPU painter projections with explicit no-GPU-readback capability text (desktop source integration plus desktop workbench/view-settings suites; populated native view switching, detach/dock, resize, focus, and dirty-save/reopen are recorded in the [viewport workspace ledger](verification/viewport-workspace/EVIDENCE_LEDGER.md); multi-monitor, arbitrary DPI combinations, and authored-camera GPU preview remain pending)
- [x] studio modules: a `StudioHost` interface is the only path from a studio to the desktop shell (UI controller, actions, file dialogs, feedback, instrument frame); the Engineering studio and its drafts moved out of the shell into `engineering_studio.cpp` (cross-compiled and linked for Windows; not yet exercised in a running desktop; the remaining studios still live in the shell)
- [x] VANTA indirect lighting in the D3D12 scene shader as the explicit `SceneIndirectLightingModel::vanta_photoreal` request option: colored multi-bounce AO, multiscatter GGX split-sum, horizon-clamped reflection and specular occlusion (legacy stays the default and its render identity is unchanged; the shader is compile-checked, not yet visually matched against VANTA)
- [x] VANTA contact-hardening shadow filter (3x3 blocker search, filter width from the receiver-to-blocker gap, nine bilinear taps) in the scene shader's `vanta_photoreal` variant at a fixed 2-texel softness, and `cartographer_scene_render --lighting legacy|vanta`
- [x] VANTA lighting in the native authoring viewport as `AuthoringLightingModel::vanta_photoreal` (indirect terms plus contact-hardening shadows at shadow radius 2, VANTA's 4x4 tent at radius 1), selected by the desktop's Display & shading > Lighting menu; the CPU reference renderer stays standard. Compile-checked; screen-space contact shadows and a visual match against VANTA remain open
- [x] source-bound native Inspector transform/vertex drafts with retained stale edits, explicit reload, owner/project-scoped text fields and live UI commit preflight ([repair ledger](verification/frontend-inspector-drafts.md); broader populated native acceptance remains open)
- [ ] persistent topology edit patches, loop/ring modeling operators, edge-edit tools, and broader modeling tool interaction (receipt-aware edge-loop/edge-ring/boundary/fan/region/path traversal, deterministic vertex/edge/face conversion, one-start shortest-path selection, session-local repeat/adjust-last replay, bounded incident-edge vertex slide, vertex patches, two-vertex target/center weld, selection-bound non-transitive merge-by-distance, bounded coplanar internal-edge dissolve with simple concave-boundary triangulation, bounded 1..64-segment internal-edge bevels and closed triangular-fan vertex bevels with 3..64 incident faces and simple planar caps, including deterministically ear-clipped concave caps whose planar source boundaries use a shared edge fraction, compatible triangle-to-quad conversion, bounded arithmetic numeric/grid-snapping substrates, revision-bound vertex/edge-midpoint/face-center candidate discovery, all-quad midpoint loop cut, and single-face planar knife cut with existing face-vertex endpoints exist; bounded human viewport knife routing dispatches through persistent patches and loop-cut now has guarded edge picking plus ambiguity feedback; arbitrary vertex-fan topology, bevel profiles beyond the bounded source continuation below, broader attribute transfer and triangle pairing, native loop-cut edge-pick/click-through acceptance, broader viewport projection and marker acceptance, topology patches for unsupported operators, and native input acceptance remain pending)

The orphan-vertex inspector can now show bounded incoming attribute references
and explicitly expand a transient selection through orphan referrers before
the existing human removal review. Surviving references, incomplete scans and
groups above 16,384 refuse expansion; no edit is authorized by the report.
Removal patches over 4,096 IDs use a version-2 format, while smaller patches
retain version 1. Native and replay acceptance remain open. See
`docs/verification/unreferenced-vertex-removal-kernel-source-20261125.md`.

Bevel attribute continuation (source only): object layers, unanimous incident
face values, unanimous edge values across affected source faces and unanimous
receipt-bound vertex values survive supported edge/vertex bevels; continuous
values also interpolate through geometrically proven parent segments. Corner
values use face-local provenance and require matching shared boundaries; marked
UV seams refuse. Unsupported domains, unweighted conflicts and removed vertex references refuse. Preview,
commit and replay share the adapter; see
`docs/verification/bevel-unanimous-vertex-attributes-source-20261125.md`.

Bevel accepts mixed sharp flags when every marked edge survives by identity.
New bevel edges are smooth in that case. An edit that would lose a marked
edge still refuses. Unanimous support retains existing patch replay behavior.

Human vertex bevel now admits convex corners on bounded planar polygon fans.
The source cut checks both remaining face geometry and the closed cap, and
preserves legacy triangular replay and the agent's triangular admission.
See `docs/verification/concave-vertex-bevel.md`.

Discrete topology transfer continuation (source only): edge split, knife cut,
loop cut and inset may copy vertex/corner categorical values only when all
source values agree. Unproven generated values, conflicts and invalid vertex
references refuse the staged edit. See
`docs/verification/discrete-topology-transfer-source-20261125.md`.

A knife cut can now keep discrete values at generated interior vertices and
corners when the complete parent face agrees. Numeric interior data keeps
its typed defaults unless an explicit interpolation policy is selected. Conflicts still refuse before mutation, and the same
adapter serves preview, commit, and replay.

The human knife's separate polygon interpolation option uses the source
compiler's triangles for continuous vertex and face-local corner attributes.
Exact shared-edge points can use the two common source vertices; ambiguous or
degenerate coverage refuses. Discrete values still need full-face agreement.
Version-3 patches retain this explicit choice, while
versions 1 and 2 keep their historical policies. This is source-only; see
`docs/verification/knife-polygon-interior-source-20261125.md`.

Model Modify can preview an adjustable cut fraction across a quad ring.
The seed's endpoint direction carries through each opposite side. Rings that
reverse that direction refuse an offset cut. The preview and commit use the
same attribute-transfer path. Midpoint cuts retain version-1 patch bytes, and
offset cuts use version 2. Native input and replay acceptance remain open.

Inset edge policy continuation (source only): an explicit native option copies
unanimous source-boundary edge values to generated edges, with 3–64 boundary
edges, complete provenance and a version-2 replayable patch. Default insets
still refuse edge layers; single-face preview uses the same policy and displays
geometry only. See
`docs/verification/inset-uniform-edge-policy-source-20261125.md`.

Bevel profile continuation (source only): a human can select a bounded
flat-to-rounded-to-fuller edge profile, or an indented-to-flat-to-raised
vertex cap profile. Non-default vertex profiles require multiple segments;
concave caps use faceted per-triangle centers. Profiles are carried by versioned, revision-bound mesh
patches and replay; historical defaults retain version-1 patch representation.
Other vertex-cap shapes and native visual acceptance remain open. This
continuation has not been built or tested.

Numeric transform continuation (source only): the existing world/local-axis modal
now projects a labeled, uncommitted origin marker and movement line into the
CPU viewport, plus a bounded wireframe of visible meshes in the selected
hierarchy at their candidate poses (origin-only if the source or budget fails).
The modal supports move, rotation delta and local/uniform scale, including
percent scale factors. It shows original and candidate local rotation or scale.
The modal can switch valid axis locks against the same pinned source; Enter
from the expression field confirms and Escape cancels while the modal owns
shortcuts. Confirmation rechecks project generation, revision, selection, and target lock
before using the generation-fenced inspector command. The wireframe samples
the frame's authored scene depth after clipping to the viewport. The moving
hierarchy's original triangles are excluded from those queries. Native
interaction and visual acceptance remain open.
See `docs/verification/numeric-transform-preview-source-20261125.md`.

The shared bounded numeric parser now reads decimal-dot expressions independent
of process locale and refuses out-of-range conversion. This source change has
not been built or tested; native interaction and locale acceptance remain open.

Mesh-edit preview continuation (source only): candidate segments now track
which have actually been drawn across camera views for the current candidate.
Confirmation retains the current-overlay requirement; the coverage count makes
unseen segments explicit. Three bounded depth samples per segment reduce
partial-occlusion ambiguity; they are not a pixel-accurate visibility proof.
Camera-based previews use the frame's projected depth index and spend the
check budget on nearby triangles. Overlapping owners at the front depth
withhold coverage. Dense buckets can still limit coverage. Native acceptance
needs mixed-owner overlaps, an occluded edge on the same object, and a large
scene with sparse local candidates.
Plan view now captures the same authored mesh coverage while editing. It
compares world-Y depths for edge previews and uses that capture for selected
knife-face visibility. Integration still needs overlapping meshes at positive
and negative elevations, edge-on projections, and the capture-limit refusal.

The Model Inspector, Tools, and Modify panels share a single candidate for
face inset, face deletion, and edge split. Inset policy, orphan cleanup, and
split factor changes invalidate the previous overlay before Apply. Native
acceptance still needs to cover panel switching, occlusion, and undo/reopen.
The Model inset preview now stages selected faces across unshared meshes in
the persistent command order. It verifies the ring and spoke provenance and
requires viewport coverage before Apply. Both authored edge-transfer policies
use the same preparation as persistence. Integration needs a later-face
refusal, mixed mesh transforms, and an obscured ring or spoke.
Grouped Model extrusion uses the same ordered patch preparation and settings
as Apply. The overlay resolves surviving generated edges on the final staged
mesh after all selected faces have been processed. The moving cap and side
edges respect foreground depth from other objects. Native acceptance still
needs adjacent selections, projected side UVs and later-face refusal.
Face deletion previews also cover bounded selections across unshared meshes.
Each unique edge is projected from its owning object, and confirmation
requires coverage of every marked edge. Apply retains the existing atomic
deletion command and per-face patch receipts. Integration still needs two
objects with overlapping local IDs, a hidden edge, and a refused later mesh.

The freehand knife resolves boundary snaps with the active viewport
projection. It checks that the selected face is visible along the stroke,
including against other faces on the same mesh, and refuses a source face
intersecting the camera near plane. Native placement and occlusion acceptance
remain open.

Modify can find compatible neighbors of one selected triangle on a bounded,
unshared mesh. Choosing a neighbor stages the shared diagonal for review.
Explicit human pairs go through preview confirmation and the existing
persistent patch. Neighbor discovery, preview, commit, and replay share
attribute transfer. Object and vertex values survive by identity. Face and
shared corner values must agree, and the diagonal must have no marked UV seam
or other authored edge value. Continuous corner values are retained per corner.
The resulting quad may interpolate across a different diagonal when rendered.
Native acceptance remains open for textured pairs, refusals, and undo/reopen.

Internal-edge dissolve shares those transfer rules for one edge and ordered
batches. The removed edges identify connected source face groups. A group
must have one surviving face and agree on its face and shared corner values.
Edge dissolve and triangle pairing retain sharp flags and UV seam flags on
surviving edges. Both refuse removal of a marked edge and unsupported edge
layers. Dissolve also refuses removal of authored interior corners. Batch
patch and replay acceptance remain open.

Model Modify can preview a dissolve batch of up to 64 edges on one object.
The overlay uses the exact removed edge IDs from the staged edit. Each edge
must have been visible before confirmation, with a current overlay still in
view. Native acceptance remains open for occlusion, stale selection, and undo.

Face poke now retains boundary attributes and copies the parent face values
to its child triangles. The center uses the same equal weights as the mesh
kernel. Discrete values must agree at their sources, and new spoke edges
receive typed defaults. Preview, mutation, and replay share the adapter.
The Model preview stages all selected faces in the persistent command order,
tags generated spokes by owning mesh, and requires coverage of every spoke
before Apply. The direct tool remains available through its existing command.
Native integration still needs attribute refusals, cross-object overlap,
and grouped undo and reopen.
Face merge provenance now scopes mappings to the authored attribute domains.
Native and replay acceptance remain open for sparse layers and UV boundaries.
Parameter changes reset this coverage. Native input and visual acceptance remain
open. See `docs/verification/mesh-edit-preview-coverage-source-20261125.md`.

The optional native source path is intentionally not marked complete by the
presence of a window class or renderer type. The CPU device supplies the
offline semantic acceptance rung, including texture sampling and bounded
lighting/temporal references. The bounded D3D12 path now has passing local
evidence for runtime DXIL production, sampled-material PBR/HDR/tone-map,
shadow-depth, and temporal-resolve graphics/compute execution, descriptor/resource retirement, typed swapchain
import/resize/present, a desktop launch smoke, and an 8192x8192 temporal
dispatch with bounded RGBA32F probe readback on the Quadro P5200. Those receipts
do not claim full IBL/render-graph scheduling parity, final output encoding,
input/DPI behavior, or full 8K presented-frame throughput.
ADR-0010 records the decision to retain the existing optional Vulkan path as
compatibility-only. Its headless mesh/readback rung does not establish
production rendering parity; the path remains separately gated and is not a
production-renderer claim.

The cross-repository tranche is also intentionally split. A valid hash chain or
content-addressed blob is not a recovered project, SQLite package, or promotion
receipt until the owning checkpoint replay, database, and user-visible recovery
workflows are independently tested. The staged transaction boundary now carries
an optional graph reference through document, journal, and checkpoint state, but
does not make the package manifest and document database one atomic multi-file
commit.

## Cartographer as downstream consumer world compiler

The compiler tranche turns Cartographer from a scene authoring tool into the
durable authoring truth and neutral prepared-product compiler for a downstream consumer
world: Cartographer owns durable authoring truth and neutral, versioned,
digest-bound prepared products; downstream consumer owns runtime embodiment; games own
domain truth. Every product below is a headless, serialization-ready record
with fail-closed validation — no engine types, runtime handles, or mutation
authority — and each tranche is implemented with tests. downstream consumer lowering and
game adapters live outside this repository; native-evidence and full-game
acceptance tiers are deferred to downstream consumer/game integration.

- [x] prepared intermediate representation: neutral preparation with saved v1 profiles now extended by [preparation profile v2](format/preparation-profile-v2.md) per-product-class inclusion toggles and approximation error budgets with v1 read compatibility, explicit stable-ID scope, destination-neutral [prepared scene envelopes](architecture/prepared-scene-envelope.md), atomic compare-and-swap publication with dependency-closure digests, and last-valid recovery
- [x] semantic ABI tranche ([semantic extension](architecture/semantic-extension.md)): digest-bound `SemanticSidecar` with donor-owned opaque payloads, per-field native-lowerable versus game-owned ownership manifests, a fail-closed cross-game schema registry, digest-bound tag lowering maps, explicit game-owned-preserving migration plans, read-only inspection/query, and v10 project format persistence that stores sidecar bytes verbatim and never parses them
- [x] ports tranche ([connection ports](architecture/connection-ports.md)): neutral `ConnectionPort` records with reference frames and namespaced compatibility vocabularies, capability contracts, pure fail-closed compatibility checks, acyclic typed connection graphs, and strict never-promoted acceptance tiers with runtime attachment state fenced out of authoring truth
- [x] physical twin tranche ([physical twin](architecture/physical-twin.md)): derived geometry evidence, downstream consumer catalog identity-only material intent, construction profiles, deterministic mass derivation receipts, the physical surface ledger, ground-pressure evidence, and conservation-checking twin acceptance receipts, with game-owned condition state fenced out of canonical digests
- [x] collision tranche ([collision representations](architecture/collision-representations.md)): primitive/compound/convex/triangle candidate fits over compiled authoring meshes, measured error metrics and digest-bound threshold policies, per-game collision profiles, per-node motion policies, and certified-variant selection receipts that never certify a fallback
- [x] bounded public hydro geometry and collision-reference tranche: source-bound bathymetry, wet/dry and shoreline products, volume-closed runoff, graph-bound boundary flux, and fluid surface contact; CPU-reference evidence only
- [x] navigation products tranche ([navigation products](architecture/navigation-products.md)): regions, routes, corridors, structure access points, off-mesh link candidates, agent profiles, and a digest-bound prepared navigation envelope with compile-time fences against dynamic cost or knowledge fields
- [x] public biological authoring contract ([biological authoring](architecture/biological-authoring.md)): reusable microstructure fields, anatomical/tissue/attachment layers, morphology stages, kinematic correspondence, digest-bound biological representation correspondence, prepared-publication receipts, deterministic serialization, and fail-closed reimport/publication gates
- [x] anatomical secondary deformation contract (`carto::deform::AnatomicalDeformationProvider`): muscle attachment, soft-tissue region and joint corrective records with optional corrective morph binding, pose input validation, and checked evaluate/deform entry points that fail closed on any provider frame or vertex outside the rig's declared ranges; the evaluator is an optional provider and the public build ships none
- [x] terrain foot placement contract (`carto::pose::TerrainContactProvider`): host-owned ground sweeps, per-foot chain records, a checked plan (known feet, walkable unit normals, targets inside the probe window, pelvis drop no deeper than needed) and `solve_terrain_contact`, which lowers the pelvis, solves each grounded leg with the public two-bone IK and verifies the residual; the ground-probe planner is an optional provider and the public build ships none
- [x] garment drape contract (`carto::production_authoring::ClothDrapeProvider`): a core-only `DrapeProblem` built from a `GarmentAsset`, its `DrapeRequest` and caller geometry (pins, sphere/capsule/plane colliders), and `drape_garment`, which runs the provider for exactly the requested steps, measures strain, shear, bend, pin error and penetration itself, digests the output bit for bit and fails closed before a receipt claims convergence the measurement does not support; the drape solver is an optional provider and the public build ships none
- [x] procedural asset recipes (`carto::procedural`): generators declare typed, ranged parameters (real, integer, choice) and whether they promise closed surfaces; `AssetRecipe` is a user-editable, canonical text recipe (generator, version, seed, values) with a SHA-256 identity that `canonical_recipe` makes independent of which defaults were left unset; `generate_asset` resolves and checks the recipe, runs an optional `ProceduralGeneratorProvider`, checks and measures the mesh itself (bounds, area, boundary, non-manifold and inconsistent edges, enclosed volume), refuses an open shell from a closed-surface generator and binds the mesh digest to the recipe; `add_recipe_node` and `make_generation_function` put a recipe in the evaluation graph and scheduler as an evaluated-mesh node; the generators themselves are optional providers and the public build ships none
- [x] procedural surface maps (`carto::procedural`): a `ProceduralSurfaceProvider` declares surface generators in the same recipe form and returns a base colour, tangent-space normal and occlusion/roughness/metallic map with material factors; `measure_surface_maps` refuses mismatched or non-power-of-two extents, transparent pixels, normals that are not unit length or face inward, maps whose wrap seam steps more than their interior, and factors outside their physical ranges; `generate_surface` binds the maps' digest to the recipe and `surface_map_texture` hands each map to the mip pipeline as a digest-bound decoded texture; the public build ships no surface provider
- [x] kinematic/temporal/archetype tranche ([kinematic graph](architecture/kinematic-graph.md), [temporal products](architecture/temporal-products.md), [archetype inference](architecture/archetype-inference.md)): rooted-tree kinematic graphs with authored joint limits, skin bindings content-addressed against mesh and graph digests, skeletal/archetype lowering descriptors with fail-closed capability admission; digest-bound channels, clips, sequences, explicit event bindings, root-motion proposals, and deterministic CPU sample references; canonical structural digests, repetition-economy archetype candidates with deterministic receipts, and persistent content-derived instance identity that survives reimport without resurrecting dead instances
- [x] reimport and cooking tranche: three-way reimport reconciliation over runtime snapshots, prepared deltas, and authored sources with digest-bound plans and receipts, `DestinationCapabilityProfile` demand answering with exact unsupported results, declarative digest-bound `ProductionRecipe` expansion that fails closed on unsupported required capabilities, world-primitive correspondences and extension bindings, and dependency-closure digests on publication receipts
- [x] verification tranche ([verification evidence](architecture/verification-evidence.md)): append-only capability claim and explicit non-claim ledgers bound to admission receipts, deterministic regression gates over prepared digests and correspondence counts, named failure injection between planning and publishing, and whole-pipeline deterministic digest-bound evidence reports
- [ ] downstream consumer lowering of every product above, native-evidence and full-game acceptance tiers, and destination/game adapters remain out-of-repo work owned by the downstream consumer and game repositories

## 0.2 - non-destructive DCC maturity

Modifiers, dependency evaluation, UV layers, materials, textures, node
materials, and the first real viewport workflow.

## 0.3 - animation foundation

Timeline, curves, basic rigs, skinning, deformers, and revision-aware
animation evaluation.

## 0.4 - CAD sketching

Units, precision input, sketches, constraints, solver diagnostics, and
parametric feature history.

## 0.5 - solid modeling

B-Rep interfaces, tessellation, booleans, and failure-visible solid workflows.

## 0.6-0.9 - platform and integration depth

Cross-platform shell, plugins, scripting, larger-scene streaming, neutral
interchange, and optional Unreal/Unity validation adapters.

## 1.0 - release gate

Stable project format/SDK, clean offline install, migration and crash recovery
fixtures, end-to-end modeling workflow, import/export loss reports, dependency
license audit, and no critical unresolved data-corruption risk.
