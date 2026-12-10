# Plugin publication candidate desktop view — source continuation

The desktop Modify instrument can inspect a user-selected local plugin archive
against an explicitly entered plugin ID, version, publisher claim, key ID,
public verification key, archive digest, target platform, and Cartographer
version. It uses the existing bounded package inspector on bytes captured at
the time of the action, and shows the verified archive and manifest digests,
the supplied public key and, when applicable, the target entrypoint digest.
Changing any input or choosing a different file clears the displayed result.

The supplied key is **not** an approval by Marketplace or proof of a publisher
identity. The result is conditional evidence for the captured bytes only: it
does not install or run the plugin, validate distribution rights, confer
entitlements, authorize publication, or lock the selected path against later
replacement. Marketplace must resolve its own current publisher/key authority
and reinspect the exact upload bytes at its governed publication boundary.
Inspection refusals use a generic message in this view because the shared
inspector's diagnostics refer to an approved basis that this local caller
cannot establish; detailed authority review remains with the Marketplace host.

Changed: `apps/desktop/main.cpp`, `apps/desktop/CMakeLists.txt`, this handoff,
`docs/architecture/plugins.md`, and `docs/roadmap.md`. No tests, builds,
plugin executions, project mutations, network operations, migrations or
deployments were performed. Dataset, training and promotion status are
unchanged. The operation can read up to the existing 256 MiB archive bound,
and parsing can allocate additional memory; it runs synchronously and may
block the UI. File selection and digest verification do not protect the
source path after inspection.

Integration must cover a valid signed candidate, unsigned and malformed
archives, wrong digest, key, publisher, version and platform, key rotation,
data-only and executable entries, edited inputs, reselected or concurrently
modified files, memory limits, responsiveness, output readability and native
accessibility. Real Marketplace identity, key, rights, exact-byte upload and
publication-transition checks remain separate and open. Roll back the desktop
inspector state, controls and direct package-library link together, retaining
the existing inspector, CLI and unrelated dirty work. Rejected treating an
operator-entered key as trusted publisher authority or reusing a path-based
inspection as approval for a later upload.
