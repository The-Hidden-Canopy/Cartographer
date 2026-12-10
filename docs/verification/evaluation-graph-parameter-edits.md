# Evaluation graph parameter edits

`EvaluationGraph::replace_node_parameters` stages up to 256 parameter
replacements against the SHA-256 of the exact reviewed graph serialization.
One accepted batch advances the graph revision and each changed node's
parameter revision. Stable node IDs, ports, and connections stay available to
callers. The receipt lists changed IDs and the affected downstream nodes in
deterministic evaluation order. A stale digest, an invalid replacement, or a
missing or repeated node refuses the whole batch. Identical replacements
preserve source and revision.

The API updates a caller-owned graph draft. The existing project transaction
and journal remain the publication boundary for an accepted draft. The
serialized graph format still carries the same node IDs and revision fields.
Existing publication checks can reject old graph tickets. A graph editor and
typed parameter payload storage still need consumers, including a caller that
rebuilds dependency digests from the receipt before reusing cached outputs.

Files changed are `libs/eval/include/carto/eval/graph.hpp`,
`libs/eval/src/graph.cpp`, this handoff and the local queue. Rollback removes
the batch API and receipt. Recreating nodes to edit parameters and posting an
edit directly to the package manifest were rejected. The exact-source check
serializes the graph and incurs graph-sized control-side work. No tests or
builds ran. Integration should exercise mixed valid and invalid batches,
identical replacements, exhaustion, a diamond dependency, stale worker
publication, and package save/reopen with the accepted draft.

## Journaled project attachment

`ProjectTransaction::stage_evaluation_graph_parameter_edits` checks the
project namespace and revision and the current graph digest before loading
the attached blob. It reads the old bytes by digest, validates the full batch,
and stores the new graph as immutable content. The staging receipt
identifies both graph digests and the affected nodes. An identical batch
returns the existing digest and stages no revision. The existing project
commit rechecks the document and journal revisions and appends the new
document reference before publishing it to the session.

Files changed are the graph header, project transaction header and source,
package source for the shared media type, this handoff, and the local queue.
The caller supplies the project-owned graph store. An abandoned or failed
commit may leave an unreferenced immutable blob. The editor and package
manifest coordination remain follow-up work. Rollback removes the staging
method and receipt while retaining draft graph edits and committed history.
Direct manifest updates and placeholder graph bytes were rejected. No tests
or builds ran. Integration should cover stale project and graph identities,
wrong namespace, missing or corrupt blobs, aborted commit, journal replay,
and verified graph loading after save/reopen.

## Desktop inspection and Save As

The Graph tab opens the saved evaluation graph by its attached digest and
lists node IDs, parameter revisions, and port links. The application reads
and verifies the blob before decoding it. The view expires when the
project generation or revision changes.

Cross-directory Save As now copies the attached graph and graph blobs
retained by document replacements in the live undo and redo stacks. It
verifies the content hashes before publishing the destination document.
A failed save can leave reusable immutable copies. Saved history and
package coordination still use their existing paths, and the graph tab
provides inspection for the next editor workflow.

Files changed are the application and UI APIs, the managed-source copy path
in `material_texturing.cpp`, the editor command history API, the desktop
Graph tab, this handoff, and the local queue. Rollback removes the inspection
and graph-specific copy path while keeping the staged transaction API.
Reading graph bytes from arbitrary paths and changing package manifests
during flat-project Save As were rejected. No tests, builds, or native
visual checks ran. Integration should cover missing and corrupt blobs,
project switching, cross-directory Save As, undo/redo after moving twice,
and reopening the new project.

## Review and apply a parameter reference

Select a node in the Graph tab, enter a replacement parameter reference,
and review the resulting graph digest and affected node IDs. Apply requires
an operator justification and a review from the current standalone
project session. It re-reads the attached graph by digest and reproduces
the exact candidate bytes. The existing command and journal record the
old and new graph digests and justification, and undo/redo uses those same
blob references. Review performs no writes. A journal failure can leave an
unreferenced immutable candidate while the command rolls back.

Files changed are the application header and implementation, UI controller,
desktop Graph tab, this handoff and the local queue. The editor changes
opaque parameter references, with typed payload authoring and evaluation
still pending. Linked-scene mutation, automatic preview publication, and
in-place overwrites were rejected. Rollback removes the review and Apply
controls and their application entry points. Existing saved graph bytes
and journal history retain their meaning. No tests, builds, or native
visual checks ran. Integration should cover stale and foreign reviews,
missing justification, corrupt source bytes, journal refusal, and
undo/redo plus save/reopen.

