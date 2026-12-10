# Hidden Canopy data-only interoperability, v1

This package ships the shared capabilities, handoff, and receipt JSON schemas also used by Foundry, Elucidary and DASRE. This is a data exchange protocol; it is not a shared execution service or authority bypass. The capabilities manifest describes only interoperable operations (not the separate local Cartographer CLI or VANTA source verification workflows).

Canonical JSON is ASCII-escaped, sorted object keys, comma/colon compact separators, no NaN; SHA-256 digests use the literal sha256: prefix and lowercase 64 hex digits. A receipt_id hashes its canonical receipt body excluding receipt_id. A handoff hashes the canonical full typed producer receipt, records its exact canonical byte length and receipt ID. The consumer validates the destination/operation, strict typed input, summary scope/tier, and optional attached receipt. No file paths, commands, source content, mesh bytes, model parameters, local process output, arbitrary requests, credentials or private implementation appear in handoff or common receipt. Detailed local workflow receipts stay on the user's side.

Canonical plugin identifiers: foundry, elucidary, dasre, cartographer, vanta-public-core. A plugin supports only the routes its own capability manifest explicitly declares. Never assume all combinations, install another plugin automatically, forward private data, or fabricate consumer acceptance.

An observed producer tier means that producer locally observed the specific bounded tool workflow. An experimental tier means metadata or supplied claims only. Neither is independent consumer verification. Consumers report metadata_shape_only without attachment, or canonical_receipt_consistency_only when a separate exact typed common producer receipt matches the canonical digest, byte count and receipt ID. No claim about underlying assets or actual execution follows from metadata admission.

## Cartographer operations

asset.metadata.describe converts a successful detailed local Cartographer workflow into the typed common receipt; evidence fields are exactly artifact_kind=cartographer-asset-receipt, scope=static-asset-metadata, contract_tier, workflow, input_count, output_count and step_count. Producer is cartographer, code ASSET_RECEIPT_ACCEPTED. If a detailed receipt is supplied to the data-only stdin CLI, it is always experimental. The ordinary workflow runner may report observed when it creates the receipt immediately after its actual successful CLI operation.

For a successful real local flow, add:
    --handoff-target dasre --correlation-id carto-review
or:
    --handoff-target vanta-public-core --correlation-id carto-asset
The runner writes interop-receipt.json and interop-handoff.json in its fresh result folder without overwriting. Existing receipt.json stays local and is not an attachment. Use the two data-only files only with the authorized target:
- DASRE receives operation evidence.validate.
- VANTA Public Core MCP receives operation asset.metadata.admit; this is metadata admission, not loading, rendering, runtime admission or visual acceptance.

To inspect capabilities or create a different explicitly selected handoff from the same common receipt, use skills/cartographer-assets/scripts/interop_cli.py:
    python -B interop_cli.py capabilities
    python -B interop_cli.py handoff --target dasre --correlation-id carto-review < interop-receipt.json
The data-only CLI accepts bounded JSON on stdin, outputs JSON, and invokes no native executable or network. Use shell-appropriate stdin redirection. Do not transfer detailed local receipt to DASRE.
