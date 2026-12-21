# Evaluation graph and attribute domains

The gap-closure series identifies evaluation as the force multiplier for
modifiers, construction history, procedural geometry, animation, materials,
and CAD features. Cartographer now has the first backend-neutral structural
rung in `carto_eval` and `carto_attributes`.

## Evaluation graph

`EvaluationGraph` owns only graph intent and revisioned node metadata. It does
not own project authority, mutable meshes, GPU handles, or worker threads.
Each node has a stable `NodeId`, registered `NodeTypeId`, typed ports,
parameter revision, and a caller-provided parameter digest. Connections are
validated before publication and the graph rejects missing ports, incompatible
types, multiple writers to one input, self-cycles, and general cycles.

The graph produces a deterministic topological order and a SHA-256 content
digest. `EvaluationCache` keys outputs by node, parameter revision, and
dependency digest. `EvaluationTicket` plus `validate_publication` is the stale
worker boundary: a result may publish only when graph revision, node parameter
revision, and dependency digest still match.

The graph also has a bounded, versioned text snapshot format for save/reopen
of graph intent. Deserialization is size-limited, rejects unknown versions,
duplicate identifiers, unsafe token fields, invalid ports, missing nodes, bad
edges, cycles, and trailing data. This is graph persistence only; it is not a
project package, journal checkpoint, or evaluator result store.

`EvaluationScheduler` provides the worker boundary with a bounded outstanding
job count, ticket validation at submission, exception-to-receipt conversion,
graceful draining, and candidate polling. It deliberately has no method that
mutates `EvaluationGraph` or `EvaluationCache`; callers must recheck the ticket
and explicitly publish a validated candidate.

Jobs carry a priority. Workers take every queued `interactive` job before any
`background` job, first in, first out within each priority, so geometry a user
is waiting on is not held behind baking. `cancel` removes matching queued jobs
and flags matching running jobs; every cancelled job still yields one `stale`
candidate with no output, whatever its evaluator returned, so the outstanding
count stays exact. Evaluators submitted with `submit_cancellable` can read the
flag through `EvaluationContext` and stop early.

`make_device_submission_evaluation` (`carto/eval/device_job.hpp`) wraps device
work such as a fenced GPU submission: the worker submits, waits on the
submission and collects its readback, so the UI thread never waits on a fence.
Cancellation is honored before submission and after the wait, never while the
device may still use the submission's storage.

The application's sculpt preview uses this boundary when background
evaluation is enabled: a viewport cache miss queues an `interactive` job,
cancels any older job for the same mesh, shows the authored source meanwhile,
and admits the product only after rechecking the project generation, mesh
revision and stack digest.

`ProjectDocument` may carry an optional content-addressed graph digest. A
`ProjectTransaction` changes that reference through the same revision path as
scene and mesh edits; its serialized document is the journal payload and the
checkpoint snapshot, so recovery cannot silently lose the graph binding. The
package layer stores and verifies the immutable graph bytes separately. A
caller still has to bind the digest returned by the package store, and the
multi-file package/document commit remains open.

This is not yet a full evaluator. It intentionally does not invent mesh,
curve, material, or B-Rep result payloads. Those typed result domains can be
added behind the same graph contract once their owning kernels exist.

The bounded `carto_web_geometry_evaluation` adapter now publishes the
validated C1-C5 package as typed graph intent through the chain
`CompileMeshNode -> SurfaceMetadataNode -> LeafClusterNode -> HierarchyNode ->
PagePackNode -> PackageNode`. Each stage carries a content digest derived from
the source revision, compiler options, cluster provenance, hierarchy, page
table/payload identities, or final package identity as appropriate. A
publication receipt also retains per-cluster and per-page identities.

