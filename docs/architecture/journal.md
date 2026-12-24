# Durable journal boundary

`carto_journal` is a project-local recovery primitive. It is separate from
editor undo/redo and from the explicit project-save state.

## Implemented foundation

The journal stores bounded, line-oriented records with:

- event ID;
- revision before and after;
- event type;
- serialized payload;
- commit timestamp;
- previous-entry hash;
- current-entry hash.

Append requires the caller's `revision_before` to equal the current journal
tail and requires a strictly advancing revision. Opening and replaying a
journal verifies the header, field bounds, event uniqueness, revision chain,
and hash chain before returning records. Replay starts after a
checkpoint revision and fails closed if the checkpoint is newer than the
journal.

### How payloads are stored

Most application entries carry a whole project snapshot, and one snapshot
differs little from the one before it. A payload of 4 KiB or more is therefore
stored as what changed since the previous entry's payload, compressed:

    ~<base64 of a packed document>

The packed document (see `docs/format/compressed-project-file.md`) holds steps
that rebuild the payload in order: `C <offset> <bytes>` copies that range of
the previous payload, and `I <bytes>` takes the bytes that follow it. Smaller
payloads, and those packing would not shrink, are stored as hex. Journals
written before this form hold only hex and are read and extended unchanged. A
Cartographer that predates the form refuses a journal that uses it.

An entry's hash covers its payload as stored, together with the hash of the
entry before it, so the chain fixes every step back to the first payload.
Before an entry is written, its stored form is unpacked and compared with the
payload.

`for_each` verifies a journal and hands over one entry at a time, and
`read_end` returns only the last entry. `read_all` holds every payload in
memory at once. A `Journal` keeps the verified end of its file, so an append
verifies the whole file again only when the size, the write time or the last
hash is no longer what that journal left.

Measured on a real 33-entry history of a 5 MB project: the file went from
324.9 MB to 1.06 MB, reading and verifying it from 8.3 s to 0.5 s, and an
append takes about 0.08 s.

### Locks and uncertain writes

Journal reads and appends acquire a per-journal sidecar lock
(`<journal>.lock`), so the read/validate/write append transaction is serialized
across cooperating processes as well as within one process. Project saves and
package creation also acquire their own cross-process path locks while their
multi-step publication is in progress, and all temporary outputs use
per-operation names rather than a fixed destination-adjacent path. Failed
journal writes roll back to the pre-append byte boundary. Each append first
creates `<journal>.uncertain` under the existing journal lock. The marker is
cleared only after a successful flush and close, or a confirmed rollback. An
unresolved marker blocks reads, verification, replay, recovery and further
appends in every instance and process, even if the uncertain record has a
valid hash and complete framing. Failure to clear a marker also fails closed.
The marker and journal remain evidence for explicit operator review; no API
silently clears the marker or repairs the journal. Recovery from uncertainty
requires preserving both files and restoring a trusted, verified pre-failure
journal or checkpoint through an explicit human decision. Checkpoint filenames
are bound to their metadata revision. These locks do not form a power-loss/
fsync guarantee or a transaction across unrelated project, checkpoint, and
blob stores; those deployment and crash-injection gates remain deferred.

`carto_assets::BlobStore` supplies the same standalone SHA-256 primitive for
immutable content-addressed blobs. Blob paths are `sha256/aa/bb/<digest>`;
existing content is rehashed instead of being trusted by filename or size.

## Application mutation integration

The current versioned authoring serializer remains the explicit save format.
It reads legacy v1/v2/v3/v4 documents and writes v5 documents with an explicit
authoring/units/coordinate-system envelope, optional graph reference, a
bounded project-bound topology receipt ledger, and a validated scientific
model record. The
`ApplicationSession` binds a project-local journal beside a saved project,
records a baseline snapshot at bind time, and appends accepted command, tool,
undo, redo, and CLI batch-import actions with before/after revisions. Project
open/save holds the project path lock across journal preparation and document
publication, and accepted mutations hold that same lease while appending their
durable snapshot. Recovery also holds the lease from verified journal read
through atomic project publication. If an append fails, the in-memory command
is reversed and the exact pre-action document snapshot is restored. The
journal remains owned by the application boundary rather than by
`ProjectDocument`; the public document API exposes no unjournaled state
mutators. Trusted application commands and `ProjectTransaction` are the only
production mutation paths.

The `ProjectTransaction` boundary provides the corresponding lower-level
durable path for integrations that own a `ProjectDocument` directly. It
requires the document revision and journal tail to match, stages all supported
document mutations, includes the actor and operation in the journal payload,
and publishes the staged document only after the append succeeds. Serialization,
load, validation, and atomic save remain low-level persistence operations; they
do not provide a second authoring path.

The `CheckpointStore` persists and verifies snapshot bytes plus the journal
prefix, can identify pending entries after restart, and fails closed when a
checkpoint metadata file matching the checkpoint naming contract is malformed
instead of silently selecting an older record. The desktop shell now exposes
an explicit human-only recovery action over this boundary, including a dirty
session discard decision. SQLite WAL authoring-database storage exists only as
a tested flat-document migration bridge; normalized authoring updates and
patch-specific delta replay are not
implemented. Automatic startup recovery is implemented as an opt-in open path
that replays the same verified snapshot primitives as the explicit human
action and converges to identical document state. The
`recover_from_journal` adapter does support the bounded snapshot-bearing
envelopes emitted by the application and project transaction paths; it returns
a validated candidate and fails closed on unknown envelopes or revision
mismatches. Application journal binding also requires the expected event type
and exact envelope shape, rather than searching for a document marker. A
journal or checkpoint therefore must not be presented as proof
that a crash-recovered document is ready for promotion without a successful
explicit recovery decision and full validation. Crash-injection acceptance covers record-boundary truncation
and torn-tail rejection, with automatic recovery reaching the last verified
snapshot and failing closed on blocked or dirty sessions.

`ApplicationSession::inspect_recovery` is the non-mutating application-side
evidence boundary for startup integration. It verifies the project and its
project-local journal, returns the bounded journal revision/event summary, and
classifies the result as `unavailable`, `clean`, `pending`, or `blocked`.
Inspection takes the project writer lease before loading either side of the
boundary, so it cannot classify a project and journal from different writer
revisions. It never applies a snapshot, rewrites a journal, truncates a
record, changes command history, or changes saved state. A `pending` result is
only a signal for a future explicit recovery decision; it is not a recovered
project.

`project::recover_latest_snapshot` and the human-only
`RecoverProjectAction` provide the next bounded step. They select only the
latest journal entry whose envelope, serialized document, revision, and full
document validation all succeed, then save that candidate through the normal
atomic project path and rebind the session. A dirty active session requires an
explicit discard flag. AI/proposal sources cannot invoke this action, and the
recovery path does not silently repair or truncate durable evidence.

## Recovery rule

The future integration path is:

```text
explicit project save
  + journal tail
  -> verified checkpoint
  -> bounded journal replay
  -> candidate document
  -> full project/geometry validation
  -> user-visible recovered state
```

Any invalid record stops recovery at the last coherent revision. Silent repair,
silent truncation, and flattening a failed payload into a successful edit are
not acceptable behaviors.
