# Cartographer Assets 0.3.0


Free skills-only plugin for Claude Code and Codex. The portable root manifest and Claude overlay point to the same skill. It requires a separately obtained trusted public Cartographer CLI; no executable is bundled. Use only ordinary geometric assets.

Prerequisite: https://github.com/The-Hidden-Canopy/Cartographer (Apache-2.0).
Claude Code local validation: `claude --plugin-dir <absolute-path-to-this-folder>` (no installation performed here); optionally add a marketplace separately. Codex accepts the portable `plugin.json` package via a local/repository marketplace or plugin review upload. Directory publication, identity verification, and install UX have not been exercised.

Tested on the available Cartographer 0.1.0 CLI: native demo/validate, OBJ export/import/revalidate, PLY/STL/glTF export, prepare and inspect-prepared --source all passed. Format loss warnings (attributes/materials/topology/float32 narrowing) are expected and must be disclosed. No current source build, GUI/render acceptance or store review was tested.

## New in 0.2.0
The versioned workflow runner performs preflight, demo, native validation, OBJ/PLY/STL import/export, glTF export, prepared publication and inspection with bounded inputs, fresh request directories, checksummed CLI/artifacts, loss warnings and explicit errors. See skills/cartographer-assets/references/WORKFLOWS.md and fixtures. Tests passed on the actual available public CLI, including 8 supported workflow scenarios and missing CLI, path escape, format mismatch and duplicate-ID rejection. No native build or rendering performed.

## New in 0.3.0
Shared Hidden Canopy capability manifest, typed common receipts and data-only handoff schemas; see interop/README.md. Canonical producer IDs and schemas are coordinated across the plugin family. No new execution, network, publishing or asset loading is introduced by interoperability.
Real CLI workflows can optionally emit metadata-only handoff and common receipt files for DASRE or VANTA Public Core MCP. Direct supplied detailed receipts remain experimental. Three automated test cases pass; actual Cartographer→DASRE attached and metadata-only; Cartographer→VANTA attached and metadata-only pass.