`compute_invalidation` compares two publication receipts and returns a
downstream-closed dirty stage set plus changed cluster and page identities.
This closes the graph-publication and incremental-invalidation contract without
pretending that a package is an evaluated mesh cache: no worker, cache write,
GPU residency, project mutation, or downstream consumer admission happens in this adapter.
The diagnostics boundary now also exposes package-bound, non-renderable
grouping error receipts, and the web-geometry core exposes a backend-neutral
cluster-overlay projection snapshot with explicit clipping and viewport-bound
validation. Renderable parent simplification, native overlay rendering and
pointer integration, and runtime admission remain separate acceptance gates.

## Attribute domains

`carto_attributes` keeps attribute cardinality per domain rather than using a
single mesh-wide count. Initial domains include object, vertex, edge, face,
corner, curve point, spline, joint, control point, B-Rep face, and B-Rep edge.
Initial types include scalar numerics, vectors, colors, and stable ID values.

UVs therefore belong in a corner-domain layer, while material slots can belong
to a face-domain layer without pretending those two layers have the same
cardinality. `TopologyProvenance` maps source indices separately for each
domain. `AttributeTransferPolicy` makes preserve, interpolate, duplicate, and
invalidate behavior explicit; discrete values reject interpolation instead of
silently averaging IDs. A topology mapping may contain an empty source set for
a newly-created destination element; only explicit invalidation may consume
that mapping, while preserve/interpolate/duplicate fail closed.

`StableTopologySnapshot` and `derive_provenance` provide a backend-neutral
adapter for kernels that expose stable element IDs. Unchanged IDs map to source
indices, new IDs become empty mappings, and duplicate or zero IDs are rejected.
`carto_mesh_attributes` now supplies the polygon-kernel adapter for stable
vertex, edge, face, and corner IDs plus `provenance_from_receipt`, which binds a
validated kernel receipt to the source and destination revisions and replaces
created-element empty mappings with explicit domain-local source indices.
Unknown identities and stale source/destination revisions fail closed. The
adapter does not infer provenance for a kernel that has not supplied stable
identity; curve and B-Rep owners still need to wire their operation receipts
into this contract.

## Boundary still open

The next structural rung is atomic package/document graph storage and broader
topology-operation coverage. Extrude, split-edge, inset, poke, target/center weld, merge-by-distance,
bounded coplanar edge dissolve, bounded closed triangular-fan vertex bevel (3..64 incident faces), and compatible triangle-to-quad conversion now
emit explicit lineage for the polygon kernel;
delete emits a validated identity delta but has no created-element lineage by
design. The weld receipt
records source-to-target mappings separately from created-element origins so a
preserved target is not misrepresented as newly generated; target and center
merge modes share that receipt shape and differ only in the surviving
position, which the mesh snapshot carries. Merge-by-distance publishes every
source-to-target mapping of one bounded selection in a single receipt and
revision. Poke records the
centroid vertex and fan faces as interpolated/generated lineage. Edge bevel now
supports a bounded circular profile with one quad per segment. Vertex bevel
accepts closed triangular fans with 3..64 incident faces and a simple planar
cap. Planar concave source boundaries use a shared edge fraction; the cap is
then subdivided and deterministically ear-clipped with source-face lineage. The
AI tool retains its convexity guard. Dissolve admits
coplanar simple concave boundaries and validates an ear-clipped triangulation;
self-intersecting/non-planar boundaries and selected multi-edge dissolves
refuse atomically. Midpoint loop cut now accepts only validated all-quad edge
loops and reports split-edge, face, connector, vertex, and corner lineage.
Single-face knife cut accepts a planar simple face, endpoints at existing face
vertices, and strictly interior path samples; self-intersection, boundary
crossing, and off-face paths refuse before mutation. These are mesh-kernel
operators only, not registered viewport tools. Vertex fans above 64 incident
faces, non-simple/non-planar caps, AI concave-cap admission, adjustable bevel profile modes,
last-selected and cursor merge modes, bridge,
batch dissolve, modifiers, sculpt, animation, and CAD claims remain deferred
until their operators have receipts, attribute-survival tests, and workflow
evidence.
