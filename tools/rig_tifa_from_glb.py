#!/usr/bin/env python3
"""
Normalize, decimate (UV-preserving), auto-rig, skin, and animate the high-detail
3A Tifa Lockhart GLB (tifa_raw_3d.glb -> tifa_lockhart.blend + tifa_lockhart.glb).

Pipeline:
  1. Import tifa_raw_3d.glb (already Z-up, facing -Y, left red/black armor = +X, right black sleeve = -X)
  2. Uniformly scale to 1.67 m tall (Z_min = 0.000, centered X/Y)
  3. Apply UV-preserving Collapse Decimation (1.98M -> ~58K tris) while keeping 2K/4K PBR maps intact
  4. Remove tiny floating island artifacts (<0.1% verts)
  5. Measure exact anatomical landmarks directly from mesh geometry & fit clean 26-bone humanoid skeleton
  6. Skin via Blender Automatic Bone Heat (with KDTree transfer for detached buckles/straps +
     clean region-partitioned smooth fallback if Bone Heat fails on any non-manifold region)
  7. Cap to max 4 bone influences per vertex & normalize strictly to sum = 1.0
  8. Author all 18 choreographed Tifa martial-arts animations matching VGE combat system
  9. Setup 3-point Cycles look-dev lighting & save packed .blend + engine-ready .glb
"""
import math
import os
import bpy
import bmesh
import numpy as np
from mathutils import Vector, Matrix, Euler, Quaternion, kdtree

RAW_GLB = "/Users/xminsky/git/vge/sandbox/assets/characters/tifa/tifa_raw_3d.glb"
OUT_DIR = "/Users/xminsky/git/vge/sandbox/assets/characters/tifa"
BLEND_PATH = os.path.join(OUT_DIR, "tifa_lockhart.blend")
GLB_PATH = os.path.join(OUT_DIR, "tifa_lockhart.glb")

TARGET_HEIGHT = 1.67
BODY_TARGET_FACES = 62000
HEAD_TARGET_FACES = 58000
SPLIT_Z = 1.405
FACE_TEX_REF_PATH = "/Users/xminsky/.gemini/antigravity/brain/4c561fcf-4ec7-4ee6-9d20-007cab3d3cee/tifa_face_tex_ref.jpg"
# Measured exact landmarks on 1024x1024 tifa_face_tex_ref.jpg (PIL top-down coords)
REF_EYE_R = (404.1, 461.2)
REF_EYE_L = (616.3, 460.6)
REF_NOSE_Y = 612.0
REF_MOUTH = (511.5, 679.0)
REF_CHIN_Y = 805.0
REF_SKIN_RGB = np.array([0.914, 0.750, 0.667], dtype=np.float32)


# ---------------------------------------------------------------------------
# 1. Import, Align, Scale & UV-Preserving Decimation
# ---------------------------------------------------------------------------
def import_and_normalize():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=RAW_GLB)

    # Remove any non-mesh objects imported from raw GLB
    for obj in list(bpy.data.objects):
        if obj.type != "MESH":
            bpy.data.objects.remove(obj, do_unlink=True)

    meshes = [o for o in bpy.data.objects if o.type == "MESH"]
    assert meshes, "No mesh objects found in raw GLB!"

    # Ensure consistent UV map name & apply transforms before joining
    for m in meshes:
        if m.data.uv_layers:
            m.data.uv_layers[0].name = "UVMap"
    bpy.ops.object.select_all(action="DESELECT")
    for m in meshes:
        m.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    if len(meshes) > 1:
        bpy.ops.object.join()

    obj = bpy.context.active_object
    obj.name = "Tifa_Mesh"
    obj.data.name = "Tifa_Mesh"

    # Compute exact world bounds from raw vertices
    co = np.empty(len(obj.data.vertices) * 3, dtype=np.float32)
    obj.data.vertices.foreach_get("co", co)
    co = co.reshape((-1, 3))
    mn = co.min(axis=0)
    mx = co.max(axis=0)
    raw_h = float(mx[2] - mn[2])
    scale = TARGET_HEIGHT / raw_h
    cx = float((mn[0] + mx[0]) * 0.5)
    # Center feet/torso Y gently on median Y of middle torso band so root is dead-center
    mid_mask = (co[:, 2] > mn[2] + 0.52 * raw_h) & (co[:, 2] < mn[2] + 0.78 * raw_h) & (np.abs(co[:, 0] - cx) < 0.14 * raw_h)
    cy = float(np.median(co[mid_mask, 1])) if mid_mask.any() else float((mn[1] + mx[1]) * 0.5)

    print(f"[RIG] Raw bounds: X=[{mn[0]:.3f},{mx[0]:.3f}] Y=[{mn[1]:.3f},{mx[1]:.3f}] Z=[{mn[2]:.3f},{mx[2]:.3f}] H={raw_h:.3f}m")
    print(f"[RIG] Scaling by {scale:.5f} -> {TARGET_HEIGHT:.3f}m, shift center=({-cx:.4f}, {-cy:.4f}, {-float(mn[2]):.4f})")

    # Apply normalization directly in vertex coordinates (clean identity transform!)
    co[:, 0] = (co[:, 0] - cx) * scale
    co[:, 1] = (co[:, 1] - cy) * scale
    co[:, 2] = (co[:, 2] - mn[2]) * scale
    obj.data.vertices.foreach_set("co", co.ravel())
    obj.data.update()

    # Weld coincident UV-seam duplicate vertices (keeps loop UVs 100% intact!)
    # Eliminates ALL cracks along UV seams during decimation, Laplacian smoothing & face sculpting.
    n_verts_pre_weld = len(obj.data.vertices)
    bm_w = bmesh.new()
    bm_w.from_mesh(obj.data)
    bmesh.ops.remove_doubles(bm_w, verts=bm_w.verts, dist=1e-5)
    bm_w.to_mesh(obj.data)
    bm_w.free()
    obj.data.update()
    print(f"[RIG] Welded coincident UV-seam verts: {n_verts_pre_weld:,} -> {len(obj.data.vertices):,} verts (loop UVs preserved)")

    # TWO-PASS SPLIT FACE-PRESERVING DECIMATION (zero cross-pass destruction!):
    # Split body (z < 1.41) & head (z >= 1.41) into separate objects, decimate each cleanly,
    # then rejoin so the body stays intact (~62k tris) and the face stays razor-smooth (~58k tris)!
    n_faces_before = len(obj.data.polygons)
    if n_faces_before > (BODY_TARGET_FACES + HEAD_TARGET_FACES) * 1.15:
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="DESELECT")
        bpy.ops.object.mode_set(mode="OBJECT")

        # Select all head polygons (center.z >= SPLIT_Z)
        n_polys = len(obj.data.polygons)
        p_centers = np.empty(n_polys * 3, dtype=np.float32)
        obj.data.polygons.foreach_get("center", p_centers)
        p_centers = p_centers.reshape((-1, 3))
        head_sel = (p_centers[:, 2] >= SPLIT_Z)
        obj.data.polygons.foreach_set("select", head_sel)
        obj.data.update()
        print(f"[RIG] Split mesh: head_polys={int(head_sel.sum()):,}, body_polys={int((~head_sel).sum()):,}")

        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.separate(type="SELECTED")
        bpy.ops.object.mode_set(mode="OBJECT")

        parts = [o for o in bpy.context.selected_objects if o.type == "MESH"]
        assert len(parts) == 2, f"Expected 2 split parts, got {len(parts)}"
        # Identify head vs body by max Z
        parts.sort(key=lambda o: max((o.matrix_world @ Vector(c)).z for c in o.bound_box))
        body_part, head_part = parts[0], parts[1]

        for label, part, target_f in (("body", body_part, BODY_TARGET_FACES), ("head", head_part, HEAD_TARGET_FACES)):
            cur_f = len(part.data.polygons)
            if cur_f > target_f:
                ratio = max(0.015, min(0.95, target_f / float(cur_f)))
                # Pin vertices along the SPLIT_Z seam so both halves stay 100% watertight (zero clavicle/shoulder cracks!)
                bm = bmesh.new()
                bm.from_mesh(part.data)
                bm.verts.ensure_lookup_table()
                bm.edges.ensure_lookup_table()
                pinned_idx = set()
                for e in bm.edges:
                    if e.is_boundary:
                        z0, z1 = e.verts[0].co.z, e.verts[1].co.z
                        if abs(z0 - SPLIT_Z) < 0.018 or abs(z1 - SPLIT_Z) < 0.018:
                            pinned_idx.add(e.verts[0].index)
                            pinned_idx.add(e.verts[1].index)
                bm.free()

                vg_dec = part.vertex_groups.new(name="_DecAllow")
                all_idx = [v.index for v in part.data.vertices]
                allow_idx = [i for i in all_idx if i not in pinned_idx]
                vg_dec.add(allow_idx, 1.0, "REPLACE")
                if pinned_idx:
                    vg_dec.add(list(pinned_idx), 0.0, "REPLACE")

                print(f"[RIG] Decimating {label}: {cur_f:,} -> ~{target_f:,} (ratio={ratio:.4f}, pinned_seam={len(pinned_idx):,})")
                dm = part.modifiers.new(f"Dec_{label}", "DECIMATE")
                dm.decimate_type = "COLLAPSE"
                dm.ratio = ratio
                dm.vertex_group = "_DecAllow"
                bpy.ops.object.select_all(action="DESELECT")
                part.select_set(True)
                bpy.context.view_layer.objects.active = part
                bpy.ops.object.modifier_apply(modifier=dm.name)
                if "_DecAllow" in part.vertex_groups:
                    part.vertex_groups.remove(part.vertex_groups["_DecAllow"])
                print(f"[RIG]   {label} result: {len(part.data.vertices):,} verts, {len(part.data.polygons):,} faces")

        bpy.ops.object.select_all(action="DESELECT")
        body_part.select_set(True)
        head_part.select_set(True)
        bpy.context.view_layer.objects.active = body_part
        bpy.ops.object.join()
        obj = bpy.context.active_object
        obj.name = "Tifa_Mesh"
        obj.data.name = "Tifa_Mesh"
        print(f"[RIG] Rejoined mesh: {len(obj.data.vertices):,} verts, {len(obj.data.polygons):,} faces")

    # Keep ALL mesh polygons intact (zero UV-seam holes!)
    print("[RIG] Keeping all connected components intact (zero hole artifacts)")
    obj.data.polygons.foreach_set("use_smooth", [True] * len(obj.data.polygons))
    obj.data.update()

    # Inspect imported materials & ensure PBR looks natural under AgX
    print(f"[RIG] Materials ({len(obj.data.materials)}):")
    for mat in obj.data.materials:
        if not mat or not mat.use_nodes:
            continue
        imgs = [n.image.name for n in mat.node_tree.nodes if n.type == "TEX_IMAGE" and n.image]
        print(f"  mat='{mat.name}', textures={imgs}")
        for n in mat.node_tree.nodes:
            if n.type == "BSDF_PRINCIPLED":
                if "Specular IOR Level" in n.inputs:
                    n.inputs["Specular IOR Level"].default_value = 0.42
                if "Subsurface Weight" in n.inputs:
                    # Keep SSS subtle so crisp dark eyelashes, eyebrows & glossy lips stay razor-sharp!
                    n.inputs["Subsurface Weight"].default_value = 0.030
                    if "Subsurface Radius" in n.inputs:
                        n.inputs["Subsurface Radius"].default_value = (1.0, 0.42, 0.28)
                    if "Subsurface Scale" in n.inputs:
                        n.inputs["Subsurface Scale"].default_value = 0.0020
                if not n.inputs["Roughness"].is_linked:
                    n.inputs["Roughness"].default_value = max(0.42, n.inputs["Roughness"].default_value)

    # Move into clean character collection
    col_char = bpy.data.collections.new("Tifa_Lockhart")
    bpy.context.scene.collection.children.link(col_char)
    for c in list(obj.users_collection):
        c.objects.unlink(obj)
    col_char.objects.link(obj)
    return obj, col_char


# ---------------------------------------------------------------------------
# 2. Automatic Anatomical Landmark Measurement & Skeleton Fitting
# ---------------------------------------------------------------------------
def slice_stats(co, z_lo, z_hi, x_lo=-10.0, x_hi=10.0):
    m = (co[:, 2] >= z_lo) & (co[:, 2] <= z_hi) & (co[:, 0] >= x_lo) & (co[:, 0] <= x_hi)
    pts = co[m]
    if len(pts) == 0:
        return None
    return pts


def median_center(pts):
    return Vector((float(np.median(pts[:, 0])), float(np.median(pts[:, 1])), float(np.median(pts[:, 2]))))


def measure_and_build_armature(obj, col_char):
    co = np.empty(len(obj.data.vertices) * 3, dtype=np.float32)
    obj.data.vertices.foreach_get("co", co)
    co = co.reshape((-1, 3))

    H = float(co[:, 2].max())
    print(f"[RIG] Normalized height: Z=[{co[:,2].min():.4f}, {H:.4f}], X=[{co[:,0].min():.4f}, {co[:,0].max():.4f}], Y=[{co[:,1].min():.4f}, {co[:,1].max():.4f}]")

    # 1. Anatomical female joint heights (skirt hides crotch in X-slices, so use exact proportions!)
    z_skirt_hem = 0.435 * H
    z_hip = 0.515 * H       # ~0.860 m (true femoral head inside skirt!)
    z_crotch = 0.495 * H    # ~0.827 m (true pelvic floor)
    print(f"[RIG] Anatomical hip Z = {z_hip:.3f} m ({z_hip/H:.2%} H), skirt hem ~ {z_skirt_hem:.3f} m")

    # 2. Measure neck Z (narrowest X span in [0.78H .. 0.89H])
    best_neck_w = 1e9
    z_neck = 0.835 * H
    for z in np.linspace(0.79 * H, 0.88 * H, 36):
        band = slice_stats(co, z - 0.008, z + 0.008, -0.16, 0.16)
        if band is None or len(band) < 10:
            continue
        w = float(np.percentile(band[:, 0], 95) - np.percentile(band[:, 0], 5))
        if w < best_neck_w:
            best_neck_w = w
            z_neck = float(z)
    neck_pts = slice_stats(co, z_neck - 0.015, z_neck + 0.015, -0.07, 0.07)
    neck_y = float(np.median(neck_pts[:, 1])) if neck_pts is not None else 0.0

    def torso_y(z):
        pts = slice_stats(co, z - 0.025, z + 0.025, -0.12, 0.12)
        return float(np.median(pts[:, 1])) if pts is not None else 0.0

    z_pelvis = 0.545 * H
    z_spine_lo = 0.610 * H
    z_spine_up = 0.675 * H
    z_chest = 0.750 * H
    z_head_base = z_neck + 0.055
    z_head_top = H - 0.015

    # 3. Measure Legs (Left = +X, Right = -X)
    def leg_landmark(side, z, z_pad=0.025):
        x_lo, x_hi = (0.015, 0.24) if side > 0 else (-0.24, -0.015)
        pts = slice_stats(co, z - z_pad, z + z_pad, x_lo, x_hi)
        if pts is None or len(pts) < 8:
            return Vector((side * 0.090, 0.0, z))
        return Vector((float(np.median(pts[:, 0])), float(np.median(pts[:, 1])), z))

    legs = {}
    for side, tag in ((1.0, "L"), (-1.0, "R")):
        hip = leg_landmark(side, z_hip, 0.028)
        hip.x = side * max(0.075, min(0.115, abs(hip.x)))
        knee = leg_landmark(side, 0.285 * H, 0.025)
        ank = leg_landmark(side, 0.072 * H, 0.020)
        foot_pts = slice_stats(co, 0.00, 0.055, (0.01 if side > 0 else -0.28), (0.28 if side > 0 else -0.01))
        y_toe = float(np.percentile(foot_pts[:, 1], 4)) if foot_pts is not None else -0.14
        ball_y = ank.y + (y_toe - ank.y) * 0.62
        ball = Vector((ank.x, ball_y, 0.028))
        toe = Vector((ank.x, y_toe + 0.01, 0.026))
        legs[tag] = (hip, knee, ank, ball, toe)

    # 4. Measure Left Arm cleanly and mirror X symmetrically for Right Arm (exact symmetry, zero sleeve/armor bias!)
    arm_mask_L = (co[:, 2] > 0.45 * H) & (co[:, 2] < 0.84 * H) & (
        ((co[:, 0] > 0.195) & (co[:, 2] > 0.65 * H)) | (co[:, 0] > 0.245)
    )
    apts_L = co[arm_mask_L]
    max_ax = float(np.max(np.abs(apts_L[:, 0]))) if len(apts_L) else 0.44

    # Also measure true max fingertip |X| across BOTH arms so neither hand extends past Hand bone!
    both_arm_mask = (co[:, 2] > 0.45 * H) & (co[:, 2] < 0.84 * H) & (np.abs(co[:, 0]) > 0.245)
    max_ax = float(np.max(np.abs(co[both_arm_mask, 0]))) if both_arm_mask.any() else max_ax

    def sample_arm_L(frac):
        target_x = 0.20 + frac * (max_ax - 0.20)
        band = apts_L[(apts_L[:, 0] >= target_x - 0.028) & (apts_L[:, 0] <= target_x + 0.028)]
        if len(band) < 6:
            return None
        return median_center(band)

    p_uarm_mid = sample_arm_L(0.14) or Vector((0.22, 0.0, 0.74 * H))
    p_elbow_L = sample_arm_L(0.42) or Vector((0.295, 0.0, 0.66 * H))
    p_wrist_L = sample_arm_L(0.75) or Vector((0.378, -0.008, 0.575 * H))
    p_hand_L = sample_arm_L(0.96) or Vector((max_ax, -0.010, 0.535 * H))
    p_hand_L.x = max_ax + 0.008

    arm_dir_in = (p_uarm_mid - p_elbow_L).normalized()
    t_sh = (0.148 - p_elbow_L.x) / (arm_dir_in.x - 1e-6)
    p_uarm_L = p_elbow_L + arm_dir_in * max(0.08, min(0.32, abs(t_sh)))
    p_uarm_L.x = 0.148
    p_uarm_L.z = max(z_chest + 0.03, min(z_neck - 0.045, p_uarm_L.z))
    p_shld_L = Vector((0.068, torso_y(z_chest), z_chest + 0.085))

    def mirror_x(v):
        return Vector((-v.x, v.y, v.z))

    arms = {
        "L": (p_shld_L, p_uarm_L, p_elbow_L, p_wrist_L, p_hand_L),
        "R": (mirror_x(p_shld_L), mirror_x(p_uarm_L), mirror_x(p_elbow_L), mirror_x(p_wrist_L), mirror_x(p_hand_L)),
    }
    for tag in ("L", "R"):
        sh, ua, el, wr, he = arms[tag]
        v_ua = (el - ua).normalized()
        ang_d = math.degrees(math.acos(max(-1.0, min(1.0, -v_ua.z))))
        print(f"  Arm {tag} joints: sh={tuple(round(c,3) for c in sh)} ua={tuple(round(c,3) for c in ua)} el={tuple(round(c,3) for c in el)} wr={tuple(round(c,3) for c in wr)} tip={tuple(round(c,3) for c in he)} (elev={ang_d:.1f} deg)")

    # Build Blender Armature
    arm_data = bpy.data.armatures.new("Tifa_Armature")
    arm_obj = bpy.data.objects.new("Tifa_Armature", arm_data)
    col_char.objects.link(arm_obj)

    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")

    def add_b(name, head, tail, parent=None, connected=False):
        b = arm_data.edit_bones.new(name)
        b.head = Vector(head)
        b.tail = Vector(tail)
        if parent:
            b.parent = arm_data.edit_bones[parent]
            b.use_connect = connected
        return b

    add_b("Root",       (0, 0, 0.00), (0, 0, 0.22))
    add_b("Pelvis",     (0, torso_y(z_pelvis), z_pelvis), (0, torso_y(z_spine_lo), z_spine_lo), "Root")
    add_b("SpineLower", (0, torso_y(z_spine_lo), z_spine_lo), (0, torso_y(z_spine_up), z_spine_up), "Pelvis", True)
    add_b("SpineUpper", (0, torso_y(z_spine_up), z_spine_up), (0, torso_y(z_chest), z_chest), "SpineLower", True)
    add_b("Chest",      (0, torso_y(z_chest), z_chest), (0, neck_y, z_neck), "SpineUpper", True)
    add_b("Neck",       (0, neck_y, z_neck), (0, neck_y, z_head_base), "Chest", True)
    add_b("Head",       (0, neck_y, z_head_base), (0, neck_y, z_head_top), "Neck", True)
    # Expressive flowing long back hair chain (2 bones -> secondary motion in Run/Kicks/Stand!)
    add_b("HairBack1",  (0, 0.075, 1.460), (0, 0.105, 1.310), "Head", False)
    add_b("HairBack2",  (0, 0.105, 1.310), (0, 0.095, 1.150), "HairBack1", True)

    for tag in ("L", "R"):
        sh, ua, el, wr, he = arms[tag]
        knuckle = wr.lerp(he, 0.48)
        add_b(f"Shoulder{tag}", sh, ua, "Chest")
        add_b(f"UpperArm{tag}", ua, el, f"Shoulder{tag}", True)
        add_b(f"ForeArm{tag}",  el, wr, f"UpperArm{tag}", True)
        add_b(f"Hand{tag}",     wr, knuckle, f"ForeArm{tag}", True)
        add_b(f"Fingers{tag}",  knuckle, he, f"Hand{tag}", True)

    for tag in ("L", "R"):
        hip, knee, ank, ball, toe = legs[tag]
        add_b(f"Thigh{tag}", hip, knee, "Pelvis")
        add_b(f"Shin{tag}",  knee, ank, f"Thigh{tag}", True)
        add_b(f"Foot{tag}",  ank, ball, f"Shin{tag}", True)
        add_b(f"Toe{tag}",   ball, toe, f"Foot{tag}", True)

    bpy.ops.object.mode_set(mode="OBJECT")

    # Save measured arm elevation angle for natural Stand pose calibration
    v_ua_l = (arms["L"][2] - arms["L"][1]).normalized()
    arm_drop_deg = math.degrees(math.acos(max(-1.0, min(1.0, -v_ua_l.z))))
    meta = {
        "height": H,
        "z_crotch": z_crotch,
        "z_neck": z_neck,
        "z_head_center": (z_head_base + z_head_top) * 0.5,
        "arm_elev_deg": arm_drop_deg,
        "arms": arms,
        "legs": legs,
    }
    return arm_obj, meta


