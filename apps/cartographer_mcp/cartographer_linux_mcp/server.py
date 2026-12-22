#!/usr/bin/env python3
"""Local stdio MCP bridge for the public Cartographer CLI and Blender."""
from __future__ import annotations

import json
import os
import re
import shlex
import subprocess
import tempfile
from pathlib import Path, PurePosixPath
from typing import Annotated, Literal

from mcp.server.fastmcp import FastMCP
from mcp.types import ToolAnnotations
from pydantic import BaseModel, ConfigDict, Field

HERE = Path(__file__).resolve().parent
DEFAULT_CLI = HERE.parents[2] / "build/default/apps/cli/cartographer_cli"
CLI = Path(os.environ.get("CARTOGRAPHER_CLI", str(DEFAULT_CLI))).expanduser().resolve()
BLENDER = Path(os.environ.get("CARTOGRAPHER_BLENDER", "/usr/bin/blender")).expanduser().resolve()
WORKSPACE = Path(os.environ.get("CARTOGRAPHER_MCP_WORKSPACE", os.getcwd())).expanduser().resolve()
OUTPUT_NAME = os.environ.get("CARTOGRAPHER_MCP_OUTPUT_DIR", "cartographer-mcp-output")
MAX_INPUT = 128 * 1024 * 1024
TIMEOUT = min(max(int(os.environ.get("CARTOGRAPHER_MCP_TIMEOUT", "180")), 1), 600)
REQUEST_ID = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$")
NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9 _.-]{0,63}$")

Finite = Annotated[float, Field(allow_inf_nan=False, ge=-1000, le=1000)]
Positive = Annotated[float, Field(allow_inf_nan=False, gt=0, le=100)]
Unit = Annotated[float, Field(allow_inf_nan=False, ge=0, le=1)]
Vec3 = tuple[Finite, Finite, Finite]
Size3 = tuple[Positive, Positive, Positive]
Color3 = tuple[Unit, Unit, Unit]


class Primitive(BaseModel):
    """A static Blender Z-up shape. Sizes are full XYZ extents in meters."""
    model_config = ConfigDict(extra="forbid")
    name: Annotated[str, Field(min_length=1, max_length=64)]
    shape: Literal["box", "cylinder", "sphere"]
    position: Vec3 = (0.0, 0.0, 0.0)
    size: Size3 = (1.0, 1.0, 1.0)
    rotation_degrees: Vec3 = (0.0, 0.0, 0.0)
    color: Color3 = (0.5, 0.5, 0.5)
    metallic: Unit = 0.0
    roughness: Unit = 0.5
    segments: Annotated[int, Field(ge=8, le=64)] = 32


class ObjectEdit(BaseModel):
    """Transform an exact Blender-imported object name in Blender Z-up coordinates."""
    model_config = ConfigDict(extra="forbid")
    object_name: Annotated[str, Field(min_length=1, max_length=128)]
    translate: Vec3 = (0.0, 0.0, 0.0)
    rotate_degrees: Vec3 = (0.0, 0.0, 0.0)
    scale: Size3 = (1.0, 1.0, 1.0)
    color: Color3 | None = None
    metallic: Unit | None = None
    roughness: Unit | None = None


def _workspace() -> Path:
    if not WORKSPACE.is_dir() or WORKSPACE == Path(WORKSPACE.anchor):
        raise ValueError("CARTOGRAPHER_MCP_WORKSPACE must name an existing non-root directory")
    return WORKSPACE


def _relative(value: str) -> PurePosixPath:
    if not isinstance(value, str) or not value or "\\" in value or "\x00" in value:
        raise ValueError("Use a nonempty, workspace-relative POSIX path")
    p = PurePosixPath(value)
    if p.is_absolute() or any(part in (".", "..") for part in p.parts):
        raise ValueError("Absolute paths and parent traversal are not allowed")
    return p


def _checked_path(value: str, *, exists: bool = True) -> Path:
    root = _workspace()
    current = root
    for part in _relative(value).parts:
        current = current / part
        if current.is_symlink():
            raise ValueError("Symlink paths are not allowed")
    if not current.resolve(strict=False).is_relative_to(root):
        raise ValueError("Path leaves the workspace")
    if exists and (not current.is_file() or current.stat().st_size > MAX_INPUT):
        raise ValueError("Input must be a regular file no larger than 128 MiB")
    return current


