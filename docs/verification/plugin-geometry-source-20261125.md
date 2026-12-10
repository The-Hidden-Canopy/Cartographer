# Plugin triangle geometry candidate — source handoff

The plugin protocol now has a detached host-side triangle-mesh candidate path.
It requires the explicit `geometry.triangle_mesh.v1` capability and
`create_candidate` method, a previously matching neutral result, and a
host-supplied current project generation and source revision. The request
payload must carry the same unsigned `project_generation` and
`source_revision`; the host supplies and checks their current values. A request
reviewed for project import must also carry the current `source_namespace`.
The result
payload has exactly four fields: `schema` = `carto.mesh.triangles.v1`,
`coordinate_system` = `meters-right-handed-y-up`, flat numeric `positions`
in XYZ triples, and flat zero-based integer `indices` in triangle triples.
Other fields and schemas are refused instead of silently discarding attributes.
`prepare_triangle_mesh_request` validates the request and creates the exact
bounded frame before a host considers launching the provider. Candidate
admission repeats the basis check; neither operation authorizes execution.

The path bounds both vertices and triangles to 1,024, coordinates to finite
absolute values at most 1e9, and rejects invalid indices and triangles with
double area at or below 1e-12. It builds a new mesh with deterministic local
IDs, delegates topology validation to the existing mesh owner, and requires
its derived mesh to compile. The candidate exposes the mesh read-only and
retains provider ID/version, request ID, host generation/revision, and hashes
of the exact request and result payloads. The coordinate-system field is a
provider declaration, not a physical-world verification.

The source also provides result-frame encode/decode and a helper that passes
a successful `ProcessOutput` through that decoder into the mesh candidate
validator. The wire format is a four-byte little-endian JSON byte length
followed by exactly one object with six fields: `protocol` is
`carto.plugin.result.v1`; `request_id` and `capability` echo the admitted
request; `request_sha256` is the lowercase SHA-256 of the full
`Protocol::encode(request)` frame including its four-byte prefix;
`source_revision` is an unsigned integer or `null`; and `payload` is an
object. The decoder checks exact frame and manifest output budgets, request
digest, identity and expected revision. The runner combines stdout and stderr,
so any log bytes mixed with the one response frame cause refusal. For this
geometry path the request must carry the host generation and revision in its
payload before dispatch. A digest or `ProcessOutput` value does not establish
which process produced it, authorize execution, or prevent replay.

`prepare_geometry_invocation` adds a read-only package/registry preparation
step. It checks the supplied archive against an installed receipt, re-verifies
the package and entrypoint with the current key ring, requires the exact
provider/version/capability to be ready or loaded in the registry, and creates
the generation/revision-bound request frame. A signed package must verify;
an unsigned package requires an explicit developer-mode option and a matching
unsigned install receipt. The resulting plan records the archive, manifest,
and entrypoint digests, selected platform and entrypoint, signature verdict,
and request frame. It does not extract or launch code or authorize either
action. The install store contains an archive, not an executable ready to run.
Verification is a point-in-time observation: host-owned execution must bind and
protect the exact executable and dependencies against replacement, recheck the
registry, key and project state, apply operator/scope policy and durable audit,
and account for the runner's lack of an OS sandbox.
`admit_planned_geometry_result` repeats package, key, registry and project
basis checks after a process response, rejects changes from the original plan,
and then performs the strict frame and mesh checks. The caller must still bind
the response to the actually authorized child process; `ProcessOutput` is an
ordinary caller-supplied value and is not a process-authentication receipt.
Package parsing, signature verification and installed-receipt scanning run
synchronously and may copy substantial package data; no responsiveness or
memory-use measurement has been made.

The application now has a separate human-review path for a detached candidate.
Review requires a saved, journaled owner session and binds the exact request
digest, project namespace/generation/revision/path, claimed provider and
candidate mesh digest to a single-use session token. Acceptance requires the
human access boundary and a justification, checks the basis and mesh again,
and uses the existing journaled undoable mesh-object command. The journal
operation records the claimed provider/version, request ID, request/result and
mesh digests, and justification as an **unverified plugin** claim. The
journaled document snapshot contains the accepted geometry; saving the project
file remains a separate action. The caller must retain any underlying
provider response and authentication evidence separately. Review does not
authenticate the provider, process, result or human operator. The journal records the local human-boundary source, not
an authenticated actor or an organization authorization decision.

The desktop Modify instrument now has a source-only local capture review.
The user selects a manifest JSON, the exact canonical request frame and the
result frame, names the proposed object, inspects the bounded vertex/face
listing, evidence digests and a fitted wireframe schematic, acknowledges the
unverified source, and supplies a justification before the existing human commit.
The schematic offers isometric, top, front and side projections of the exact
reviewed mesh. It draws all edges and vertices without depth testing or
materials; overlapping geometry can obscure details and it is not a rendered
viewport, geometric certification or a provenance assertion. File reads are bounded to
64 KiB for the manifest and 4 MiB for each frame; files are read when review
is prepared and the token retains the resulting candidate, not live paths.
This interface does not verify a manifest signature, start a process, or establish
who produced the files. It does not
replace the host's operator authentication or org/scope checks. File reads and
candidate preparation run synchronously and may block; the bounded schematic
is rebuilt while visible and has no measured performance profile. Selected
files can be changed while being read, and only the resulting bytes are checked. Desktop
build, visual/accessibility, stale-state and click-through acceptance are open.

The preparation and result helpers do not run a plugin, authorize a provider,
bind a process to a manifest, prevent request replay, or grant asset
publication. They cannot prove absence of self-intersections,
overlapping disconnected triangles, semantic errors, or truthful units. The
owner must bind the manifest and request to an authenticated invocation,
keep replay evidence, enforce all relevant org/scope and user-approval rules,
and connect the review to a trusted human interface. Windows process
containment remains without filesystem/network/user-token isolation.

No tests, builds, plugin executions, or project mutations were run, as
requested. Integration must cover malformed JSON, nested/unknown fields,
oversized or concatenated frames, stdout/stderr interleaving, changed request
bytes, revoked keys, stale or mismatched package receipts, unsigned policy,
entrypoint replacement, provider state changes, numeric overflow and underflow, degenerate or nonmanifold
triangles, winding, stale/cross-project/replayed results, review token reuse,
provider identity, journal rollback/undo/redo, schematic projections, clipping,
different panel sizes, coordinate conventions, and
transaction/audit behavior. Rollback removes the desktop schematic and
capture-review and UI
controller additions, the application review API and source, the candidate,
result-transport, and package preparation source/headers and their target
dependencies, and restores the documentation entries. Preserve unrelated
working-tree changes and any later host-created project or audit records.