# ---------------------------------------------------------------------------
# 3. Clean Skinning (Bone Heat + KDTree Transfer / Smooth Partitioned Fallback)
# ---------------------------------------------------------------------------
def pt_seg_dist(p, a, b):
    ab = b - a
    d2 = ab.length_squared
    if d2 < 1e-8:
        return (p - a).length
    t = max(0.0, min(1.0, (p - a).dot(ab) / d2))
    return (p - (a + ab * t)).length


def skin_mesh_cleanly(mesh_obj, arm_obj, meta):
    print("[RIG] Attempting Blender Automatic Bone Heat skinning...")
    bpy.ops.object.select_all(action="DESELECT")
    mesh_obj.select_set(True)
    arm_obj.select_set(True)
    bpy.context.view_layer.objects.active = arm_obj

    bone_heat_ok = False
    try:
        bpy.ops.object.parent_set(type="ARMATURE_AUTO")
        bone_heat_ok = True
    except Exception as e:
        print(f"[RIG] ARMATURE_AUTO threw exception: {e}")

    verts = mesh_obj.data.vertices
    n_verts = len(verts)
    weighted = 0
    if bone_heat_ok:
        for v in verts:
            if v.groups and sum(g.weight for g in v.groups) > 1e-4:
                weighted += 1
        cov = weighted / max(1, n_verts)
        print(f"[RIG] Bone Heat coverage: {weighted:,}/{n_verts:,} ({cov*100:.1f}%)")
    else:
        cov = 0.0

    if cov >= 0.85 and weighted > 0:
        # Transfer weights to any remaining unweighted floating parts (buckles/straps/laces) via KDTree
        unweighted = [v.index for v in verts if (not v.groups or sum(g.weight for g in v.groups) <= 1e-4)]
        if unweighted:
            print(f"[RIG] Transferring weights to {len(unweighted):,} unweighted island verts via KDTree...")
            kd = kdtree.KDTree(weighted)
            weighted_indices = []
            for v in verts:
                if v.groups and sum(g.weight for g in v.groups) > 1e-4:
                    kd.insert(v.co, len(weighted_indices))
                    weighted_indices.append(v.index)
            kd.balance()
            vg_by_idx = {vg.index: vg for vg in mesh_obj.vertex_groups}
            for ui in unweighted:
                _, k_idx, _ = kd.find(verts[ui].co)
                src_v = verts[weighted_indices[k_idx]]
                for g in src_v.groups:
                    if g.weight > 0.005:
                        vg_by_idx[g.group].add([ui], g.weight, "REPLACE")
    else:
        print("[RIG] Falling back to clean region-partitioned smooth volumetric skinning...")
        mesh_obj.vertex_groups.clear()
        if not mesh_obj.parent:
            mesh_obj.parent = arm_obj
        has_arm_mod = any(m.type == "ARMATURE" for m in mesh_obj.modifiers)
        if not has_arm_mod:
            mod = mesh_obj.modifiers.new("Armature", "ARMATURE")
            mod.object = arm_obj

        segs = {b.name: (b.head_local.copy(), b.tail_local.copy()) for b in arm_obj.data.bones if b.name != "Root"}
        vgs = {n: mesh_obj.vertex_groups.new(name=n) for n in segs}
        z_crotch = meta["z_crotch"]
        z_neck = meta["z_neck"]

        # Sample per-vertex albedo luminance so HairBack1/2 ONLY capture free-hanging dark back hair
        # (NEVER overlapping her white back crop top!)
        v_lum_skin = np.full(len(verts), 0.7, dtype=np.float32)
        alb_img = next((im for im in bpy.data.images if "albedo" in im.name.lower() or im.name == "Image_0"), None)
        if alb_img is not None and mesh_obj.data.uv_layers:
            aw, ah = alb_img.size[0], alb_img.size[1]
            apx = np.empty(aw * ah * 4, dtype=np.float32)
            alb_img.pixels.foreach_get(apx)
            apx = apx.reshape((ah, aw, 4))
            nl = len(mesh_obj.data.loops)
            lvi = np.empty(nl, dtype=np.int32)
            mesh_obj.data.loops.foreach_get("vertex_index", lvi)
            luv = np.empty(nl * 2, dtype=np.float32)
            mesh_obj.data.uv_layers[0].data.foreach_get("uv", luv)
            luv = luv.reshape((-1, 2))
            ix = np.clip((luv[:, 0] * (aw - 1)).astype(np.int32), 0, aw - 1)
            iy = np.clip((luv[:, 1] * (ah - 1)).astype(np.int32), 0, ah - 1)
            rgb = apx[iy, ix, :3]
            v_lum_skin[lvi] = rgb[:, 0] * 0.299 + rgb[:, 1] * 0.587 + rgb[:, 2] * 0.114

        def arm_dist(tag, p):
            return min(
                pt_seg_dist(p, *segs[f"UpperArm{tag}"]),
                pt_seg_dist(p, *segs[f"ForeArm{tag}"]),
                pt_seg_dist(p, *segs[f"Hand{tag}"]),
                pt_seg_dist(p, *segs[f"Fingers{tag}"]),
            )

        wr_L, tip_L = meta["arms"]["L"][3], meta["arms"]["L"][4]
        hand_vec_L = tip_L - wr_L
        hand_len_L = max(0.02, hand_vec_L.length)
        hand_dir_L = hand_vec_L / hand_len_L

        wr_R, tip_R = meta["arms"]["R"][3], meta["arms"]["R"][4]
        hand_vec_R = tip_R - wr_R
        hand_len_R = max(0.02, hand_vec_R.length)
        hand_dir_R = hand_vec_R / hand_len_R

        wrist_x_thr = max(0.34, abs(wr_L.x) - 0.015)

        for v in verts:
            p = v.co
            # Unconditional outer hand + smooth knuckle blend into FingersL/R (crisp fists, ZERO spikes!)
            if p.x > wrist_x_thr and p.z > 0.44 * meta["height"]:
                t_h = (p - wr_L).dot(hand_dir_L) / hand_len_L
                if t_h <= 0.36:
                    vgs["HandL"].add([v.index], 1.0, "REPLACE")
                elif t_h >= 0.54:
                    vgs["FingersL"].add([v.index], 1.0, "REPLACE")
                else:
                    fw = (t_h - 0.36) / 0.18
                    vgs["HandL"].add([v.index], 1.0 - fw, "REPLACE")
                    vgs["FingersL"].add([v.index], fw, "REPLACE")
                continue
            if p.x < -wrist_x_thr and p.z > 0.44 * meta["height"]:
                t_h = (p - wr_R).dot(hand_dir_R) / hand_len_R
                if t_h <= 0.36:
                    vgs["HandR"].add([v.index], 1.0, "REPLACE")
                elif t_h >= 0.54:
                    vgs["FingersR"].add([v.index], 1.0, "REPLACE")
                else:
                    fw = (t_h - 0.36) / 0.18
                    vgs["HandR"].add([v.index], 1.0 - fw, "REPLACE")
                    vgs["FingersR"].add([v.index], fw, "REPLACE")
                continue

            # Free-hanging dark back hair ONLY (strictly verified outside white back crop top!)
            if v_lum_skin[v.index] < 0.28 and p.y > 0.068 and 1.13 < p.z < 1.48 and abs(p.x) < 0.115:
                if p.z >= 1.33:
                    w1 = max(0.0, min(1.0, (1.48 - p.z) / 0.15))
                    w_head = 1.0 - w1
                    if w_head > 0.005:
                        vgs["Head"].add([v.index], w_head, "REPLACE")
                    if w1 > 0.005:
                        vgs["HairBack1"].add([v.index], w1, "REPLACE")
                else:
                    w2 = max(0.0, min(1.0, (1.33 - p.z) / 0.15))
                    w1 = 1.0 - w2
                    if w1 > 0.005:
                        vgs["HairBack1"].add([v.index], w1, "REPLACE")
                    if w2 > 0.005:
                        vgs["HairBack2"].add([v.index], w2, "REPLACE")
                continue

            dL = arm_dist("L", p)
            dR = arm_dist("R", p)
            in_arm_L = p.x > 0.145 and p.z > 0.44 * meta["height"] and (p.x > 0.235 or (dL < 0.105 and p.z > 0.63 * meta["height"]))
            in_arm_R = p.x < -0.145 and p.z > 0.44 * meta["height"] and (p.x < -0.235 or (dR < 0.105 and p.z > 0.63 * meta["height"]))

            if p.z < z_crotch + 0.035 and not (in_arm_L or in_arm_R):
                tag = "L" if p.x >= 0 else "R"
                pool = ["Pelvis", f"Thigh{tag}", f"Shin{tag}", f"Foot{tag}", f"Toe{tag}"]
                pwr = 4.2
            elif in_arm_L:
                pool = ["Chest", "ShoulderL", "UpperArmL", "ForeArmL", "HandL"]
                pwr = 4.5
            elif in_arm_R:
                pool = ["Chest", "ShoulderR", "UpperArmR", "ForeArmR", "HandR"]
                pwr = 4.5
            elif p.z > z_neck - 0.01:
                pool = ["Chest", "Neck", "Head"]
                pwr = 4.0
            else:
                pool = ["Pelvis", "SpineLower", "SpineUpper", "Chest", "Neck", "ShoulderL", "ShoulderR"]
                pwr = 3.8

            scores = [(bn, 1.0 / ((pt_seg_dist(p, *segs[bn]) + 0.015) ** pwr)) for bn in pool]
            scores.sort(key=lambda x: x[1], reverse=True)
            top = scores[:4]
            tot = sum(w for _, w in top)
            for bn, w in top:
                if w / tot > 0.005:
                    vgs[bn].add([v.index], w / tot, "REPLACE")

    # Smooth weights gently across joints for natural crease-free bending
    bpy.ops.object.select_all(action="DESELECT")
    mesh_obj.select_set(True)
    bpy.context.view_layer.objects.active = mesh_obj
    bpy.ops.object.mode_set(mode="WEIGHT_PAINT")
    bpy.ops.object.vertex_group_smooth(group_select_mode="ALL", factor=0.45, repeat=2, expand=0.0)
    bpy.ops.object.vertex_group_limit_total(group_select_mode="ALL", limit=4)
    bpy.ops.object.vertex_group_normalize_all(group_select_mode="ALL", lock_active=False)
    bpy.ops.object.mode_set(mode="OBJECT")

    # Final weight sanity audit
    unbound = bad = 0
    for v in mesh_obj.data.vertices:
        ws = sum(g.weight for g in v.groups)
        if not v.groups or ws < 1e-4:
            unbound += 1
        elif math.isnan(ws) or abs(ws - 1.0) > 0.05:
            bad += 1
    print(f"[RIG] Skin audit complete: verts={len(mesh_obj.data.vertices):,}, unbound={unbound}, bad_weights={bad}")


# ---------------------------------------------------------------------------
# 4. Hierarchical Pose Solver + Analytical 2-Bone IK + All 18 Fluid Animations
# ---------------------------------------------------------------------------
def _reset_pose(arm_obj):
    for pb in arm_obj.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = Quaternion((1, 0, 0, 0))
        pb.location = Vector((0, 0, 0))
    bpy.context.view_layer.update()


def _apply_world_rot(arm_obj, bone_name, rx_deg, ry_deg, rz_deg):
    """Apply world-space Euler rotation around the bone's LIVE posed head (hierarchical!)."""
    pb = arm_obj.pose.bones.get(bone_name)
    if pb is None:
        return
    R_w = Euler((math.radians(rx_deg), math.radians(ry_deg), math.radians(rz_deg)), "XYZ").to_matrix().to_4x4()
    head = pb.head.copy()
    pb.matrix = Matrix.Translation(head) @ R_w @ Matrix.Translation(-head) @ pb.matrix
    bpy.context.view_layer.update()


def _set_pelvis_loc_world(arm_obj, dx, dy, dz):
    """Move Pelvis in world space regardless of Root rotation."""
    pb = arm_obj.pose.bones.get("Pelvis")
    if pb is None:
        return
    m = pb.matrix.copy()
    m.translation = pb.bone.head_local + Vector((dx, dy, dz))
    if pb.parent:
        # Respect Root transform (e.g. Death_Fall / Hurricane kick spin)
        m.translation = (pb.parent.matrix @ pb.parent.bone.matrix_local.inverted()) @ (pb.bone.head_local + Vector((dx, dy, dz)))
    pb.matrix = m
    bpy.context.view_layer.update()


def _solve_2bone_ik(arm_obj, upper_bn, lower_bn, target_world, pole_world):
    """
    Exact deterministic analytical 2-bone IK solver operating in live posed world space.
    Resets upper/lower first so repeated frames NEVER accumulate twist drift.
    """
    pb_u = arm_obj.pose.bones.get(upper_bn)
    pb_l = arm_obj.pose.bones.get(lower_bn)
    if pb_u is None or pb_l is None:
        return
    pb_u.rotation_mode = "QUATERNION"
    pb_l.rotation_mode = "QUATERNION"
    pb_u.rotation_quaternion = Quaternion((1, 0, 0, 0))
    pb_l.rotation_quaternion = Quaternion((1, 0, 0, 0))
    bpy.context.view_layer.update()

    # Transform target & pole relative to Root if Root rotated (keeps IK coherent in spin/fall)
    p_root = pb_u.head.copy()
    L1 = pb_u.bone.length
    L2 = pb_l.bone.length
    tgt = Vector(target_world)
    pole = Vector(pole_world)

    to_tgt = tgt - p_root
    dist = to_tgt.length
    if dist < 1e-4:
        return
    fwd = to_tgt / dist
    d = max(abs(L1 - L2) + 0.004, min(L1 + L2 - 0.003, dist))

    p_vec = pole - p_root
    perp = p_vec - fwd * p_vec.dot(fwd)
    if perp.length < 1e-4:
        fallback = Vector((0.0, -1.0, 0.0))
        perp = fallback - fwd * fallback.dot(fwd)
        if perp.length < 1e-4:
            perp = Vector((1.0, 0.0, 0.0))
    perp.normalize()

    cos_a = max(-1.0, min(1.0, (L1 * L1 + d * d - L2 * L2) / (2.0 * L1 * d)))
    sin_a = math.sqrt(max(0.0, 1.0 - cos_a * cos_a))
    mid_pos = p_root + fwd * (L1 * cos_a) + perp * (L1 * sin_a)

    # Aim upper bone from p_root -> mid_pos
    cur_u = (pb_u.tail - pb_u.head).normalized()
    des_u = (mid_pos - p_root).normalized()
    q_u = cur_u.rotation_difference(des_u)
    m_u = q_u.to_matrix().to_4x4() @ pb_u.matrix.to_3x3().to_4x4()
    m_u.translation = p_root
    pb_u.matrix = m_u
    bpy.context.view_layer.update()

    # Aim lower bone from live mid_pos -> target
    mid_live = pb_l.head.copy()
    cur_l = (pb_l.tail - pb_l.head).normalized()
    des_l = (tgt - mid_live).normalized()
    q_l = cur_l.rotation_difference(des_l)
    m_l = q_l.to_matrix().to_4x4() @ pb_l.matrix.to_3x3().to_4x4()
    m_l.translation = mid_live
    pb_l.matrix = m_l
    bpy.context.view_layer.update()


def _curl_fist(arm_obj, side, amount):
    """Curl FingersL/R smoothly inward toward the palm (0=open, 0.32=relaxed, 1.0=tight fist)."""
    pb_f = arm_obj.pose.bones.get(f"Fingers{side}")
    pb_h = arm_obj.pose.bones.get(f"Hand{side}")
    if pb_f is None or pb_h is None:
        return
    ang = math.radians(max(0.0, min(1.05, amount)) * 90.0)
    # In rest pose Left hand (+X) curls around +Y inward; Right hand (-X) curls around -Y inward
    # Express curl axis in Hand's live posed world frame so fist stays palm-inward at ANY angle!
    rest_axis = Vector((0.0, 1.0 if side == "L" else -1.0, 0.0))
    # Rotate rest axis by Hand's delta from rest matrix_local
    R_hand_delta = pb_h.matrix.to_3x3() @ pb_h.bone.matrix_local.to_3x3().transposed()
    live_axis = (R_hand_delta @ rest_axis).normalized()
    q = Quaternion(live_axis, ang)
    head = pb_f.head.copy()
    m_f = q.to_matrix().to_4x4() @ pb_f.matrix.to_3x3().to_4x4()
    m_f.translation = head
    pb_f.matrix = m_f
    bpy.context.view_layer.update()


def _aim_foot_level(arm_obj, side, pitch_deg=0.0, toe_bend_deg=0.0):
    """Align Foot level with ground (plus optional heel-strike/toe-off pitch) & bend Toe."""
    pb_f = arm_obj.pose.bones.get(f"Foot{side}")
    if pb_f is None:
        return
    # Flatten foot pitch toward horizontal forward (-Y) rotated by pitch_deg around world X
    des_dir = Euler((math.radians(pitch_deg), 0.0, 0.0), "XYZ").to_matrix() @ Vector((0.0, -0.92, -0.39))
    des_dir.normalize()
    cur_dir = (pb_f.tail - pb_f.head).normalized()
    q = cur_dir.rotation_difference(des_dir)
    head = pb_f.head.copy()
    m = q.to_matrix().to_4x4() @ pb_f.matrix.to_3x3().to_4x4()
    m.translation = head
    pb_f.matrix = m
    bpy.context.view_layer.update()
    if abs(toe_bend_deg) > 0.1:
        _apply_world_rot(arm_obj, f"Toe{side}", toe_bend_deg, 0.0, 0.0)