def _output_dir(request_id: str) -> Path:
    if not REQUEST_ID.fullmatch(request_id):
        raise ValueError("request_id must be 1–64 ASCII letters, digits, underscores or hyphens")
    root = _workspace()
    out = _checked_path(OUTPUT_NAME, exists=False)
    if out == root or (out.exists() and not out.is_dir()):
        raise ValueError("Output root must be a directory under the workspace")
    out.mkdir(parents=True, exist_ok=True)
    if out.is_symlink() or not out.resolve().is_relative_to(root):
        raise ValueError("Output root cannot be a symlink or leave the workspace")
    dest = out / request_id
    try:
        dest.mkdir()
    except FileExistsError as exc:
        raise ValueError("Output request_id already exists; choose a new ID") from exc
    return dest


def _program(path: Path, label: str) -> None:
    if not path.is_file() or not os.access(path, os.X_OK):
        raise ValueError(f"{label} executable not found: {path}")


def _run(program: Path, args: list[str], cwd: Path) -> dict:
    _program(program, program.name)
    try:
        with tempfile.TemporaryFile() as stdout, tempfile.TemporaryFile() as stderr:
            result = subprocess.run([str(program), *args], cwd=cwd, stdin=subprocess.DEVNULL,
                                    stdout=stdout, stderr=stderr, timeout=TIMEOUT, check=False)
            stdout.seek(0); stderr.seek(0)
            out = stdout.read(32769).decode("utf-8", "replace")
            err = stderr.read(32769).decode("utf-8", "replace")
    except subprocess.TimeoutExpired as exc:
        raise ValueError(f"{program.name} timed out after {TIMEOUT}s; partial output is in {cwd}") from exc
    step = {"command": [program.name, *args], "exit_code": result.returncode,
            "stdout": out[:32768], "stderr": err[:32768],
            "output_truncated": len(out) > 32768 or len(err) > 32768}
    if result.returncode:
        raise ValueError(f"{program.name} failed ({result.returncode}): {(err or out)[-4000:]}\nPartial output: {cwd}")
    return step


def _cli(*args: str, cwd: Path | None = None) -> dict:
    return _run(CLI, list(args), cwd or _workspace())


def _project(source: str) -> Path:
    p = _checked_path(source)
    if p.suffix.lower() != ".carto":
        raise ValueError("Expected a .carto project")
    return p


def _validate(path: Path) -> dict:
    return _cli("validate", str(path))


def _worker(manifest: Path, cwd: Path) -> dict:
    return _run(BLENDER, ["--background", "--factory-startup", "--disable-autoexec", "--threads", "2",
                          "--python-exit-code", "1", "--python", str(HERE / "blender_worker.py"),
                          "--", str(manifest)], cwd)


def _result(out: Path, steps: list[dict], **extra) -> dict:
    return {"output_directory": str(out), "relative_output_directory": out.relative_to(_workspace()).as_posix(), "steps": steps,
            "limitations": "Review candidates only; headless checks do not establish visual, material or game-engine acceptance.", **extra}


mcp = FastMCP("Cartographer Linux", log_level="WARNING", instructions=(
    "Use trusted inputs within the configured workspace. Outputs go into a fresh request directory. "
    "Cartographer projects and Blender files are static review candidates; conversions can lose features. "
    "Transforms in authoring tools use Blender Z-up meters; Cartographer and glTF use Y-up meters."))


@mcp.tool(annotations=ToolAnnotations(readOnlyHint=True, openWorldHint=False))
def cartographer_status() -> dict:
    """Report configured workspace, available executables and supported scope."""
    root = _workspace()
    return {"workspace": str(root), "output_directory": str(root / OUTPUT_NAME),
            "cartographer_cli": str(CLI), "cartographer_available": CLI.is_file() and os.access(CLI, os.X_OK),
            "blender": str(BLENDER), "blender_available": BLENDER.is_file() and os.access(BLENDER, os.X_OK),
            "max_input_bytes": MAX_INPUT, "timeout_seconds": TIMEOUT,
            "transport": "stdio", "scope": "local static geometry; no automatic publishing"}