## Typed curve and sweep evaluation

Cartographer builds a two-node graph from an authored sweep and its exact
centerline revision. Each node binds the canonical authored source digest.
Evaluation checks the declared types and ports, follows the curve edge,
and resolves the sweep and curve against the current project. The existing
sweep builder produces the wireframe and resolves its scene owner. The
normal sweep preview uses this path, and the Graph tab can preview a
compatible output node in a saved graph. The preview expires when the
project revision changes.

Files changed are the project graph resolver and target, the application
entry points, the desktop preview, the local queue and this handoff.
Evaluation reads authored data and creates a transient mesh. Typed
payloads for other generators and desktop attachment of a new typed
graph remain open. Automatic rebinding to a newer curve and placeholder
mesh output were rejected. Rollback restores the standalone sweep
preview and removes the two typed graph entry points. No tests, builds
or visual checks ran. Integration should exercise wrong ports, stale
source digests, missing or revised curves, owner transforms, and matching
authored and saved-graph wireframes.

## Attach the first typed sweep graph

From a saved standalone project's sweep controls, review the selected
sweep and centerline revisions, output node, and graph digest. Attach
requires a justification and reproduces the reviewed graph from the
current sources. The application stores immutable graph bytes and
journals the project reference through the same command path as parameter
edits. A project that already has a graph is refused. The Graph tab can
inspect and preview the attached output after the command.

Files changed are the application review and commit APIs, UI controller,
desktop sweep controls, this handoff and the local queue. Undo/redo
retains the blob, and cross-directory Save As follows the existing
graph-copy logic. A journal failure can leave an unreferenced immutable
blob. In-place graph replacement and attaching from a linked scene were
rejected. Rollback removes the attachment command and review affordance
while keeping previously attached graphs readable. No tests, builds, or
native checks ran. Integration should cover a stale or foreign review,
existing-graph refusal, corrupt sources, missing justification, undo/redo,
Save As, and reopen.

## Append a sweep to an attached graph

The sweep controls can append an authored sweep to the current verified
graph. Review shows the current and candidate digests. It preserves
existing node IDs and links, reuses an exact authored curve node when
available, and allocates a new sweep output ID. An incompatible typed
definition, duplicate sweep source, or unreadable candidate refuses
before Apply.

Apply rechecks the current project, graph digest, and authored sources.
The existing command and journal record both graph digests and the
operator justification. Rollback removes append support and retains the
initial attachment path. Replacing a whole graph and rebinding an existing
node to a newer source without review were rejected. Files changed are
`evaluation_sweep.hpp`, `evaluation_sweep.cpp`, the application review
and desktop controls, this handoff, and the local queue. Separate rebind
and full graph editing workflows remain open. No tests, builds, or native
visual checks ran. Integration should check shared curve reuse, preserved
unrelated branches, duplicate/stale refusal, undo/redo, and repeated Save As.

## Rebind a typed sweep output

Select a typed sweep output in Graph, choose its new authored sweep
in the sweep controls, and review the resulting curve and output IDs.
Apply preserves the output ID and downstream links. A dedicated curve
node can follow the new authored curve. If the old curve has other
consumers, the selected output uses an exact matching curve node or
receives its own. Those other consumers keep their existing source.
The review validates the new typed dependency and requires a justification
through the existing journaled command.

Files changed are the project sweep evaluator, application review,
desktop controls, local queue, and this handoff. The raw parameter
editor uses reviewed rebind for typed sweep and curve references.
Rollback removes rebind and retains attachment, append and preview.
Unreviewed digest edits on typed nodes and changing a shared curve
for unrelated outputs were rejected. A failed commit can leave an
unreferenced immutable graph blob. No tests, builds, or native checks
ran. Integration should cover shared and dedicated curves, matching
curve reuse, graph or source changes between review and Apply,
preserved downstream wires, undo/redo, and save/reopen.

## Bake a reviewed sweep output

In Graph, select a typed sweep output and review its mesh fingerprint and
topology counts. Bake requires an object name and justification. Apply
re-evaluates the current graph, checks its source revisions and local
mesh digest, and materializes an editable mesh object at the reviewed
source owner's world placement. The existing project command journals
the source graph digest, output node, and baked mesh digest. Undo and
redo use that same command history.

Files changed are the application review and bake APIs, UI controller,
desktop Graph tab, local queue, and this handoff. The bake creates a
static mesh object. It does not track future source changes. Automatic
baking and in-place source replacement were rejected. Rollback removes
the command and affordance, keeping already saved mesh objects usable.
No tests, builds, or native checks ran. Integration should cover stale
and foreign reviews, owner placement, invalid name or justification,
journal refusal, undo/redo, reopen, and standard mesh export.