def create_all_animations(arm_obj, arm_elev_deg):
    print(f"[RIG] Authoring 18 fluid martial-arts Actions (27 bones, hierarchical + 2-bone IK + fist curl)...")
    arm_obj.animation_data_create()
    bpy.context.scene.render.fps = 30
    all_bone_names = [b.name for b in arm_obj.data.bones]

    # Measure rest foot heights for crisp ground contact during Stand / Walk / Run / Combat!
    ank_L_z = float(arm_obj.data.bones["FootL"].head_local.z)
    ank_L_x = float(arm_obj.data.bones["FootL"].head_local.x)
    ank_R_x = float(arm_obj.data.bones["FootR"].head_local.x)

    def key_all(frame):
        for bn in all_bone_names:
            pb = arm_obj.pose.bones[bn]
            pb.rotation_mode = "QUATERNION"
            pb.keyframe_insert(data_path="rotation_quaternion", frame=frame)
            pb.keyframe_insert(data_path="location", frame=frame)

    def pose_frame(frame, spec):
        """
        Apply a complete hierarchical + 2-bone IK pose deterministically:
          1. Reset -> Root -> Pelvis loc/rot -> Spine/Chest/Neck/Head -> Shoulders -> HairBack
          2. Solve 2-bone analytical IK for Arms & Legs using live posed parent transforms!
          3. Curl FingersL/R -> Level/pitch Feet & Toes -> Keyframe ALL 27 bones cleanly.
        """
        _reset_pose(arm_obj)
        if "root" in spec:
            _apply_world_rot(arm_obj, "Root", *spec["root"])
        if "pelvis_loc" in spec:
            _set_pelvis_loc_world(arm_obj, *spec["pelvis_loc"])
        for bn in ("Pelvis", "SpineLower", "SpineUpper", "Chest", "Neck", "Head",
                   "ShoulderL", "ShoulderR", "HairBack1", "HairBack2"):
            if bn in spec:
                _apply_world_rot(arm_obj, bn, *spec[bn])
        # Solve legs IK (or direct FK fallback if supplied)
        for tag in ("L", "R"):
            ik_k = f"ik_leg_{tag}"
            if ik_k in spec:
                tgt, pole = spec[ik_k]
                _solve_2bone_ik(arm_obj, f"Thigh{tag}", f"Shin{tag}", tgt, pole)
            else:
                for bn in (f"Thigh{tag}", f"Shin{tag}"):
                    if bn in spec:
                        _apply_world_rot(arm_obj, bn, *spec[bn])
        # Solve arms IK (or direct FK fallback if supplied)
        for tag in ("L", "R"):
            ik_k = f"ik_arm_{tag}"
            if ik_k in spec:
                tgt, pole = spec[ik_k]
                _solve_2bone_ik(arm_obj, f"UpperArm{tag}", f"ForeArm{tag}", tgt, pole)
            else:
                for bn in (f"UpperArm{tag}", f"ForeArm{tag}"):
                    if bn in spec:
                        _apply_world_rot(arm_obj, bn, *spec[bn])
        # Optional wrist/hand rotation tweaks
        for tag in ("L", "R"):
            if f"Hand{tag}" in spec:
                _apply_world_rot(arm_obj, f"Hand{tag}", *spec[f"Hand{tag}"])
            if f"fist_{tag}" in spec:
                _curl_fist(arm_obj, tag, spec[f"fist_{tag}"])
            if f"foot_{tag}" in spec:
                fp = spec[f"foot_{tag}"]
                if isinstance(fp, tuple) and len(fp) == 2:
                    _aim_foot_level(arm_obj, tag, fp[0], fp[1])
                else:
                    _aim_foot_level(arm_obj, tag, fp, 0.0)
            elif f"Foot{tag}" in spec:
                _apply_world_rot(arm_obj, f"Foot{tag}", *spec[f"Foot{tag}"])
        key_all(frame)

    def set_bezier(act):
        # Leave default smooth Bezier interpolation on all slotted action fcurves (Blender 5.3 safe)
        try:
            for fc in getattr(act, "fcurves", []):
                for kp in fc.keyframe_points:
                    kp.interpolation = "BEZIER"
                    kp.handle_left_type = "AUTO_CLAMPED"
                    kp.handle_right_type = "AUTO_CLAMPED"
        except Exception:
            pass

    def make_clip(name, duration_sec, key_fn):
        _reset_pose(arm_obj)
        act = bpy.data.actions.new(name=name)
        act.use_fake_user = True
        arm_obj.animation_data.action = act
        ef = max(2, int(round(duration_sec * 30.0)) + 1)
        key_fn(ef)
        set_bezier(act)
        tr = arm_obj.animation_data.nla_tracks.new()
        tr.name = name
        tr.mute = True
        strip = tr.strips.new(name, 1, act)
        strip.action_frame_start = 1
        strip.action_frame_end = ef
        return act

    # 1. Stand (2.40s, 7 keyframes): Graceful confident FF7R Tifa contrapposto hero stance!
    #    Weight subtly onto right leg, S-curve spine, soft bent elbows, relaxed finger curl 0.32,
    #    subtle breathing chest rise & 4-frame phase-delayed hair follow-through.
    def anim_stand(ef):
        def st(breath, sway_x=0.0, hair_lag=0.0):
            return {
                "pelvis_loc": (-0.016 + sway_x, 0.005, -0.012 + breath * 0.003),
                "Pelvis":     (2.0, -3.5, -8.0 + sway_x * 60.0),
                "SpineLower": (-1.5 - breath * 1.0, 2.0, 4.0),
                "SpineUpper": (1.5 - breath * 1.8, 2.2, 5.5),
                "Chest":      (-1.0 - breath * 1.4, 0.8, 2.0),
                "Neck":       (-0.5 + breath * 0.8, -0.8, -2.0),
                "Head":       (-1.5 + breath * 1.2, -1.2, -3.5),
                "ShoulderL":  (0.0, -2.0 - breath * 1.2, -3.0),
                "ShoulderR":  (0.0,  2.0 + breath * 1.2,  3.0),
                "HairBack1":  (3.0 + hair_lag, 0.0, 1.5),
                "HairBack2":  (4.0 + hair_lag * 1.4, 0.0, 1.0),
                "ik_arm_L":   ((0.205, -0.045 - breath * 0.006, 0.895 + breath * 0.006), (0.31, 0.14, 1.09)),
                "ik_arm_R":   ((-0.215, -0.055 - breath * 0.006, 0.885 + breath * 0.006), (-0.32, 0.14, 1.09)),
                "fist_L": 0.34, "fist_R": 0.32,
                "ik_leg_L":   ((ank_L_x + 0.012, -0.055, ank_L_z - 0.004), (ank_L_x + 0.02, -0.35, 0.48)),
                "ik_leg_R":   ((ank_R_x + 0.010,  0.025, ank_L_z - 0.004), (ank_R_x + 0.01, -0.32, 0.48)),
                "foot_L": (0.0, 0.0), "foot_R": (0.0, 0.0),
            }
        pts = [(1, 0.0, 0.0, 0.0), (14, 0.45, 0.003, -0.8), (26, 0.95, 0.005, -1.4),
               (38, 1.0, 0.004, -0.3), (50, 0.45, -0.001, 1.2), (62, -0.05, -0.002, 0.8), (ef, 0.0, 0.0, 0.0)]
        for f, br, sw, hl in pts:
            pose_frame(f, st(br, sw, hl))

    # 2. Walk (1.00s, 9 keyframes — full Contact / Down / Passing / Up athletic feminine stride!)
    def anim_walk(ef):
        for s in range(9):
            f = 1 + int(round((s / 8.0) * (ef - 1)))
            ph = (s / 8.0) * 2.0 * math.pi
            sw = math.sin(ph)
            c2 = math.cos(2.0 * ph)
            bob = -0.018 + 0.020 * abs(math.cos(ph))
            # Swing feet smoothly front (-Y) to back (+Y) with natural clearance lift
            fl_y = -0.25 * sw
            fl_z = ank_L_z + max(0.0, math.cos(ph)) * 0.055 * (1.0 if sw > -0.2 else 0.3)
            fr_y =  0.25 * sw
            fr_z = ank_L_z + max(0.0, -math.cos(ph)) * 0.055 * (1.0 if sw < 0.2 else 0.3)
            fl_pitch = 16.0 * sw if sw > 0 else 22.0 * sw
            fr_pitch = -16.0 * sw if sw < 0 else -22.0 * sw
            pose_frame(f, {
                "pelvis_loc": (0.018 * sw, 0.0, bob),
                "Pelvis":     (4.0, 3.8 * sw, 7.5 * sw),
                "SpineLower": (1.5, -1.8 * sw, -4.0 * sw),
                "SpineUpper": (2.5, -2.0 * sw, -5.5 * sw),
                "Chest":      (1.0, -1.0 * sw, -2.5 * sw),
                "Head":       (-3.0, 1.0 * sw, 4.5 * sw),
                "HairBack1":  (6.0 + 4.0 * c2, 0.0, -3.5 * sw),
                "HairBack2":  (8.0 + 6.0 * math.sin(2.0 * ph - 0.6), 0.0, -4.5 * sw),
                "ik_leg_L":   ((ank_L_x, fl_y, fl_z), (ank_L_x, fl_y - 0.32, 0.48)),
                "ik_leg_R":   ((ank_R_x, fr_y, fr_z), (ank_R_x, fr_y - 0.32, 0.48)),
                "foot_L": (fl_pitch, max(0.0, -sw) * 20.0), "foot_R": (fr_pitch, max(0.0, sw) * 20.0),
                "ik_arm_L":   ((0.21,  0.14 * sw - 0.05, 0.96 + 0.03 * abs(sw)), (0.28, 0.20, 1.12)),
                "ik_arm_R":   ((-0.21, -0.14 * sw - 0.05, 0.96 + 0.03 * abs(sw)), (-0.28, 0.20, 1.12)),
                "fist_L": 0.30, "fist_R": 0.30,
            })

    # 3. Run (0.60s, 9 keyframes — dynamic agile athletic sprint with bent-elbow pump & trailing hair!)
    def anim_run(ef):
        for s in range(9):
            f = 1 + int(round((s / 8.0) * (ef - 1)))
            ph = (s / 8.0) * 2.0 * math.pi
            sw = math.sin(ph)
            c2 = math.cos(2.0 * ph)
            bob = -0.055 + 0.068 * abs(math.cos(ph))
            fl_y = -0.38 * sw
            fl_z = ank_L_z + (0.14 * max(0.0, math.cos(ph)) + 0.09 * max(0.0, -sw))
            fr_y =  0.38 * sw
            fr_z = ank_L_z + (0.14 * max(0.0, -math.cos(ph)) + 0.09 * max(0.0, sw))
            pose_frame(f, {
                "pelvis_loc": (0.015 * sw, -0.02, bob),
                "Pelvis":     (14.0, 4.5 * sw, 10.0 * sw),
                "SpineLower": (6.0, -2.5 * sw, -6.0 * sw),
                "SpineUpper": (7.0, -2.5 * sw, -8.0 * sw),
                "Chest":      (4.0, -1.0 * sw, -4.0 * sw),
                "Neck":       (-8.0, 0.0, 3.0 * sw),
                "Head":       (-14.0, 0.0, 5.0 * sw),
                "HairBack1":  (20.0 + 5.0 * c2, 0.0, -4.0 * sw),
                "HairBack2":  (22.0 + 7.0 * math.sin(2.0 * ph - 0.7), 0.0, -6.0 * sw),
                "ik_leg_L":   ((ank_L_x + 0.01, fl_y, fl_z), (ank_L_x, fl_y - 0.42, 0.56)),
                "ik_leg_R":   ((ank_R_x - 0.01, fr_y, fr_z), (ank_R_x, fr_y - 0.42, 0.56)),
                "foot_L": (24.0 * sw, max(0.0, -sw) * 28.0), "foot_R": (-24.0 * sw, max(0.0, sw) * 28.0),
                # Compact 90-degree bent-elbow athletic pump arms!
                "ik_arm_L":   ((0.18, -0.32 + 0.24 * sw, 1.07 - 0.08 * sw), (0.28, 0.14 + 0.18 * sw, 1.05)),
                "ik_arm_R":   ((-0.18, -0.32 - 0.24 * sw, 1.07 + 0.08 * sw), (-0.28, 0.14 - 0.18 * sw, 1.05)),
                "fist_L": 0.78, "fist_R": 0.78,
            })

    # 4. Jump (0.75s, 5 keyframes — crouch launch -> soaring tuck -> hang -> landing cushion)
    def anim_jump(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.0, -0.14), "Pelvis": (16.0, 0.0, 0.0), "SpineUpper": (16.0, 0.0, 0.0), "Head": (-18.0, 0.0, 0.0),
            "HairBack1": (8.0, 0.0, 0.0), "HairBack2": (6.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x, -0.08, ank_L_z), (ank_L_x, -0.45, 0.48)),
            "ik_leg_R": ((ank_R_x,  0.04, ank_L_z), (ank_R_x, -0.42, 0.48)),
            "ik_arm_L": ((0.24, 0.18, 0.94), (0.30, 0.30, 1.12)),
            "ik_arm_R": ((-0.24, 0.18, 0.94), (-0.30, 0.30, 1.12)),
            "fist_L": 0.70, "fist_R": 0.70,
        })
        pose_frame(7, {
            "pelvis_loc": (0.0, -0.04, 0.14), "Pelvis": (-8.0, 0.0, -6.0), "SpineUpper": (10.0, 0.0, 6.0), "Head": (-10.0, 0.0, 0.0),
            "HairBack1": (24.0, 0.0, 0.0), "HairBack2": (24.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.32, 0.42), (ank_L_x, -0.58, 0.85)),
            "ik_leg_R": ((ank_R_x - 0.02, -0.10, 0.28), (ank_R_x, -0.44, 0.65)),
            "foot_L": (-34.0, 0.0), "foot_R": (-28.0, 0.0),
            "ik_arm_L": ((0.26, -0.28, 1.56), (0.36, -0.05, 1.32)),
            "ik_arm_R": ((-0.22, -0.26, 1.48), (-0.32, 0.00, 1.24)),
            "fist_L": 0.75, "fist_R": 0.75,
        })
        pose_frame(13, {
            "pelvis_loc": (0.0, -0.06, 0.20), "Pelvis": (-10.0, 0.0, -4.0), "SpineUpper": (12.0, 0.0, 4.0), "Head": (-10.0, 0.0, 0.0),
            "HairBack1": (16.0, 0.0, 0.0), "HairBack2": (12.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.28, 0.44), (ank_L_x, -0.55, 0.86)),
            "ik_leg_R": ((ank_R_x - 0.02, -0.22, 0.38), (ank_R_x, -0.52, 0.80)),
            "foot_L": (-30.0, 0.0), "foot_R": (-30.0, 0.0),
            "ik_arm_L": ((0.24, -0.30, 1.46), (0.36, -0.10, 1.24)),
            "ik_arm_R": ((-0.24, -0.30, 1.46), (-0.36, -0.10, 1.24)),
            "fist_L": 0.60, "fist_R": 0.60,
        })
        pose_frame(19, {
            "pelvis_loc": (0.0, 0.0, -0.10), "Pelvis": (14.0, 0.0, 0.0), "SpineUpper": (14.0, 0.0, 0.0), "Head": (-14.0, 0.0, 0.0),
            "HairBack1": (-8.0, 0.0, 0.0), "HairBack2": (-10.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x, -0.08, ank_L_z), (ank_L_x, -0.45, 0.48)),
            "ik_leg_R": ((ank_R_x,  0.02, ank_L_z), (ank_R_x, -0.42, 0.48)),
            "ik_arm_L": ((0.26, -0.20, 1.05), (0.34, 0.08, 1.18)),
            "ik_arm_R": ((-0.26, -0.20, 1.05), (-0.34, 0.08, 1.18)),
            "fist_L": 0.50, "fist_R": 0.50,
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, -6.0), "SpineUpper": (4.0, 0.0, 6.0),
            "HairBack1": (4.0, 0.0, 0.0), "HairBack2": (4.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x, -0.05, ank_L_z), (ank_L_x, -0.35, 0.48)),
            "ik_leg_R": ((ank_R_x,  0.03, ank_L_z), (ank_R_x, -0.34, 0.48)),
            "ik_arm_L": ((0.20, -0.08, 0.92), (0.30, 0.14, 1.10)),
            "ik_arm_R": ((-0.20, -0.08, 0.92), (-0.30, 0.14, 1.10)),
            "fist_L": 0.35, "fist_R": 0.35,
        })

    # 5. Attack_Light1 (0.48s, 5 keyframes — fast crisp straight jab-cross!)
    def anim_l1(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.02, -0.04), "Pelvis": (6.0, 0.0, -24.0), "SpineUpper": (8.0, 0.0, -24.0), "Head": (-6.0, 0.0, 32.0),
            "ik_arm_R": ((-0.18, -0.08, 1.12), (-0.28, 0.18, 1.04)),
            "ik_arm_L": ((0.12, -0.30, 1.28), (0.20, -0.28, 1.04)),
            "fist_L": 0.98, "fist_R": 0.98,
            "ik_leg_L": ((ank_L_x + 0.04, -0.18, ank_L_z), (ank_L_x + 0.05, -0.45, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.14, ank_L_z), (ank_R_x - 0.04, -0.20, 0.46)),
        })
        pose_frame(5, {
            "pelvis_loc": (0.0, -0.10, -0.06), "Pelvis": (10.0, 0.0, 26.0), "SpineUpper": (12.0, 0.0, 28.0), "Head": (-8.0, 0.0, -34.0),
            "HairBack1": (16.0, 0.0, -14.0), "HairBack2": (20.0, 0.0, -18.0),
            "ik_arm_R": ((-0.02, -0.60, 1.26), (-0.18, -0.28, 1.16)),
            "ik_arm_L": ((0.19, -0.10, 1.16), (0.28, 0.18, 1.06)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.05, -0.24, ank_L_z), (ank_L_x + 0.06, -0.52, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.05,  0.18, ank_L_z), (ank_R_x - 0.05, -0.18, 0.46)),
        })
        pose_frame(8, {
            "pelvis_loc": (0.0, -0.11, -0.06), "Pelvis": (10.0, 0.0, 28.0), "SpineUpper": (13.0, 0.0, 30.0), "Head": (-9.0, 0.0, -36.0),
            "HairBack1": (18.0, 0.0, -16.0), "HairBack2": (22.0, 0.0, -22.0),
            "ik_arm_R": ((-0.01, -0.62, 1.26), (-0.17, -0.28, 1.16)),
            "ik_arm_L": ((0.20, -0.06, 1.14), (0.29, 0.22, 1.05)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.05, -0.24, ank_L_z), (ank_L_x + 0.06, -0.52, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.05,  0.18, ank_L_z), (ank_R_x - 0.05, -0.18, 0.46)),
        })
        pose_frame(12, {
            "pelvis_loc": (0.0, -0.04, -0.04), "Pelvis": (6.0, 0.0, 10.0), "SpineUpper": (8.0, 0.0, 10.0), "Head": (-6.0, 0.0, -14.0),
            "HairBack1": (8.0, 0.0, -6.0), "HairBack2": (10.0, 0.0, -8.0),
            "ik_arm_R": ((-0.12, -0.34, 1.28), (-0.22, -0.24, 1.04)),
            "ik_arm_L": ((0.14, -0.28, 1.26), (0.22, -0.22, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
            "ik_leg_L": ((ank_L_x + 0.04, -0.16, ank_L_z), (ank_L_x + 0.05, -0.44, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.12, ank_L_z), (ank_R_x - 0.04, -0.24, 0.46)),
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.03), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (6.0, 0.0, -10.0), "Head": (-4.0, 0.0, 12.0),
            "ik_arm_R": ((-0.11, -0.32, 1.28), (-0.20, -0.28, 1.04)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
            "ik_leg_L": ((ank_L_x + 0.03, -0.14, ank_L_z), (ank_L_x + 0.04, -0.42, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
        })

    # 6. Attack_Light2 (0.48s, 5 keyframes — snapping spinning left hook / elbow strike!)
    def anim_l2(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.02, -0.04), "Pelvis": (6.0, 0.0, 26.0), "SpineUpper": (8.0, 0.0, 28.0), "Head": (-6.0, 0.0, -34.0),
            "ik_arm_L": ((0.22, -0.06, 1.18), (0.34, 0.16, 1.08)),
            "ik_arm_R": ((-0.12, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 1.0, "fist_R": 0.95,
            "ik_leg_L": ((ank_L_x + 0.04, -0.18, ank_L_z), (ank_L_x + 0.05, -0.44, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.14, ank_L_z), (ank_R_x - 0.04, -0.20, 0.46)),
        })
        pose_frame(6, {
            "pelvis_loc": (0.0, -0.10, -0.06), "Pelvis": (10.0, 0.0, -30.0), "SpineUpper": (12.0, 0.0, -32.0), "Head": (-8.0, 0.0, 38.0),
            "HairBack1": (16.0, 0.0, 18.0), "HairBack2": (22.0, 0.0, 22.0),
            "ik_arm_L": ((-0.08, -0.46, 1.32), (0.32, -0.28, 1.28)),
            "ik_arm_R": ((-0.18, -0.10, 1.18), (-0.26, 0.18, 1.06)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.05, -0.22, ank_L_z), (ank_L_x + 0.06, -0.50, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.05,  0.16, ank_L_z), (ank_R_x - 0.05, -0.18, 0.46)),
        })
        pose_frame(9, {
            "pelvis_loc": (0.0, -0.10, -0.06), "Pelvis": (10.0, 0.0, -34.0), "SpineUpper": (12.0, 0.0, -36.0), "Head": (-8.0, 0.0, 42.0),
            "HairBack1": (18.0, 0.0, 20.0), "HairBack2": (24.0, 0.0, 24.0),
            "ik_arm_L": ((-0.10, -0.44, 1.32), (0.30, -0.32, 1.28)),
            "ik_arm_R": ((-0.18, -0.08, 1.16), (-0.26, 0.20, 1.05)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.05, -0.22, ank_L_z), (ank_L_x + 0.06, -0.50, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.05,  0.16, ank_L_z), (ank_R_x - 0.05, -0.18, 0.46)),
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.03), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (6.0, 0.0, -10.0), "Head": (-4.0, 0.0, 12.0),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.32, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
            "ik_leg_L": ((ank_L_x + 0.03, -0.14, ank_L_z), (ank_L_x + 0.04, -0.42, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
        })

    # 7. Attack_Light3 (0.55s, 6 keyframes — signature Tifa HIGH ROUNDHOUSE KICK via IK, tight fists!)
    def anim_l3(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.02, -0.04), "Pelvis": (6.0, 0.0, -16.0), "SpineUpper": (8.0, 0.0, 12.0), "Head": (-6.0, 0.0, 12.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.04, ank_L_z), (ank_L_x + 0.08, -0.36, 0.48)),
            "ik_leg_R": ((ank_R_x - 0.04, -0.28, 0.62), (ank_R_x - 0.16, -0.48, 0.88)),
            "foot_R": (-28.0, 0.0),
            "ik_arm_L": ((0.13, -0.26, 1.30), (0.22, -0.24, 1.05)),
            "ik_arm_R": ((-0.11, -0.28, 1.28), (-0.20, -0.24, 1.04)),
            "fist_L": 0.98, "fist_R": 0.98,
        })
        pose_frame(5, {
            "pelvis_loc": (0.02, -0.02, 0.00), "Pelvis": (-6.0, -16.0, -28.0), "SpineUpper": (6.0, 10.0, 18.0), "Head": (-4.0, 6.0, 14.0),
            "HairBack1": (18.0, 8.0, -12.0), "HairBack2": (24.0, 12.0, -18.0),
            "ik_leg_L": ((ank_L_x + 0.02, 0.02, ank_L_z), (ank_L_x + 0.10, -0.32, 0.48)),
            "ik_leg_R": ((-0.36, -0.44, 1.18), (-0.42, -0.18, 1.14)),
            "foot_R": (-38.0, 0.0),
            "ik_arm_L": ((0.16, -0.22, 1.28), (0.26, -0.16, 1.04)),
            "ik_arm_R": ((-0.18, -0.16, 1.22), (-0.28, 0.12, 1.06)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        # Apex frame 8: explosive crisp high roundhouse kick (support foot firmly grounded!)
        pose_frame(8, {
            "pelvis_loc": (0.03, -0.03, -0.02), "Pelvis": (-10.0, -22.0, -34.0), "SpineUpper": (8.0, 14.0, 22.0), "Chest": (2.0, 6.0, 8.0), "Head": (-6.0, 8.0, 14.0),
            "HairBack1": (22.0, 10.0, -16.0), "HairBack2": (26.0, 14.0, -22.0),
            "ik_leg_L": ((ank_L_x + 0.02, 0.03, ank_L_z), (ank_L_x + 0.10, -0.30, 0.48)),
            "ik_leg_R": ((-0.44, -0.52, 1.34), (-0.52, -0.24, 1.26)),
            "foot_R": (-42.0, 0.0),
            "ik_arm_L": ((0.15, -0.24, 1.28), (0.25, -0.18, 1.04)),
            "ik_arm_R": ((-0.19, -0.14, 1.18), (-0.28, 0.16, 1.02)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(11, {
            "pelvis_loc": (0.02, -0.02, 0.01), "Pelvis": (-8.0, -18.0, -28.0), "SpineUpper": (6.0, 10.0, 18.0), "Head": (-4.0, 6.0, 12.0),
            "HairBack1": (16.0, 6.0, -10.0), "HairBack2": (20.0, 10.0, -14.0),
            "ik_leg_L": ((ank_L_x + 0.02, 0.02, ank_L_z), (ank_L_x + 0.10, -0.32, 0.48)),
            "ik_leg_R": ((-0.38, -0.44, 1.22), (-0.44, -0.18, 1.16)),
            "foot_R": (-38.0, 0.0),
            "ik_arm_L": ((0.14, -0.24, 1.28), (0.24, -0.18, 1.04)),
            "ik_arm_R": ((-0.18, -0.16, 1.20), (-0.28, 0.14, 1.04)),
            "fist_L": 0.98, "fist_R": 0.98,
        })
        pose_frame(14, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (2.0, -4.0, -14.0), "SpineUpper": (4.0, 2.0, 10.0), "Head": (-4.0, 0.0, 6.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.04, ank_L_z), (ank_L_x + 0.05, -0.36, 0.48)),
            "ik_leg_R": ((ank_R_x - 0.04, -0.22, 0.36), (ank_R_x - 0.08, -0.46, 0.66)),
            "ik_arm_L": ((0.12, -0.26, 1.30), (0.21, -0.26, 1.04)),
            "ik_arm_R": ((-0.12, -0.28, 1.28), (-0.21, -0.26, 1.04)),
            "fist_L": 0.92, "fist_R": 0.92,
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (5.0, 0.0, 10.0), "Head": (-4.0, 0.0, 6.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.12, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })

    # 8. Attack_Light4 (0.50s, 5 keyframes — soaring rising uppercut launch!)
    def anim_l4(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.04, -0.14), "Pelvis": (14.0, 0.0, -24.0), "SpineUpper": (16.0, 0.0, -22.0), "Head": (-18.0, 0.0, 28.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.18, ank_L_z), (ank_L_x + 0.05, -0.48, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.12, ank_L_z), (ank_R_x - 0.04, -0.26, 0.44)),
            "ik_arm_R": ((-0.20, 0.08, 0.96), (-0.28, 0.28, 1.08)),
            "ik_arm_L": ((0.14, -0.26, 1.20), (0.22, -0.22, 1.00)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(7, {
            "pelvis_loc": (0.0, -0.06, 0.14), "Pelvis": (-8.0, 0.0, 24.0), "SpineUpper": (-12.0, 0.0, 26.0), "Head": (10.0, 0.0, -28.0),
            "HairBack1": (24.0, 0.0, -10.0), "HairBack2": (26.0, 0.0, -14.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.10, 0.18), (ank_L_x + 0.04, -0.40, 0.62)),
            "ik_leg_R": ((ank_R_x - 0.03, -0.26, 0.42), (ank_R_x - 0.03, -0.52, 0.84)),
            "foot_L": (-28.0, 0.0), "foot_R": (-34.0, 0.0),
            "ik_arm_R": ((-0.08, -0.34, 1.84), (-0.24, -0.34, 1.54)),
            "ik_arm_L": ((0.22, 0.12, 1.18), (0.30, 0.30, 1.10)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(11, {
            "pelvis_loc": (0.0, -0.06, 0.10), "Pelvis": (-6.0, 0.0, 20.0), "SpineUpper": (-8.0, 0.0, 22.0), "Head": (6.0, 0.0, -24.0),
            "HairBack1": (16.0, 0.0, -8.0), "HairBack2": (18.0, 0.0, -12.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.12, 0.08), (ank_L_x + 0.04, -0.40, 0.54)),
            "ik_leg_R": ((ank_R_x - 0.03, -0.18, 0.28), (ank_R_x - 0.03, -0.48, 0.72)),
            "ik_arm_R": ((-0.10, -0.32, 1.72), (-0.24, -0.32, 1.44)),
            "ik_arm_L": ((0.20, 0.08, 1.16), (0.28, 0.26, 1.08)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.03), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (5.0, 0.0, 10.0), "Head": (-4.0, 0.0, 6.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.12, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })

    # 9. Attack_Light5 (0.62s, 5 keyframes — soaring axe-kick finisher!)
    def anim_l5(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.0, -0.10), "Pelvis": (10.0, 0.0, 0.0), "SpineUpper": (12.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x, -0.12, ank_L_z), (ank_L_x, -0.44, 0.46)),
            "ik_leg_R": ((ank_R_x,  0.10, ank_L_z), (ank_R_x, -0.26, 0.46)),
            "ik_arm_L": ((0.20, -0.20, 1.18), (0.30, 0.08, 1.06)),
            "ik_arm_R": ((-0.20, -0.20, 1.18), (-0.30, 0.08, 1.06)),
            "fist_L": 0.95, "fist_R": 0.95,
        })
        pose_frame(7, {
            "pelvis_loc": (0.0, -0.04, 0.24), "Pelvis": (-12.0, 0.0, 0.0), "SpineUpper": (-14.0, 0.0, 0.0), "Head": (12.0, 0.0, 0.0),
            "HairBack1": (24.0, 0.0, 0.0), "HairBack2": (26.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.16, 0.30), (ank_L_x, -0.48, 0.72)),
            "ik_leg_R": ((-0.12, -0.52, 1.62), (-0.12, -0.24, 1.48)),
            "foot_R": (-42.0, 0.0),
            "ik_arm_L": ((0.24, -0.24, 1.72), (0.36, -0.05, 1.44)),
            "ik_arm_R": ((-0.24, -0.24, 1.72), (-0.36, -0.05, 1.44)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(12, {
            "pelvis_loc": (0.0, -0.12, -0.14), "Pelvis": (20.0, 0.0, 0.0), "SpineUpper": (22.0, 0.0, 0.0), "Head": (-22.0, 0.0, 0.0),
            "HairBack1": (-10.0, 0.0, 0.0), "HairBack2": (-14.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.22, ank_L_z), (ank_L_x + 0.04, -0.52, 0.44)),
            "ik_leg_R": ((-0.08, -0.34, ank_L_z), (-0.08, -0.56, 0.44)),
            "ik_arm_L": ((0.28, 0.16, 1.04), (0.36, 0.34, 1.12)),
            "ik_arm_R": ((-0.28, 0.16, 1.04), (-0.36, 0.34, 1.12)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (5.0, 0.0, 10.0), "Head": (-4.0, 0.0, 6.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.12, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })

    # 10. Attack_Heavy_Smash (0.68s, 5 keyframes — leaping meteor double-fist dive!)
    def anim_hs(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.0, -0.08), "Pelvis": (10.0, 0.0, 0.0), "SpineUpper": (12.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x, -0.12, ank_L_z), (ank_L_x, -0.44, 0.46)),
            "ik_leg_R": ((ank_R_x,  0.10, ank_L_z), (ank_R_x, -0.26, 0.46)),
            "ik_arm_L": ((0.18, -0.22, 1.26), (0.28, -0.10, 1.08)),
            "ik_arm_R": ((-0.18, -0.22, 1.26), (-0.28, -0.10, 1.08)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(8, {
            "pelvis_loc": (0.0, -0.02, 0.22), "Pelvis": (-14.0, 0.0, 0.0), "SpineUpper": (-18.0, 0.0, 0.0), "Head": (12.0, 0.0, 0.0),
            "HairBack1": (24.0, 0.0, 0.0), "HairBack2": (26.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.02, 0.14, 0.30), (ank_L_x, -0.22, 0.62)),
            "ik_leg_R": ((ank_R_x - 0.02, 0.10, 0.36), (ank_R_x, -0.26, 0.68)),
            "foot_L": (-30.0, 0.0), "foot_R": (-32.0, 0.0),
            "ik_arm_L": ((0.12, -0.14, 1.88), (0.28, -0.24, 1.56)),
            "ik_arm_R": ((-0.12, -0.14, 1.88), (-0.28, -0.24, 1.56)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(14, {
            "pelvis_loc": (0.0, -0.12, -0.18), "Pelvis": (24.0, 0.0, 0.0), "SpineUpper": (28.0, 0.0, 0.0), "Head": (-26.0, 0.0, 0.0),
            "HairBack1": (-10.0, 0.0, 0.0), "HairBack2": (-14.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.22, ank_L_z), (ank_L_x + 0.04, -0.52, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.14, ank_L_z), (ank_R_x - 0.04, -0.20, 0.44)),
            "ik_arm_L": ((0.08, -0.44, 0.88), (0.28, -0.20, 1.06)),
            "ik_arm_R": ((-0.08, -0.44, 0.88), (-0.28, -0.20, 1.06)),
            "fist_L": 1.0, "fist_R": 1.0,
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (5.0, 0.0, 10.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.12, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })

    # 11. Attack_Heavy_Pillar (0.70s, 5 keyframes — 360° spinning hurricane kick!)
    def anim_hp(ef):
        for f, r_yaw in ((1, 0.0), (6, 90.0), (11, 180.0), (16, 270.0), (ef, 355.0)):
            pose_frame(f, {
                "root": (0.0, 0.0, r_yaw),
                "pelvis_loc": (0.0, 0.0, 0.16 if f < ef else 0.0),
                "Pelvis": (-8.0, -18.0, 0.0), "SpineUpper": (8.0, 12.0, 0.0), "Head": (-4.0, 6.0, 0.0),
                "HairBack1": (20.0, 0.0, -16.0), "HairBack2": (24.0, 0.0, -22.0),
                "ThighR": (-82.0, 32.0, 0.0), "ShinR": (10.0, 0.0, 0.0), "foot_R": (-32.0, 0.0),
                "ThighL": (-24.0, -4.0, 0.0), "ShinL": (46.0, 0.0, 0.0),
                "UpperArmL": (-42.0, 18.0, 0.0), "ForeArmL": (-70.0, 0.0, 0.0),
                "UpperArmR": (-42.0, -18.0, 0.0), "ForeArmR": (-70.0, 0.0, 0.0),
                "fist_L": 1.0, "fist_R": 1.0,
            })

    # 12. Attack_Heavy_Thrust (0.65s, 6 keyframes — explosive TRUE STRIKE straight right-hand punch!)
    def anim_ht(ef):
        # Anticipation wind-up
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.08, -0.06), "Pelvis": (8.0, 0.0, -32.0), "SpineUpper": (10.0, 0.0, -34.0), "Head": (-8.0, 0.0, 42.0),
            "HairBack1": (6.0, 0.0, 10.0), "HairBack2": (8.0, 0.0, 12.0),
            "ik_arm_R": ((-0.20, 0.08, 1.08), (-0.32, 0.28, 1.06)),
            "ik_arm_L": ((0.14, -0.32, 1.24), (0.24, -0.26, 1.04)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.05, -0.22, ank_L_z), (ank_L_x + 0.06, -0.50, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.05,  0.18, ank_L_z), (ank_R_x - 0.05, -0.18, 0.44)),
        })
        pose_frame(5, {
            "pelvis_loc": (0.0, -0.04, -0.08), "Pelvis": (10.0, 0.0, 6.0), "SpineUpper": (12.0, 0.0, 8.0), "Head": (-8.0, 0.0, -10.0),
            "HairBack1": (14.0, 0.0, -8.0), "HairBack2": (18.0, 0.0, -12.0),
            "ik_arm_R": ((-0.08, -0.44, 1.20), (-0.22, -0.12, 1.12)),
            "ik_arm_L": ((0.18, -0.16, 1.14), (0.28, 0.14, 1.05)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.06, -0.30, ank_L_z), (ank_L_x + 0.06, -0.58, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.06,  0.26, ank_L_z), (ank_R_x - 0.06, -0.08, 0.44)),
        })
        # Impact Hold (frame 9): explosive straight TRUE STRIKE thrust punch!
        pose_frame(9, {
            "pelvis_loc": (0.0, -0.14, -0.09), "Pelvis": (12.0, 0.0, 28.0), "SpineLower": (6.0, 0.0, 12.0),
            "SpineUpper": (10.0, 0.0, 18.0), "Chest": (4.0, 0.0, 8.0), "Head": (-14.0, 0.0, -40.0),
            "HairBack1": (22.0, 0.0, -18.0), "HairBack2": (26.0, 0.0, -24.0),
            "ik_arm_R": ((-0.02, -0.68, 1.26), (-0.18, -0.28, 1.18)),
            "ik_arm_L": ((0.18, -0.08, 1.12), (0.28, 0.22, 1.04)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.06, -0.32, ank_L_z), (ank_L_x + 0.06, -0.60, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.06,  0.28, ank_L_z), (ank_R_x - 0.06, -0.06, 0.44)),
        })
        pose_frame(13, {
            "pelvis_loc": (0.0, -0.13, -0.08), "Pelvis": (11.0, 0.0, 24.0), "SpineUpper": (12.0, 0.0, 20.0), "Head": (-12.0, 0.0, -34.0),
            "HairBack1": (20.0, 0.0, -14.0), "HairBack2": (24.0, 0.0, -18.0),
            "ik_arm_R": ((-0.04, -0.58, 1.24), (-0.19, -0.24, 1.15)),
            "ik_arm_L": ((0.18, -0.10, 1.14), (0.28, 0.20, 1.05)),
            "fist_L": 1.0, "fist_R": 1.0,
            "ik_leg_L": ((ank_L_x + 0.06, -0.30, ank_L_z), (ank_L_x + 0.06, -0.58, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.06,  0.26, ank_L_z), (ank_R_x - 0.06, -0.08, 0.44)),
        })
        pose_frame(17, {
            "pelvis_loc": (0.0, -0.04, -0.05), "Pelvis": (6.0, 0.0, 6.0), "SpineUpper": (8.0, 0.0, 8.0), "Head": (-6.0, 0.0, -10.0),
            "HairBack1": (8.0, 0.0, -4.0), "HairBack2": (10.0, 0.0, -6.0),
            "ik_arm_R": ((-0.12, -0.34, 1.26), (-0.22, -0.24, 1.04)),
            "ik_arm_L": ((0.14, -0.26, 1.28), (0.22, -0.22, 1.04)),
            "fist_L": 0.94, "fist_R": 0.94,
            "ik_leg_L": ((ank_L_x + 0.04, -0.18, ank_L_z), (ank_L_x + 0.05, -0.44, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.14, ank_L_z), (ank_R_x - 0.04, -0.22, 0.46)),
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.03), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (5.0, 0.0, 10.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.12, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })

    # 13. Dodge_Roll (0.45s, 5 keyframes — agile low martial dash)
    def anim_dodge(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.0, -0.12), "Pelvis": (20.0, 0.0, 10.0), "SpineUpper": (16.0, 0.0, 10.0), "Head": (-22.0, 0.0, -10.0),
            "HairBack1": (20.0, 0.0, 0.0), "HairBack2": (24.0, 0.0, 0.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.26, ank_L_z), (ank_L_x + 0.05, -0.56, 0.44)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.22, ank_L_z), (ank_R_x - 0.04, -0.12, 0.44)),
            "ik_arm_L": ((0.20, -0.34, 1.12), (0.28, -0.02, 1.02)),
            "ik_arm_R": ((-0.22, 0.14, 1.02), (-0.30, 0.30, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })
        pose_frame(7, {
            "pelvis_loc": (0.0, -0.08, -0.20), "Pelvis": (28.0, 0.0, 16.0), "SpineUpper": (22.0, 0.0, 14.0), "Head": (-30.0, 0.0, -16.0),
            "HairBack1": (26.0, 0.0, -8.0), "HairBack2": (28.0, 0.0, -12.0),
            "ik_leg_L": ((ank_L_x + 0.04, -0.30, ank_L_z), (ank_L_x + 0.05, -0.60, 0.42)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.28, ank_L_z), (ank_R_x - 0.04, -0.06, 0.42)),
            "ik_arm_L": ((0.18, -0.38, 1.08), (0.28, -0.04, 1.00)),
            "ik_arm_R": ((-0.22, 0.22, 0.98), (-0.32, 0.36, 1.04)),
            "fist_L": 0.95, "fist_R": 0.95,
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.03), "Pelvis": (4.0, 0.0, -10.0), "SpineUpper": (5.0, 0.0, 10.0),
            "ik_leg_L": ((ank_L_x + 0.03, -0.12, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.03,  0.10, ank_L_z), (ank_R_x - 0.03, -0.26, 0.46)),
            "ik_arm_L": ((0.12, -0.28, 1.32), (0.20, -0.28, 1.04)),
            "ik_arm_R": ((-0.11, -0.30, 1.28), (-0.20, -0.28, 1.04)),
            "fist_L": 0.90, "fist_R": 0.90,
        })

    # 14. Block_Guard (0.60s, 5 keyframes — TRUE FF7R tight martial-arts double-forearm chin/rib guard via IK!)
    def anim_guard(ef):
        for f, br in ((1, 0.0), (5, 0.5), (10, 1.0), (15, 0.4), (ef, 0.0)):
            pose_frame(f, {
                "pelvis_loc": (0.0, 0.01, -0.075 + br * 0.008),
                "Pelvis":     (8.0, -2.0, -16.0),
                "SpineLower": (4.0, 0.0, 2.0),
                "SpineUpper": (6.0 - br * 1.5, 2.0, -6.0),
                "Chest":      (2.0, 0.0, -2.0),
                "Head":       (-10.0, 0.0, 22.0),
                "HairBack1":  (8.0 + br * 2.0, 0.0, 6.0),
                "HairBack2":  (10.0 + br * 2.5, 0.0, 8.0),
                # Tight double forearms shielding chin & ribs, elbows tucked forward/down!
                "ik_arm_L":   ((0.11, -0.28, 1.38 + br * 0.010), (0.18, -0.36, 1.04)),
                "ik_arm_R":   ((-0.09, -0.31, 1.31 + br * 0.010), (-0.18, -0.36, 1.04)),
                "fist_L": 0.96, "fist_R": 0.96,
                "ik_leg_L":   ((ank_L_x + 0.05, -0.20, ank_L_z), (ank_L_x + 0.06, -0.48, 0.46)),
                "ik_leg_R":   ((ank_R_x - 0.05,  0.16, ank_L_z), (ank_R_x - 0.05, -0.20, 0.46)),
                "foot_L": (0.0, 0.0), "foot_R": (0.0, 0.0),
            })

    # 15. Spell_Cast (0.55s, 5 keyframes — Unbridled Strength chi focus!)
    def anim_spell(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.0, -0.06), "Pelvis": (6.0, 0.0, 0.0), "SpineUpper": (6.0, 0.0, 0.0),
            "ik_arm_L": ((0.14, -0.28, 1.18), (0.26, -0.18, 1.02)),
            "ik_arm_R": ((-0.14, -0.28, 1.18), (-0.26, -0.18, 1.02)),
            "fist_L": 0.85, "fist_R": 0.85,
            "ik_leg_L": ((ank_L_x + 0.04, -0.14, ank_L_z), (ank_L_x + 0.04, -0.42, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.12, ank_L_z), (ank_R_x - 0.04, -0.24, 0.46)),
        })
        pose_frame(8, {
            "pelvis_loc": (0.0, -0.04, -0.03), "Pelvis": (-4.0, 0.0, -14.0), "SpineUpper": (-6.0, 0.0, -10.0), "Head": (4.0, 0.0, 18.0),
            "HairBack1": (12.0, 0.0, 0.0), "HairBack2": (16.0, 0.0, 0.0),
            "ik_arm_L": ((0.10, -0.52, 1.32), (0.26, -0.24, 1.12)),
            "ik_arm_R": ((-0.20, -0.10, 1.18), (-0.30, 0.16, 1.04)),
            "fist_L": 0.15, "fist_R": 0.95,
            "ik_leg_L": ((ank_L_x + 0.05, -0.18, ank_L_z), (ank_L_x + 0.05, -0.44, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.05,  0.14, ank_L_z), (ank_R_x - 0.05, -0.22, 0.46)),
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, -8.0), "SpineUpper": (5.0, 0.0, 8.0),
            "ik_leg_L": ((ank_L_x + 0.02, -0.08, ank_L_z), (ank_L_x + 0.02, -0.36, 0.48)),
            "ik_leg_R": ((ank_R_x - 0.02,  0.06, ank_L_z), (ank_R_x - 0.02, -0.30, 0.48)),
            "ik_arm_L": ((0.18, -0.16, 1.02), (0.28, 0.10, 1.10)),
            "ik_arm_R": ((-0.18, -0.16, 1.02), (-0.28, 0.10, 1.10)),
            "fist_L": 0.40, "fist_R": 0.40,
        })

    # 16. Hit_Flinch (0.35s, 4 keyframes — crisp recoil)
    def anim_hit(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.06, -0.04), "Pelvis": (-10.0, 0.0, 12.0), "SpineUpper": (-18.0, -6.0, 10.0), "Head": (-18.0, 0.0, 0.0),
            "HairBack1": (-10.0, 0.0, -8.0), "HairBack2": (-14.0, 0.0, -10.0),
            "ik_arm_L": ((0.24, -0.22, 1.24), (0.34, 0.06, 1.06)),
            "ik_arm_R": ((-0.24, -0.22, 1.24), (-0.34, 0.06, 1.06)),
            "fist_L": 0.55, "fist_R": 0.55,
            "ik_leg_L": ((ank_L_x + 0.04, -0.10, ank_L_z), (ank_L_x + 0.04, -0.40, 0.46)),
            "ik_leg_R": ((ank_R_x - 0.04,  0.14, ank_L_z), (ank_R_x - 0.04, -0.22, 0.46)),
        })
        pose_frame(ef, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, -8.0), "SpineUpper": (5.0, 0.0, 8.0),
            "ik_leg_L": ((ank_L_x + 0.02, -0.08, ank_L_z), (ank_L_x + 0.02, -0.36, 0.48)),
            "ik_leg_R": ((ank_R_x - 0.02,  0.06, ank_L_z), (ank_R_x - 0.02, -0.30, 0.48)),
            "ik_arm_L": ((0.14, -0.26, 1.28), (0.22, -0.22, 1.04)),
            "ik_arm_R": ((-0.14, -0.26, 1.28), (-0.22, -0.22, 1.04)),
            "fist_L": 0.85, "fist_R": 0.85,
        })

    # 17. Stagger_Kneel (1.20s, 3 keyframes — grounded one-knee stagger)
    def anim_stagger(ef):
        for f, sl in ((1, 0.0), (19, 1.0), (ef, 0.0)):
            pose_frame(f, {
                "pelvis_loc": (0.0, 0.04, -0.29 - sl * 0.015),
                "Pelvis": (14.0, 0.0, 0.0), "SpineUpper": (22.0 + sl * 3.0, 0.0, 0.0), "Head": (12.0, 0.0, 0.0),
                "HairBack1": (12.0, 0.0, 0.0), "HairBack2": (16.0, 0.0, 0.0),
                "ThighL": (-64.0, -3.0, 0.0), "ShinL": (86.0, 0.0, 0.0), "foot_L": (0.0, 0.0),
                "ThighR": (16.0, 3.0, 0.0), "ShinR": (92.0, 0.0, 0.0), "foot_R": (20.0, 0.0),
                "ik_arm_L": ((0.16, -0.28, 0.72), (0.28, -0.10, 0.88)),
                "ik_arm_R": ((-0.18, -0.18, 0.62), (-0.28, 0.02, 0.80)),
                "fist_L": 0.50, "fist_R": 0.50,
            })

    # 18. Death_Fall (0.90s, 3 keyframes — clean backward collapse)
    def anim_death(ef):
        pose_frame(1, {
            "pelvis_loc": (0.0, 0.0, -0.02), "Pelvis": (4.0, 0.0, 0.0),
            "ik_arm_L": ((0.20, -0.06, 0.90), (0.30, 0.14, 1.09)),
            "ik_arm_R": ((-0.20, -0.06, 0.90), (-0.30, 0.14, 1.09)),
            "fist_L": 0.30, "fist_R": 0.30,
        })
        pose_frame(14, {
            "root": (-42.0, 0.0, 0.0), "pelvis_loc": (0.0, -0.18, -0.28),
            "UpperArmL": (-20.0, 20.0, 0.0), "UpperArmR": (-16.0, -20.0, 0.0),
            "fist_L": 0.15, "fist_R": 0.15,
        })
        pose_frame(ef, {
            "root": (-84.0, 0.0, 0.0), "pelvis_loc": (0.0, -0.38, -0.72),
            "UpperArmL": (-24.0, 22.0, 0.0), "UpperArmR": (-20.0, -22.0, 0.0),
            "fist_L": 0.10, "fist_R": 0.10,
        })

    clips = [
        ("Stand", 2.40, anim_stand),
        ("Walk", 1.00, anim_walk),
        ("Run", 0.60, anim_run),
        ("Jump", 0.75, anim_jump),
        ("Attack_Light1", 0.48, anim_l1),
        ("Attack_Light2", 0.48, anim_l2),
        ("Attack_Light3", 0.55, anim_l3),
        ("Attack_Light4", 0.50, anim_l4),
        ("Attack_Light5", 0.62, anim_l5),
        ("Attack_Heavy_Smash", 0.68, anim_hs),
        ("Attack_Heavy_Pillar", 0.70, anim_hp),
        ("Attack_Heavy_Thrust", 0.65, anim_ht),
        ("Dodge_Roll", 0.45, anim_dodge),
        ("Block_Guard", 0.60, anim_guard),
        ("Spell_Cast", 0.55, anim_spell),
        ("Hit_Flinch", 0.35, anim_hit),
        ("Stagger_Kneel", 1.20, anim_stagger),
        ("Death_Fall", 0.90, anim_death),
    ]
    for name, dur, fn in clips:
        make_clip(name, dur, fn)

    _reset_pose(arm_obj)
    arm_obj.animation_data.action = bpy.data.actions["Stand"]
    bpy.context.scene.frame_set(1)
    bpy.context.view_layer.update()
    print(f"[RIG] Created {len(clips)} fluid skeletal animation Actions (hierarchical + 2-bone IK + fist curl).")