@mcp.tool(annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def inspect_project(source: str, limit: Annotated[int, Field(ge=1, le=500)] = 100) -> dict:
    """Validate a workspace-relative .carto file and list up to limit serialized object names and IDs."""
    project = _project(source); step = _validate(project); objects = []; declared = None
    with project.open(encoding="utf-8") as f:
        for line in f:
            if line.startswith("OBJECTS "):
                declared = int(line.split()[1])
            elif line.startswith("OBJECT "):
                parts = shlex.split(line)
                if len(parts) < 4: raise ValueError("Malformed object record")
                objects.append({"id": int(parts[1]), "parent_id": int(parts[2]), "name": parts[3], "translation_y_up": [float(value) for value in parts[4:7]], "mesh_asset_id": int(parts[-1]) or None})
                if len(objects) >= limit: break
            elif declared is not None and (objects or declared == 0):
                break
    return {"source": str(project), "declared_objects": declared, "objects": objects,
            "truncated": declared is not None and declared > len(objects), "validation": step}


@mcp.tool(annotations=ToolAnnotations(readOnlyHint=True, openWorldHint=False))
def search_asset_index(catalog: str, query: Annotated[str, Field(max_length=128)] = "", limit: Annotated[int, Field(ge=1, le=100)] = 25) -> dict:
    """Search a workspace-relative Shared-Assets JSON index by name or path; status remains as recorded."""
    path = _checked_path(catalog)
    if path.suffix.lower() != ".json": raise ValueError("Expected a JSON asset index")
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, list): raise ValueError("Expected an array of asset entries")
    found = []
    needle = query.casefold()
    for item in data:
        if not isinstance(item, dict): continue
        name, asset_path = item.get("name", ""), item.get("path", "")
        if not isinstance(name, str) or not isinstance(asset_path, str): continue
        if needle not in name.casefold() and needle not in asset_path.casefold(): continue
        found.append({"name": name, "path": asset_path, "status": item.get("status"), "schema": item.get("schema")})
        if len(found) > limit: break
    return {"catalog": str(path), "matches": found[:limit], "truncated": len(found) > limit}


@mcp.tool(annotations=ToolAnnotations(destructiveHint=False, openWorldHint=False))
def import_mesh(source: str, request_id: str, confirm_reuse_rights: bool) -> dict:
    """Import a trusted OBJ, PLY, STL, glTF or GLB into a new validated Cartographer project."""
    if not confirm_reuse_rights: raise ValueError("Explicit reuse-rights confirmation is required")
    src = _checked_path(source); suffix = src.suffix.lower()
    command = {".obj": "import-obj", ".ply": "import-ply", ".stl": "import-stl", ".gltf": "import-gltf", ".glb": "import-gltf"}.get(suffix)
    if command is None: raise ValueError("Supported input: OBJ, PLY, STL, glTF or GLB")
    out = _output_dir(request_id); project = out / "asset.carto"
    args = [command, str(src), str(project)] + (["--confirm-reuse-rights"] if command == "import-gltf" else [])
    steps = [_cli(*args, cwd=out), _validate(project)]
    if not project.is_file(): raise ValueError(f"Expected project missing; partial output: {out}")
    return _result(out, steps, project=str(project), project_relative=project.relative_to(_workspace()).as_posix())


@mcp.tool(annotations=ToolAnnotations(destructiveHint=False, openWorldHint=False))
def export_mesh(source: str, request_id: str, format: Literal["glb", "obj", "ply", "stl"] = "glb", mesh_asset_id: Annotated[int | None, Field(ge=1)] = None) -> dict:
    """Export a static scene as GLB, or one selected mesh as OBJ, PLY or STL; inspect CLI loss warnings."""
    if format == "glb" and mesh_asset_id is not None: raise ValueError("GLB exports the full scene; omit mesh_asset_id")
    src = _project(source); out = _output_dir(request_id); target = out / ("asset." + format)
    args = ["export-" + format, str(src)] + ([str(mesh_asset_id)] if mesh_asset_id is not None else []) + [str(target)]
    steps = [_validate(src), _cli(*args, cwd=out)]
    if not target.is_file(): raise ValueError(f"Expected export missing; partial output: {out}")
    return _result(out, steps, artifact=str(target), artifact_relative=target.relative_to(_workspace()).as_posix())


