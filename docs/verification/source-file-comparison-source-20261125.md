# Selected source-file comparison — source continuation

The asset browser can compare a human-selected file against one source record's
registered SHA-256. The existing bounded reader accepts at most 128 MiB and
returns an error for missing, unreadable, over-budget, or incomplete reads.
The UI reports match or difference, observed byte count and digest. The result
is bound to the project generation, revision, saved path and source generation
and digest; source or project changes discard or suppress the displayed result.
The chosen path is held by the worker during the read; afterward only its
filename is held in transient UI state. Neither is saved to the project. No
file is staged, relinked, imported, or written by the comparison.

The registry does not retain the original external path. The chosen file may
be unrelated, and the comparison is a single observed byte stream: it does
not establish original-file identity, current or future existence, atomic
snapshot semantics during concurrent file writes, or freshness after the read.
A later reimport or relink still requires its own existing review and command
path. The desktop now reads and hashes on a worker without accessing the
application session. It permits one active comparison, checks cancellation
between 64 KiB reads and before and after hashing, and discards cancelled or
stale results. The UI rechecks project generation, revision, path, and source
generation/digest before publishing the observation. The worker now reads and
hashes in 64 KiB chunks rather than retaining the whole file, checks
cancellation between reads and hash chunks, and reports hashed bytes against
the initially observed size. It also compares file size and modification time
after the read and refuses detected changes. These metadata checks cannot
establish an atomic snapshot: same-size edits with unchanged/coarse timestamps,
file replacement or changes after the check may still go undetected.
Cancellation cannot interrupt a blocked filesystem operation or an individual
64 KiB hash update; shutdown requests cancellation but may still wait for a
blocked worker. Progress is not an accepted match or proof of currentness.

Files changed: `libs/assets/include/carto/assets/blob_store.hpp`,
`libs/assets/src/blob_store.cpp`, `libs/ui/include/carto/ui/ui.hpp`,
`libs/ui/src/ui.cpp`, `apps/desktop/main.cpp`, `docs/roadmap.md`, and the local work queue. Capability
gained is an explicit read-only match/difference check, including when the
existing identical-only relink review would refuse changed bytes. No project
schema, state transition, domain event, audit, permission, or approval path is
changed. Other products, APIs, datasets, training and promotion are unchanged.

No tests or builds were run or added, as requested. Source and native behavior
remain unverified. Integration should check matching, differing and empty
files; unavailable and over-limit inputs; source/project change while reading;
same-size concurrent writes; Unicode paths; file selection cancellation;
cancel during read/hash and just before completion; incremental versus one-shot
digest parity for empty, chunk-boundary and maximum-size files; missing or
unsupported timestamps; concurrent file replacement and timestamp changes;
progress lifetime and reset; stale worker completion,
shutdown, worker exceptions, unchanged project/history; and native layout and
responsiveness. Roll back the
incremental file-hash API, progress wiring, comparison type, method, browser control and these ledger notes together,
leaving existing source records and relink/reimport paths intact. Rejected
guessing or persisting an original location, silently reimporting changed
bytes, inventing progress from file size alone, and labeling a selected-file
match as a live currentness guarantee. Incremental hashing and metadata checks
are source changes only; no tests or builds have established their behavior.
