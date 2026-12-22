import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

APP = Path(__file__).resolve().parents[1]
REPO = APP.parents[1]
CLI = Path(os.environ.get("CARTOGRAPHER_CLI", REPO / "build/default/apps/cli/cartographer_cli"))
BLENDER = Path(os.environ.get("CARTOGRAPHER_BLENDER", "/usr/bin/blender"))
sys.path.insert(0, str(APP))
from cartographer_linux_mcp import server


class PathPolicyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.old_workspace = server.WORKSPACE
        server.WORKSPACE = Path(self.tmp.name).resolve()
        self.addCleanup(setattr, server, "WORKSPACE", self.old_workspace)

    def test_paths_and_fresh_output(self):
        root = server.WORKSPACE
        (root / "ok.carto").write_text("test")
        self.assertEqual(server._checked_path("ok.carto"), root / "ok.carto")
        for bad in ("", "../outside", "/etc/passwd", "a/../../etc", "a\\b"):
            with self.subTest(path=bad), self.assertRaises(ValueError):
                server._checked_path(bad)
        (root / "link").symlink_to("/etc", target_is_directory=True)
        with self.assertRaises(ValueError): server._checked_path("link/passwd")
        with (root / "large.carto").open("wb") as f: f.truncate(server.MAX_INPUT + 1)
        with self.assertRaises(ValueError): server._checked_path("large.carto")
        dest = server._output_dir("a-1")
        marker = dest / "keep"; marker.write_text("preserve")
        with self.assertRaises(ValueError): server._output_dir("a-1")
        self.assertEqual(marker.read_text(), "preserve")
        with self.assertRaises(ValueError): server._output_dir("../escape")


