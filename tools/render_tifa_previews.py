#!/usr/bin/env python3
"""
Render multi-angle & animation-pose verification previews from tifa_lockhart.blend.
Saves PNGs directly into the conversation artifact directory for inspection & display.
"""
import os
import bpy
import numpy as np
from mathutils import Vector

BLEND_PATH = "/Users/xminsky/git/vge/sandbox/assets/characters/tifa/tifa_lockhart.blend"
OUT_DIR = "/Users/xminsky/.gemini/antigravity/brain/4c561fcf-4ec7-4ee6-9d20-007cab3d3cee"

os.makedirs(OUT_DIR, exist_ok=True)


def aim_camera(cam, loc, target, lens=55.0):
    cam.location = Vector(loc)
    direction = Vector(target) - cam.location
    cam.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
    cam.data.lens = lens


def render_shot(scene, cam, path, rx, ry, samples=48):
    scene.camera = cam
    scene.render.resolution_x = rx
    scene.render.resolution_y = ry
    scene.render.resolution_percentage = 100
    scene.cycles.samples = samples
    scene.cycles.use_denoising = False
    scene.render.image_settings.file_format = "PNG"
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    print(f"[Render] Saved {path} ({rx}x{ry}, {samples} spp)")


def compose_grid_2x2(paths, out_path):
    """Combine 4 same-size PNGs into a 2x2 contact sheet using Blender's built-in image API."""
    imgs = [bpy.data.images.load(p, check_existing=False) for p in paths]
    w, h = imgs[0].size[0], imgs[0].size[1]
    sheet = bpy.data.images.new("PosesSheet", width=w * 2, height=h * 2, alpha=True)
    canvas = np.zeros((h * 2, w * 2, 4), dtype=np.float32)

    # Bottom-to-top in Blender pixels: row 1 = top, row 0 = bottom
    offsets = [(0, h), (w, h), (0, 0), (w, 0)]
    for img, (ox, oy) in zip(imgs, offsets):
        arr = np.array(img.pixels[:], dtype=np.float32).reshape((h, w, 4))
        canvas[oy:oy + h, ox:ox + w, :] = arr

    sheet.pixels[:] = canvas.ravel().tolist()
    sheet.filepath_raw = out_path
    sheet.file_format = "PNG"
    sheet.save()
    for img in imgs:
        bpy.data.images.remove(img)
    bpy.data.images.remove(sheet)
    print(f"[Render] Saved 2x2 pose sheet: {out_path}")


