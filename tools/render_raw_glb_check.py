#!/usr/bin/env python3
"""Render a quick 3-angle check (front, side, back) + bounding box report for tifa_raw_3d.glb."""
import os
import bpy
import numpy as np
from mathutils import Vector

GLB_PATH = "/Users/xminsky/git/vge/sandbox/assets/characters/tifa/tifa_raw_3d.glb"
OUT_DIR = "/Users/xminsky/.gemini/antigravity/brain/4c561fcf-4ec7-4ee6-9d20-007cab3d3cee"

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.preferences.addon_enable(module="cycles")
bpy.ops.import_scene.gltf(filepath=GLB_PATH)

meshes = [o for o in bpy.data.objects if o.type == "MESH"]
print(f"[RAW_CHECK] Imported {len(meshes)} meshes")
min_v = Vector((1e9, 1e9, 1e9))
max_v = Vector((-1e9, -1e9, -1e9))
tot_v = tot_f = 0
for m in meshes:
    tot_v += len(m.data.vertices)
    tot_f += len(m.data.polygons)
    print(f"  mesh '{m.name}': {len(m.data.vertices)} verts, {len(m.data.polygons)} faces, mats={[mt.name for mt in m.data.materials if mt]}")
    for corner in m.bound_box:
        wc = m.matrix_world @ Vector(corner)
        min_v.x = min(min_v.x, wc.x); max_v.x = max(max_v.x, wc.x)
        min_v.y = min(min_v.y, wc.y); max_v.y = max(max_v.y, wc.y)
        min_v.z = min(min_v.z, wc.z); max_v.z = max(max_v.z, wc.z)

center = (min_v + max_v) * 0.5
size = max_v - min_v
span = max(size.x, size.y, size.z)
print(f"[RAW_CHECK] TOTAL: {tot_v} verts, {tot_f} faces")
print(f"[RAW_CHECK] BOUNDS: X=[{min_v.x:.3f},{max_v.x:.3f}] Y=[{min_v.y:.3f},{max_v.y:.3f}] Z=[{min_v.z:.3f},{max_v.z:.3f}] SIZE=({size.x:.3f},{size.y:.3f},{size.z:.3f})")

scene = bpy.context.scene
scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 24
scene.cycles.use_denoising = False
scene.view_settings.view_transform = "AgX"

world = bpy.data.worlds.new("W")
scene.world = world
world.use_nodes = True
bg = world.node_tree.nodes.get("Background")
bg.inputs["Color"].default_value = (0.16, 0.17, 0.20, 1.0)
bg.inputs["Strength"].default_value = 1.2

def add_light(name, loc, energy, size_l):
    ld = bpy.data.lights.new(name, "AREA")
    ld.energy = energy
    ld.size = size_l
    lo = bpy.data.objects.new(name, ld)
    lo.location = Vector(loc)
    lo.rotation_euler = (center - lo.location).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(lo)

dist = span * 2.1
add_light("L1", center + Vector((span, -dist, span * 0.8)), 120.0 * span * span, span * 1.2)
add_light("L2", center + Vector((-span, dist, span * 0.7)), 100.0 * span * span, span * 1.2)
add_light("L3", center + Vector((dist, 0.0, span * 0.6)), 80.0 * span * span, span * 1.2)
add_light("L4", center + Vector((-dist, 0.0, span * 0.6)), 80.0 * span * span, span * 1.2)

cd = bpy.data.cameras.new("C")
cd.type = "ORTHO"
cd.ortho_scale = span * 1.18
cam = bpy.data.objects.new("C", cd)
scene.collection.objects.link(cam)
scene.camera = cam

views = [
    ("front_-Y", center + Vector((0, -dist, 0))),
    ("right_+X", center + Vector((dist, 0, 0))),
    ("back_+Y",  center + Vector((0, dist, 0))),
    ("left_-X",  center + Vector((-dist, 0, 0))),
]
paths = []
for vname, loc in views:
    cam.location = loc
    cam.rotation_euler = (center - loc).to_track_quat("-Z", "Y").to_euler()
    p = os.path.join(OUT_DIR, f"tmp_raw_{vname}.png")
    scene.render.resolution_x = 512
    scene.render.resolution_y = 640
    scene.render.filepath = p
    bpy.ops.render.render(write_still=True)
    paths.append(p)

# Stitch horizontally into 4-panel strip
imgs = [bpy.data.images.load(p, check_existing=False) for p in paths]
w, h = imgs[0].size[0], imgs[0].size[1]
sheet = bpy.data.images.new("RawStrip", width=w * 4, height=h, alpha=True)
canvas = np.zeros((h, w * 4, 4), dtype=np.float32)
for i, img in enumerate(imgs):
    arr = np.array(img.pixels[:], dtype=np.float32).reshape((h, w, 4))
    canvas[:, i * w:(i + 1) * w, :] = arr
sheet.pixels[:] = canvas.ravel().tolist()
out_sheet = os.path.join(OUT_DIR, "tifa_raw_4views.png")
sheet.filepath_raw = out_sheet
sheet.file_format = "PNG"
sheet.save()
print(f"[RAW_CHECK] Saved {out_sheet}")
for p in paths:
    os.remove(p)
