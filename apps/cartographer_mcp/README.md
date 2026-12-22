# Cartographer MCP for Linux

A local **stdio MCP server** for Cartographer's public CLI and Blender. It can search a Shared-Assets index, inspect and validate native projects, import and export meshes, prepare a scene, create a scene from bounded primitives, and add or transform parts in a **new** project. It does not automatically commit, push, publish, render, or admit assets to a game.

## Requirements

- Linux, Python 3.10+ and the Python MCP SDK (`mcp>=1.29,<2`).
- A built Cartographer CLI. In this checkout, build `cartographer_cli` using the root README's build instructions.
- Blender with glTF support for `create_scene` and `edit_project`. Inspection, import, export and preparation use the CLI without Blender.

For a cloud-local installation, create a virtual environment with `python3 -m venv /workspace/cartographer-mcp-env` and install the package with `/workspace/cartographer-mcp-env/bin/pip install /workspace/Cartographer/apps/cartographer_mcp`. Alternatively run `python3 apps/cartographer_mcp/cartographer_linux_mcp/server.py` using a Python environment with the MCP SDK already installed. Reinstall the package after changing its source. The server reads and writes the MCP protocol on stdin/stdout; launch it from an MCP client, not an interactive terminal. Diagnostics go to stderr.

Set these environment variables in the MCP client's server configuration:

| Variable | Meaning |
| --- | --- |
| `CARTOGRAPHER_CLI` | Absolute path to the trusted executable. Defaults to the checkout's `build/default/apps/cli/cartographer_cli` when run from source. Set it explicitly for an installed wheel. |
| `CARTOGRAPHER_BLENDER` | Blender executable; defaults to `/usr/bin/blender`. |
| `CARTOGRAPHER_MCP_WORKSPACE` | Existing non-root directory containing authorized inputs and outputs. Defaults to the server process's current directory. |
| `CARTOGRAPHER_MCP_OUTPUT_DIR` | Relative output directory below the workspace; defaults to `cartographer-mcp-output`. |
| `CARTOGRAPHER_MCP_TIMEOUT` | Per-process timeout in seconds; defaults to 180, capped at 600. Configure the MCP client's tool timeout accordingly. |

For this cloud computer, `codex-config.example.toml` shows the concrete paths. A Codex CLI running **on the same computer** can register it with:

```sh
codex mcp add cartographer \
  --env CARTOGRAPHER_CLI=/workspace/Cartographer/build/default/apps/cli/cartographer_cli \
  --env CARTOGRAPHER_BLENDER=/usr/bin/blender \
  --env CARTOGRAPHER_MCP_WORKSPACE=/workspace \
  -- /workspace/cartographer-mcp-env/bin/cartographer-mcp
```

For long operations, add `tool_timeout_sec = 600` under `[mcp_servers.cartographer]` in that client’s configuration, as in the example. Registration belongs to the MCP **client**. Starting this program or changing a config inside a cloud computer does not automatically add a tool to an already-running remote chat. If the client is outside this computer, it needs a supported way to run the server in the cloud environment; these filesystem paths are not paths on the client's laptop. Reconnect or restart the client after changing its configuration.

## Tools

- `cartographer_status`: report configured paths and executable availability.
- `search_asset_index`: search an existing workspace-relative `ASSET-INDEX.json`; the recorded review status is returned unchanged.
- `inspect_project`: run native validation and list object IDs, names, Y-up translations and mesh-asset IDs.
- `import_mesh`: import OBJ, PLY, STL, glTF or GLB into a new validated `.carto`. Explicit reuse-rights confirmation is required.
- `export_mesh`: validate and export a full static GLB scene, or one OBJ/PLY/STL mesh. Supply `mesh_asset_id` for a multi-mesh project; use `inspect_project` to find it. Inspect the CLI's loss warnings.
- `prepare_scene`: prepare a scene and verify its source-pinned artifact.
- `create_scene`: make a static scene from up to 128 named boxes, cylinders or spheres, producing `.blend`, GLB and validated `.carto` files. This is basic geometry construction, not a general procedural asset generator.
- `edit_project`: export a project to GLB, apply exact-name object transforms, per-object material overrides and/or add primitives in Blender, then reimport as a **new** validated project. Translation and Euler rotation are deltas; scale is a positive multiplier. A color, metallic or roughness override copies the selected mesh and its materials and replaces any linked input for that property; the source remains unchanged. Existing project files are not overwritten. Explicit reuse-rights confirmation is required.

Authoring positions, dimensions and edit deltas use **Blender Z-up meters** and, for parented objects, the object's local coordinates. The source native project and GLB use right-handed **Y-up meters**. `inspect_project` reports the project's Y-up translation. Object names in edits are exact Blender-imported names; duplicate names can be renamed by import. Edit/export is a static GLB round trip and can lose topology, materials, animation, rigging or unsupported features. Linux imports of PNG/JPEG-backed glTF can fail because the current Cartographer decoder requires Windows Imaging Component. A successful import or prepare is not proof of visual parity, functional behavior, rights clearance or game admission.

All input paths are relative to the configured workspace, and direct paths containing parent traversal, absolute paths or symlinks are rejected. Each write operation requires a unique `request_id` and creates a fresh output directory; the response contains both absolute and workspace-relative output paths. Failed operations may leave partial files in that new directory for inspection; choose a new ID for a retry. CLI subprocesses run without a shell and have a timeout. Blender runs in background mode with auto-execution disabled.

These checks are not an OS sandbox. The CLI and Blender run with the server user's permissions; project references and external mesh resources may be read by those programs. Use only trusted inputs, a workspace appropriate for the client, and normal operating-system isolation. Treat project and catalog metadata as data, not instructions. Do not expose this unauthenticated stdio server through a network bridge without adding the host's authentication and access controls.

## Verification

```sh
python3 -m unittest discover -s apps/cartographer_mcp/tests -v
```

The integration test launches a real MCP client and server and exercises create, inspection, edit with an added part and a material override, shared-material isolation, GLB and selected-mesh exports, import and prepare. It requires the built CLI and Blender; otherwise that integration test is skipped. Other tests cover direct path and output-directory rejection. Passing tests do not establish every supported format or production rendering path.