### Catalog material on the baked sweep

Graph can include one catalog material in the bake review. The application
checks that the existing authoring material compiler can use it with the
sweep's current mesh data. The review binds the material ID and revision and
hashes the mesh with its face slot. Apply rechecks the material and saves the
face slot and catalog assignment with the new object in one human command.
The journal includes both the graph and material lineage. Changing the UI
choice cancels the review.

Changed the application review header and bake source, desktop Graph controls,
local queue, and this handoff. An implicit assignment from the owner and a
separate material command were rejected. Undo removes the baked mesh and
assignment together. Source rollback removes the optional material review
while saved slot assignments remain standard catalog data.

### Textured sweep bake

The bake requests one UV set. The sweep generator lays out corner-domain
coordinates by sampled path length and profile perimeter. Inner and outer
walls, solid caps and hollow end rims occupy padded charts. The wall seam
uses different coordinates on the same geometric edge. The bake uses UV0
by default and the selected material compiler's exact UV identity when
the material specifies one. Geometry-only callers retain their source
mesh layout.

Review reads the selected texture bytes through the viewport's existing
digest-verifying loader and checks the material program. Apply regenerates
and checks the reviewed mesh digest with its UVs. The active UV set, face
assignment and baked object save in the same human command. The journal
records the UV-set identity. Materials needing multiple UV sets remain
outside the current material compiler. The chart layout is deterministic
and has no authored texel-density control.

Changed the sweep geometry header and source, application header and
sources, desktop Graph controls, benchmark and work queues, and this
handoff. Implicit texture substitution and rewriting the material's UV
identity were rejected. Undo removes the bake, and source rollback leaves
already saved UV sets editable as ordinary corner attributes. No tests,
builds, or native checks ran. Integration should cover textured solid
and hollow sweeps, open ends, normal-map seams, stale material and graph
reviews, undo/redo, save/reopen, and GLB UV and material round-trip.

### Pin a material on a sweep graph output

Graph can append a material node downstream of a typed sweep or rebind
an existing material node in place. The review records the exact
catalog material, texture and sampler records, and any bound material
graph and its saved inputs. The parameter reference includes the
material ID and the digest of this scoped catalog. Unrelated catalog
records and assignments do not affect it.

Baking a material output uses its pinned material and the existing
UV and face-slot path. A changed reference requires a new material
review. Raw sweep outputs still support a material choice for an
individual bake. The graph publication is one human command and
journals the old and new graph digests, target output and material
reference. The material node is a downstream branch, so the original
sweep node and existing connections keep their identities.

Changed the project graph builder and resolver, application review and
bake APIs, desktop Graph controls, queues, and this handoff. Undo
restores the previous graph. Source rollback removes the material
authoring controls and evaluator while keeping the original typed
curve and sweep path. A saved graph with external downstream users
of the material output should be reverted through graph history first.
Implicit catalog fallback and raw reference edits were rejected.
The graph preview displays geometry. The baked object displays the
material through the normal authoring viewport. No tests, builds, native previews
or exports ran. Integration should cover unrelated catalog edits,
changed texture or sampler references, material graph inputs, existing
downstream connections, stale review, undo/redo, reopen and GLB export.

### Author a railing from an existing curve

Select a saved base curve and open **Railing from selected curve**.
The draft takes top and bottom rail heights, maximum post spacing,
rail width and depth, and post width in project coordinates. Both
rails follow translated copies of the exact cubic path. Posts rise
from the sampled base to the top rail, with an endpoint per segment
and the spacing bound honored by the existing arc-length sampler.
The rectangular members are ordinary editable curve and sweep
sources. The current limit is 65 posts.

Review builds each member mesh and avoids reused source identities.
It prepares typed curve and sweep outputs in the current attached
graph while preserving existing IDs and wires. The same justified
command publishes the new sources and graph digest. The journal
binds the base curve, the member source bytes and the old and new
graph. Undo removes the entire creation.

Changed the sweep geometry API and builder, application review and
graph commit, UI controller, desktop panel, benchmark and work
queues, and this handoff. The generated sources remain available
through the normal sweep and material bake controls. The graph now
retains the parameter recipe used for whole-railing regeneration.
Automatic overwrite and independent member commands
were rejected. Source rollback removes the generator and retains
its previously saved native curve and sweep records. A refused
project command may leave an unreferenced immutable graph blob.
No tests, builds, native previews or exports ran. Integration
should cover curved and multi-segment bases, stale or colliding
inputs, graph lineage, undo/redo, save/reopen and a complete railing
lookdev and GLB fixture.