@mcp.tool(annotations=ToolAnnotations(destructiveHint=False, openWorldHint=False))
def prepare_scene(source: str, request_id: str) -> dict:
    """Prepare a validated project and inspect the resulting source-pinned scene artifact."""
    src = _project(source); out = _output_dir(request_id); prepared = out / "prepared"
    steps = [_validate(src), _cli("prepare", str(src), str(prepared), "scene", cwd=out),
             _cli("inspect-prepared", str(prepared), "--source", str(src), cwd=out)]
    if not (prepared / "current").is_file(): raise ValueError(f"Prepared marker missing; partial output: {out}")
    return _result(out, steps, prepared=str(prepared), prepared_relative=prepared.relative_to(_workspace()).as_posix())


@mcp.tool(annotations=ToolAnnotations(destructiveHint=False, openWorldHint=False))
def create_scene(request_id: str, objects: Annotated[list[Primitive], Field(min_length=1, max_length=128)]) -> dict:
    """Create editable static primitives (boxes, cylinders, spheres) and import the GLB into Cartographer.

    Coordinates are Blender Z-up meters. The output is a new Blender file, GLB and validated .carto project.
    """
    names = [obj.name for obj in objects]
    if any(not NAME.fullmatch(name) for name in names) or len(names) != len(set(names)):
        raise ValueError("Primitive names must be unique, 1–64 ASCII letters/digits/spaces/._- and start alphanumeric")
    out = _output_dir(request_id); manifest = out / "scene.json"
    manifest.write_text(json.dumps({"mode": "create", "objects": [x.model_dump() for x in objects]}, indent=2) + "\n")
    glb = out / "asset.glb"; project = out / "asset.carto"
    steps = [_worker(manifest, out), _cli("import-gltf", str(glb), str(project), "--confirm-reuse-rights", cwd=out), _validate(project)]
    return _result(out, steps, project=str(project), project_relative=project.relative_to(_workspace()).as_posix(), glb=str(glb), blender_file=str(out / "asset.blend"))


@mcp.tool(annotations=ToolAnnotations(destructiveHint=False, openWorldHint=False))
def edit_project(source: str, request_id: str, confirm_reuse_rights: bool, edits: Annotated[list[ObjectEdit] | None, Field(max_length=128)] = None, add_objects: Annotated[list[Primitive] | None, Field(max_length=128)] = None) -> dict:
    """Export a project, apply per-object Blender Z-up transforms, and import as a new static project.

    Translation and Euler rotation are deltas; scale is a positive multiplier. Optional material overrides affect only that object and replace linked inputs. Optionally add primitives. Never modifies the source.
    GLB round-tripping may lose unsupported features and Linux image import may require a platform codec.
    """
    if not confirm_reuse_rights: raise ValueError("Explicit reuse-rights confirmation is required")
    edits = edits or []; add_objects = add_objects or []
    if not edits and not add_objects: raise ValueError("Provide at least one edit or added primitive")
    if len(edits) + len(add_objects) > 128: raise ValueError("At most 128 edits and added primitives are allowed")
    names = [e.object_name for e in edits]
    added_names = [o.name for o in add_objects]
    if len(names) != len(set(names)): raise ValueError("Specify at most one edit per object")
    if any(not NAME.fullmatch(name) for name in added_names) or len(added_names) != len(set(added_names)):
        raise ValueError("Added primitive names must be unique, 1–64 ASCII letters/digits/spaces/._- and start alphanumeric")
    src = _project(source); out = _output_dir(request_id); exported = out / "source.glb"; manifest = out / "scene.json"
    steps = [_validate(src), _cli("export-glb", str(src), str(exported), cwd=out)]
    manifest.write_text(json.dumps({"mode": "edit", "source": str(exported), "edits": [e.model_dump() for e in edits], "objects": [o.model_dump() for o in add_objects]}, indent=2) + "\n")
    glb = out / "asset.glb"; project = out / "asset.carto"
    steps += [_worker(manifest, out), _cli("import-gltf", str(glb), str(project), "--confirm-reuse-rights", cwd=out), _validate(project)]
    return _result(out, steps, project=str(project), project_relative=project.relative_to(_workspace()).as_posix(), glb=str(glb), blender_file=str(out / "asset.blend"), source=str(src))


def main() -> None:
    mcp.run(transport="stdio")


if __name__ == "__main__":
    main()
