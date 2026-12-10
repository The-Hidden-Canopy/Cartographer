# Versioned local asset workflows

The bundled Python 3.9+ runner invokes only the real public Cartographer CLI with fixed argument templates. Python does not implement geometry or interchange itself. The selected executable must be trusted and named cartographer_cli (with .exe on Windows). The user configures its absolute path using CARTOGRAPHER_CLI and selects a dedicated ordinary local workspace. Inputs are relative to that workspace; outputs are created under carto-<request-id>/ and existing output directories are never reused. Never select private source, an unrelated user folder, a network share, or symlinks. The CLI runs with its usual local permissions; this runner is not an OS sandbox. Use only authorized, trusted mesh/project inputs because CLI-level project dependencies are not sandboxed.

Find the runner relative to the installed skill: scripts/carto_workflow.py. Invoke from a terminal as:

    python -B scripts/carto_workflow.py --workspace <absolute-workspace> --request-id preflight01 --operation preflight

The bundled fixtures (copy to the workspace first; explicit user scope) are ordinary planar quad OBJ and triangle PLY/STL. They include no external resources.

## Supported scenarios

1. **Convert and preserve evidence:** Convert a polygonal OBJ into a native project, validate, export ASCII PLY, then reimport and validate that mesh:

       python -B scripts/carto_workflow.py --workspace <workspace> --request-id convert01 --operation convert --source quad.obj --format ply --roundtrip

   Results: imported.carto, converted.ply, roundtrip.carto, receipt.json; read CLI loss warnings. Roundtrip parseability is not equality of material, normals, UVs or topology.

2. **Bounded web preview export:** Convert a simple STL into a validated native project and glTF file:

       python -B scripts/carto_workflow.py --workspace <workspace> --request-id gltf01 --operation convert --source triangle.stl --format gltf

   No generalized glTF import or rendered consumer parity is implied.

3. **Prepared-scene publication for an ordinary asset:** Prepare a saved .carto revision, then verify its source pin:

       python -B scripts/carto_workflow.py --workspace <workspace> --request-id prepare01 --operation prepare --source carto-convert01/imported.carto

       python -B scripts/carto_workflow.py --workspace <workspace> --request-id inspect01 --operation inspect --source carto-prepare01/prepared --source-project carto-convert01/imported.carto

   Inspect prints revision/geometry/profile pins and freshness. No VANTA runtime admission or visual result is claimed.

4. **Local sample/demo and validation:** Use demo to generate the actual CLI sample in a fresh run directory; validate it through a separate request, for example --operation validate --source carto-demo01/sample.carto.

5. **Failure handling:** Unknown formats, missing CLI, path traversal, nonzero exit, missing outputs, changed source, and reused request IDs return a machine-readable failed receipt. Do not bypass a failed preflight or rewrite the evidence.

## Evidence envelope

Schema: cartographer.assets.receipt.v1. Stable user-provided request_id; operation; status (ok|failed); error object (code/message or null); actual executable SHA-256; relative input/output artifact path, byte count and SHA-256; CLI steps with normalized command arguments, exit code, bounded stdout/stderr; declared byte and entry limits. No timestamp or absolute workspace path is recorded intentionally. Native project source namespaces may differ across separate imports, so the receipt records actual hashes rather than claiming identical output across runs.

Representative error codes: INVALID_REQUEST, CLI_UNAVAILABLE, CLI_INCOMPATIBLE, UNSUPPORTED_FORMAT, PATH_REJECTED, INPUT_LIMIT, OUTPUT_LIMIT, OUTPUT_EXISTS, CLI_TIMEOUT, CLI_REJECTED, ARTIFACT_MISSING, SOURCE_CHANGED, IO_FAILURE, EVIDENCE_WRITE_FAILED. Failed preflight before output directory creation has stdout receipt only; after creation, receipt.json is written without overwrite. If a command fails after creating artifacts, keep partial artifacts as failed evidence; do not imply they are publishable.

Input/receipt checks are bounded (32 MiB single input, 128 MiB tree/output accounting, 256 entries, 60 seconds per subprocess). Windows prepared paths can be deeply nested: use a short workspace path, and no concurrent writes. Byte accounting occurs before input reads and after CLI output; it is not a hard filesystem sandbox or quota. Do not launch unknown/private programs or perform biological or weapon design.

## Verification

Run scripts/test_workflow.py with CARTOGRAPHER_CLI set to the trusted public CLI and optionally CARTOGRAPHER_TEST_ROOT set to a short dedicated parent directory for temporary fixtures. Without the executable, the unavailable-CLI test runs and the integration scenario is explicitly skipped.