def _measure_face_landmarks(obj, co, img0_arr, W, H):
    """Measure exact 3D eye, nose, and mouth centers directly from mesh + Image_0."""
    uv_data = obj.data.uv_layers[0].data
    n_loops = len(obj.data.loops)
    l_vi = np.empty(n_loops, dtype=np.int32)
    obj.data.loops.foreach_get("vertex_index", l_vi)
    l_uv = np.empty(n_loops * 2, dtype=np.float32)
    uv_data.foreach_get("uv", l_uv)
    l_uv = l_uv.reshape((-1, 2))

    p = co[l_vi]
    mask = (p[:, 2] > 1.44) & (p[:, 2] < 1.63) & (p[:, 1] < -0.025) & (np.abs(p[:, 0]) < 0.085)
    pf = p[mask]
    uvf = l_uv[mask]
    ix = np.clip((uvf[:, 0] * (W - 1)).astype(np.int32), 0, W - 1)
    iy = np.clip((uvf[:, 1] * (H - 1)).astype(np.int32), 0, H - 1)
    rgb = img0_arr[iy, ix, :3]
    lum = rgb[:, 0] * 0.299 + rgb[:, 1] * 0.587 + rgb[:, 2] * 0.114
    red_dom = rgb[:, 0] - 0.5 * (rgb[:, 1] + rgb[:, 2])

    eye_r_m = (pf[:, 0] >= -0.052) & (pf[:, 0] <= -0.010) & (pf[:, 2] > 1.525) & (pf[:, 2] < 1.580) & (red_dom > 0.10) & (lum < 0.45)
    eye_l_m = (pf[:, 0] >= 0.010) & (pf[:, 0] <= 0.052) & (pf[:, 2] > 1.525) & (pf[:, 2] < 1.580) & (red_dom > 0.10) & (lum < 0.45)
    eye_r = np.median(pf[eye_r_m], axis=0) if eye_r_m.sum() > 5 else np.array([-0.0345, -0.0858, 1.5596], dtype=np.float32)
    eye_l = np.median(pf[eye_l_m], axis=0) if eye_l_m.sum() > 5 else np.array([0.0375, -0.0839, 1.5529], dtype=np.float32)

    nm = (np.abs(pf[:, 0]) < 0.015) & (pf[:, 2] > 1.495) & (pf[:, 2] < 1.545)
    nose = pf[nm][np.argmin(pf[nm, 1])] if nm.any() else np.array([0.0, -0.1145, 1.5142], dtype=np.float32)

    mm = (np.abs(pf[:, 0]) < 0.025) & (pf[:, 2] > 1.465) & (pf[:, 2] < nose[2] - 0.010) & (red_dom > 0.09)
    mouth = np.median(pf[mm], axis=0) if mm.sum() > 5 else np.array([0.0006, -0.0883, 1.4880], dtype=np.float32)

    sm = (np.abs(pf[:, 0]) > 0.018) & (np.abs(pf[:, 0]) < 0.045) & (pf[:, 2] > 1.498) & (pf[:, 2] < 1.530) & (lum > 0.55)
    skin_rgb = np.median(rgb[sm], axis=0) if sm.sum() > 10 else np.array([0.87, 0.64, 0.52], dtype=np.float32)
    return eye_r, eye_l, nose, mouth, skin_rgb


