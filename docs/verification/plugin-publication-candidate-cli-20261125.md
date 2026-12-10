# Plugin publication candidate CLI: source handoff

The Cartographer CLI now has a read-only
`inspect-plugin-publication-candidate` route to the existing package inspector.
It reads a bounded archive, rejects incomplete or growing input, and requires
an explicit plugin, version, publisher, public verification key, archive digest,
platform, and target Cartographer version. The inspector checks the captured
bytes, manifest, caller-provided key, signature and executable target. Output
retains the supplied basis in UTF-8 hex to avoid terminal control injection,
plus the public key, verified archive and manifest digests, and applicable
entrypoint digest. The output is scoped to the captured bytes, not a future
read of the path.

The supplied key is an inspection input, not proof of Marketplace publisher/key
approval. No installation, publication, entitlement, distribution-rights
decision, plugin execution, network access, or project mutation is performed.
Marketplace must independently verify its current publisher authority and
reinspect exact upload bytes before any governed publication transition.

No tests or builds were run. Integration should check a compatible signed
archive, wrong digest/publisher/key/target/version, unsigned and malformed
archives, binary-size limits, concurrent file changes, output escaping, and
the public-key approval and rotation boundary in the real host. The CLI holds
the bounded archive in memory, and package parsing may allocate additional
buffers. Roll back the CLI command and its package-library link together;
retain the existing inspection library and any unrelated worktree changes.