@unittest.skipUnless(CLI.is_file() and BLENDER.is_file(), "built Cartographer CLI and Blender required")
class MCPIntegrationTests(unittest.IsolatedAsyncioTestCase):
    async def test_real_stdio_workflows_and_failures(self):
        with tempfile.TemporaryDirectory() as workspace:
            root = Path(workspace)
            env = os.environ.copy()
            env.update(CARTOGRAPHER_MCP_WORKSPACE=workspace, CARTOGRAPHER_CLI=str(CLI), CARTOGRAPHER_BLENDER=str(BLENDER))
            installed = os.environ.get("CARTOGRAPHER_MCP_TEST_COMMAND")
            config = StdioServerParameters(command=installed or sys.executable, args=[] if installed else [str(APP / "cartographer_linux_mcp/server.py")], env=env)
            async with stdio_client(config) as (read, write):
                async with ClientSession(read, write) as session:
                    await session.initialize()
                    tools = {t.name for t in (await session.list_tools()).tools}
                    self.assertEqual(tools, {"cartographer_status", "search_asset_index", "inspect_project", "import_mesh", "export_mesh", "prepare_scene", "create_scene", "edit_project"})

                    async def call(name, arguments, error=False):
                        response = await session.call_tool(name, arguments)
                        self.assertEqual(bool(response.isError), error, str(response.content))
                        if error: return " ".join(getattr(c, "text", "") for c in response.content)
                        return response.structuredContent or json.loads(response.content[0].text)

                    info = await call("cartographer_status", {})
                    self.assertTrue(info["cartographer_available"] and info["blender_available"])
                    self.assertEqual(Path(info["workspace"]), root)
                    (root / "index.json").write_text(json.dumps([{"name": "PROP.WOOD.TABLE", "path": "models/table.carto", "status": "review-candidate", "schema": 41}, {"name": "PROP.STEEL.CART", "path": "models/cart.carto", "status": "draft"}]))
                    matches = await call("search_asset_index", {"catalog": "index.json", "query": "wood"})
                    self.assertEqual(matches["matches"][0]["status"], "review-candidate")
                    self.assertEqual(len(matches["matches"]), 1)

                    objects = [{"name": "block", "shape": "box", "size": [0.4, 0.3, 0.2], "position": [0, 0, 0.1]}, {"name": "post", "shape": "cylinder", "size": [0.1, 0.1, 0.5], "position": [0.3, 0, 0.25]}, {"name": "ball", "shape": "sphere", "size": [0.2, 0.2, 0.2], "position": [0, 0.4, 0.1], "segments": 16}]
                    created = await call("create_scene", {"request_id": "create01", "objects": objects})
                    source = root / "cartographer-mcp-output/create01/asset.carto"
                    self.assertTrue(source.is_file() and Path(created["blender_file"]).is_file())
                    old_digest = hashlib.sha256(source.read_bytes()).hexdigest()
                    inspected = await call("inspect_project", {"source": "cartographer-mcp-output/create01/asset.carto"})
                    self.assertEqual(inspected["declared_objects"], 3)
                    self.assertEqual({x["name"] for x in inspected["objects"]}, {"block", "post", "ball"})
                    old_z = next(x for x in inspected["objects"] if x["name"] == "block")["translation_y_up"][1]
                    edited = await call("edit_project", {"source": "cartographer-mcp-output/create01/asset.carto", "request_id": "edit01", "confirm_reuse_rights": True, "edits": [{"object_name": "block", "translate": [0, 0, 0.25], "color": [0.2, 0.4, 0.6], "metallic": 0.3, "roughness": 0.7}], "add_objects": [{"name": "new part", "shape": "box", "size": [0.1, 0.1, 0.1]}]})
                    self.assertTrue(Path(edited["project"]).is_file())
                    glb = Path(edited["glb"]).read_bytes()
                    chunk = struct.unpack_from("<I", glb, 12)[0]
                    scene = json.loads(glb[20:20 + chunk])
                    node = next(n for n in scene["nodes"] if n.get("name") == "block" and "mesh" in n)
                    mat_id = scene["meshes"][node["mesh"]]["primitives"][0]["material"]
                    pbr = scene["materials"][mat_id]["pbrMetallicRoughness"]
                    for actual, expected in zip(pbr["baseColorFactor"][:3], (0.2, 0.4, 0.6)):
                        self.assertAlmostEqual(actual, expected, places=5)
                    self.assertAlmostEqual(pbr["metallicFactor"], 0.3, places=5)
                    self.assertAlmostEqual(pbr["roughnessFactor"], 0.7, places=5)
                    again = await call("inspect_project", {"source": "cartographer-mcp-output/edit01/asset.carto"})
                    self.assertEqual(again["declared_objects"], 4)
                    self.assertAlmostEqual(next(x for x in again["objects"] if x["name"] == "block")["translation_y_up"][1] - old_z, 0.25, places=5)
                    self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), old_digest)
                    exported = await call("export_mesh", {"source": "cartographer-mcp-output/edit01/asset.carto", "request_id": "export01", "format": "glb"})
                    self.assertTrue(Path(exported["artifact"]).is_file())
                    selected = next(x for x in again["objects"] if x["name"] == "block")["mesh_asset_id"]
                    self.assertIsInstance(selected, int)
                    for fmt in ("obj", "ply", "stl"):
                        single = await call("export_mesh", {"source": "cartographer-mcp-output/edit01/asset.carto", "request_id": "export-" + fmt, "format": fmt, "mesh_asset_id": selected})
                        self.assertTrue(Path(single["artifact"]).is_file())
                    await call("export_mesh", {"source": "cartographer-mcp-output/edit01/asset.carto", "request_id": "invalid-mesh", "format": "glb", "mesh_asset_id": selected}, error=True)
                    self.assertFalse((root / "cartographer-mcp-output/invalid-mesh").exists())
                    imported = await call("import_mesh", {"source": "cartographer-mcp-output/export01/asset.glb", "request_id": "import01", "confirm_reuse_rights": True})
                    self.assertTrue(Path(imported["project"]).is_file())
                    fixture_dir = REPO / "agent-plugin-release/plugins/cartographer/skills/cartographer-assets/fixtures"
                    for fixture_name in ("quad.obj", "triangle.ply", "triangle.stl"):
                        shutil.copy2(fixture_dir / fixture_name, root / fixture_name)
                        converted = await call("import_mesh", {"source": fixture_name, "request_id": "input-" + fixture_name.split(".")[-1], "confirm_reuse_rights": True})
                        self.assertTrue(Path(converted["project"]).is_file())
                    prepared = await call("prepare_scene", {"source": "cartographer-mcp-output/import01/asset.carto", "request_id": "prepare01"})
                    self.assertTrue((Path(prepared["prepared"]) / "current").is_file())

                    await call("create_scene", {"request_id": "create01", "objects": objects}, error=True)
                    self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), old_digest)
                    await call("import_mesh", {"source": "cartographer-mcp-output/export01/asset.glb", "request_id": "denied", "confirm_reuse_rights": False}, error=True)
                    self.assertFalse((root / "cartographer-mcp-output/denied").exists())
                    await call("inspect_project", {"source": "../outside.carto"}, error=True)
                    (root / "linked.carto").symlink_to(source)
                    await call("inspect_project", {"source": "linked.carto"}, error=True)
                    await call("create_scene", {"request_id": "bad", "objects": [{"name": "bad", "shape": "box", "size": [0, 1, 1]}]}, error=True)
                    await call("edit_project", {"source": "cartographer-mcp-output/create01/asset.carto", "request_id": "missing", "confirm_reuse_rights": True, "edits": [{"object_name": "nonexistent", "translate": [1, 0, 0]}]}, error=True)
                    self.assertFalse((root / "cartographer-mcp-output/missing/asset.carto").exists())
                    self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), old_digest)

                    # Two distinct objects deliberately share a material; changing one must not recolor the other.
                    fixture = root / "shared_material.py"
                    fixture.write_text("""import bpy,sys
bpy.ops.object.select_all(action='SELECT'); bpy.ops.object.delete(use_global=False)
m=bpy.data.materials.new('shared');m.use_nodes=True;m.node_tree.nodes.get('Principled BSDF').inputs['Base Color'].default_value=(.12,.23,.34,1)
for i,name in enumerate(('first','second')):
 bpy.ops.mesh.primitive_cube_add(size=1,location=(i*2,0,0));o=bpy.context.object;o.name=name;o.data.materials.append(m)
 if name=='first':o.rotation_euler=(.2,.1,.35)
bpy.ops.object.select_all(action='SELECT');bpy.ops.export_scene.gltf(filepath=sys.argv[sys.argv.index('--')+1],export_format='GLB',use_selection=True)
bpy.ops.export_scene.gltf(filepath=sys.argv[sys.argv.index('--')+1][:-3]+'gltf',export_format='GLTF_SEPARATE',use_selection=True)
""")
                    subprocess.run([str(BLENDER), "--background", "--factory-startup", "--disable-autoexec", "--threads", "1", "--python-exit-code", "1", "--python", str(fixture), "--", str(root / "shared.glb")], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=60)
                    await call("import_mesh", {"source": "shared.gltf", "request_id": "gltf-import", "confirm_reuse_rights": True})
                    await call("import_mesh", {"source": "shared.glb", "request_id": "shared-import", "confirm_reuse_rights": True})
                    changed = await call("edit_project", {"source": "cartographer-mcp-output/shared-import/asset.carto", "request_id": "shared-edit", "confirm_reuse_rights": True, "edits": [{"object_name": "first", "color": [0.7, 0.1, 0.2]}]})
                    blob = Path(changed["glb"]).read_bytes(); length = struct.unpack_from("<I", blob, 12)[0]; doc = json.loads(blob[20:20 + length])
                    def object_color(name):
                        n = next(n for n in doc["nodes"] if n.get("name") == name and "mesh" in n)
                        material = doc["meshes"][n["mesh"]]["primitives"][0]["material"]
                        return doc["materials"][material]["pbrMetallicRoughness"]["baseColorFactor"][:3]
                    for actual, expected in zip(object_color("first"), (.7, .1, .2)): self.assertAlmostEqual(actual, expected, places=5)
                    for actual, expected in zip(object_color("second"), (.12, .23, .34)): self.assertAlmostEqual(actual, expected, places=5)
                    mode_check = root / "check_rotation_mode.py"
                    mode_check.write_text("""import bpy,sys
args=sys.argv[sys.argv.index('--')+1:]
bpy.ops.object.select_all(action='SELECT');bpy.ops.object.delete(use_global=False);bpy.ops.import_scene.gltf(filepath=args[0]);bpy.context.view_layer.update()
o=bpy.context.scene.objects['first'];mode=o.rotation_mode;matrix=[v for row in o.matrix_world for v in row]
bpy.ops.wm.open_mainfile(filepath=args[1]);bpy.context.view_layer.update();o=bpy.context.scene.objects['first']
assert o.rotation_mode==mode,(o.rotation_mode,mode)
assert all(abs(a-b)<1e-6 for a,b in zip(matrix,[v for row in o.matrix_world for v in row]))
""")
                    subprocess.run([str(BLENDER), "--background", "--factory-startup", "--disable-autoexec", "--threads", "1", "--python-exit-code", "1", "--python", str(mode_check), "--", str(root / "cartographer-mcp-output/shared-edit/source.glb"), changed["blender_file"]], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=60)


if __name__ == "__main__":
    unittest.main()