def _bilinear_sample(img, x, y):
    """Vectorized bilinear sample of HxWx3 float32 image at float arrays x, y."""
    H, W = img.shape[0], img.shape[1]
    x = np.clip(x, 0.0, W - 1.001)
    y = np.clip(y, 0.0, H - 1.001)
    x0 = np.floor(x).astype(np.int32)
    y0 = np.floor(y).astype(np.int32)
    fx = (x - x0)[:, None]
    fy = (y - y0)[:, None]
    c00 = img[y0, x0]
    c10 = img[y0, x0 + 1]
    c01 = img[y0 + 1, x0]
    c11 = img[y0 + 1, x0 + 1]
    return (c00 * (1 - fx) + c10 * fx) * (1 - fy) + (c01 * (1 - fx) + c11 * fx) * fy


def _paint_fine_hair_microdetail(obj, co, uv_data, tex_out, px1, norm_out, W, H, mid3, mouth_z):
    """
    Layer 1: Paint high-frequency seamless 3D-flow hair-strand micro-detail into Tifa_Mesh's
    4K albedo, roughness (G channel), and normal map across ALL hair triangles (z > 1.08),
    eliminating clay-like low-frequency AI hair blocks.
    """
    lum0 = tex_out[:, :, 0] * 0.299 + tex_out[:, :, 1] * 0.587 + tex_out[:, :, 2] * 0.114
    sat0 = tex_out.max(axis=2) - tex_out.min(axis=2)
    # Pre-identify global hair texel candidate mask (warm dark neutral-brown, avoids white top/skin/armor)
    hair_cand = (lum0 > 0.015) & (lum0 < 0.42) & (sat0 < 0.17) & (tex_out[:, :, 0] >= tex_out[:, :, 2] * 0.94)
    espresso_mult = np.array([0.64, 0.58, 0.54], dtype=np.float32)

    part_x, part_y, part_z = 0.010, -0.042, 1.645
    hair_px_total = 0
    tris_touched = 0

    for poly in obj.data.polygons:
        li = poly.loop_indices
        if len(li) != 3:
            continue
        vis = [obj.data.loops[k].vertex_index for k in li]
        pts = co[vis]
        if pts[:, 2].max() < 1.08:
            continue
        uvs = np.array([uv_data[k].uv[:] for k in li], dtype=np.float32)
        u0 = max(0, int(math.floor(uvs[:, 0].min() * (W - 1))))
        u1 = min(W - 1, int(math.ceil(uvs[:, 0].max() * (W - 1))))
        v0 = max(0, int(math.floor(uvs[:, 1].min() * (H - 1))))
        v1 = min(H - 1, int(math.ceil(uvs[:, 1].max() * (H - 1))))
        if u1 - u0 > 240 or v1 - v0 > 240 or u1 < u0 or v1 < v0:
            continue

        # Fast skip if bounding box has no dark hair texels
        if not hair_cand[v0:v1 + 1, u0:u1 + 1].any():
            continue

        p0 = uvs[0] * np.array([W - 1, H - 1])
        p1 = uvs[1] * np.array([W - 1, H - 1])
        p2 = uvs[2] * np.array([W - 1, H - 1])
        denom = (p1[1] - p2[1]) * (p0[0] - p2[0]) + (p2[0] - p1[0]) * (p0[1] - p2[1])
        if abs(denom) < 1e-4:
            continue
        xs = np.arange(u0, u1 + 1, dtype=np.float32)[None, :]
        ys = np.arange(v0, v1 + 1, dtype=np.float32)[:, None]
        w0 = ((p1[1] - p2[1]) * (xs - p2[0]) + (p2[0] - p1[0]) * (ys - p2[1])) / denom
        w1 = ((p2[1] - p0[1]) * (xs - p2[0]) + (p0[0] - p2[0]) * (ys - p2[1])) / denom
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -0.02) & (w1 >= -0.02) & (w2 >= -0.02)
        if not inside.any():
            continue

        iy_i, ix_i = np.where(inside)
        ty = v0 + iy_i
        tx = u0 + ix_i
        hm = hair_cand[ty, tx]
        if not hm.any():
            continue

        b0, b1, b2 = w0[iy_i[hm], ix_i[hm]], w1[iy_i[hm], ix_i[hm]], w2[iy_i[hm], ix_i[hm]]
        ty_h, tx_h = ty[hm], tx[hm]
        px_x = b0 * pts[0, 0] + b1 * pts[1, 0] + b2 * pts[2, 0]
        px_y = b0 * pts[0, 1] + b1 * pts[1, 1] + b2 * pts[2, 1]
        px_z = b0 * pts[0, 2] + b1 * pts[1, 2] + b2 * pts[2, 2]

        # Exclude non-hair region (lower neck/torso/arm dark clothes like black sleeve/straps/skirt!)
        # Keep only scalp, bangs, side locks & back hair cascade
        in_head_hair = (px_z > 1.445)
        in_front_lock = (px_z > 1.24) & (px_z <= 1.445) & (px_y < -0.03) & (np.abs(px_x) > 0.045) & (np.abs(px_x) < 0.135)
        in_back_hair = (px_z > 1.12) & (px_z <= 1.46) & (px_y > 0.045) & (np.abs(px_x) < 0.135)
        # Exclude inner eye sockets & brows/lips on face
        in_face_core = (
            (px_y < -0.055)
            & (np.abs(px_x - mid3[0]) < 0.048)
            & (px_z > mouth_z - 0.025)
            & (px_z < mid3[2] + 0.025)
            & (px_y > -0.095)
        )
        valid = (in_head_hair | in_front_lock | in_back_hair) & (~in_face_core)
        if not valid.any():
            continue

        px_x, px_y, px_z = px_x[valid], px_y[valid], px_z[valid]
        ty_h, tx_h = ty_h[valid], tx_h[valid]

        # Seamless 3D hair-flow coordinate around scalp centerline & diagonal bangs sweep!
        phi = np.arctan2(px_x - 0.008, -(px_y + 0.005))
        # Subtle organic wave along Z so strands flow naturally
        wave = 0.015 * np.sin(px_z * 24.0 + phi * 3.0) + 0.007 * np.cos(px_z * 52.0 - phi * 4.0)
        crown_t = np.clip((px_z - 1.54) / 0.09, 0.0, 1.0)
        part_ang = np.arctan2(px_x - part_x, -(px_y - part_y))
        # Follow diagonal bangs direction on front forehead so NO cross-hatch corduroy!
        front_bang_t = np.clip((-px_y - 0.055) / 0.045, 0.0, 1.0) * crown_t
        bang_diag = (px_x + 0.42 * (px_z - 1.62)) * 22.0
        flow_vert = (1.0 - crown_t) * phi + crown_t * (0.55 * phi + 0.45 * part_ang) + wave
        flow = (1.0 - front_bang_t) * flow_vert + front_bang_t * (bang_diag * 0.14 + wave)

        # Ultra-fine silky parallel hair-strand fibers (subtle, velvety — zero plastic/corduroy!)
        s1 = np.sin(flow * 165.0)
        s2 = np.sin(flow * 360.0 + 1.37)
        s3 = np.sin(flow * 680.0 + 3.11 + px_z * 10.0)
        strand = 0.45 * s1 + 0.35 * s2 + 0.20 * s3  # [-1 .. +1]
        ridge = np.clip((strand + 1.0) * 0.5, 0.0, 1.0)

        # Gentle velvety silky angel-ring sheen (NO bright white plastic glare!)
        ring_hi = (
            np.exp(-0.5 * ((px_z - 1.618) / 0.022) ** 2) * 0.12
            + np.exp(-0.5 * ((px_z - 1.475) / 0.032) ** 2) * 0.08
        ) * (0.4 + 0.6 * ridge)

        base = tex_out[ty_h, tx_h] * espresso_mult
        mod = (1.0 + 0.12 * strand + ring_hi)[:, None]
        tex_out[ty_h, tx_h] = np.clip(base * mod, 0.0, 1.0)

        if px1 is not None:
            # Silky satin dark hair roughness: 0.38 ridges vs 0.52 valleys
            px1[ty_h, tx_h, 1] = np.clip(0.52 - 0.14 * ridge, 0.36, 0.56)

        if norm_out is not None:
            # Gently soften blobby clay bumps & add subtle fine silky fiber normal
            flat_n = np.array([0.5, 0.5, 1.0], dtype=np.float32)
            n_cur = norm_out[ty_h, tx_h] * 0.68 + flat_n * 0.32
            ds = (0.45 * np.cos(flow * 165.0) + 0.35 * np.cos(flow * 360.0 + 1.37) + 0.20 * np.cos(flow * 680.0 + 3.11 + px_z * 10.0))
            n_cur[:, 0] = np.clip(n_cur[:, 0] + 0.045 * ds, 0.05, 0.95)
            n_cur[:, 1] = np.clip(n_cur[:, 1] + 0.015 * ds, 0.05, 0.95)
            norm_out[ty_h, tx_h] = n_cur

        hair_px_total += int(valid.sum())
        tris_touched += 1

    print(f"[HAIR-L1] Painted 3D-flow fine hair micro-detail on {hair_px_total:,} texels across {tris_touched:,} hair triangles.")