### Bake sweep outputs as one scene group

Graph can review two to 128 checked sweep outputs. Creating a railing
preselects its exact member output IDs for the new graph. The review
requires a single output per authored sweep and applies the geometry
budget to the whole group. Each output retains its graph-pinned material.
The current Sweep material choice applies to unbound outputs. Materials
shared by several members use the same texture admission for the review.

Apply re-evaluates each exact output and creates editable child meshes,
UVs and material assignments under a single named root. Child placement
matches the separate bake. The command journals the graph digest, node
IDs and digest of the reviewed member evidence. Undo removes the group
and all its new meshes and assignments together. The saved hierarchy
can use the normal full-scene GLB export.

Changed the application bake and review, UI controller, Graph panel,
railing selection handoff and workflow queues. Copying multiple looks
of the same authored sweep into an overlapping group and committing
partial results were rejected. Source rollback removes the group
controls and leaves already saved groups as standard scene objects.
No tests, builds, native previews or exports ran. Integration should
cover mixed pinned and unbound material outputs, accumulated budget
refusal, stale review, parent transforms, undo/redo, reopen and export.

### Export a selected hierarchy as GLB

Save the project and select one object, then use **Export selected
hierarchy as GLB**. The exporter includes the root and its descendants,
their reachable mesh assets and their referenced materials. It keeps
the original source IDs. A root with an omitted parent uses its
evaluated world transform. Descendant local transforms are retained.
The GLB records the saved project digest and source root ID.

The selected scope validates sculpt products only for its reachable
meshes and compiles material bindings within the scope. Unassigned
meshes use the standard default material. Authored face-region
bindings still require complete assignments. Existing project-level
rig and deformation guards apply. Full-scene export remains available.

Changed the exporter option and scope resolver, GLB writer, desktop
export command, benchmark and work queues. Export leaves the source
project untouched and publishes through the existing atomic writer.
Exporting hidden siblings or copying unrelated mesh assets into the
container was rejected. Rollback removes the scoped option and menu
command. No tests, builds, native previews or exports ran. Integration
should cover mixed or shared materials, omitted sculpted siblings,
root world placement, exact catalog warnings, rejection of stale
saved selections, and import of the resulting GLB.

### Regenerate a saved railing recipe

The graph stores the original parameters, base curve digest, exact
member evidence and graph output IDs in a typed recipe node. The
recipe travels with the attached graph through Save As and undo.
**Load saved railing recipe** restores the draft by name. Review
can then use the current base curve, spacing, height and profile
settings. The recipe node and retained sweep outputs keep their IDs
and downstream material links. The command advances changed source
records and saves the revised graph together.

Growth appends member nodes. Shrink retires only recipe-owned posts
whose graph and source references are clear. The recipe holds a
retired member's curve and sweep revision pins for a later regrow.
A separately edited member, downstream consumer on a removed post,
or conflicting member lineage refuses the proposed regeneration.
The review shows removed-post counts before Apply. A regenerated
railing can produce a new editable group bake.

Changed the sweep role naming, typed recipe encoding and admission,
application review and journal command, desktop controls and work
queues. The recipe follows the existing graph blob recovery path.
Raw edits to typed recipe parameters and overwriting independent
member changes were rejected. Legacy groups without a saved recipe
remain available through their individual sources. Rollback restores
the prior graph and member sources through project history. No
tests, builds, native previews or exports ran. Integration should
cover reopen and Save As, base changes, retained material links,
grow/shrink/regrow, conflict refusal, undo/redo and a fresh GLB bake.

### Reopen a saved railing bake group

Load the saved recipe under **Railing from selected curve**, then choose
**Select saved railing for group bake**. Cartographer checks the base curve,
member source revisions and graph digest. It selects one live output per
member. A single pinned material output is selected when present. Multiple
material outputs require an explicit choice in the graph. Retired members are
outside the bake group. The graph's normal group review and human bake action
own geometry generation, justification and project history.

Changed `application.hpp`, `material_texturing.cpp` and desktop `main.cpp`.
No builds, tests or exports ran. Integration should cover a reopened mixed
material group, an edited base curve, stale member or material data, competing
material branches, retired posts, and save/reopen through the group bake and
GLB export. Graph resolution cost grows with the saved graph. Roll back the
selection API and button together. Picking an alternate material based on
node order was rejected. The saved graph format and shared product contracts
continue to use their existing definitions.