def main():
    bpy.ops.wm.open_mainfile(filepath=BLEND_PATH)
    bpy.ops.preferences.addon_enable(module="cycles")
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.use_denoising = False
    scene.cycles.transparent_max_bounces = 16

    cam = scene.camera
    arm = bpy.data.objects["Tifa_Armature"]
    arm.animation_data_create()

    def reset_arm():
        for pb in arm.pose.bones:
            pb.rotation_mode = "QUATERNION"
            pb.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
            pb.location = (0.0, 0.0, 0.0)

    # Ensure Stand frame 1
    reset_arm()
    arm.animation_data.action = bpy.data.actions["Stand"]
    scene.frame_set(1)
    bpy.context.view_layer.update()

    # 1. Full-body hero front/3-4 shot
    aim_camera(cam, (0.72, -3.10, 1.06), (0.0, 0.0, 0.89), lens=56.0)
    render_shot(scene, cam, os.path.join(OUT_DIR, "tifa_front_stand.png"), 720, 1024, samples=48)

    # 2. High-res portrait close-up (rest head alignment for exact 1:1 straight-on comparison!)
    reset_arm()
    arm.animation_data.action = None
    bpy.context.view_layer.update()
    aim_camera(cam, (0.01, -0.74, 1.548), (0.0, 0.0, 1.535), lens=78.0)
    face_path = os.path.join(OUT_DIR, "tifa_face_closeup.png")
    render_shot(scene, cam, face_path, 1024, 1024, samples=64)
    # Restore Stand frame 1
    arm.animation_data.action = bpy.data.actions["Stand"]
    scene.frame_set(1)
    bpy.context.view_layer.update()

    # 2b. Side-by-side comparison: User's target close-up (left, aspect-preserved) vs New 3D Render (right)
    ref_img_path = os.path.join(OUT_DIR, ".user_uploaded", "media_1798343845726_0ab20b96.jpg")
    if os.path.exists(ref_img_path):
        r_img = bpy.data.images.load(ref_img_path, check_existing=False)
        rw, rh = r_img.size[0], r_img.size[1]
        r_arr = np.array(r_img.pixels[:], dtype=np.float32).reshape((rh, rw, 4))
        # Center-crop horizontally to square (aspect-preserved!) before scaling to 512x512
        if rw > rh:
            x0 = (rw - rh) // 2
            r_crop = r_arr[:, x0:x0 + rh, :]
            r_sq = bpy.data.images.new("_RefSquare", width=rh, height=rh, alpha=True)
            r_sq.pixels[:] = r_crop.ravel().tolist()
            bpy.data.images.remove(r_img)
            r_img = r_sq
        elif rh > rw:
            y0 = (rh - rw) // 2
            r_crop = r_arr[y0:y0 + rw, :, :]
            r_sq = bpy.data.images.new("_RefSquare", width=rw, height=rw, alpha=True)
            r_sq.pixels[:] = r_crop.ravel().tolist()
            bpy.data.images.remove(r_img)
            r_img = r_sq
        f_img = bpy.data.images.load(face_path, check_existing=False)
        r_img.scale(512, 512)
        f_img.scale(512, 512)
        comp = bpy.data.images.new("FaceVsRef", width=1024, height=512, alpha=True)
        canvas = np.zeros((512, 1024, 4), dtype=np.float32)
        canvas[:, :512, :] = np.array(r_img.pixels[:], dtype=np.float32).reshape((512, 512, 4))
        canvas[:, 512:, :] = np.array(f_img.pixels[:], dtype=np.float32).reshape((512, 512, 4))
        comp.pixels[:] = canvas.ravel().tolist()
        vs_path = os.path.join(OUT_DIR, "tifa_face_vs_ref.png")
        comp.filepath_raw = vs_path
        comp.file_format = "PNG"
        comp.save()
        bpy.data.images.remove(r_img)
        bpy.data.images.remove(f_img)
        bpy.data.images.remove(comp)
        print(f"[Render] Saved side-by-side comparison: {vs_path}")

    # 3. Rear / 3-4 side shot (hair cascade, hair-tie, elbow guard, skirt, boots)
    aim_camera(cam, (1.85, 2.35, 1.18), (0.0, 0.04, 0.90), lens=54.0)
    render_shot(scene, cam, os.path.join(OUT_DIR, "tifa_back_side.png"), 720, 1024, samples=44)

    # 4. 4-Panel Skeletal Animation Pose Contact Sheet (matched to new IK apex frames!)
    pose_specs = [
        ("Run",                 5,  ( 1.95, -2.55, 1.10), (0.0,  0.0, 0.88), "tmp_pose_run.png"),
        ("Attack_Light3",       8,  ( 1.35, -2.95, 1.12), (0.0,  0.0, 0.92), "tmp_pose_kick.png"),
        ("Attack_Heavy_Thrust", 9,  ( 2.25, -2.15, 1.12), (0.0, -0.22, 0.90), "tmp_pose_thrust.png"),
        ("Block_Guard",        10,  ( 0.95, -2.60, 1.12), (0.0, -0.05, 0.92), "tmp_pose_guard.png"),
    ]
    pose_paths = []
    for act_name, frame, cam_loc, target, fname in pose_specs:
        reset_arm()
        arm.animation_data.action = bpy.data.actions[act_name]
        scene.frame_set(frame)
        bpy.context.view_layer.update()
        aim_camera(cam, cam_loc, target, lens=52.0)
        p = os.path.join(OUT_DIR, fname)
        render_shot(scene, cam, p, 512, 600, samples=32)
        pose_paths.append(p)

    sheet_path = os.path.join(OUT_DIR, "tifa_poses_sheet.png")
    compose_grid_2x2(pose_paths, sheet_path)
    for p in pose_paths:
        try:
            os.remove(p)
        except OSError:
            pass


if __name__ == "__main__":
    main()