def resculpt_and_project_face(obj):
    """
    Compact Japanese anime FF7R face sculpting matching user's close-up reference
    (media_1798343845726_0ab20b96.jpg: eye_to_mouth/IOD=0.92, eye_to_chin/IOD=1.35, HEAD_H/HAIR_W=1.085),
    landmark-pinned circular-eye projection from tifa_face_tex_ref.jpg, flattened inner-face
    normals, crisp dark lashes, and 4K 3D-flow fine hair micro-detail.
    """
    img0 = bpy.data.images.get("Image_0")
    img1 = bpy.data.images.get("Image_1")
    img2 = bpy.data.images.get("Image_2")
    if img0 is None:
        print("[FACE] Image_0 not found, skipping face re-sculpt.")
        return

    W, H = img0.size[0], img0.size[1]
    px0 = np.empty(W * H * 4, dtype=np.float32)
    img0.pixels.foreach_get(px0)
    px0 = px0.reshape((H, W, 4))

    co = np.empty(len(obj.data.vertices) * 3, dtype=np.float32)
    obj.data.vertices.foreach_get("co", co)
    co = co.reshape((-1, 3))

    eye_r, eye_l, nose, mouth, skin_rgb = _measure_face_landmarks(obj, co, px0, W, H)
    print(f"[FACE] Pre-sculpt EYE_R={tuple(round(float(v),4) for v in eye_r)} EYE_L={tuple(round(float(v),4) for v in eye_l)} NOSE={tuple(round(float(v),4) for v in nose)} MOUTH={tuple(round(float(v),4) for v in mouth)}")

    # Compute vertex color sample from Image_0 (for hair-vs-skin soft weights)
    uv_data = obj.data.uv_layers[0].data
    n_loops = len(obj.data.loops)
    l_vi = np.empty(n_loops, dtype=np.int32)
    obj.data.loops.foreach_get("vertex_index", l_vi)
    l_uv = np.empty(n_loops * 2, dtype=np.float32)
    uv_data.foreach_get("uv", l_uv)
    l_uv = l_uv.reshape((-1, 2))
    v_lum = np.full(len(co), 0.7, dtype=np.float32)
    hm_l = co[l_vi, 2] > 1.43
    ix_l = np.clip((l_uv[hm_l, 0] * (W - 1)).astype(np.int32), 0, W - 1)
    iy_l = np.clip((l_uv[hm_l, 1] * (H - 1)).astype(np.int32), 0, H - 1)
    rgb_l = px0[iy_l, ix_l, :3]
    v_lum[l_vi[hm_l]] = rgb_l[:, 0] * 0.299 + rgb_l[:, 1] * 0.587 + rgb_l[:, 2] * 0.114

    eye_mid_z = float(0.5 * (eye_r[2] + eye_l[2]))
    eye_mid_x = float(0.5 * (eye_r[0] + eye_l[0]))
    tilt_dz = float(eye_r[2] - eye_l[2])
    iod = float(abs(eye_l[0] - eye_r[0]))
    pre_ratio = (eye_mid_z - float(mouth[2])) / max(0.02, iod)
    ref_iod = float(REF_EYE_L[0] - REF_EYE_R[0])
    print(f"[FACE] Pre eye_to_mouth/IOD = {pre_ratio:.4f} (target=0.90-0.92, IOD={iod:.4f}m, tilt_dz={tilt_dz*1000:.2f}mm)")

    # --- 1. Targeted Gentle Laplacian Smoothing on Inner Facial Skin ONLY ---
    dx0 = co[:, 0] - eye_mid_x
    front0 = np.clip((-co[:, 1] - 0.032) / 0.045, 0.0, 1.0)
    smooth_w = (
        front0
        * np.clip((v_lum - 0.30) / 0.20, 0.0, 1.0)
        * np.exp(-0.5 * (dx0 / 0.048) ** 2)
        * np.clip((co[:, 2] - (mouth[2] - 0.030)) / 0.022, 0.0, 1.0)
        * np.clip(((eye_mid_z + 0.022) - co[:, 2]) / 0.022, 0.0, 1.0)
    )
    active_smooth = np.where(smooth_w > 0.08)[0]
    if len(active_smooth) > 0:
        active_set = set(int(i) for i in active_smooth)
        bm_s = bmesh.new()
        bm_s.from_mesh(obj.data)
        bm_s.verts.ensure_lookup_table()
        adj = {}
        for vi in active_set:
            v = bm_s.verts[vi]
            nbs = [e.other_vert(v).index for e in v.link_edges]
            if nbs:
                adj[vi] = nbs
        bm_s.free()
        for _ in range(2):
            co_new = co.copy()
            for vi, nbs in adj.items():
                w = float(smooth_w[vi]) * 0.36
                avg = co[nbs].mean(axis=0)
                co_new[vi] = co[vi] * (1.0 - w) + avg * w
            co = co_new
        print(f"[FACE] Applied 2 gentle Laplacian smoothing passes on {len(adj):,} inner-face verts.")

    # --- 2. Compact Japanese Anime FF7R 3D Face Sculpting ---
    # Target media_1798343845726_0ab20b96.jpg: compact heart-oval face, NEVER elongated!
    dx = co[:, 0] - eye_mid_x
    dy = co[:, 1]
    dz = co[:, 2] - eye_mid_z
    front_w = np.clip((-dy - 0.025) / 0.050, 0.0, 1.0)
    head_mask = (co[:, 2] > 1.410) & (co[:, 2] < 1.678) & (np.abs(dx) < 0.115)

    # 2a. Level EYE_R and EYE_L strictly horizontal & soften upturned outer eyelid angle
    eye_band = np.exp(-0.5 * ((dz - 0.002) / 0.028) ** 2) * np.exp(-0.5 * (dx / 0.068) ** 2) * front_w
    level_shift = np.clip(dx / max(0.02, iod * 0.5), -1.0, 1.0) * (tilt_dz * 0.52) * eye_band
    co[:, 2] += level_shift
    outer_lid_g = (
        np.exp(-0.5 * ((np.abs(dx) - (iod * 0.5 + 0.014)) / 0.012) ** 2)
        * np.exp(-0.5 * ((dz - 0.003) / 0.014) ** 2)
        * front_w
    )
    co[:, 2] -= 0.0018 * outer_lid_g

    def _ss(t):
        tc = np.clip(t, 0.0, 1.0)
        return tc * tc * (3.0 - 2.0 * tc)

    # 2a-bis. Symmetric inward eye-socket & brow pull -> IOD_3D ~ 63.4mm (exact linear calibration for IOD/face_w = 0.573!)
    # Fades to 0 at |x - x_c| < 0.008 (no nose pinch) and > 0.056 (outer cheeks/temples stay full!)
    x_fc = float(nose[0])
    target_half_iod = 0.0317
    shift_r = float(np.clip((x_fc - target_half_iod) - float(eye_r[0]), -0.006, 0.008))
    shift_l = float(np.clip((x_fc + target_half_iod) - float(eye_l[0]), -0.009, 0.006))
    abs_xc = np.abs(co[:, 0] - x_fc)
    bridge_gate = _ss((abs_xc - 0.008) / 0.010)
    temple_gate = _ss((0.056 - abs_xc) / 0.014)
    lobe_r = np.exp(-0.5 * (((co[:, 0] - float(eye_r[0])) / 0.017) ** 2 + ((co[:, 2] - (eye_mid_z + 0.003)) / 0.022) ** 2))
    lobe_l = np.exp(-0.5 * (((co[:, 0] - float(eye_l[0])) / 0.017) ** 2 + ((co[:, 2] - (eye_mid_z + 0.003)) / 0.022) ** 2))
    eye_in_shift = (shift_r * lobe_r + shift_l * lobe_l) * front_w * bridge_gate * temple_gate
    co[:, 0] += eye_in_shift
    print(f"[FACE] Inward eye-socket pull: EYE_R {shift_r*1000:+.2f}mm, EYE_L {shift_l*1000:+.2f}mm (target IOD=63.4mm around x={x_fc:.4f})")

    # 2b. Smooth UPWARD compact lower-face lift (+6.0mm peak -> hits EXACT target ratios 0.90/1.34/1.08!)
    up_ramp = _ss((co[:, 2] - 1.412) / 0.036)
    down_ramp = _ss((eye_mid_z - co[:, 2]) / max(0.03, eye_mid_z - 1.498))
    lower_lift_shape = up_ramp * down_ramp
    co[:, 2] += np.where(head_mask, 0.0060 * lower_lift_shape * (0.58 + 0.42 * front_w), 0.0)
    print("[FACE] Applied calibrated lower-face UP lift: peak +6.0mm (exact media_1798343845726_0ab20b96 ratio)")

    # 2c. Subtly lower crown (-2.5mm) & widen ONLY outer cheeks/side hair (+2.5% where |dx| > 0.044, NOT eyes!)
    crown_drop = (
        np.exp(-0.5 * ((co[:, 2] - 1.655) / 0.038) ** 2)
        * np.clip((co[:, 2] - 1.592) / 0.025, 0.0, 1.0)
        * np.exp(-0.5 * (dx / 0.095) ** 2)
    )
    co[:, 2] -= 0.0025 * crown_drop

    widen_z = _ss((co[:, 2] - 1.455) / 0.030) * _ss((1.675 - co[:, 2]) / 0.030)
    widen_outer = _ss((np.abs(dx) - 0.044) / 0.016)
    widen_x = np.exp(-0.5 * (dx / 0.115) ** 2)
    co[:, 0] += dx * 0.025 * widen_z * widen_outer * widen_x

    # 2e. Fuller soft youthful mid-cheeks (-1.6mm forward -Y)
    cheek_g = (
        np.exp(-0.5 * ((np.abs(dx) - 0.036) / 0.018) ** 2)
        * np.exp(-0.5 * ((co[:, 2] - (eye_mid_z - 0.030)) / 0.018) ** 2)
        * front_w
    )
    co[:, 1] -= 0.0016 * cheek_g

    # 2f. Petite dainty slender nose (~14% narrowing, soft refined tip)
    nose_z_new = float(nose[2]) + 0.003
    nose_g = (
        np.exp(-0.5 * ((co[:, 2] - (nose_z_new + 0.010)) / 0.026) ** 2)
        * np.exp(-0.5 * (dx / 0.020) ** 2)
        * np.clip((-dy - 0.068) / 0.028, 0.0, 1.0)
    )
    co[:, 0] -= dx * 0.14 * nose_g
    tip_g = (
        np.exp(-0.5 * ((co[:, 2] - nose_z_new) / 0.010) ** 2)
        * np.exp(-0.5 * (dx / 0.011) ** 2)
        * np.clip((-dy - 0.085) / 0.025, 0.0, 1.0)
    )
    co[:, 2] += 0.0010 * tip_g
    co[:, 1] += 0.0008 * tip_g

    # 2g. Flatten bulky lower lip protrusion (+1.6mm inward +Y) + soft smile corners
    mz_new = float(mouth[2]) + 0.0055
    lower_lip_g = (
        np.exp(-0.5 * ((co[:, 2] - (mz_new - 0.006)) / 0.009) ** 2)
        * np.exp(-0.5 * (dx / 0.017) ** 2)
        * np.clip((-dy - 0.068) / 0.024, 0.0, 1.0)
    )
    co[:, 1] += 0.0016 * lower_lip_g
    corner_lift = (
        np.exp(-0.5 * ((np.abs(dx) - 0.020) / 0.009) ** 2)
        * np.exp(-0.5 * ((co[:, 2] - mz_new) / 0.009) ** 2)
        * front_w
    )
    co[:, 2] += 0.0009 * corner_lift

    # Extra gentle smoothing pass around mouth corners to clear tiny residual shadow crease
    mc_w = (
        np.clip((0.026 - np.abs(dx)) / 0.008, 0.0, 1.0)
        * np.clip((0.010 - np.abs(co[:, 2] - mz_new)) / 0.004, 0.0, 1.0)
        * np.clip((front_w - 0.50) / 0.30, 0.0, 1.0)
    )
    mc_idx = np.where(mc_w > 0.08)[0]
    if len(mc_idx) > 0:
        mc_set = set(int(i) for i in mc_idx)
        bm_mc = bmesh.new()
        bm_mc.from_mesh(obj.data)
        bm_mc.verts.ensure_lookup_table()
        mc_adj = {}
        for vi in mc_set:
            v = bm_mc.verts[vi]
            nbs = [e.other_vert(v).index for e in v.link_edges]
            if nbs:
                mc_adj[vi] = nbs
        bm_mc.free()
        co_mc = co.copy()
        for vi, nbs in mc_adj.items():
            w = float(mc_w[vi]) * 0.48
            co_mc[vi] = co[vi] * (1.0 - w) + co[nbs].mean(axis=0) * w
        co = co_mc

    # 2h. Gently tuck back protruding lower rim of thick raw sculpted bangs (+2.8mm inward +Y)
    # so airy alpha-feathered hair cards form the soft delicate bang edge without blocking her eye corner!
    dark_bang_w = np.clip((0.30 - v_lum) / 0.14, 0.0, 1.0)
    bang_tuck_m = (
        dark_bang_w
        * np.clip((-dy - 0.098) / 0.008, 0.0, 1.0)
        * np.exp(-0.5 * ((co[:, 2] - 1.574) / 0.016) ** 2)
        * np.exp(-0.5 * ((co[:, 0] + 0.018) / 0.026) ** 2)
    )
    co[:, 1] += 0.0028 * bang_tuck_m

    # 2i. Lush fuller rounded side hair silhouette (smooth ramp, zero hairline cracks!)
    hair_w = np.clip((0.35 - v_lum) / 0.14, 0.0, 1.0)
    face_protect = 1.0 - (
        np.clip((0.056 - np.abs(dx)) / 0.016, 0.0, 1.0)
        * np.clip((1.600 - co[:, 2]) / 0.025, 0.0, 1.0)
        * np.clip((-dy - 0.055) / 0.025, 0.0, 1.0)
    )
    head_c = np.array([eye_mid_x, -0.005, 1.565], dtype=np.float32)
    rad_v = co - head_c
    rad_len = np.linalg.norm(rad_v, axis=1, keepdims=True)
    rad_dir = rad_v / np.maximum(rad_len, 1e-4)
    side_vol_m = (
        np.clip((co[:, 2] - 1.515) / 0.045, 0.0, 1.0)
        * np.clip((rad_len[:, 0] - 0.058) / 0.028, 0.0, 1.0)
        * np.exp(-0.5 * ((co[:, 2] - 1.585) / 0.058) ** 2)
        * hair_w
        * face_protect
    )
    co[:, 0] += rad_dir[:, 0] * (0.0045 * side_vol_m)

    obj.data.vertices.foreach_set("co", co.ravel())
    obj.data.update()

    # Re-measure exact post-sculpt 3D landmarks & log target ratios!
    eye_r2, eye_l2, nose2, mouth2, skin_rgb2 = _measure_face_landmarks(obj, co, px0, W, H)
    mid3 = 0.5 * (eye_r2 + eye_l2)
    iod_3d = float(np.hypot(eye_l2[0] - eye_r2[0], eye_l2[2] - eye_r2[2]))
    fm = (np.abs(co[:, 0]) < 0.015) & (co[:, 1] < -0.062) & (co[:, 2] > 1.43) & (co[:, 2] < 1.50)
    chin_z = float(co[fm, 2].min()) if fm.any() else 1.460
    hm_top = (co[:, 2] > 1.44) & (co[:, 2] < 1.68)
    head_top_z = float(co[hm_top, 2].max())
    hwm = (np.abs(co[:, 2] - mid3[2]) < 0.012) & (co[:, 1] < 0.025)
    hair_w_3d = float(co[hwm, 0].max() - co[hwm, 0].min()) if hwm.any() else 0.195
    print(f"[FACE] Post-sculpt EYE_R={tuple(round(float(v),4) for v in eye_r2)} EYE_L={tuple(round(float(v),4) for v in eye_l2)} NOSE={tuple(round(float(v),4) for v in nose2)} MOUTH={tuple(round(float(v),4) for v in mouth2)} CHIN_Z={chin_z:.4f}")
    print(f"[FACE] Post ratios: eye_to_mouth/IOD={(mid3[2]-mouth2[2])/iod_3d:.3f} (target 0.88-0.92), eye_to_chin/IOD={(mid3[2]-chin_z)/iod_3d:.3f} (target 1.32-1.36), HEAD_H/HAIR_W={(head_top_z-chin_z)/max(0.05,hair_w_3d):.3f} (target 1.08-1.11)")

    # --- 3. Load 1024x1024 Unobstructed Face Texture Reference (top-down PIL order) ---
    ref_img = bpy.data.images.load(FACE_TEX_REF_PATH, check_existing=False)
    ref_img.colorspace_settings.name = "Non-Color"
    rw, rh = ref_img.size[0], ref_img.size[1]
    ref_arr = np.empty(rw * rh * 4, dtype=np.float32)
    ref_img.pixels.foreach_get(ref_arr)
    ref_arr = np.flipud(ref_arr.reshape((rh, rw, 4))[:, :, :3]).copy()
    bpy.data.images.remove(ref_img)

    # Landmark-pinned projection: cap projected IOD <= 60.0mm (exact ref IOD/face_w ~ 0.573!),
    # keeping eyes 1:1 circular & smoothly mapped to compact lower-face vertical scale below eyes!
    mouth_dist_3d = float(mid3[2] - mouth2[2])
    ref_mid = np.array([0.5 * (REF_EYE_R[0] + REF_EYE_L[0]), 0.5 * (REF_EYE_R[1] + REF_EYE_L[1])], dtype=np.float32)
    target_iod_proj = iod_3d
    sx = ref_iod / max(0.02, target_iod_proj)
    sz_lower = (float(REF_MOUTH[1]) - ref_mid[1]) / max(0.02, mouth_dist_3d)
    ang_3d = math.atan2(float(eye_l2[2] - eye_r2[2]), float(eye_l2[0] - eye_r2[0]))
    cos_a, sin_a = math.cos(-ang_3d), math.sin(-ang_3d)
    print(f"[FACE] Landmark-pinned fit: iod_3d={iod_3d*1000:.2f}mm -> proj_iod={target_iod_proj*1000:.2f}mm, sx={sx:.1f} px/m, sz_lower={sz_lower:.1f} px/m, roll={math.degrees(ang_3d):+.2f} deg")

    # Color-match ref skin tone gently to Tifa's neck/cheek tone
    nm_mask = (np.abs(co[l_vi, 0]) < 0.036) & (co[l_vi, 2] > 1.425) & (co[l_vi, 2] < 1.455) & (co[l_vi, 1] < -0.025)
    ixn = np.clip((l_uv[nm_mask, 0] * (W - 1)).astype(np.int32), 0, W - 1)
    iyn = np.clip((l_uv[nm_mask, 1] * (H - 1)).astype(np.int32), 0, H - 1)
    rn = px0[iyn, ixn, :3]
    ln = rn[:, 0] * 0.299 + rn[:, 1] * 0.587 + rn[:, 2] * 0.114
    neck_rgb = np.median(rn[ln > 0.45], axis=0) if (ln > 0.45).sum() > 20 else skin_rgb2
    target_skin = 0.45 * skin_rgb2 + 0.25 * neck_rgb + 0.30 * REF_SKIN_RGB
    skin_gain = np.clip(target_skin / np.maximum(REF_SKIN_RGB, 0.05), 0.85, 1.12)
    print(f"[FACE] Skin match: model_cheek={skin_rgb2.round(3)} neck={neck_rgb.round(3)} ref={REF_SKIN_RGB.round(3)} -> gain={skin_gain.round(3)}")

    px1 = None
    if img1 is not None and img1.size[0] == W and img1.size[1] == H:
        px1 = np.empty(W * H * 4, dtype=np.float32)
        img1.pixels.foreach_get(px1)
        px1 = px1.reshape((H, W, 4))

    px2 = None
    if img2 is not None and img2.size[0] == W and img2.size[1] == H:
        px2 = np.empty(W * H * 4, dtype=np.float32)
        img2.pixels.foreach_get(px2)
        px2 = px2.reshape((H, W, 4))

    tex_out = px0[:, :, :3].copy()
    norm_out = px2[:, :, :3].copy() if px2 is not None else None

    # --- 4. Layer 1: High-Frequency 3D-Flow Fine Hair Strand Micro-Detail (Albedo/MR/Normal) ---
    _paint_fine_hair_microdetail(obj, co, uv_data, tex_out, px1, norm_out, W, H, mid3, float(mouth2[2]))

    # --- 5. Opaque Landmark-Pinned Inner-Face Projection + Normal Flattening + Roughness Polish ---
    # Use symmetric closer-set eye centers for projection boxes & lash/iris polish!
    proj_half_iod = 0.5 * target_iod_proj
    er_rel_x = -proj_half_iod
    el_rel_x =  proj_half_iod
    updated = 0
    for poly in obj.data.polygons:
        if poly.normal.y > -0.22:
            continue
        li = poly.loop_indices
        if len(li) != 3:
            continue
        pts = co[np.array([obj.data.loops[k].vertex_index for k in li])]
        cx_t, cy_t, cz_t = float(pts[:, 0].mean()), float(pts[:, 1].mean()), float(pts[:, 2].mean())
        if (
            cy_t > -0.042
            or abs(cx_t - mid3[0]) > 0.076
            or cz_t < mouth2[2] - 0.056
            or cz_t > mid3[2] + 0.068
        ):
            continue

        uvs = np.array([uv_data[k].uv[:] for k in li], dtype=np.float32)
        u0 = max(0, int(math.floor(uvs[:, 0].min() * (W - 1))))
        u1 = min(W - 1, int(math.ceil(uvs[:, 0].max() * (W - 1))))
        v0 = max(0, int(math.floor(uvs[:, 1].min() * (H - 1))))
        v1 = min(H - 1, int(math.ceil(uvs[:, 1].max() * (H - 1))))
        if u1 - u0 > 260 or v1 - v0 > 260 or u1 < u0 or v1 < v0:
            continue

        p0 = uvs[0] * np.array([W - 1, H - 1])
        p1 = uvs[1] * np.array([W - 1, H - 1])
        p2 = uvs[2] * np.array([W - 1, H - 1])
        denom = (p1[1] - p2[1]) * (p0[0] - p2[0]) + (p2[0] - p1[0]) * (p0[1] - p2[1])
        if abs(denom) < 1e-4:
            continue
        xs = np.arange(u0, u1 + 1, dtype=np.float32)[None, :]
        ys = np.arange(v0, v1 + 1, dtype=np.float32)[:, None]
        w0 = ((p1[1] - p2[1]) * (xs - p2[0]) + (p2[0] - p1[0]) * (ys - p2[1])) / denom
        w1 = ((p2[1] - p0[1]) * (xs - p2[0]) + (p0[0] - p2[0]) * (ys - p2[1])) / denom
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -0.02) & (w1 >= -0.02) & (w2 >= -0.02)
        if not inside.any():
            continue

        iy_i, ix_i = np.where(inside)
        b0, b1, b2 = w0[iy_i, ix_i], w1[iy_i, ix_i], w2[iy_i, ix_i]
        px_x = b0 * pts[0, 0] + b1 * pts[1, 0] + b2 * pts[2, 0]
        px_y = b0 * pts[0, 1] + b1 * pts[1, 1] + b2 * pts[2, 1]
        px_z = b0 * pts[0, 2] + b1 * pts[1, 2] + b2 * pts[2, 2]

        ty = v0 + iy_i
        tx = u0 + ix_i
        orig = tex_out[ty, tx]
        lum_o = orig[:, 0] * 0.299 + orig[:, 1] * 0.587 + orig[:, 2] * 0.114
        red_do = orig[:, 0] - 0.5 * (orig[:, 1] + orig[:, 2])

        # Protect sculpted 3D bangs & dark hairline cleanly
        is_bangs_geom = (px_y < -0.095) & (lum_o < 0.30)
        in_eye_socket = (
            (np.abs(px_x - (mid3[0] + er_rel_x)) < 0.024) | (np.abs(px_x - (mid3[0] + el_rel_x)) < 0.024)
        ) & (px_z > mid3[2] - 0.017) & (px_z < mid3[2] + 0.020) & (px_y > -0.095)
        near_hairline = (px_z > mid3[2] + 0.028) | (np.abs(px_x - mid3[0]) > 0.052)
        is_hair_orig = np.where(near_hairline, lum_o < 0.30, (lum_o < 0.22) & (red_do < 0.08)) & (~in_eye_socket)
        protect_hair = np.where(is_bangs_geom | is_hair_orig, 0.0, 1.0)
        soft_skin_ramp = np.where(
            in_eye_socket,
            1.0,
            np.where(near_hairline, np.clip((lum_o - 0.30) / 0.14, 0.0, 1.0), np.clip((lum_o - 0.18) / 0.12, 0.0, 1.0)),
        )
        bangs_mask = protect_hair * np.where(px_y < -0.095, np.clip((lum_o - 0.26) / 0.14, 0.0, 1.0), soft_skin_ramp)

        rx0 = px_x - mid3[0]
        rz0 = px_z - mid3[2]
        xr = rx0 * cos_a - rz0 * sin_a
        zr = rx0 * sin_a + rz0 * cos_a

        # Landmark-pinned vertical mapping: 1:1 circular irises at eye line (zr >= -0.010)
        # blending smoothly into sz_lower below eyes (zr <= -0.024) so mouth/chin hit dead-on!
        t_low = np.clip((-zr - 0.010) / 0.014, 0.0, 1.0)
        t_low = t_low * t_low * (3.0 - 2.0 * t_low)
        sz_eff = sx * (1.0 - t_low) + sz_lower * t_low

        # Keep natural luminous iris size (0.96 scale inside closer-set socket box!)
        u_ref = ref_mid[0] + xr * sx
        v_ref = ref_mid[1] - zr * sz_eff
        for ex_c, ref_ex in ((er_rel_x, REF_EYE_R[0]), (el_rel_x, REF_EYE_L[0])):
            d_ex = np.sqrt(((xr - ex_c) / 0.018) ** 2 + (zr / 0.012) ** 2)
            ew = np.clip((1.0 - d_ex) / 0.40, 0.0, 1.0)
            ew = ew * ew * (3.0 - 2.0 * ew)
            u_ref = u_ref + (ref_ex + (u_ref - ref_ex) * 0.96 - u_ref) * ew
            v_ref = v_ref + (ref_mid[1] + (v_ref - ref_mid[1]) * 0.96 - v_ref) * ew

        ref_rgb = _bilinear_sample(ref_arr, u_ref, v_ref)
        ref_lum = ref_rgb[:, 0] * 0.299 + ref_rgb[:, 1] * 0.587 + ref_rgb[:, 2] * 0.114
        ref_rd = ref_rgb[:, 0] - 0.5 * (ref_rgb[:, 1] + ref_rgb[:, 2])
        is_feature = np.clip((ref_rd - 0.09) / 0.09, 0.0, 1.0) + np.clip((0.40 - ref_lum) / 0.20, 0.0, 1.0)
        gain_w = np.clip(1.0 - is_feature, 0.0, 1.0)[:, None]
        ref_matched = np.clip(ref_rgb * (1.0 + (skin_gain[None, :] - 1.0) * gain_w), 0.0, 1.0)

        # Warm glossy peachy-rose smile lips
        lip_zone = np.exp(-0.5 * ((xr / 0.019) ** 2 + ((px_z - mouth2[2]) / 0.0085) ** 2))
        lip_boost = np.clip((ref_rd - 0.09) / 0.10, 0.0, 1.0) * lip_zone * 0.30
        ref_matched = np.clip(
            ref_matched * (1.0 - lip_boost[:, None]) + np.array([0.89, 0.45, 0.40], dtype=np.float32) * lip_boost[:, None],
            0.0,
            1.0,
        )
        # Razor-sharp dark brown-black upper/lower eyelashes, deep velvety burgundy-ruby irises & eyebrows!
        eye_box = ((np.abs(xr - er_rel_x) < 0.019) | (np.abs(xr - el_rel_x) < 0.019)) & (np.abs(zr) < 0.013)
        brow_box = ((np.abs(xr - er_rel_x) < 0.021) | (np.abs(xr - el_rel_x) < 0.021)) & (zr > 0.010) & (zr < 0.024)
        lash_dark = eye_box & (ref_lum < 0.30) & (ref_rd < 0.16)
        iris_ruby = eye_box & (ref_rd >= 0.16) & (ref_lum <= 0.55)
        brow_dark = brow_box & (ref_lum < 0.42)
        ref_matched[lash_dark] = ref_matched[lash_dark] * 0.45
        ref_matched[iris_ruby] = ref_matched[iris_ruby] * 0.84
        ref_matched[brow_dark] = ref_matched[brow_dark] * 0.78

        # Soft warm peach cheek blush
        blush_l = np.exp(-0.5 * (((xr - 0.034) / 0.016) ** 2 + ((zr + 0.022) / 0.013) ** 2))
        blush_r = np.exp(-0.5 * (((xr + 0.034) / 0.016) ** 2 + ((zr + 0.022) / 0.013) ** 2))
        blush_w = np.maximum(blush_l, blush_r) * np.clip((ref_lum - 0.48) / 0.18, 0.0, 1.0) * 0.14
        ref_matched = np.clip(
            ref_matched * (1.0 - blush_w[:, None]) + np.array([0.94, 0.57, 0.49], dtype=np.float32) * blush_w[:, None],
            0.0,
            1.0,
        )

        # Normalized ellipse around inner face (opaque blend = 1.00 across core)
        ex = xr / 0.058
        ez = (zr + 0.012) / 0.068
        er = np.sqrt(ex * ex + ez * ez)
        t_feath = np.clip((1.05 - er) / 0.33, 0.0, 1.0)
        blend = t_feath * t_feath * (3.0 - 2.0 * t_feath)
        is_ref_bg = (ref_lum > 0.96) & (np.abs(u_ref - ref_mid[0]) > 140.0)
        is_ref_hair = (v_ref < 320.0) & (ref_lum < 0.30)
        blend = blend * bangs_mask * (~is_ref_bg) * (~is_ref_hair)
        front_fade = np.clip((-float(poly.normal.y) - 0.22) / 0.35, 0.0, 1.0)
        blend = blend * np.where(er < 0.72, np.maximum(0.92, front_fade), front_fade)

        tex_out[ty, tx] = orig * (1.0 - blend[:, None]) + ref_matched * blend[:, None]

        # Flatten Image_2 (Normal map) over inner face + strong 0.96 across lip/philtrum (ZERO mustache crease!)
        if norm_out is not None:
            nose_d = np.sqrt((xr / 0.014) ** 2 + ((zr + 0.032) / 0.018) ** 2)
            nose_keep = np.exp(-0.5 * nose_d * nose_d) * 0.55
            lip_flat_d = np.sqrt((xr / 0.026) ** 2 + ((px_z - mouth2[2]) / 0.014) ** 2)
            lip_flat_w = np.clip(1.0 - lip_flat_d, 0.0, 1.0) * 0.96
            flat_w = np.maximum(np.clip(blend * 0.90 * (1.0 - nose_keep), 0.0, 0.90), lip_flat_w * bangs_mask)
            flat_n = np.array([0.5, 0.5, 1.0], dtype=np.float32)
            norm_out[ty, tx] = norm_out[ty, tx] * (1.0 - flat_w[:, None]) + flat_n * flat_w[:, None]

        # Polish Image_1 (Roughness G channel): cornea 0.06, glossy lips 0.20, satin skin 0.42
        if px1 is not None:
            d_er = np.sqrt(((px_x - (mid3[0] + er_rel_x)) / 0.014) ** 2 + ((px_z - mid3[2]) / 0.009) ** 2)
            d_el = np.sqrt(((px_x - (mid3[0] + el_rel_x)) / 0.014) ** 2 + ((px_z - mid3[2]) / 0.009) ** 2)
            eye_spec = np.maximum(np.clip(1.05 - d_er * 1.15, 0.0, 1.0), np.clip(1.05 - d_el * 1.15, 0.0, 1.0)) * bangs_mask
            lip_m = np.exp(-0.5 * ((xr / 0.020) ** 2 + ((px_z - mouth2[2]) / 0.0085) ** 2))
            lip_spec = np.clip((ref_rd - 0.12) / 0.12, 0.0, 1.0) * lip_m * bangs_mask
            r_cur = px1[ty, tx, 1]
            r_cur = r_cur * (1.0 - blend * 0.75) + 0.42 * (blend * 0.75)
            r_cur = r_cur * (1.0 - lip_spec * 0.85) + 0.20 * (lip_spec * 0.85)
            r_cur = r_cur * (1.0 - eye_spec * 0.90) + 0.06 * (eye_spec * 0.90)
            px1[ty, tx, 1] = np.clip(r_cur, 0.05, 0.95)
        updated += 1

    print(f"[FACE] Projected landmark-pinned FF7R face texture + flattened normals onto {updated:,} face triangles.")

    # Write refined 4K PNGs and load as BRAND-NEW packed Blender images
    tex_dir = os.path.join(OUT_DIR, "textures")
    os.makedirs(tex_dir, exist_ok=True)

    def replace_mat_image(old_img, out_png, pixels_f32, colorspace):
        tmp = bpy.data.images.new("_tmp_save", width=W, height=H, alpha=True)
        tmp.colorspace_settings.name = colorspace
        tmp.pixels.foreach_set(pixels_f32.ravel())
        tmp.filepath_raw = out_png
        tmp.file_format = "PNG"
        tmp.save()
        bpy.data.images.remove(tmp)
        new_img = bpy.data.images.load(out_png, check_existing=False)
        new_img.colorspace_settings.name = colorspace
        new_img.pack()
        for mat in bpy.data.materials:
            if not mat or not mat.use_nodes:
                continue
            for node in mat.node_tree.nodes:
                if node.type == "TEX_IMAGE" and node.image == old_img:
                    node.image = new_img
        return new_img

    px0[:, :, :3] = tex_out
    alb_path = os.path.join(tex_dir, "tifa_refined_albedo.png")
    replace_mat_image(img0, alb_path, px0, "sRGB")

    if px1 is not None:
        mr_path = os.path.join(tex_dir, "tifa_refined_mr.png")
        replace_mat_image(img1, mr_path, px1, "Non-Color")

    if px2 is not None and norm_out is not None:
        px2[:, :, :3] = norm_out
        nrm_path = os.path.join(tex_dir, "tifa_refined_normal.png")
        replace_mat_image(img2, nrm_path, px2, "Non-Color")

    print(f"[FACE] Saved, wired & packed refined 4K albedo/MR/normal textures to {tex_dir}")


