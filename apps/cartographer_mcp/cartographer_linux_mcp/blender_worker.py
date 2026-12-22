"""Internal Blender worker. Inputs are JSON produced by server.py, not Python code."""
import json
import math
import sys
from pathlib import Path

import bpy
from mathutils import Euler, Quaternion, Vector

args = sys.argv[sys.argv.index("--") + 1:]
if len(args) != 1:
    raise ValueError("Expected one manifest path")
manifest_path = Path(args[0]).resolve()
out = manifest_path.parent
manifest = json.loads(manifest_path.read_text())
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)

def add_primitives(items):
    for item in items:
        if bpy.data.objects.get(item["name"]) is not None:
            raise ValueError("Object name already exists: " + item["name"])
        kind = item["shape"]
        if kind == "box":
            bpy.ops.mesh.primitive_cube_add(size=1)
        elif kind == "cylinder":
            bpy.ops.mesh.primitive_cylinder_add(vertices=item["segments"], radius=0.5, depth=1)
        elif kind == "sphere":
            bpy.ops.mesh.primitive_uv_sphere_add(segments=item["segments"], ring_count=max(4, item["segments"] // 2), radius=0.5)
        else:
            raise ValueError("Unsupported primitive")
        obj = bpy.context.object
        obj.name = item["name"]
        obj.dimensions = item["size"]
        bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
        obj.location = item["position"]
        obj.rotation_euler = Euler(tuple(math.radians(v) for v in item["rotation_degrees"]), "XYZ")
        material = bpy.data.materials.new(item["name"] + " material")
        material.diffuse_color = (*item["color"], 1)
        material.use_nodes = True
        bsdf = material.node_tree.nodes.get("Principled BSDF")
        bsdf.inputs["Base Color"].default_value = (*item["color"], 1)
        bsdf.inputs["Metallic"].default_value = item["metallic"]
        bsdf.inputs["Roughness"].default_value = item["roughness"]
        obj.data.materials.append(material)

if manifest["mode"] == "create":
    add_primitives(manifest["objects"])
elif manifest["mode"] == "edit":
    bpy.ops.import_scene.gltf(filepath=manifest["source"])
    targets = []
    for edit in manifest["edits"]:
        obj = bpy.context.scene.objects.get(edit["object_name"])
        if obj is None:
            raise ValueError("Object not found in exported GLB: " + edit["object_name"])
        targets.append((obj, edit))
    for obj, edit in targets:
        obj.location += Vector(edit["translate"])
        if any(edit["rotate_degrees"]):
            if obj.rotation_mode == "QUATERNION":
                current = obj.rotation_quaternion.to_euler("XYZ")
            elif obj.rotation_mode == "AXIS_ANGLE":
                current = Quaternion(Vector(obj.rotation_axis_angle[1:]), obj.rotation_axis_angle[0]).to_euler("XYZ")
            else:
                current = obj.rotation_euler.to_matrix().to_euler("XYZ")
            obj.rotation_mode = "XYZ"
            obj.rotation_euler = Euler(tuple(current[i] + math.radians(edit["rotate_degrees"][i]) for i in range(3)), "XYZ")
        obj.scale = tuple(obj.scale[i] * edit["scale"][i] for i in range(3))
        if any(edit.get(key) is not None for key in ("color", "metallic", "roughness")):
            if obj.type != "MESH":
                raise ValueError("Material override requires a mesh object: " + obj.name)
            # Imported objects may share both the mesh and its materials. Isolate this edit.
            obj.data = obj.data.copy()
            if not obj.data.materials:
                obj.data.materials.append(bpy.data.materials.new(obj.name + " material"))
            for index, old in enumerate(obj.data.materials):
                material = old.copy() if old else bpy.data.materials.new(obj.name + " material")
                obj.data.materials[index] = material
                material.use_nodes = True
                bsdf = next((n for n in material.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
                if bsdf is None:
                    raise ValueError("Material has no Principled BSDF: " + material.name)
                values = {"Base Color": (*edit["color"], 1) if edit.get("color") is not None else None,
                          "Metallic": edit.get("metallic"), "Roughness": edit.get("roughness")}
                for name, value in values.items():
                    if value is None:
                        continue
                    socket = bsdf.inputs[name]
                    for link in list(socket.links):
                        material.node_tree.links.remove(link)
                    socket.default_value = value
                if edit.get("color") is not None:
                    material.diffuse_color = (*edit["color"], 1)
    add_primitives(manifest.get("objects", []))
else:
    raise ValueError("Unsupported worker mode")

bpy.ops.object.select_all(action="SELECT")
bpy.ops.export_scene.gltf(filepath=str(out / "asset.glb"), export_format="GLB", use_selection=True, export_apply=True)
bpy.ops.wm.save_as_mainfile(filepath=str(out / "asset.blend"))
print("CARTOGRAPHER_MCP_WORKER_OK", manifest["mode"])
