# Plugin isolation boundary

`carto_plugin_protocol` provides the host-side contract and a bounded Windows
child-process runner. The protocol and runner do not grant project authority.

## Implemented foundation

- plugin manifests are bounded and use a stable API version;
- the default native trust class is `sandboxed_process`;
- implicit remote-service and network permissions are rejected;
- project-write permission requests are rejected until a host transaction
  admission path exists;
- filesystem permissions are logical bounded input names, not arbitrary paths;
- request envelopes use `carto.plugin.v1` and a four-byte length-prefixed frame;
- frame size, request ID, capability, method, and object payload boundaries are
  validated before a host can consider dispatching them.
- neutral results are accepted only when they match the admitted request and
  capability, fit the bounded object-payload limit, and match an expected
  source revision when the host supplies one; the result type contains no
  authoring mutation primitive.
- manifests carry bounded wall-time, CPU-time, and output-size policy values;
  the host rejects zero or over-limit declarations and applies the output cap
  to neutral results. These are admission limits, not OS enforcement.
- A source-only triangle-mesh admission path validates a matching neutral
  result into a detached, read-only candidate using the host mesh kernel. A
  separate journaled human review can accept unverified geometry; it grants no
  plugin transaction or publication authority. See
  [geometry candidate handoff](../verification/plugin-geometry-source-20261125.md).
- A source-only package preparation step rechecks the installed package,
  current signature policy, entrypoint, provider lifecycle, and request basis.
  It does not authorize, extract, or execute code.
- Package preparation reads the receipt and archive for the exact installed
  version. A missing or invalid requested version refuses the request. Full
  inventory inspection remains a separate operation. Integration still needs
  an intact requested version next to a damaged unrelated installation, as
  well as direct-path, stale receipt and signature checks.

## Package inspection and local install foundation

The first plugin-ecosystem wave is implemented in `carto_plugin_package` and
is intentionally local-first. A `.cartoplug` is a bounded ZIP package with a
`manifest.json`, optional resources and platform entrypoints, and an optional
`signature.json`. The reader currently accepts stored ZIP entries only; it
rejects traversal, absolute or backslash paths, duplicate entries, symlinks,
encrypted/data-descriptor entries, central/local-directory disagreement,
entrypoint digest mismatches, and archive/file size violations before any
package is installed.

Verification binds the canonical manifest and a deterministic content digest of
all entries except `signature.json` (the raw archive digest is retained in the
install receipt). Ed25519 signatures are checked against an explicit local
keyring, including canonical field/scalar encodings and small-subgroup
rejection. Unsigned packages are installable only in explicit Developer Mode,
and never for `trusted_native`; every successful local install writes an
identity- and package-digest-bound receipt. The receipt listing path also
rechecks the installed package digest so stale or tampered receipts do not
become trusted state.

`inspect_package_for_publication` gives a Marketplace host read-only evidence
for an exact plugin ID, version, publisher, raw archive digest, approved key,
and target. The host supplies the current publisher-to-key binding. The
inspection verifies only that key, requires the target Cartographer version
to satisfy the manifest, and records the verified entrypoint digest for an
executable target. Marketplace still owns distribution rights, dependency
approval and publication. Integration needs exact-byte, key rotation, wrong
publisher, wrong target, unsigned package, and compatible-package acceptance.

The source-only `inspect-plugin-publication-candidate` CLI routes an exact
bounded archive and caller-supplied basis and public key through that inspector.
Its output is local conditional evidence: the command does not establish that
the key is approved for the publisher, authorize distribution, install or
publish anything. Marketplace must independently resolve current publisher and
key authority and inspect the exact bytes at its own boundary. The command and
its new link dependency have not been built or tested in this continuation.
The result binds the bytes captured for this invocation; it does not lock the
source file against later replacement or authorize a subsequent upload by path.
See the [CLI handoff](../verification/plugin-publication-candidate-cli-20261125.md).

The desktop Modify instrument also offers a source-only local candidate
inspection with the same caller-supplied basis and key. It displays the
captured archive, manifest and target-entrypoint digests, clears its result
when inputs change, and explicitly leaves publisher approval and publication
to Marketplace. See the [desktop handoff](../verification/plugin-publication-candidate-desktop-20261125.md).
No desktop build, test or native acceptance is claimed.

This wave does not claim OS/filesystem/network sandboxing, user-token
isolation, cancellation, general plugin execution, project geometry admission,
Hub/catalog authority, update resolution, network
permissions, or external runtime control. Those capabilities remain
outside the current host authority boundary. The signing primitive has standard
RFC8032 vector coverage but is not an external cryptographic-audit claim.

## Isolated process execution

`run_isolated_process` (Windows) launches one provider executable as a child
process with bounded stdin/stdout, wall time, and aggregate job user-CPU time;
a child crash, timeout, CPU limit, or output cap fails closed without taking
down the host. Tests verify a distinct child process identity, echo
transport, crash containment, wall-time rejection, CPU-time rejection, and
output-size rejection. This is crash/resource containment only: it does not
sandbox filesystem, network, or user-token authority, and does not cancel a
running child. Source-only result framing and a `ProcessOutput`-to-triangle
candidate helper now connect the formats. A source-only desktop can review
user-selected, explicitly unverified capture files; production host invocation
and native review acceptance remain open.

## Required host flow

```text
package -> manifest -> inspect -> capability registry -> bounded frame
         -> contained child (no OS sandbox) -> neutral result admission
         -> host geometry validation -> separate human-reviewed command
```

The protocol does not pass a `ProjectDocument*`, mutable mesh pointer, GPU
handle, or credential to a plugin. The existing Windows child runs without an
OS filesystem, network, or user-token sandbox and may exercise the launching
user's ambient privileges; logical manifest permissions do not restrict it.
A malformed frame, oversized payload, process crash, timeout, or invalid geometry
result must stay outside authoring truth. Bounded child-process containment with wall/CPU/output
enforcement is implemented on Windows (see above); OS sandbox policy,
production process orchestration, cancellation, broader geometry validation, and
native review acceptance remain deferred runtime work. Before a host dispatches
an envelope, it must validate the manifest and require that the envelope
capability is explicitly listed by that manifest; envelope framing alone is not
an authority grant.