# ---------------------------------------------------------------------------
# 4b. AAA Procedural Alpha-Feathered Multi-Strand Anime Hair Cards (Tifa_HairCards)
# ---------------------------------------------------------------------------
def _generate_haircard_textures(tex_dir):
    """Generate crisp 1024x1024 RGBA albedo, MR (roughness G), and cylindrical strand normal textures."""
    os.makedirs(tex_dir, exist_ok=True)
    S = 1024
    u = np.linspace(0.0, 1.0, S, dtype=np.float32)[None, :]      # width across card
    # Blender row 0 = v=0 (root anchored at scalp), row S-1 = v=1 (feathered wispy tips)
    v = np.linspace(0.0, 1.0, S, dtype=np.float32)[:, None]

    rng = np.random.default_rng(707)
    n_strands = 54
    alpha = np.zeros((S, S), dtype=np.float32)
    alb_r = np.zeros((S, S), dtype=np.float32)
    alb_g = np.zeros((S, S), dtype=np.float32)
    alb_b = np.zeros((S, S), dtype=np.float32)
    rough = np.full((S, S), 0.44, dtype=np.float32)
    nrm_x = np.full((S, S), 0.50, dtype=np.float32)

    # Dark espresso base (sRGB) matching deepened Tifa_Mesh hair
    base_colors = [
        (0.115, 0.082, 0.068),
        (0.145, 0.104, 0.084),
        (0.088, 0.062, 0.052),
        (0.168, 0.122, 0.098),
    ]

    for i in range(n_strands):
        # Distribute evenly with subtle jitter, slightly denser in center
        uc = 0.08 + 0.84 * (i / max(1, n_strands - 1)) + float(rng.uniform(-0.012, 0.012))
        edge_d = abs(uc - 0.5) * 2.0  # 0 at center, 1 at outer card edges
        # Graceful staggered strand lengths: center longer, outer wispy edges shorter & airy!
        tip_len = float(np.clip(0.97 - 0.28 * (edge_d ** 1.4) - rng.uniform(0.0, 0.22), 0.56, 0.99))
        # Subtle organic S-wave curvature converging gently toward tip
        sway_amp = float(rng.uniform(-0.022, 0.022))
        sway_ph = float(rng.uniform(0.0, 2.0 * math.pi))
        pinch = 1.0 - 0.28 * (v ** 1.3)
        center = 0.5 + (uc - 0.5) * pinch + sway_amp * np.sin(v * math.pi * 1.4 + sway_ph) * (0.2 + 0.8 * v)

        half_w = float(rng.uniform(0.0085, 0.0145)) * np.clip(1.0 - (v / tip_len) ** 2.2, 0.0, 1.0)
        dist = np.abs(u - center)
        prof = np.clip(1.0 - dist / np.maximum(half_w, 1e-4), 0.0, 1.0)
        # Soft anti-aliased strand alpha + smooth root fade-in
        root_fade = np.clip(v / 0.07, 0.0, 1.0)
        tip_fade = np.clip((tip_len - v) / 0.14, 0.0, 1.0)
        s_alpha = (prof ** 0.70) * root_fade * (tip_fade ** 0.55)

        bc = base_colors[i % len(base_colors)]
        shade = 0.86 + 0.28 * prof  # brighter cylindrical center highlight!
        # Subtle silky highlight band near v ~ 0.32..0.48
        hi_band = 1.0 + 0.10 * np.exp(-0.5 * ((v - 0.38) / 0.14) ** 2) * prof
        sr = np.clip(bc[0] * shade * hi_band, 0.0, 1.0)
        sg = np.clip(bc[1] * shade * hi_band, 0.0, 1.0)
        sb = np.clip(bc[2] * shade * hi_band, 0.0, 1.0)

        # Cylindrical normal ridge across each individual hair fiber
        s_nx = np.clip(0.5 + 0.16 * np.clip((u - center) / np.maximum(half_w, 1e-4), -1.0, 1.0), 0.25, 0.75)
        s_rough = np.clip(0.50 - 0.14 * prof, 0.36, 0.52)

        # Blend where this strand sits visibly on top
        take = s_alpha > alpha
        alpha = np.maximum(alpha, s_alpha)
        alb_r = np.where(take, sr, alb_r)
        alb_g = np.where(take, sg, alb_g)
        alb_b = np.where(take, sb, alb_b)
        rough = np.where(take, s_rough, rough)
        nrm_x = np.where(take, s_nx, nrm_x)

    # Slight extra root fullness so bangs anchor cleanly into scalp
    alb_rgba = np.stack([alb_r, alb_g, alb_b, np.clip(alpha, 0.0, 1.0)], axis=-1).astype(np.float32)
    mr_rgba = np.stack([np.ones((S, S), dtype=np.float32), rough, np.zeros((S, S), dtype=np.float32), np.ones((S, S), dtype=np.float32)], axis=-1).astype(np.float32)
    nrm_rgba = np.stack([nrm_x, np.full((S, S), 0.50, dtype=np.float32), np.full((S, S), 0.92, dtype=np.float32), np.ones((S, S), dtype=np.float32)], axis=-1).astype(np.float32)

    def _save_and_pack(name, arr, colorspace):
        out_p = os.path.join(tex_dir, name)
        tmp = bpy.data.images.new("_tmp_hc", width=S, height=S, alpha=True)
        tmp.colorspace_settings.name = colorspace
        tmp.pixels.foreach_set(arr.ravel())
        tmp.filepath_raw = out_p
        tmp.file_format = "PNG"
        tmp.save()
        bpy.data.images.remove(tmp)
        loaded = bpy.data.images.load(out_p, check_existing=False)
        loaded.colorspace_settings.name = colorspace
        loaded.pack()
        return loaded

    img_alb = _save_and_pack("tifa_haircard_albedo.png", alb_rgba, "sRGB")
    img_mr = _save_and_pack("tifa_haircard_mr.png", mr_rgba, "Non-Color")
    img_nrm = _save_and_pack("tifa_haircard_normal.png", nrm_rgba, "Non-Color")
    print(f"[HAIR-L2] Generated & packed 1024x1024 alpha-feathered hair-card textures in {tex_dir}")
    return img_alb, img_mr, img_nrm


