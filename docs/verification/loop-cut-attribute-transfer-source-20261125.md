# Loop-cut attribute transfer — source continuation, 2026-11-25

Historical note: the blanket discrete-layer refusal below has been narrowed by
the later [discrete transfer continuation](discrete-topology-transfer-source-20261125.md).

Project-bound midpoint loop cuts and persistent patch replay now use the
receipt-based attribute-transfer path. Midpoint vertices and face-local
corners derive weighted values from their exact source edges and corners;
child faces retain their source face values. Generated connector edges have no
single source edge, so their attribute values are deliberately invalidated
to the existing typed defaults. Unsupported discrete vertex/corner
interpolation or incomplete provenance refuses the staged candidate.

The loop-cut kernel historically records each connector edge's source face ID
in its edge-origin record. The transfer adapter requires same-domain source
IDs, so this operation builds a temporary mapping from that face to its four
source boundary edges before asking the adapter to invalidate the connector.
The emitted and persisted geometry receipt is not rewritten. The mapping
checks the source face and its quad boundary and builds the lookup in one
pass over source half-edges. Other operations retain their existing receipt
interpretation.

The project still stages, validates, records its patch and receipt, and
publishes through the existing owner boundary. No schema migration or direct
World/scene mutation was added. Unattributed loop cuts retain their existing
path. This is source work only: no tests, builds, or native interaction were
run, as requested.

Integration must examine per-face UV seams, nonuniform attributes, generated
connector defaults, discrete-layer refusal, malformed and historical receipt
lineage, source revision exhaustion, closed/open quad rings, persistent
replay, digest and receipt consistency, undo/redo, shared mesh restrictions,
and native selection. Other topology operations remain subject to their own
transfer limitations. Rollback the loop-cut wrapper and temporary lineage
mapping, restore the two project loop-cut calls, and remove this note and its
roadmap entry; preserve the earlier edge-split and knife-cut work.