def create_feathered_hair_cards(mesh_obj, arm_obj, col_char):
    """
    Layer 2: Create ~42 curved UV-mapped alpha-feathered multi-strand anime hair cards
    (18 wispy diagonal bangs, 12 side-cheek framing locks strictly outside eye sockets,
    12 crown/temple/back silhouette soft-layer cards).
    Anchored smoothly onto Tifa_Mesh via closest_point_on_mesh so ZERO z-fighting or floating stubs.
    """
    tex_dir = os.path.join(OUT_DIR, "textures")
    img_alb, img_mr, img_nrm = _generate_haircard_textures(tex_dir)

    mat = bpy.data.materials.new("Mat_Tifa_HairCards")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out_n = nt.nodes.new("ShaderNodeOutputMaterial")
    out_n.location = (450, 0)
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (120, 0)
    bsdf.inputs["Specular IOR Level"].default_value = 0.42
    if "Coat Weight" in bsdf.inputs:
        bsdf.inputs["Coat Weight"].default_value = 0.0
    nt.links.new(bsdf.outputs["BSDF"], out_n.inputs["Surface"])

    t_alb = nt.nodes.new("ShaderNodeTexImage")
    t_alb.image = img_alb
    t_alb.location = (-360, 220)
    nt.links.new(t_alb.outputs["Color"], bsdf.inputs["Base Color"])
    nt.links.new(t_alb.outputs["Alpha"], bsdf.inputs["Alpha"])

    t_mr = nt.nodes.new("ShaderNodeTexImage")
    t_mr.image = img_mr
    t_mr.location = (-360, -40)
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    sep.location = (-100, -40)
    nt.links.new(t_mr.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])

    t_nrm = nt.nodes.new("ShaderNodeTexImage")
    t_nrm.image = img_nrm
    t_nrm.location = (-360, -300)
    nrm_node = nt.nodes.new("ShaderNodeNormalMap")
    nrm_node.location = (-100, -300)
    nrm_node.inputs["Strength"].default_value = 0.75
    nt.links.new(t_nrm.outputs["Color"], nrm_node.inputs["Color"])
    nt.links.new(nrm_node.outputs["Normal"], bsdf.inputs["Normal"])

    if hasattr(mat, "blend_method"):
        mat.blend_method = "HASHED"
    if hasattr(mat, "surface_render_method"):
        mat.surface_render_method = "DITHERED"

    # Helper to snap control point onto outer surface of Tifa_Mesh + outward offset
    bpy.context.view_layer.update()
    def hug(pt, out_off=0.0028, prefer_dir=None):
        ok, loc, nrm, _ = mesh_obj.closest_point_on_mesh(Vector(pt))
        if ok:
            n = Vector(nrm)
            if prefer_dir is not None and n.dot(prefer_dir) < 0:
                n = -n
            # Blend target direction smoothly so cards hug without snapping sharply around creases
            if prefer_dir is not None:
                n = (n * 0.55 + prefer_dir.normalized() * 0.45).normalized()
            return loc + n * out_off
        return Vector(pt)

    # Card spec: (p0, p1, p2, p3, width_root, width_tip, out_off, pref_out_vec)
    cards = []
    # --- A. 18 Layered Diagonal Wispy Bangs (sweeping from part +X across forehead toward -X brow/temple) ---
    front_dir = Vector((-0.08, -1.0, 0.14)).normalized()
    for i in range(18):
        f = i / 17.0
        # Vary root cleanly along diagonal hair part from (0.014, -0.092, 1.644) down-left to (-0.025, -0.098, 1.630)
        rx = 0.014 - 0.036 * (f ** 1.05) + (i % 3 - 1) * 0.0025
        rz = 1.644 - 0.014 * f + (i % 2) * 0.0025
        ry = -0.096 - 0.005 * (1.0 - abs(f - 0.5))
        # Feather diagonally down-left: airy peek-a-boo strands stop above brow/eye (NEVER block pupils!)
        if i % 3 == 0:
            # Fine delicate airy tips framing upper brow line
            tx = rx - 0.024 - 0.016 * f
            tz = 1.576 - 0.018 * f
        elif i % 3 == 1:
            # Medium feathery wisps curving smoothly across forehead
            tx = rx - 0.032 - 0.018 * f
            tz = 1.568 - 0.022 * f
        else:
            # Outer longer wisps tapering toward viewer-left outer brow/temple
            tx = rx - 0.038 - 0.022 * f
            tz = 1.562 - 0.026 * f
        p0 = (rx, ry, rz)
        p1 = (rx * 0.65 + tx * 0.35, -0.114, rz * 0.68 + tz * 0.32 + 0.003)
        p2 = (rx * 0.25 + tx * 0.75, -0.112, rz * 0.28 + tz * 0.72)
        p3 = (tx, -0.096 - 0.006 * (1.0 - f), tz)
        off = 0.0020 + (i % 4) * 0.0010
        cards.append((p0, p1, p2, p3, 0.0105, 0.0145, off, front_dir))

    # --- B. 10 Tapered Face-Framing Side-Cheek Locks (strictly outside eye sockets & tucked inside silhouette!) ---
    for side in (-1.0, 1.0):
        s_dir = Vector((side * 0.45, -0.88, 0.04)).normalized()
        for j in range(5):
            g = j / 4.0
            rx = side * (0.064 + 0.015 * g)
            rz = 1.610 - 0.012 * g
            ry = -0.056 + 0.018 * g
            drop = 0.130 + 0.065 * g
            tx = side * (0.060 + 0.014 * g - 0.008 * (1.0 - g))
            tz = rz - drop
            p0 = (rx, ry, rz)
            p1 = (rx + side * 0.006, ry - 0.004, rz - drop * 0.32)
            p2 = (rx + side * 0.003, ry - 0.002, rz - drop * 0.68)
            p3 = (tx, ry + 0.008, tz)
            off = 0.0018 + (j % 3) * 0.0006
            cards.append((p0, p1, p2, p3, 0.011, 0.013, off, s_dir))

    # --- C. 10 Soft Crown & Back Hair Silhouette Cards (tight offsets, ZERO curtain sticking past ear!) ---
    crown_specs = [
        # Soft crown part halo feathers (4)
        (( 0.008, -0.072, 1.648), ( 0.036, -0.064, 1.632), ( 0.062, -0.046, 1.600), ( 0.074, -0.028, 1.560), 0.014, 0.016, 0.0018, Vector(( 0.6, -0.6, 0.5))),
        (( 0.012, -0.064, 1.651), ( 0.042, -0.054, 1.634), ( 0.068, -0.032, 1.598), ( 0.080, -0.012, 1.552), 0.014, 0.016, 0.0018, Vector(( 0.7, -0.4, 0.5))),
        (( 0.006, -0.073, 1.648), (-0.024, -0.068, 1.632), (-0.052, -0.054, 1.600), (-0.070, -0.038, 1.560), 0.014, 0.016, 0.0018, Vector((-0.6, -0.6, 0.5))),
        (( 0.002, -0.062, 1.652), (-0.032, -0.054, 1.634), (-0.064, -0.036, 1.596), (-0.078, -0.016, 1.550), 0.014, 0.016, 0.0018, Vector((-0.7, -0.4, 0.5))),
        # Shoulder-draping back hair soft feathery layers (6)
        ((-0.048,  0.055, 1.555), (-0.054,  0.072, 1.475), (-0.050,  0.088, 1.390), (-0.040,  0.092, 1.290), 0.020, 0.024, 0.0020, Vector((-0.3,  0.9, 0.0))),
        ((-0.016,  0.066, 1.558), (-0.018,  0.086, 1.472), (-0.016,  0.100, 1.380), (-0.012,  0.098, 1.260), 0.022, 0.026, 0.0022, Vector((-0.1,  1.0, 0.0))),
        (( 0.018,  0.066, 1.558), ( 0.020,  0.086, 1.472), ( 0.018,  0.100, 1.380), ( 0.014,  0.098, 1.260), 0.022, 0.026, 0.0022, Vector(( 0.1,  1.0, 0.0))),
        (( 0.050,  0.055, 1.555), ( 0.056,  0.072, 1.475), ( 0.052,  0.088, 1.390), ( 0.042,  0.092, 1.290), 0.020, 0.024, 0.0020, Vector(( 0.3,  0.9, 0.0))),
        ((-0.028,  0.072, 1.350), (-0.026,  0.092, 1.280), (-0.020,  0.095, 1.210), (-0.014,  0.090, 1.150), 0.022, 0.025, 0.0020, Vector((-0.2,  1.0, -0.1))),
        (( 0.028,  0.072, 1.350), ( 0.026,  0.092, 1.280), ( 0.020,  0.095, 1.210), ( 0.014,  0.090, 1.150), 0.022, 0.025, 0.0020, Vector(( 0.2,  1.0, -0.1))),
    ]
    cards.extend(crown_specs)

    bm = bmesh.new()
    uv_lay = bm.loops.layers.uv.new("UVMap")
    segs_v = 10
    cols_u = 2  # 3 verts across width for subtle 3D cross-sectional arch!

    for p0, p1, p2, p3, wr, wt, out_off, pref_out in cards:
        v0 = hug(p0, out_off * 0.7, pref_out)
        v1 = hug(p1, out_off, pref_out)
        v2 = hug(p2, out_off, pref_out)
        v3 = hug(p3, out_off * 0.85, pref_out)
        rows = []
        for s in range(segs_v + 1):
            tv = s / float(segs_v)
            u_b = 1.0 - tv
            pos = (u_b**3) * v0 + 3 * (u_b**2) * tv * v1 + 3 * u_b * (tv**2) * v2 + (tv**3) * v3
            tan = (
                3 * (u_b**2) * (v1 - v0)
                + 6 * u_b * tv * (v2 - v1)
                + 3 * (tv**2) * (v3 - v2)
            )
            tan = tan.normalized() if tan.length > 1e-5 else Vector((0, 0, -1))
            out_d = pref_out.normalized()
            side_d = tan.cross(out_d)
            if side_d.length < 1e-4:
                side_d = Vector((1, 0, 0))
            side_d.normalize()
            out_d = side_d.cross(tan).normalized()
            w_cur = wr * (1.0 - tv) + wt * tv
            row = []
            for c in range(cols_u + 1):
                tu = c / float(cols_u)  # 0..1 across width
                x_off = (tu - 0.5) * w_cur * 2.0
                # Gentle curved convex arch toward outward side for 3D volume from side angles
                arch = (1.0 - ((tu - 0.5) * 2.0) ** 2) * (w_cur * 0.16)
                vert = bm.verts.new(pos + side_d * x_off + out_d * arch)
                row.append((vert, tu, tv))
            rows.append(row)
        for s in range(segs_v):
            r0, r1 = rows[s], rows[s + 1]
            for c in range(cols_u):
                f = bm.faces.new((r0[c][0], r0[c + 1][0], r1[c + 1][0], r1[c][0]))
                for loop, (_, tu, tv) in zip(f.loops, (r0[c], r0[c + 1], r1[c + 1], r1[c])):
                    loop[uv_lay].uv = (tu, tv)

    hc_mesh = bpy.data.meshes.new("Tifa_HairCards")
    bm.to_mesh(hc_mesh)
    bm.free()
    hc_mesh.polygons.foreach_set("use_smooth", [True] * len(hc_mesh.polygons))
    hc_mesh.update()
    hc_mesh.materials.append(mat)

    hc_obj = bpy.data.objects.new("Tifa_HairCards", hc_mesh)
    col_char.objects.link(hc_obj)

    # Bind to Tifa_Armature: Head=1.0 for z>=1.46, smooth Head->HairBack1/2 (back) or Head->Chest (side/front) below!
    hc_obj.parent = arm_obj
    mod = hc_obj.modifiers.new("Armature", "ARMATURE")
    mod.object = arm_obj
    vg_head = hc_obj.vertex_groups.new(name="Head")
    vg_hb1 = hc_obj.vertex_groups.new(name="HairBack1")
    vg_hb2 = hc_obj.vertex_groups.new(name="HairBack2")
    vg_neck = hc_obj.vertex_groups.new(name="Neck")
    vg_chest = hc_obj.vertex_groups.new(name="Chest")

    for v in hc_mesh.vertices:
        p = v.co
        if p.z >= 1.46:
            vg_head.add([v.index], 1.0, "REPLACE")
        elif p.y > 0.045:
            # Back shoulder-draping feathered layers follow HairBack1/2 smoothly!
            if p.z >= 1.32:
                w1 = max(0.0, min(1.0, (1.46 - p.z) / 0.14))
                if 1.0 - w1 > 1e-4:
                    vg_head.add([v.index], 1.0 - w1, "REPLACE")
                if w1 > 1e-4:
                    vg_hb1.add([v.index], w1, "REPLACE")
            else:
                w2 = max(0.0, min(1.0, (1.32 - p.z) / 0.16))
                if 1.0 - w2 > 1e-4:
                    vg_hb1.add([v.index], 1.0 - w2, "REPLACE")
                if w2 > 1e-4:
                    vg_hb2.add([v.index], w2, "REPLACE")
        else:
            # Front/side lower tips blend subtly Head -> Neck/Chest
            t = max(0.0, min(1.0, (1.46 - p.z) / 0.12))
            if 1.0 - t > 1e-4:
                vg_head.add([v.index], 1.0 - t, "REPLACE")
            if t * 0.65 > 1e-4:
                vg_neck.add([v.index], t * 0.65, "REPLACE")
            if t * 0.35 > 1e-4:
                vg_chest.add([v.index], t * 0.35, "REPLACE")

    print(f"[HAIR-L2] Created Tifa_HairCards ({len(cards)} curved alpha-feathered cards, {len(hc_mesh.vertices):,} verts, {len(hc_mesh.polygons):,} quads).")
    return hc_obj


# ---------------------------------------------------------------------------
# 5. Studio Look-Dev Setup & Export
# ---------------------------------------------------------------------------
def setup_studio(col_studio, head_z):
    scene = bpy.context.scene
    bpy.ops.preferences.addon_enable(module="cycles")
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 48
    scene.cycles.use_denoising = False
    scene.cycles.transparent_max_bounces = 16
    scene.view_settings.view_transform = "AgX"
    try:
        scene.view_settings.look = "AgX - Base Contrast"
    except Exception:
        pass
    scene.view_settings.exposure = 0.02

    world = bpy.data.worlds.new("StudioWorld")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.055, 0.060, 0.075, 1.0)
        bg.inputs["Strength"].default_value = 0.80

    bpy.ops.mesh.primitive_cylinder_add(vertices=64, radius=3.5, depth=0.04, location=(0, 0, -0.02))
    floor = bpy.context.active_object
    floor.name = "Studio_Floor"
    fmat = bpy.data.materials.new("Mat_Studio_Floor")
    fmat.use_nodes = True
    bsdf = fmat.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = (0.08, 0.085, 0.10, 1.0)
        bsdf.inputs["Roughness"].default_value = 0.50
    floor.data.materials.append(fmat)
    for c in list(floor.users_collection):
        c.objects.unlink(floor)
    col_studio.objects.link(floor)

    def add_area(name, loc, target, energy, color, size):
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.color = color
        ld.size = size
        lo = bpy.data.objects.new(name, ld)
        lo.location = Vector(loc)
        lo.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        col_studio.objects.link(lo)

    add_area("KeyLight_Warm",   ( 1.4, -2.6, 2.05), (0, 0, 1.32), 145.0, (1.00, 0.96, 0.92), 2.5)
    add_area("FillLight_Cool",  (-1.8, -2.2, 1.65), (0, 0, 1.30),  88.0, (0.94, 0.96, 1.00), 2.8)
    add_area("BeautyFrontSoft", ( 0.0, -2.0, 1.56), (0, 0, 1.52),  28.0, (1.00, 0.97, 0.95), 1.8)
    add_area("RimLight_Left",   ( 1.6,  2.1, 2.10), (0, 0, 1.35), 140.0, (0.92, 0.95, 1.00), 1.6)
    add_area("RimLight_Right",  (-1.8,  1.9, 1.85), (0, 0, 1.15), 115.0, (1.00, 0.90, 0.84), 1.6)
    add_area("HairTopLight",    ( 0.0,  0.2, 2.55), (0, 0, head_z), 48.0, (1.00, 0.98, 0.95), 1.5)

    cd = bpy.data.cameras.new("StudioCamera")
    cd.lens = 56.0
    cam = bpy.data.objects.new("StudioCamera", cd)
    cam.location = Vector((0.68, -3.05, 1.04))
    cam.rotation_euler = (Vector((0, 0, 0.88)) - cam.location).to_track_quat("-Z", "Y").to_euler()
    col_studio.objects.link(cam)
    scene.camera = cam


def main():
    mesh_obj, col_char = import_and_normalize()
    resculpt_and_project_face(mesh_obj)
    arm_obj, meta = measure_and_build_armature(mesh_obj, col_char)
    skin_mesh_cleanly(mesh_obj, arm_obj, meta)
    hair_obj = create_feathered_hair_cards(mesh_obj, arm_obj, col_char)
    create_all_animations(arm_obj, meta["arm_elev_deg"])

    col_studio = bpy.data.collections.new("Studio_LookDev")
    bpy.context.scene.collection.children.link(col_studio)
    setup_studio(col_studio, meta["z_head_center"])

    # Validate mesh geometry before saving & GLB export (clears any degenerate face from remove_doubles)
    if mesh_obj.data.validate(clean_customdata=False):
        print("[RIG] Validated & cleaned degenerate mesh indices on Tifa_Mesh.")

    # Pack all PBR textures inside .blend
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH)
    print(f"[RIG] Saved Blender scene: {BLEND_PATH}")

    # Export clean GLB (ONLY Armature + Tifa_Mesh + Tifa_HairCards)
    bpy.ops.object.select_all(action="DESELECT")
    arm_obj.select_set(True)
    mesh_obj.select_set(True)
    if hair_obj is not None:
        hair_obj.select_set(True)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.export_scene.gltf(
        filepath=GLB_PATH,
        export_format="GLB",
        use_selection=True,
        export_yup=True,
        export_apply=False,
        export_materials="EXPORT",
        export_texcoords=True,
        export_normals=True,
        export_skins=True,
        export_all_influences=False,
        export_animations=True,
        export_animation_mode="ACTIONS",
        export_bake_animation=True,
        export_def_bones=False,
    )
    print(f"[RIG] Exported engine-ready GLB: {GLB_PATH} ({os.path.getsize(GLB_PATH)/1024/1024:.2f} MB)")


if __name__ == "__main__":
    main()
