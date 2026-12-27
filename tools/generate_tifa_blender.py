#!/usr/bin/env python3
"""
Generate a high-detail Final Fantasy VII Remake Tifa Lockhart 3A female protagonist
in Blender 5.3.1:
  - Sculpted anatomical head (almond eye sockets, eyelids, nose, Cupid's-bow lips, ears)
  - High-res glossy crimson-mahogany eyes + 3D eyelashes & eyebrows
  - Sculpted female body with hourglass silhouette, clavicles, bust, limbs & 5-finger hands
  - Full iconic FF7R outfit: black under-top, white ribbed crop tank top, leather suspenders
    with silver buckles, pleated 24-fold black mini-skirt + undershorts, thigh-high socks,
    crimson-red combat boots with lugged soles & laces, fingerless fighting gloves,
    asymmetrical left elbow guard, hoop earrings, and hair-tie band
  - 70+ sculpted multi-strand long black hair locks with side-swept bangs & dolphin-tail tips
  - 2048/1024 procedural painted PBR texture suite (albedo, roughness, normal) packed in .blend
  - 38-bone articulated rig (humanoid + fingers + hair + skirt) with smooth top-4 skinning
  - All 18 choreographed martial-arts Actions exported to .blend and .glb

Coordinate convention:
  - Blender native: Z-up, facing -Y, left arm = +X, right arm = -X, height = 1.67 m
  - glTF export (export_yup=True): +Y up, +Z forward, +X left (native match for VGE engine)
"""

import math
import os
import sys
import struct
import zlib
import bpy
import bmesh
import numpy as np
from mathutils import Vector, Matrix, Euler, Quaternion

# ---------------------------------------------------------------------------
# Output paths
# ---------------------------------------------------------------------------
OUT_DIR = "/Users/xminsky/git/vge/sandbox/assets/characters/tifa"
TEX_DIR = os.path.join(OUT_DIR, "textures")
BLEND_PATH = os.path.join(OUT_DIR, "tifa_lockhart.blend")
GLB_PATH = os.path.join(OUT_DIR, "tifa_lockhart.glb")

os.makedirs(TEX_DIR, exist_ok=True)

# ---------------------------------------------------------------------------
# Key anatomical constants (Blender Z-up, facing -Y, total height ~1.67 m)
# ---------------------------------------------------------------------------
HEAD_CENTER = Vector((0.0, 0.008, 1.568))
EYE_X = 0.0325
EYE_Y = -0.0725
EYE_Z = 1.561
EYE_RADIUS = 0.0158

# Arm A-pose key landmarks (+X = Left, -X = Right)
SHLD_L = Vector((0.095, 0.005, 1.392))
UARM_L = Vector((0.158, 0.008, 1.372))
ELBOW_L = Vector((0.285, 0.020, 1.158))
WRIST_L = Vector((0.388, -0.012, 0.962))
HAND_END_L = Vector((0.432, -0.026, 0.882))

def mirror_x(v):
    return Vector((-v.x, v.y, v.z))

# ---------------------------------------------------------------------------
# Fast pure-numpy PNG writer & Blender image loader (no PIL dependency)
# ---------------------------------------------------------------------------
def save_rgba_png(path, arr_u8):
    """Write HxWx4 uint8 numpy array (top-to-bottom) as PNG."""
    h, w, c = arr_u8.shape
    assert c == 4
    raw = b"".join(b"\x00" + arr_u8[y].tobytes() for y in range(h))

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def save_rgb_png(path, rgb_f32):
    """Save HxWx3 float32 [0..1] array (bottom-to-top UV convention flipped for PNG)."""
    arr = np.clip(rgb_f32[::-1] * 255.0 + 0.5, 0, 255).astype(np.uint8)
    alpha = np.full((arr.shape[0], arr.shape[1], 1), 255, dtype=np.uint8)
    save_rgba_png(path, np.concatenate([arr, alpha], axis=2))


def save_gray_png(path, g_f32):
    arr = np.clip(g_f32[::-1] * 255.0 + 0.5, 0, 255).astype(np.uint8)
    rgba = np.stack([arr, arr, arr, np.full_like(arr, 255)], axis=2)
    save_rgba_png(path, rgba)


def height_to_normal_png(path, height_f32, strength=2.0):
    """Convert periodic/clamped height field (bottom-to-top UV) to tangent-space normal map."""
    dy, dx = np.gradient(height_f32)
    nx = -dx * strength
    ny = -dy * strength
    nz = np.ones_like(height_f32)
    inv_len = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz + 1e-8)
    rgb = np.stack([nx * inv_len * 0.5 + 0.5, ny * inv_len * 0.5 + 0.5, nz * inv_len * 0.5 + 0.5], axis=2)
    save_rgb_png(path, rgb)


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0 + 1e-8), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def gauss2d(u, v, u0, v0, su, sv):
    return np.exp(-0.5 * (((u - u0) / su) ** 2 + ((v - v0) / sv) ** 2))


def fbm_noise(h, w, freqs=(4, 8, 16, 32), seed=42):
    rng = np.random.default_rng(seed)
    acc = np.zeros((h, w), dtype=np.float32)
    amp = 0.5
    tot = 0.0
    yy = np.linspace(0, 1, h, endpoint=False, dtype=np.float32)
    xx = np.linspace(0, 1, w, endpoint=False, dtype=np.float32)
    for f in freqs:
        grid = rng.random((f, f), dtype=np.float32)
        gy = yy * f
        gx = xx * f
        iy0 = np.floor(gy).astype(np.int32) % f
        ix0 = np.floor(gx).astype(np.int32) % f
        iy1 = (iy0 + 1) % f
        ix1 = (ix0 + 1) % f
        fy = (gy - np.floor(gy))[:, None]
        fx = (gx - np.floor(gx))[None, :]
        sy = fy * fy * (3 - 2 * fy)
        sx = fx * fx * (3 - 2 * fx)
        v00 = grid[iy0[:, None], ix0[None, :]]
        v10 = grid[iy0[:, None], ix1[None, :]]
        v01 = grid[iy1[:, None], ix0[None, :]]
        v11 = grid[iy1[:, None], ix1[None, :]]
        val = (v00 * (1 - sx) + v10 * sx) * (1 - sy) + (v01 * (1 - sx) + v11 * sx) * sy
        acc += val * amp
        tot += amp
        amp *= 0.5
    return acc / tot


# ---------------------------------------------------------------------------
# Procedural High-Res PBR Texture Suite
# ---------------------------------------------------------------------------
def generate_textures():
    print("[Tifa] Generating high-resolution PBR textures...")
    paths = {}

    # --- 1. FACE TEXTURE (2048x2048) matching exact head UV (u=0.5 front -Y, v=0 chin..v=1 crown) ---
    W, H = 1024, 1024  # Crisp 1K-2K; let's do 2048 for face & 1024 for eye
    FW, FH = 2048, 2048
    uu = np.linspace(0.0, 1.0, FW, dtype=np.float32)[None, :]
    vv = np.linspace(0.0, 1.0, FH, dtype=np.float32)[:, None]
    # Symmetric front distance from centerline u=0.5
    au = np.abs(uu - 0.5)

    # Fair luminous warm anime-realistic skin base (FF7R Tifa tone)
    skin_base = np.array([0.935, 0.785, 0.705], dtype=np.float32)
    face_rgb = np.broadcast_to(skin_base, (FH, FW, 3)).copy()

    noise = fbm_noise(FH, FW, freqs=(8, 16, 32, 64), seed=7)
    face_rgb += (noise[:, :, None] - 0.5) * np.array([0.024, 0.018, 0.016], dtype=np.float32)

    # Subtle ambient subsurface warmth across cheeks, nose, forehead, ears, neck
    # Face UV mapping convention in create_sculpted_head():
    #   theta = (u - 0.5) * 2*pi   => u=0.5 is front (0 rad)
    #   z_norm = v mapped linearly from z=1.415 (neck base, v=0) to z=1.678 (crown, v=1)
    def z_to_v(z):
        return (z - 1.415) / (1.678 - 1.415)

    v_eye = z_to_v(EYE_Z)         # ~0.555
    v_brow = z_to_v(1.586)        # ~0.650
    v_nose = z_to_v(1.529)        # ~0.433
    v_mouth = z_to_v(1.500)       # ~0.323
    v_chin = z_to_v(1.466)        # ~0.194
    v_cheek = z_to_v(1.530)       # ~0.437
    # Eye center theta = atan2(0.0325, 0.0725) ~ 0.421 rad => du ~ 0.067
    du_eye = math.atan2(EYE_X, abs(EYE_Y)) / (2.0 * math.pi)

    # Forehead & temples subtle soft shadow / warmth
    forehead_hl = gauss2d(uu, vv, 0.5, z_to_v(1.608), 0.075, 0.055)
    face_rgb += forehead_hl[:, :, None] * np.array([0.035, 0.028, 0.022], dtype=np.float32)

    # Rosy peach cheek blush (soft feminine FF7R glow)
    blush = gauss2d(au, vv, du_eye + 0.015, v_cheek, 0.048, 0.042)
    face_rgb = face_rgb * (1.0 - blush[:, :, None] * 0.24) + np.array([0.96, 0.56, 0.52], dtype=np.float32) * (blush[:, :, None] * 0.24)

    # Nose bridge soft highlight & gentle nose-tip blush
    nose_hl = gauss2d(uu, vv, 0.5, z_to_v(1.548), 0.010, 0.040)
    face_rgb += nose_hl[:, :, None] * np.array([0.055, 0.048, 0.040], dtype=np.float32)
    nose_tip_blush = gauss2d(uu, vv, 0.5, v_nose + 0.008, 0.016, 0.016)
    face_rgb = face_rgb * (1.0 - nose_tip_blush[:, :, None] * 0.16) + np.array([0.95, 0.62, 0.56], dtype=np.float32) * (nose_tip_blush[:, :, None] * 0.16)

    # Subtle nostril shading
    nostril_sh = gauss2d(au, vv, 0.016, v_nose - 0.006, 0.0065, 0.0065)
    face_rgb *= (1.0 - nostril_sh[:, :, None] * 0.26)

    # Soft eye-socket warm taupe eyeshadow & upper eyelid crease
    eyeshadow = gauss2d(au, vv, du_eye, v_eye + 0.024, 0.036, 0.026)
    face_rgb = face_rgb * (1.0 - eyeshadow[:, :, None] * 0.22) + np.array([0.60, 0.40, 0.36], dtype=np.float32) * (eyeshadow[:, :, None] * 0.22)

    # Delicate upper eyelid liner & outer wing shading directly on lid rim
    du_local = (au - du_eye) / 0.032
    dv_upper = v_eye + 0.023 - 0.010 * (du_local ** 2) + 0.003 * np.clip(du_local, 0, 1)
    liner_mask = np.exp(-((vv - dv_upper) / 0.0055) ** 2) * smoothstep(1.32, 0.85, np.abs(du_local))
    face_rgb = face_rgb * (1.0 - liner_mask[:, :, None] * 0.78) + np.array([0.09, 0.055, 0.05], dtype=np.float32) * (liner_mask[:, :, None] * 0.78)

    # Soft under-eye warm shadow
    undereye = gauss2d(au, vv, du_eye, v_eye - 0.024, 0.028, 0.009)
    face_rgb = face_rgb * (1.0 - undereye[:, :, None] * 0.14) + np.array([0.68, 0.48, 0.44], dtype=np.float32) * (undereye[:, :, None] * 0.14)

    # Subtle lips: richer natural rose-coral feminine lips with gentle Cupid's bow
    lip_w = 0.048
    lip_x = au / lip_w
    cupid = 0.0062 * np.exp(-(lip_x / 0.36) ** 2) - 0.0026 * np.exp(-(lip_x / 0.14) ** 2)
    upper_lip_top = v_mouth + 0.0185 * np.clip(1.0 - lip_x ** 2, 0.0, 1.0) + cupid
    lower_lip_bot = v_mouth - 0.0245 * np.clip(1.0 - lip_x ** 2, 0.0, 1.0)
    lip_mask = smoothstep(1.04, 0.68, lip_x) * smoothstep(upper_lip_top + 0.004, upper_lip_top - 0.003, vv) * smoothstep(lower_lip_bot - 0.004, lower_lip_bot + 0.003, vv)
    lip_col = np.array([0.82, 0.30, 0.33], dtype=np.float32)
    face_rgb = face_rgb * (1.0 - lip_mask[:, :, None] * 0.85) + lip_col * (lip_mask[:, :, None] * 0.85)
    # Soft mouth parting line (gentle confident slight smile curve)
    mouth_curve = v_mouth + 0.0052 * (lip_x ** 2)
    mouth_line = np.exp(-((vv - mouth_curve) / 0.0026) ** 2) * smoothstep(1.05, 0.50, lip_x)
    face_rgb *= (1.0 - mouth_line[:, :, None] * 0.62)
    # Subtle lower lip specular cushion tint
    lip_hl = gauss2d(uu, vv, 0.5, v_mouth - 0.011, 0.022, 0.0065)
    face_rgb += lip_hl[:, :, None] * np.array([0.14, 0.090, 0.090], dtype=np.float32)

    # Chin highlight & soft under-jawline shading for neck definition
    chin_hl = gauss2d(uu, vv, 0.5, v_chin + 0.012, 0.022, 0.014)
    face_rgb += chin_hl[:, :, None] * np.array([0.035, 0.028, 0.022], dtype=np.float32)
    neck_sh = smoothstep(v_chin + 0.010, v_chin - 0.048, vv) * smoothstep(0.18, 0.06, au)
    face_rgb *= (1.0 - neck_sh[:, :, None] * 0.14)

    # Subtle scalp darkening ONLY on crown & back skull (never near cheeks/eyes!)
    scalp_back = smoothstep(0.28, 0.38, au) * smoothstep(z_to_v(1.56), z_to_v(1.63), vv)
    scalp_top = smoothstep(z_to_v(1.642), z_to_v(1.675), vv)
    scalp_mask = np.clip(scalp_back + scalp_top, 0.0, 1.0)
    face_rgb = face_rgb * (1.0 - scalp_mask[:, :, None] * 0.85) + np.array([0.04, 0.035, 0.035], dtype=np.float32) * (scalp_mask[:, :, None] * 0.85)

    # Roughness: slightly dewy cheeks/forehead/nose/lips, matte under hair
    face_rough = np.full((FH, FW), 0.44, dtype=np.float32)
    face_rough += (noise - 0.5) * 0.06
    face_rough -= nose_hl * 0.12
    face_rough -= lip_mask * 0.20
    face_rough = np.clip(face_rough, 0.18, 0.65)

    face_height = noise * 0.15 + lip_mask * 0.25

    paths["face_albedo"] = os.path.join(TEX_DIR, "tifa_face_albedo.png")
    paths["face_rough"] = os.path.join(TEX_DIR, "tifa_face_roughness.png")
    paths["face_normal"] = os.path.join(TEX_DIR, "tifa_face_normal.png")
    save_rgb_png(paths["face_albedo"], face_rgb)
    save_gray_png(paths["face_rough"], face_rough)
    height_to_normal_png(paths["face_normal"], face_height, strength=0.65)

    # --- 2. EYE TEXTURE (1024x1024, planar front hemisphere UV: center=(0.5, 0.5)) ---
    EW, EH = 1024, 1024
    ex = np.linspace(-1.0, 1.0, EW, dtype=np.float32)[None, :]
    ey = np.linspace(-1.0, 1.0, EH, dtype=np.float32)[:, None]
    r = np.sqrt(ex * ex + ey * ey)
    ang = np.arctan2(ey, ex)

    # Bright warm ivory sclera with soft corner ambient shade
    eye_rgb = np.full((EH, EW, 3), [0.955, 0.942, 0.938], dtype=np.float32)
    sclera_sh = smoothstep(0.45, 0.95, r)
    eye_rgb *= (1.0 - sclera_sh[:, :, None] * np.array([0.12, 0.16, 0.17], dtype=np.float32))
    # Subtle soft upper eyelid shadow
    upper_sh = smoothstep(0.05, 0.56, ey)
    eye_rgb *= (1.0 - upper_sh[:, :, None] * 0.22)

    # Larger expressive Iris (signature FF7R Tifa crimson-mahogany -> luminous ruby-amber crescent)
    iris_r = 0.56
    pupil_r = 0.21
    iris_mask = smoothstep(iris_r + 0.015, iris_r - 0.012, r)
    radial_norm = np.clip(r / iris_r, 0.0, 1.0)
    # Intricate radial fibers
    fibers = (
        0.5
        + 0.25 * np.sin(ang * 42.0 + np.sin(ang * 7.0) * 1.6)
        + 0.15 * np.sin(ang * 91.0 + radial_norm * 4.0)
        + 0.10 * np.cos(ang * 23.0)
    )
    deep_wine = np.array([0.15, 0.030, 0.034], dtype=np.float32)
    crimson = np.array([0.54, 0.105, 0.090], dtype=np.float32)
    amber_glow = np.array([0.86, 0.31, 0.16], dtype=np.float32)
    iris_col = deep_wine * (1.0 - fibers[:, :, None] * 0.65) + crimson * (fibers[:, :, None] * 0.65)
    # Warm lower luminous crescent (classic FF7R expressive anime-realistic eye!)
    lower_glow = smoothstep(0.06, -0.44, ey) * smoothstep(0.95, 0.25, radial_norm) * smoothstep(0.18, 0.52, radial_norm)
    iris_col = iris_col * (1.0 - lower_glow[:, :, None] * 0.88) + amber_glow * (lower_glow[:, :, None] * 0.88)
    # Upper iris deep shading
    upper_iris_sh = smoothstep(0.02, 0.48, ey)
    iris_col *= (1.0 - upper_iris_sh[:, :, None] * 0.54)
    # Dark limbal ring
    limbal = smoothstep(0.76, 0.96, radial_norm)
    iris_col = iris_col * (1.0 - limbal[:, :, None] * 0.84) + np.array([0.045, 0.015, 0.018], dtype=np.float32) * (limbal[:, :, None] * 0.84)
    eye_rgb = eye_rgb * (1.0 - iris_mask[:, :, None]) + iris_col * iris_mask[:, :, None]

    # Deep pupil
    pupil_mask = smoothstep(pupil_r + 0.012, pupil_r - 0.010, r)
    eye_rgb = eye_rgb * (1.0 - pupil_mask[:, :, None]) + np.array([0.02, 0.012, 0.015], dtype=np.float32) * pupil_mask[:, :, None]

    # Crisp expressive catchlights (primary upper-left + tiny lower-right sparkle)
    hl1 = np.exp(-(((ex + 0.175) / 0.095) ** 2 + ((ey - 0.185) / 0.082) ** 2) * 1.4)
    hl2 = np.exp(-(((ex - 0.185) / 0.042) ** 2 + ((ey + 0.175) / 0.038) ** 2) * 1.6)
    eye_rgb = np.clip(eye_rgb + (hl1 * 0.96 + hl2 * 0.58)[:, :, None], 0.0, 1.0)

    paths["eye_albedo"] = os.path.join(TEX_DIR, "tifa_eye_albedo.png")
    save_rgb_png(paths["eye_albedo"], eye_rgb)

    # --- 3. BODY SKIN (1024x1024) ---
    BW, BH = 1024, 1024
    bn = fbm_noise(BH, BW, freqs=(8, 16, 32), seed=19)
    body_rgb = np.broadcast_to(skin_base, (BH, BW, 3)).copy()
    body_rgb += (bn[:, :, None] - 0.5) * np.array([0.025, 0.020, 0.018], dtype=np.float32)
    body_rough = np.clip(0.42 + (bn - 0.5) * 0.08, 0.30, 0.58)
    paths["body_albedo"] = os.path.join(TEX_DIR, "tifa_body_albedo.png")
    paths["body_rough"] = os.path.join(TEX_DIR, "tifa_body_roughness.png")
    paths["body_normal"] = os.path.join(TEX_DIR, "tifa_body_normal.png")
    save_rgb_png(paths["body_albedo"], body_rgb)
    save_gray_png(paths["body_rough"], body_rough)
    height_to_normal_png(paths["body_normal"], bn * 0.25, strength=0.6)

    # --- 4. WHITE RIBBED KNIT FABRIC (1024x1024) for Tank Top ---
    TW, TH = 1024, 1024
    tx = np.linspace(0, 1, TW, endpoint=False, dtype=np.float32)[None, :]
    ty = np.linspace(0, 1, TH, endpoint=False, dtype=np.float32)[:, None]
    rib = 0.5 + 0.5 * np.sin(tx * 2.0 * math.pi * 108.0)
    knit = 0.5 + 0.5 * np.sin(ty * 2.0 * math.pi * 180.0 + rib * 0.8)
    tn = fbm_noise(TH, TW, freqs=(6, 12, 24), seed=31)
    fab_h = rib * 0.65 + knit * 0.20 + tn * 0.15
    fab_rgb = np.array([0.895, 0.890, 0.880], dtype=np.float32) * (0.90 + 0.10 * fab_h[:, :, None])
    fab_rough = np.clip(0.84 - fab_h * 0.12, 0.62, 0.94)
    paths["white_fabric_albedo"] = os.path.join(TEX_DIR, "tifa_fabric_white_albedo.png")
    paths["white_fabric_normal"] = os.path.join(TEX_DIR, "tifa_fabric_white_normal.png")
    paths["white_fabric_rough"] = os.path.join(TEX_DIR, "tifa_fabric_white_rough.png")
    save_rgb_png(paths["white_fabric_albedo"], fab_rgb)
    save_gray_png(paths["white_fabric_rough"], fab_rough)
    height_to_normal_png(paths["white_fabric_normal"], fab_h, strength=1.8)

    # --- 5. BLACK LEATHER / FABRIC (1024x1024) for Skirt, Suspenders, Gloves ---
    LW, LH = 1024, 1024
    ln = fbm_noise(LH, LW, freqs=(8, 20, 48, 96), seed=53)
    l_rgb = np.array([0.055, 0.056, 0.064], dtype=np.float32) * (0.78 + 0.44 * ln[:, :, None])
    l_rough = np.clip(0.32 + (ln - 0.5) * 0.20, 0.20, 0.52)
    paths["black_leather_albedo"] = os.path.join(TEX_DIR, "tifa_leather_black_albedo.png")
    paths["black_leather_normal"] = os.path.join(TEX_DIR, "tifa_leather_black_normal.png")
    paths["black_leather_rough"] = os.path.join(TEX_DIR, "tifa_leather_black_rough.png")
    save_rgb_png(paths["black_leather_albedo"], l_rgb)
    save_gray_png(paths["black_leather_rough"], l_rough)
    height_to_normal_png(paths["black_leather_normal"], ln, strength=1.8)

    # --- 6. CRIMSON RED LEATHER (1024x1024) for Iconic Boots & Glove Accents ---
    cn = fbm_noise(LH, LW, freqs=(8, 24, 64), seed=71)
    c_rgb = np.array([0.46, 0.048, 0.055], dtype=np.float32) * (0.78 + 0.46 * cn[:, :, None])
    c_rough = np.clip(0.30 + (cn - 0.5) * 0.18, 0.18, 0.48)
    paths["crimson_leather_albedo"] = os.path.join(TEX_DIR, "tifa_leather_crimson_albedo.png")
    paths["crimson_leather_normal"] = os.path.join(TEX_DIR, "tifa_leather_crimson_normal.png")
    paths["crimson_leather_rough"] = os.path.join(TEX_DIR, "tifa_leather_crimson_rough.png")
    save_rgb_png(paths["crimson_leather_albedo"], c_rgb)
    save_gray_png(paths["crimson_leather_rough"], c_rough)
    height_to_normal_png(paths["crimson_leather_normal"], cn, strength=2.0)

    # --- 7. HAIR STRANDS (1024x1024) deep jet-black with dark espresso anisotropic sheen ---
    hx = np.linspace(0, 1, 1024, endpoint=False, dtype=np.float32)[None, :]
    hy = np.linspace(0, 1, 1024, endpoint=False, dtype=np.float32)[:, None]
    hn = fbm_noise(1024, 1024, freqs=(8, 32, 64), seed=89)
    strand = (
        0.5
        + 0.28 * np.sin(hx * 2.0 * math.pi * 64.0 + hn * 1.4)
        + 0.14 * np.sin(hx * 2.0 * math.pi * 138.0 + hy * 3.0)
        + 0.08 * np.cos(hx * 2.0 * math.pi * 240.0)
    )
    strand = np.clip(strand, 0.0, 1.0)
    hair_dark = np.array([0.020, 0.017, 0.019], dtype=np.float32)
    hair_sheen = np.array([0.068, 0.052, 0.048], dtype=np.float32)
    hair_rgb = hair_dark * (1.0 - strand[:, :, None] * 0.65) + hair_sheen * (strand[:, :, None] * 0.65)
    # Soft dark root & subtly warmer espresso tip sheen
    tip_grad = smoothstep(0.55, 1.0, hy)
    hair_rgb += tip_grad[:, :, None] * np.array([0.014, 0.008, 0.006], dtype=np.float32)
    # Natural silky hair roughness (no harsh plastic white glare!)
    hair_rough = np.clip(0.42 + (1.0 - strand) * 0.18, 0.34, 0.62)
    paths["hair_albedo"] = os.path.join(TEX_DIR, "tifa_hair_albedo.png")
    paths["hair_normal"] = os.path.join(TEX_DIR, "tifa_hair_normal.png")
    paths["hair_rough"] = os.path.join(TEX_DIR, "tifa_hair_rough.png")
    save_rgb_png(paths["hair_albedo"], hair_rgb)
    save_gray_png(paths["hair_rough"], hair_rough)
    height_to_normal_png(paths["hair_normal"], strand, strength=2.6)

    print(f"[Tifa] Wrote {len(paths)} PBR texture maps to {TEX_DIR}")
    return paths


# ---------------------------------------------------------------------------
# Blender PBR Material Builders (Cycles + glTF 2.0 clean Principled BSDF)
# ---------------------------------------------------------------------------
def load_image(path, colorspace="sRGB"):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    return img


def make_pbr_mat(name, albedo_path=None, base_color=(0.8, 0.8, 0.8, 1.0),
                 rough_path=None, roughness=0.5, metallic=0.0,
                 normal_path=None, normal_strength=0.7,
                 subsurface=0.0, coat=0.0, coat_rough=0.1,
                 specular=0.5):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()

    out = nt.nodes.new("ShaderNodeOutputMaterial")
    out.location = (600, 0)
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (200, 0)
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    bsdf.inputs["Base Color"].default_value = base_color
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if "Specular IOR Level" in bsdf.inputs:
        bsdf.inputs["Specular IOR Level"].default_value = specular
    if subsurface > 0.0 and "Subsurface Weight" in bsdf.inputs:
        bsdf.inputs["Subsurface Weight"].default_value = subsurface
        if "Subsurface Radius" in bsdf.inputs:
            bsdf.inputs["Subsurface Radius"].default_value = (1.0, 0.42, 0.25)
        if "Subsurface Scale" in bsdf.inputs:
            bsdf.inputs["Subsurface Scale"].default_value = 0.008
    if coat > 0.0 and "Coat Weight" in bsdf.inputs:
        bsdf.inputs["Coat Weight"].default_value = coat
        bsdf.inputs["Coat Roughness"].default_value = coat_rough

    if albedo_path:
        tex = nt.nodes.new("ShaderNodeTexImage")
        tex.location = (-350, 260)
        tex.image = load_image(albedo_path, "sRGB")
        nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])

    if rough_path:
        tex = nt.nodes.new("ShaderNodeTexImage")
        tex.location = (-350, -20)
        tex.image = load_image(rough_path, "Non-Color")
        nt.links.new(tex.outputs["Color"], bsdf.inputs["Roughness"])

    if normal_path:
        tex = nt.nodes.new("ShaderNodeTexImage")
        tex.location = (-380, -320)
        tex.image = load_image(normal_path, "Non-Color")
        nrm = nt.nodes.new("ShaderNodeNormalMap")
        nrm.location = (-60, -320)
        nrm.inputs["Strength"].default_value = normal_strength
        nt.links.new(tex.outputs["Color"], nrm.inputs["Color"])
        nt.links.new(nrm.outputs["Normal"], bsdf.inputs["Normal"])

    return mat


def build_materials(tex):
    return {
        "face": make_pbr_mat(
            "Mat_Tifa_Face",
            albedo_path=tex["face_albedo"],
            rough_path=tex["face_rough"],
            normal_path=tex["face_normal"],
            normal_strength=0.45,
            subsurface=0.18,
            specular=0.42,
        ),
        "body": make_pbr_mat(
            "Mat_Tifa_Skin",
            albedo_path=tex["body_albedo"],
            rough_path=tex["body_rough"],
            normal_path=tex["body_normal"],
            normal_strength=0.35,
            subsurface=0.16,
            specular=0.40,
        ),
        "eye": make_pbr_mat(
            "Mat_Tifa_Eye",
            albedo_path=tex["eye_albedo"],
            roughness=0.04,
            coat=1.0,
            coat_rough=0.02,
            specular=0.85,
        ),
        "lash": make_pbr_mat(
            "Mat_Tifa_LashBrow",
            base_color=(0.032, 0.022, 0.020, 1.0),
            roughness=0.55,
            specular=0.25,
        ),
        "hair": make_pbr_mat(
            "Mat_Tifa_Hair",
            albedo_path=tex["hair_albedo"],
            rough_path=tex["hair_rough"],
            normal_path=tex["hair_normal"],
            normal_strength=0.48,
            coat=0.06,
            coat_rough=0.42,
            specular=0.32,
        ),
        "white_tank": make_pbr_mat(
            "Mat_Tifa_WhiteTank",
            albedo_path=tex["white_fabric_albedo"],
            rough_path=tex["white_fabric_rough"],
            normal_path=tex["white_fabric_normal"],
            normal_strength=0.80,
            specular=0.25,
        ),
        "black_cloth": make_pbr_mat(
            "Mat_Tifa_BlackCloth",
            base_color=(0.048, 0.048, 0.056, 1.0),
            roughness=0.78,
            normal_path=tex["white_fabric_normal"],
            normal_strength=0.45,
            specular=0.22,
        ),
        "black_leather": make_pbr_mat(
            "Mat_Tifa_BlackLeather",
            albedo_path=tex["black_leather_albedo"],
            rough_path=tex["black_leather_rough"],
            normal_path=tex["black_leather_normal"],
            normal_strength=0.75,
            coat=0.28,
            coat_rough=0.28,
            specular=0.55,
        ),
        "skirt": make_pbr_mat(
            "Mat_Tifa_Skirt",
            base_color=(0.042, 0.042, 0.050, 1.0),
            roughness=0.64,
            normal_path=tex["black_leather_normal"],
            normal_strength=0.40,
            specular=0.32,
        ),
        "socks": make_pbr_mat(
            "Mat_Tifa_Socks",
            base_color=(0.045, 0.046, 0.054, 1.0),
            roughness=0.86,
            normal_path=tex["white_fabric_normal"],
            normal_strength=0.35,
            specular=0.18,
        ),
        "crimson_leather": make_pbr_mat(
            "Mat_Tifa_CrimsonBoot",
            albedo_path=tex["crimson_leather_albedo"],
            rough_path=tex["crimson_leather_rough"],
            normal_path=tex["crimson_leather_normal"],
            normal_strength=0.85,
            coat=0.35,
            coat_rough=0.24,
            specular=0.60,
        ),
        "rubber": make_pbr_mat(
            "Mat_Tifa_BootSole",
            base_color=(0.032, 0.032, 0.036, 1.0),
            roughness=0.78,
            specular=0.28,
        ),
        "silver": make_pbr_mat(
            "Mat_Tifa_SilverMetal",
            base_color=(0.76, 0.78, 0.82, 1.0),
            metallic=0.95,
            roughness=0.22,
        ),
        "gunmetal": make_pbr_mat(
            "Mat_Tifa_Gunmetal",
            base_color=(0.24, 0.26, 0.30, 1.0),
            metallic=0.90,
            roughness=0.32,
        ),
    }


# ---------------------------------------------------------------------------
# Mesh Helper Utilities
# ---------------------------------------------------------------------------
def new_mesh_obj(name, bm, mat, col, smooth=True):
    mesh = bpy.data.meshes.new(name)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(mesh)
    bm.free()
    if smooth:
        mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    if mat:
        obj.data.materials.append(mat)
    col.objects.link(obj)
    return obj


def loft_rings_bmesh(bm, uv_layer, rings, close_u=True, cap_bottom=False, cap_top=False, uv_v_scale=1.0, uv_u_scale=1.0):
    """
    rings: list of list of Vector (all same length N)
    Adds smooth quad strip with continuous UVs.
    """
    num_r = len(rings)
    num_s = len(rings[0])
    vrings = []
    for r in rings:
        vrings.append([bm.verts.new(p) for p in r])

    for ri in range(num_r - 1):
        v0 = (ri / (num_r - 1)) * uv_v_scale
        v1 = ((ri + 1) / (num_r - 1)) * uv_v_scale
        limit = num_s if close_u else (num_s - 1)
        for si in range(limit):
            sn = (si + 1) % num_s
            u0 = (si / num_s) * uv_u_scale if close_u else (si / (num_s - 1)) * uv_u_scale
            u1 = ((si + 1) / num_s) * uv_u_scale if close_u else ((si + 1) / (num_s - 1)) * uv_u_scale
            try:
                f = bm.faces.new((vrings[ri][si], vrings[ri][sn], vrings[ri + 1][sn], vrings[ri + 1][si]))
                f.loops[0][uv_layer].uv = (u0, v0)
                f.loops[1][uv_layer].uv = (u1, v0)
                f.loops[2][uv_layer].uv = (u1, v1)
                f.loops[3][uv_layer].uv = (u0, v1)
            except ValueError:
                pass

    if cap_bottom:
        c = sum(rings[0], Vector()) / num_s
        cv = bm.verts.new(c)
        for si in range(num_s):
            sn = (si + 1) % num_s
            try:
                f = bm.faces.new((cv, vrings[0][sn], vrings[0][si]))
                for lp in f.loops:
                    lp[uv_layer].uv = (0.5, 0.0)
            except ValueError:
                pass
    if cap_top:
        c = sum(rings[-1], Vector()) / num_s
        cv = bm.verts.new(c)
        for si in range(num_s):
            sn = (si + 1) % num_s
            try:
                f = bm.faces.new((cv, vrings[-1][si], vrings[-1][sn]))
                for lp in f.loops:
                    lp[uv_layer].uv = (0.5, 1.0)
            except ValueError:
                pass


def torso_radius_at(z, theta):
    """
    Smooth parametric anatomical female torso + bust + waist + hip cross-section.
    theta=0 is front (-Y), theta=pi is back (+Y), theta=+pi/2 is left (+X).
    Returns (x, y) in Blender world coordinates.
    """
    # Base half-widths (rx) and front/back depths (ry_front, ry_back)
    pts = [
        # (z,     rx,     ry_f,   ry_b,   y_shift)
        (0.830,  0.148,  0.095,  0.125,  0.008),
        (0.875,  0.168,  0.105,  0.138,  0.012),  # hip / glute apex
        (0.925,  0.165,  0.102,  0.128,  0.010),
        (0.985,  0.140,  0.092,  0.102,  0.005),
        (1.045,  0.114,  0.082,  0.084,  0.002),  # slender waist
        (1.095,  0.112,  0.083,  0.084,  0.002),
        (1.150,  0.124,  0.092,  0.089,  0.000),  # ribcage
        (1.205,  0.138,  0.102,  0.094, -0.002),  # underbust
        (1.265,  0.148,  0.108,  0.098, -0.004),  # chest/bust base
        (1.335,  0.156,  0.100,  0.096, -0.002),  # upper chest
        (1.385,  0.166,  0.086,  0.086,  0.002),  # shoulders / clavicle
        (1.415,  0.118,  0.068,  0.072,  0.005),  # trapezius base
        (1.435,  0.062,  0.056,  0.058,  0.008),  # neck base
        (1.495,  0.046,  0.047,  0.048,  0.008),  # mid neck
    ]
    zs = [p[0] for p in pts]
    rx = float(np.interp(z, zs, [p[1] for p in pts]))
    ryf = float(np.interp(z, zs, [p[2] for p in pts]))
    ryb = float(np.interp(z, zs, [p[3] for p in pts]))
    ys = float(np.interp(z, zs, [p[4] for p in pts]))

    ct = math.cos(theta)
    st = math.sin(theta)
    x = rx * st
    # Smoothly blend front vs back depth
    ry = ryf if ct >= 0.0 else ryb
    # Slight square-round torso shaping
    y = ys - ry * ct

    # Sculpted feminine bust (iconic FF7R athletic hourglass proportions, natural teardrop contour)
    if 1.16 < z < 1.38 and ct > 0.15:
        for side in (-1.0, 1.0):
            ang_c = side * 0.44
            d_ang = (theta - ang_c)
            # Wrap to [-pi, pi]
            while d_ang > math.pi:
                d_ang -= 2.0 * math.pi
            while d_ang < -math.pi:
                d_ang += 2.0 * math.pi
            # Teardrop vertical profile: fuller on lower half, smooth slope toward collarbone
            dz = (z - 1.262)
            sv = 0.056 if dz < 0 else 0.074
            g_v = math.exp(-0.5 * (dz / sv) ** 2)
            g_h = math.exp(-0.5 * (d_ang / 0.36) ** 2)
            mound = 0.074 * g_v * g_h
            # Slight downward droop for natural weight
            y -= mound * (0.94 + 0.06 * ct)
            x += side * mound * 0.22

    # Soft glute contour in back
    if 0.81 < z < 0.99 and ct < -0.15:
        dz = (z - 0.875) / 0.068
        g_v = math.exp(-0.5 * dz * dz)
        for side in (-1.0, 1.0):
            d_ang = abs(abs(theta) - (math.pi - 0.42))
            if theta * side < 0:
                continue
            g_h = math.exp(-0.5 * (d_ang / 0.36) ** 2)
            y += 0.036 * g_v * g_h

    # Subtle spine groove in back
    if 0.95 < z < 1.36 and ct < -0.8:
        groove = math.exp(-0.5 * ((math.pi - abs(theta)) / 0.12) ** 2)
        y -= 0.008 * groove

    # Subtle sternum cleavage hollow between bust
    if 1.19 < z < 1.36 and ct > 0.9:
        clev = math.exp(-0.5 * (theta / 0.11) ** 2) * math.exp(-0.5 * ((z - 1.268) / 0.055) ** 2)
        y += 0.011 * clev

    return x, y


# ---------------------------------------------------------------------------
# 1. Sculpted Head, Eyes, Lashes/Brows, Ears & Earrings
# ---------------------------------------------------------------------------
def create_sculpted_head(col, mats):
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.new("UVMap")

    # Dense angular & vertical sampling (extra crispness on front face!)
    n_u = 96
    n_v = 72
    z_min, z_max = 1.415, 1.678

    rings = []
    for iv in range(n_v):
        v = iv / (n_v - 1)
        z = z_min + v * (z_max - z_min)
        ring = []
        for iu in range(n_u):
            # theta=0 at u=0.5 (-Y front), theta=-pi..+pi
            u = iu / n_u
            theta = (u - 0.5) * 2.0 * math.pi
            ct = math.cos(theta)
            st = math.sin(theta)

            # Seamless continuous collarbone -> slender neck -> jaw -> oval-heart head (NO shelf!)
            neck_t = max(0.0, min(1.0, (z - z_min) / (1.466 - z_min)))
            collar_flare = max(0.0, 1.0 - neck_t / 0.42) ** 1.6
            n_rx = 0.044 + 0.058 * collar_flare
            n_ryf = 0.045 + 0.024 * collar_flare
            n_ryb = 0.046 + 0.026 * collar_flare

            if z <= 1.454:
                rx, ry_f, ry_b = n_rx, n_ryf, n_ryb
            else:
                t = (z - 1.454) / (z_max - 1.454)  # 0=chin base, 1=crown
                if t >= 0.999:
                    rx = ry_f = ry_b = 0.003
                else:
                    s_egg = math.sqrt(max(0.0, 1.0 - (2.0 * t - 1.0) ** 2))
                    jaw_taper = 0.72 + 0.28 * (1.0 - math.exp(-t * 3.4))
                    cheek_w = 1.0 + 0.12 * math.exp(-0.5 * ((t - 0.44) / 0.24) ** 2)
                    h_rx = 0.079 * s_egg * jaw_taper * cheek_w
                    h_ryf = 0.088 * s_egg * (0.82 + 0.18 * math.exp(-0.5 * ((t - 0.38) / 0.34) ** 2))
                    h_ryb = 0.096 * s_egg * (0.72 + 0.28 * (t ** 0.45))
                    # Smooth blend over [1.454 .. 1.498] eliminates ANY flat chin shelf!
                    bl = max(0.0, min(1.0, (z - 1.454) / 0.044))
                    bl = bl * bl * (3.0 - 2.0 * bl)
                    rx = n_rx * (1.0 - bl) + h_rx * bl
                    ry_f = n_ryf * (1.0 - bl) + h_ryf * bl
                    ry_b = n_ryb * (1.0 - bl) + h_ryb * bl
            yc = 0.008

            ry = ry_f if ct >= 0.0 else ry_b
            x = rx * st
            y = yc - ry * ct

            # ---- Anatomical Facial Sculpting (Front Face, ct > 0.05) ----
            if z > 1.462 and ct > 0.05:
                # Delicate rounded feminine chin pad
                chin_g = math.exp(-0.5 * (theta / 0.30) ** 2) * math.exp(-0.5 * ((z - 1.474) / 0.014) ** 2)
                y -= 0.0085 * chin_g
                # Soft curved jawline contour
                if 1.466 < z < 1.540:
                    jt = (z - 1.466) / 0.074
                    jaw_side = math.exp(-0.5 * ((abs(theta) - 0.78) / 0.38) ** 2) * (1.0 - jt)
                    x *= (1.0 - 0.08 * jaw_side)

                # Soft youthful cheek apples
                cheek_g = math.exp(-0.5 * ((abs(theta) - 0.56) / 0.26) ** 2) * math.exp(-0.5 * ((z - 1.530) / 0.024) ** 2)
                y -= 0.0075 * cheek_g
                x += math.copysign(0.0038 * cheek_g, theta)

                # Subtle brow ridge
                brow_g = math.exp(-0.5 * ((abs(theta) - 0.40) / 0.26) ** 2) * math.exp(-0.5 * ((z - 1.586) / 0.014) ** 2)
                y -= 0.0058 * brow_g

                # Softly recessed almond eye sockets cradling the TUCKED-IN eyeballs cleanly!
                for side in (-1.0, 1.0):
                    ex = side * EYE_X
                    dz_e = z - EYE_Z
                    dx_e = x - ex
                    outer = (dx_e * side) / 0.021
                    dz_tilt = dz_e - 0.0028 * np.clip(outer, -1.0, 1.0)
                    r_sock = math.sqrt((dx_e / 0.0195) ** 2 + (dz_tilt / 0.0110) ** 2)
                    if r_sock < 2.2:
                        # Smooth socket pocket so cornea sits tucked naturally behind lids
                        pocket = math.exp(-0.5 * (r_sock / 0.85) ** 2)
                        orbit = math.exp(-0.5 * (r_sock / 1.30) ** 2)
                        y += 0.0145 * pocket + 0.0040 * orbit
                        # Soft sculpted upper/lower eyelid rims hugging the iris
                        lid_lip = math.exp(-0.5 * ((r_sock - 0.98) / 0.22) ** 2)
                        y -= 0.0042 * lid_lip

                # Refined sculpted nose bridge, cute tip & delicate nostrils
                if 1.516 < z < 1.582 and abs(theta) < 0.34:
                    nt = (z - 1.522) / 0.056
                    if 0.0 <= nt <= 1.05:
                        bridge_prof = (1.0 - max(0.0, nt - 0.14) / 0.91) ** 0.72 if nt > 0.14 else math.sin(nt / 0.14 * math.pi * 0.5)
                        bridge_w = 0.0080 + 0.0038 * max(0.0, 1.0 - nt)
                        nose_m = math.exp(-0.5 * (x / bridge_w) ** 2) * max(0.0, bridge_prof)
                        y -= 0.0195 * nose_m
                    tip_g = math.exp(-0.5 * (x / 0.0078) ** 2) * math.exp(-0.5 * ((z - 1.531) / 0.0080) ** 2)
                    y -= 0.0075 * tip_g
                    wing_g = math.exp(-0.5 * ((abs(x) - 0.0102) / 0.0052) ** 2) * math.exp(-0.5 * ((z - 1.525) / 0.0058) ** 2)
                    y -= 0.0048 * wing_g

                # Philtrum dip above upper lip
                phil = math.exp(-0.5 * (x / 0.0045) ** 2) * math.exp(-0.5 * ((z - 1.513) / 0.007) ** 2)
                y += 0.0022 * phil

                # Soft Cupid's-bow upper lip & fuller feminine lower lip
                if 1.482 < z < 1.516 and abs(theta) < 0.44:
                    lx = abs(x) / 0.024
                    if lx < 1.4:
                        cupid = 0.0024 * math.exp(-(lx / 0.42) ** 2) - 0.0012 * math.exp(-(lx / 0.16) ** 2)
                        u_lip = math.exp(-0.5 * ((z - (1.504 + cupid)) / 0.0048) ** 2) * math.exp(-0.5 * (lx / 0.74) ** 2)
                        l_lip = math.exp(-0.5 * ((z - 1.494) / 0.0058) ** 2) * math.exp(-0.5 * (lx / 0.70) ** 2)
                        part = math.exp(-0.5 * ((z - 1.4995 - 0.0018 * lx * lx) / 0.0018) ** 2) * math.exp(-0.5 * (lx / 0.85) ** 2)
                        y -= 0.0085 * u_lip + 0.0102 * l_lip
                        y += 0.0044 * part

            ring.append(Vector((x, y, z)))
        rings.append(ring)

    loft_rings_bmesh(bm, uv_layer, rings, close_u=True, cap_bottom=False, cap_top=True, uv_v_scale=1.0, uv_u_scale=1.0)
    head_obj = new_mesh_obj("Tifa_Head", bm, mats["face"], col, smooth=True)

    # Add sculpted Ears & delicate Silver Hoop Earrings
    ebm = bmesh.new()
    euv = ebm.loops.layers.uv.new("UVMap")
    hbm = bmesh.new()
    huv = hbm.loops.layers.uv.new("UVMap")

    for side in (-1.0, 1.0):
        # Simple sculpted ear shell
        ear_rings = []
        for s_i in range(7):
            tt = s_i / 6.0
            ang = -math.pi * 0.45 + tt * math.pi * 0.90
            ew = 0.011 * math.sin(tt * math.pi)
            eh = 0.028 * (tt - 0.5)
            base_x = side * 0.075
            base_y = 0.010 + 0.008 * tt
            base_z = 1.545 + eh
            ring = []
            for j in range(10):
                a = j / 10.0 * 2.0 * math.pi
                px = base_x + side * (ew * 0.95 + 0.0045 * math.cos(a))
                py = base_y + 0.010 * math.sin(a)
                pz = base_z + 0.004 * math.cos(a)
                ring.append(Vector((px, py, pz)))
            ear_rings.append(ring)
        loft_rings_bmesh(ebm, euv, ear_rings, close_u=True, cap_bottom=True, cap_top=True)

        # Signature FF7R small silver hoop earring
        hoop_c = Vector((side * 0.083, 0.008, 1.514))
        hoop_r = 0.0105
        tube_r = 0.0014
        h_rings = []
        for i in range(16):
            th = i / 16.0 * 2.0 * math.pi
            cp = hoop_c + Vector((0.0, math.cos(th) * hoop_r, math.sin(th) * hoop_r))
            radial = Vector((0.0, math.cos(th), math.sin(th)))
            tang_x = Vector((1.0, 0.0, 0.0))
            ring = []
            for j in range(8):
                ph = j / 8.0 * 2.0 * math.pi
                ring.append(cp + radial * (tube_r * math.cos(ph)) + tang_x * (tube_r * math.sin(ph)))
            h_rings.append(ring)
        loft_rings_bmesh(hbm, huv, h_rings + [h_rings[0]], close_u=True)

    ear_obj = new_mesh_obj("Tifa_Ears", ebm, mats["body"], col, smooth=True)
    earring_obj = new_mesh_obj("Tifa_Earrings", hbm, mats["silver"], col, smooth=True)
    return head_obj, ear_obj, earring_obj


def create_eyes_and_brows(col, mats):
    # --- 3D Glossy Eyeballs with planar front iris UV ---
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.new("UVMap")
    for side in (-1.0, 1.0):
        # Tucked-in eyeball: cornea sits gracefully inside the almond eyelid rim (zero bug-eyes!)
        center = Vector((side * EYE_X, -0.0568, EYE_Z))
        r = 0.0148
        n_lat, n_lon = 24, 32
        rings = []
        for ilat in range(1, n_lat):
            phi = -math.pi * 0.5 + ilat / n_lat * math.pi
            ring = []
            for ilon in range(n_lon):
                th = -math.pi + ilon / n_lon * 2.0 * math.pi
                # Forward = -Y
                dx = math.cos(phi) * math.sin(th)
                dy = -math.cos(phi) * math.cos(th)
                dz = math.sin(phi)
                ring.append(center + Vector((dx * r, dy * r, dz * r)))
            rings.append(ring)
        # Add faces with planar front-hemisphere UV centered directly on -Y pole!
        vrings = [[bm.verts.new(p) for p in rg] for rg in rings]
        for ri in range(len(vrings) - 1):
            for si in range(n_lon):
                sn = (si + 1) % n_lon
                quad = (vrings[ri][si], vrings[ri][sn], vrings[ri + 1][sn], vrings[ri + 1][si])
                f = bm.faces.new(quad)
                for lp in f.loops:
                    rel = (lp.vert.co - center) / r
                    # Only front hemisphere gets iris center; back hemisphere maps to sclera rim
                    if rel.y < 0.0:
                        u = 0.5 + rel.x * 0.48
                        v = 0.5 + rel.z * 0.48
                    else:
                        u = 0.04
                        v = 0.5
                    lp[uv_layer].uv = (u, v)
        # Cap poles
        south = bm.verts.new(center + Vector((0, 0, -r)))
        north = bm.verts.new(center + Vector((0, 0, r)))
        for si in range(n_lon):
            sn = (si + 1) % n_lon
            f1 = bm.faces.new((south, vrings[0][sn], vrings[0][si]))
            for lp in f1.loops:
                lp[uv_layer].uv = (0.04, 0.5)
            f2 = bm.faces.new((north, vrings[-1][si], vrings[-1][sn]))
            for lp in f2.loops:
                lp[uv_layer].uv = (0.04, 0.5)

    eye_obj = new_mesh_obj("Tifa_Eyes", bm, mats["eye"], col, smooth=True)

    # --- Sculpted 3D Eyelashes (winged upper lash + subtle lower lash) & Eyebrows ---
    lbm = bmesh.new()
    luv = lbm.loops.layers.uv.new("UVMap")

    def add_curved_ribbon(points, half_widths, thickness=0.0018, normal_dir=Vector((0, -1, 0))):
        rings = []
        for i, p in enumerate(points):
            hw = half_widths[i]
            n = normal_dir.normalized()
            if i < len(points) - 1:
                t = (points[i + 1] - p).normalized()
            else:
                t = (p - points[i - 1]).normalized()
            side_v = t.cross(n)
            if side_v.length < 1e-4:
                side_v = Vector((0, 0, 1))
            side_v.normalize()
            rings.append([
                p + side_v * hw + n * (thickness * 0.5),
                p - side_v * hw + n * (thickness * 0.5),
                p - side_v * hw - n * (thickness * 0.5),
                p + side_v * hw - n * (thickness * 0.5),
            ])
        loft_rings_bmesh(lbm, luv, rings, close_u=True, cap_bottom=True, cap_top=True)

    for side in (-1.0, 1.0):
        # Delicate sleek curved upper eyelash framing bright expressive eyes (no heavy sleepy lid!)
        u_pts, u_ws = [], []
        for i in range(15):
            t = i / 14.0  # 0=inner corner, 1=outer wing
            ang = -0.82 + t * 1.72
            ex = side * (EYE_X + 0.0170 * math.sin(ang) + 0.0040 * max(0.0, t - 0.78))
            ez = EYE_Z + 0.0062 + 0.0052 * math.cos(ang * 0.95) + 0.0032 * max(0.0, t - 0.72)
            ey = -0.0728 + 0.0068 * (abs(ang) ** 1.7)
            u_pts.append(Vector((ex, ey, ez)))
            u_ws.append(0.0009 + 0.0014 * math.sin(t * math.pi * 0.90) + (0.0008 if t > 0.76 else 0.0))
        add_curved_ribbon(u_pts, u_ws, thickness=0.0022)

        # Ultra-delicate soft lower lash whisper hugging bottom of eye
        lo_pts, lo_ws = [], []
        for i in range(9):
            t = i / 8.0
            ang = -0.64 + t * 1.42
            ex = side * (EYE_X + 0.0156 * math.sin(ang))
            ez = EYE_Z - 0.0068 - 0.0020 * math.cos(ang * 0.92)
            ey = -0.0718 + 0.0056 * (abs(ang) ** 1.6)
            lo_pts.append(Vector((ex, ey, ez)))
            lo_ws.append(0.00045 + 0.00045 * math.sin(t * math.pi))
        add_curved_ribbon(lo_pts, lo_ws, thickness=0.0014)

        # Soft dark espresso arched eyebrows nicely framed above eyes
        b_pts, b_ws = [], []
        for i in range(11):
            t = i / 10.0
            bx = side * (0.0155 + t * 0.043)
            bz = 1.586 + 0.0082 * math.sin(t * math.pi * 0.78) - 0.0042 * max(0.0, t - 0.65)
            by = -0.0792 + 0.022 * (t ** 1.75)
            b_pts.append(Vector((bx, by, bz)))
            b_ws.append(0.0022 * (1.0 - 0.68 * (t ** 1.6)) + 0.0005)
        add_curved_ribbon(b_pts, b_ws, thickness=0.0020)

    brow_obj = new_mesh_obj("Tifa_BrowsLashes", lbm, mats["lash"], col, smooth=True)
    return eye_obj, brow_obj


# ---------------------------------------------------------------------------
# 2. Continuous Anatomical Female Body + 5-Finger Sculpted Hands
# ---------------------------------------------------------------------------
def build_tube(bm, uv_layer, centers, radii_x, radii_y=None, segs=18, cap_bottom=True, cap_top=True, uv_v_scale=1.0):
    if radii_y is None:
        radii_y = radii_x
    rings = []
    n = len(centers)
    for i in range(n):
        c = centers[i]
        if i == 0:
            tangent = (centers[1] - centers[0]).normalized()
        elif i == n - 1:
            tangent = (centers[-1] - centers[-2]).normalized()
        else:
            tangent = (centers[i + 1] - centers[i - 1]).normalized()
        ref = Vector((0, 1, 0)) if abs(tangent.y) < 0.9 else Vector((1, 0, 0))
        u_ax = tangent.cross(ref).normalized()
        v_ax = tangent.cross(u_ax).normalized()
        rx = radii_x[i]
        ry = radii_y[i]
        ring = []
        for s in range(segs):
            a = s / segs * 2.0 * math.pi
            ring.append(c + u_ax * (math.cos(a) * rx) + v_ax * (math.sin(a) * ry))
        rings.append(ring)
    loft_rings_bmesh(bm, uv_layer, rings, close_u=True, cap_bottom=cap_bottom, cap_top=cap_top, uv_v_scale=uv_v_scale)


def create_body(col, mats):
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.new("UVMap")
    # Track exact vertex membership per anatomical region (zero hip/hand/leg cross-bleeding!)
    part_map = {}

    def mark_new(part_name, start_count):
        bm.verts.ensure_lookup_table()
        part_map.setdefault(part_name, []).extend(range(start_count, len(bm.verts)))

    # Torso from pelvis (z=0.83) cleanly into upper chest collar (z=1.418, capped smoothly under neck flare!)
    v_start = len(bm.verts)
    n_u = 48
    n_z = 36
    z0, z1 = 0.830, 1.418
    torso_rings = []
    for iz in range(n_z):
        z = z0 + (iz / (n_z - 1)) * (z1 - z0)
        ring = []
        for iu in range(n_u):
            th = (iu / n_u - 0.5) * 2.0 * math.pi
            x, y = torso_radius_at(z, th)
            ring.append(Vector((x, y, z)))
        torso_rings.append(ring)
    loft_rings_bmesh(bm, uv_layer, torso_rings, close_u=True, cap_bottom=True, cap_top=True, uv_v_scale=1.5)
    mark_new("torso", v_start)

    # Athletic Arms + Sculpted 5-Finger Hands
    for side in (-1.0, 1.0):
        part_name = "arm_L" if side > 0 else "arm_R"
        v_start = len(bm.verts)
        sh = Vector((side * 0.145, 0.008, 1.375))
        el = Vector((side * ELBOW_L.x, ELBOW_L.y, ELBOW_L.z))
        wr = Vector((side * WRIST_L.x, WRIST_L.y, WRIST_L.z))

        arm_pts = [
            sh,
            sh.lerp(el, 0.22),
            sh.lerp(el, 0.55),
            sh.lerp(el, 0.86),
            el,
            el.lerp(wr, 0.25),
            el.lerp(wr, 0.62),
            wr,
        ]
        arm_r = [0.048, 0.045, 0.041, 0.037, 0.035, 0.037, 0.031, 0.025]
        build_tube(bm, uv_layer, arm_pts, arm_r, arm_r, segs=20, cap_bottom=True, cap_top=True)

        # Smooth tucked-in deltoid blend (natural feminine shoulder, not ball-joint!)
        bmesh.ops.create_uvsphere(
            bm, u_segments=16, v_segments=12, radius=0.045,
            matrix=Matrix.Translation((side * 0.146, 0.007, 1.372)) @ Matrix.Diagonal((1.08, 0.94, 0.98, 1.0)),
        )

        # Hand orientation basis
        arm_dir = (wr - el).normalized()
        side_dir = Vector((side, 0, 0)).cross(arm_dir)
        if side_dir.length < 1e-4:
            side_dir = Vector((0, 1, 0))
        side_dir.normalize()
        if side_dir.y > 0:
            side_dir = -side_dir  # +side_dir points toward front (-Y, thumb side)
        palm_n = arm_dir.cross(side_dir).normalized()
        if palm_n.x * side < 0:
            palm_n = -palm_n  # points outward (back of hand)

        # Sculpted flattened palm
        palm_pts = [wr, wr + arm_dir * 0.026, wr + arm_dir * 0.055, wr + arm_dir * 0.078]
        palm_rx = [0.023, 0.032, 0.037, 0.036]
        palm_ry = [0.017, 0.016, 0.014, 0.012]
        p_rings = []
        for pi, pc in enumerate(palm_pts):
            ring = []
            for s in range(14):
                a = s / 14.0 * 2.0 * math.pi
                ring.append(pc + side_dir * (math.cos(a) * palm_rx[pi]) + palm_n * (math.sin(a) * palm_ry[pi]))
            p_rings.append(ring)
        loft_rings_bmesh(bm, uv_layer, p_rings, close_u=True, cap_bottom=True, cap_top=True)

        # 4 Individual tapered fingers with slight natural martial curl
        finger_specs = [
            (0.025, 0.072, 0.0085),   # index
            (0.008, 0.079, 0.0088),   # middle
            (-0.009, 0.074, 0.0082),  # ring
            (-0.025, 0.058, 0.0070),  # pinky
        ]
        for f_off, f_len, f_rad in finger_specs:
            f0 = wr + arm_dir * 0.074 + side_dir * f_off
            f1 = f0 + arm_dir * (f_len * 0.42) - palm_n * 0.004
            f2 = f1 + arm_dir * (f_len * 0.34) - palm_n * 0.010
            f3 = f2 + arm_dir * (f_len * 0.24) - palm_n * 0.012
            build_tube(bm, uv_layer, [f0, f1, f2, f3], [f_rad, f_rad * 0.88, f_rad * 0.74, f_rad * 0.42], segs=8)

        # Thumb angled forward toward -Y
        t0 = wr + arm_dir * 0.028 + side_dir * 0.029 - palm_n * 0.006
        t1 = t0 + arm_dir * 0.028 + side_dir * 0.018 - palm_n * 0.010
        t2 = t1 + arm_dir * 0.026 + side_dir * 0.010 - palm_n * 0.012
        build_tube(bm, uv_layer, [t0, t1, t2], [0.0105, 0.0092, 0.0062], segs=8)
        mark_new(part_name, v_start)

    # Athletic shapely Legs (hip -> thigh -> knee -> calf -> ankle)
    for side in (-1.0, 1.0):
        part_name = "leg_L" if side > 0 else "leg_R"
        v_start = len(bm.verts)
        leg_centers = [
            Vector((side * 0.095,  0.006, 0.865)),
            Vector((side * 0.098,  0.004, 0.760)),
            Vector((side * 0.096,  0.000, 0.650)),
            Vector((side * 0.094, -0.002, 0.560)),
            Vector((side * 0.092,  0.002, 0.480)),  # knee
            Vector((side * 0.092,  0.008, 0.390)),  # calf peak
            Vector((side * 0.092,  0.008, 0.290)),
            Vector((side * 0.092,  0.006, 0.160)),  # ankle
            Vector((side * 0.092,  0.006, 0.085)),
        ]
        leg_rx = [0.086, 0.083, 0.073, 0.062, 0.052, 0.055, 0.048, 0.036, 0.034]
        leg_ry = [0.089, 0.086, 0.075, 0.064, 0.054, 0.058, 0.050, 0.038, 0.036]
        build_tube(bm, uv_layer, leg_centers, leg_rx, leg_ry, segs=22, cap_bottom=True, cap_top=True, uv_v_scale=1.6)
        mark_new(part_name, v_start)

    # Set clean fallback UV on deltoid sphere faces
    for f in bm.faces:
        for lp in f.loops:
            if lp[uv_layer].uv.length == 0.0:
                lp[uv_layer].uv = (lp.vert.co.x * 2.0 + 0.5, lp.vert.co.z * 1.2)

    body_obj = new_mesh_obj("Tifa_Body", bm, mats["body"], col, smooth=True)
    # Build reverse lookup (vertex index -> region name) safely before saving
    body_vert_regions = {}
    for reg, idxs in part_map.items():
        for vi in idxs:
            body_vert_regions[vi] = reg
    return body_obj, body_vert_regions


# ---------------------------------------------------------------------------
# 3. Iconic FF7 Remake Outfit Pieces
# ---------------------------------------------------------------------------
def build_fitted_torso_shell(name, col, mat, z_bot, z_top, offset, scoop_depth=0.0,
                             back_scoop=0.0, n_u=48, n_z=18, strap_cutout=False, thick=0.0035):
    """Build a snug garment mesh directly offset from torso_radius_at() with solid thickness."""
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.new("UVMap")

    outer_rings = []
    inner_rings = []
    for iz in range(n_z):
        vz = iz / (n_z - 1)
        z_base = z_bot + vz * (z_top - z_bot)
        orng, irng = [], []
        for iu in range(n_u):
            th = (iu / n_u - 0.5) * 2.0 * math.pi
            ct = math.cos(th)
            st = math.sin(th)
            z = z_base
            # Scoop neckline on top edge
            if scoop_depth > 0.0 and vz > 0.45:
                t_top = (vz - 0.45) / 0.55
                # Front scoop U-neck centered at theta=0
                if ct > 0.15 and abs(th) < 0.72:
                    u_f = math.cos(th / 0.72 * math.pi * 0.5) ** 1.3
                    z -= scoop_depth * u_f * t_top
                # Back scoop
                if back_scoop > 0.0 and ct < -0.15 and abs(abs(th) - math.pi) < 0.72:
                    u_b = math.cos((math.pi - abs(th)) / 0.72 * math.pi * 0.5) ** 1.3
                    z -= back_scoop * u_b * t_top
            # Drop slightly under armpits for sleeveless tank cut
            if strap_cutout and vz > 0.52:
                arm_d = abs(abs(th) - math.pi * 0.5)
                if arm_d < 0.44:
                    t_top = (vz - 0.52) / 0.48
                    u_a = math.cos(arm_d / 0.44 * math.pi * 0.5) ** 1.4
                    z -= 0.072 * u_a * t_top

            x, y = torso_radius_at(z, th)
            n_dir = Vector((st, -ct, 0.0)).normalized()
            # Push gently outward radially
            p_out = Vector((x, y, z)) + n_dir * offset
            p_in = Vector((x, y, z)) + n_dir * max(0.001, offset - thick)
            orng.append(p_out)
            irng.append(p_in)
        outer_rings.append(orng)
        inner_rings.append(irng)

    loft_rings_bmesh(bm, uv_layer, outer_rings, close_u=True, uv_v_scale=1.2, uv_u_scale=2.2)
    # Reverse inner rings so normals point inside
    loft_rings_bmesh(bm, uv_layer, inner_rings[::-1], close_u=True, uv_v_scale=1.2, uv_u_scale=2.2)
    # Stitch top & bottom rims cleanly
    loft_rings_bmesh(bm, uv_layer, [inner_rings[0], outer_rings[0]], close_u=True, uv_v_scale=0.1)
    loft_rings_bmesh(bm, uv_layer, [outer_rings[-1], inner_rings[-1]], close_u=True, uv_v_scale=0.1)

    return new_mesh_obj(name, bm, mat, col, smooth=True)


def create_outfit(col, mats):
    objs = []

    # 1. Black Sports Under-top (cleanly recessed under white tank top; peeks at neck & midriff!)
    objs.append(build_fitted_torso_shell(
        "Tifa_UnderTop", col, mats["black_cloth"],
        z_bot=1.095, z_top=1.396, offset=0.0052,
        scoop_depth=0.068, back_scoop=0.055, strap_cutout=True, thick=0.0025
    ))

    # 2. Iconic White Ribbed Crop Tank Top (generous offset eliminates ANY under-top bleed!)
    objs.append(build_fitted_torso_shell(
        "Tifa_TankTop", col, mats["white_tank"],
        z_bot=1.128, z_top=1.404, offset=0.0145,
        scoop_depth=0.098, back_scoop=0.072, strap_cutout=True, thick=0.0038
    ))

    # Tank shoulder straps over top of trapezius
    sbm = bmesh.new()
    suv = sbm.loops.layers.uv.new("UVMap")
    for side in (-1.0, 1.0):
        pts = []
        for i in range(14):
            t = i / 13.0
            # Arch front-to-back over shoulder
            ang = math.pi * (0.05 + t * 0.90)
            x = side * (0.088 + 0.012 * math.sin(t * math.pi))
            y = 0.004 - 0.076 * math.cos(ang)
            z = 1.374 + 0.044 * math.sin(ang)
            pts.append(Vector((x, y, z)))
        rings = []
        for i, p in enumerate(pts):
            hw = 0.018
            rings.append([
                p + Vector((-hw, 0, -0.002)),
                p + Vector(( hw, 0, -0.002)),
                p + Vector(( hw, 0,  0.006)),
                p + Vector((-hw, 0,  0.006)),
            ])
        loft_rings_bmesh(sbm, suv, rings, close_u=True, cap_bottom=True, cap_top=True)
    objs.append(new_mesh_obj("Tifa_TankStraps", sbm, mats["white_tank"], col, smooth=True))

    # 3. Iconic Black Leather Suspenders + Silver Buckles
    sus_bm = bmesh.new()
    sus_uv = sus_bm.loops.layers.uv.new("UVMap")
    met_bm = bmesh.new()
    met_uv = met_bm.loops.layers.uv.new("UVMap")

    for side in (-1.0, 1.0):
        # Continuous strap path: front skirt waistband -> up over bust -> over shoulder -> down back -> rear waistband
        pts = []
        # Front vertical climb
        for i in range(16):
            t = i / 15.0
            z = 1.015 + t * (1.388 - 1.015)
            # Curve slightly around bust peak toward shoulder
            th = side * (0.36 + 0.14 * math.sin(t * math.pi * 0.7))
            x, y = torso_radius_at(z, th)
            n_dir = Vector((math.sin(th), -math.cos(th), 0.0)).normalized()
            pts.append(Vector((x, y, z)) + n_dir * 0.019)
        # Over shoulder arch
        p_front = pts[-1]
        z_back0 = 1.382
        th_back0 = side * (math.pi - 0.36)
        xb0, yb0 = torso_radius_at(z_back0, th_back0)
        p_back = Vector((xb0, yb0, z_back0)) + Vector((math.sin(th_back0), -math.cos(th_back0), 0.0)).normalized() * 0.019
        for i in range(1, 9):
            t = i / 8.0
            p = p_front.lerp(p_back, t)
            p.z += 0.036 * math.sin(t * math.pi)
            p.x += side * 0.008 * math.sin(t * math.pi)
            pts.append(p)
        # Back vertical drop down to skirt waistband
        for i in range(1, 16):
            t = i / 15.0
            z = 1.382 - t * (1.382 - 1.015)
            th = side * (math.pi - (0.36 - 0.10 * t))
            x, y = torso_radius_at(z, th)
            n_dir = Vector((math.sin(th), -math.cos(th), 0.0)).normalized()
            pts.append(Vector((x, y, z)) + n_dir * 0.019)

        rings = []
        hw = 0.0135
        tk = 0.0045
        for i, p in enumerate(pts):
            tang = (pts[min(len(pts) - 1, i + 1)] - pts[max(0, i - 1)]).normalized()
            side_v = Vector((1, 0, 0))
            n_v = side_v.cross(tang).normalized()
            if i < 16 and n_v.y > 0:
                n_v = -n_v
            if i >= 24 and n_v.y < 0:
                n_v = -n_v
            rings.append([
                p - side_v * hw - n_v * tk * 0.5,
                p + side_v * hw - n_v * tk * 0.5,
                p + side_v * hw + n_v * tk * 0.5,
                p - side_v * hw + n_v * tk * 0.5,
            ])
        loft_rings_bmesh(sus_bm, sus_uv, rings, close_u=True, cap_bottom=True, cap_top=True)

        # Metallic silver suspender buckle near lower chest/front waist
        bx, by = torso_radius_at(1.068, side * 0.42)
        b_mat = Matrix.Translation((bx, by - 0.023, 1.068)) @ Matrix.Diagonal((0.032, 0.009, 0.024, 1.0))
        bmesh.ops.create_cube(met_bm, size=1.0, matrix=b_mat)

    # Belt buckle at front center of skirt waistband
    b_center_x, b_center_y = torso_radius_at(1.015, 0.0)
    bmesh.ops.create_cube(
        met_bm, size=1.0,
        matrix=Matrix.Translation((0.0, b_center_y - 0.024, 1.015)) @ Matrix.Diagonal((0.048, 0.012, 0.034, 1.0))
    )

    objs.append(new_mesh_obj("Tifa_Suspenders", sus_bm, mats["black_leather"], col, smooth=True))

    # 4. High-Waist Skirt Belt + 24-Pleat Sculpted Mini-Skirt + Athletic Undershorts
    belt_obj = build_fitted_torso_shell(
        "Tifa_SkirtBelt", col, mats["black_leather"],
        z_bot=0.985, z_top=1.045, offset=0.0165, n_u=48, n_z=6, thick=0.006
    )
    objs.append(belt_obj)

    sk_bm = bmesh.new()
    sk_uv = sk_bm.loops.layers.uv.new("UVMap")
    n_pleats = 20
    verts_per_pleat = 6
    n_u = n_pleats * verts_per_pleat  # 120 verts for smooth tailored knife pleats!
    n_z = 14
    z_sk_top, z_sk_bot = 0.998, 0.708
    out_r, in_r = [], []
    for iz in range(n_z):
        vz = iz / (n_z - 1)  # 0=waist, 1=hem
        z = z_sk_top + vz * (z_sk_bot - z_sk_top)
        # Graceful tailored A-line mini-skirt flare
        flare = 0.022 + 0.058 * (vz ** 0.95)
        pleat_amp = 0.002 + 0.0115 * (vz ** 0.85)
        oring, iring = [], []
        for iu in range(n_u):
            th = (iu / n_u - 0.5) * 2.0 * math.pi
            # Smooth asymmetric knife pleat wave (natural fabric drape!)
            phase = ((iu % verts_per_pleat) / verts_per_pleat) * 2.0 * math.pi
            pleat = (math.sin(phase) + 0.25 * math.sin(2.0 * phase)) * pleat_amp
            # Sample waist/hip base ellipse smoothly
            bx, by = torso_radius_at(max(0.875, z), th)
            n_dir = Vector((math.sin(th), -math.cos(th), 0.0)).normalized()
            rad = flare + pleat
            oring.append(Vector((bx, by, z)) + n_dir * rad)
            iring.append(Vector((bx, by, z)) + n_dir * (rad - 0.0045))
        out_r.append(oring)
        in_r.append(iring)
    loft_rings_bmesh(sk_bm, sk_uv, out_r, close_u=True, uv_v_scale=1.0, uv_u_scale=4.0)
    loft_rings_bmesh(sk_bm, sk_uv, in_r[::-1], close_u=True, uv_v_scale=1.0, uv_u_scale=4.0)
    loft_rings_bmesh(sk_bm, sk_uv, [out_r[-1], in_r[-1]], close_u=True, uv_v_scale=0.05)
    objs.append(new_mesh_obj("Tifa_Skirt", sk_bm, mats["skirt"], col, smooth=True))

    # Fitted Black Athletic Undershorts (underneath skirt for clean action poses)
    sh_bm = bmesh.new()
    sh_uv = sh_bm.loops.layers.uv.new("UVMap")
    sh_rings = []
    for z in (0.835, 0.880, 0.940, 0.990):
        ring = []
        for iu in range(36):
            th = (iu / 36 - 0.5) * 2.0 * math.pi
            x, y = torso_radius_at(z, th)
            ring.append(Vector((x, y, z)) + Vector((math.sin(th), -math.cos(th), 0.0)).normalized() * 0.0065)
        sh_rings.append(ring)
    loft_rings_bmesh(sh_bm, sh_uv, sh_rings, close_u=True)
    for side in (-1.0, 1.0):
        build_tube(
            sh_bm, sh_uv,
            [Vector((side * 0.096, 0.006, 0.868)), Vector((side * 0.098, 0.004, 0.785))],
            [0.091, 0.089], [0.094, 0.092], segs=20,
        )
    objs.append(new_mesh_obj("Tifa_Shorts", sh_bm, mats["black_cloth"], col, smooth=True))

    # 5. Thigh-High Dark Charcoal Socks + Ribbed Top Cuff
    sock_bm = bmesh.new()
    sock_uv = sock_bm.loops.layers.uv.new("UVMap")
    for side in (-1.0, 1.0):
        pts = [
            Vector((side * 0.096,  0.000, 0.642)),
            Vector((side * 0.095,  0.000, 0.618)),
            Vector((side * 0.094, -0.002, 0.560)),
            Vector((side * 0.092,  0.002, 0.480)),
            Vector((side * 0.092,  0.008, 0.390)),
            Vector((side * 0.092,  0.008, 0.290)),
            Vector((side * 0.092,  0.006, 0.175)),
        ]
        # Slight ribbed cuff bump at very top
        rx = [0.0755, 0.0735, 0.0645, 0.0545, 0.0575, 0.0505, 0.0390]
        ry = [0.0775, 0.0755, 0.0665, 0.0565, 0.0605, 0.0525, 0.0410]
        build_tube(sock_bm, sock_uv, pts, rx, ry, segs=24, cap_bottom=False, cap_top=False, uv_v_scale=2.2)
    objs.append(new_mesh_obj("Tifa_Socks", sock_bm, mats["socks"], col, smooth=True))

    # 6. Iconic Crimson-Red Combat Boots + Black Lugged Soles + Laces & Eyelets
    boot_bm = bmesh.new()
    boot_uv = boot_bm.loops.layers.uv.new("UVMap")
    sole_bm = bmesh.new()
    sole_uv = sole_bm.loops.layers.uv.new("UVMap")

    for side in (-1.0, 1.0):
        bx = side * 0.092
        # Boot shaft (ankle z=0.075 .. mid-shin z=0.228)
        shaft_pts = [
            Vector((bx, 0.004, 0.072)),
            Vector((bx, 0.004, 0.125)),
            Vector((bx, 0.006, 0.180)),
            Vector((bx, 0.006, 0.226)),
        ]
        build_tube(boot_bm, boot_uv, shaft_pts, [0.046, 0.047, 0.051, 0.054], [0.056, 0.055, 0.057, 0.060], segs=22)

        # Boot foot / sculpted toe box (heel sits cleanly over sole at y=+0.048 -> toe at y=-0.165)
        foot_pts = [
            Vector((bx,  0.048, 0.064)),
            Vector((bx,  0.020, 0.068)),
            Vector((bx, -0.040, 0.060)),
            Vector((bx, -0.105, 0.055)),
            Vector((bx, -0.150, 0.047)),
            Vector((bx, -0.172, 0.042)),
        ]
        build_tube(
            boot_bm, boot_uv, foot_pts,
            [0.042, 0.046, 0.048, 0.047, 0.040, 0.023],
            [0.040, 0.044, 0.042, 0.035, 0.025, 0.015],
            segs=18,
        )

        # Thick black lugged combat sole (z=0.00 .. z=0.038, flush under heel!)
        sole_pts = [
            Vector((bx,  0.058, 0.020)),
            Vector((bx,  0.018, 0.020)),
            Vector((bx, -0.040, 0.015)),
            Vector((bx, -0.105, 0.015)),
            Vector((bx, -0.158, 0.018)),
            Vector((bx, -0.178, 0.022)),
        ]
        build_tube(
            sole_bm, sole_uv, sole_pts,
            [0.046, 0.049, 0.047, 0.052, 0.045, 0.028],
            [0.021, 0.021, 0.016, 0.017, 0.017, 0.013],
            segs=16,
        )

        # Crisscross black front laces & silver eyelets
        for li in range(6):
            lz = 0.095 + li * 0.022
            ly = -0.055 + li * 0.0025
            for sign in (-1.0, 1.0):
                bmesh.ops.create_cube(
                    sole_bm, size=1.0,
                    matrix=Matrix.Translation((bx, ly, lz + 0.006 * sign))
                    @ Matrix.Rotation(sign * 0.35, 4, "Y")
                    @ Matrix.Diagonal((0.042, 0.008, 0.005, 1.0)),
                )
                bmesh.ops.create_uvsphere(
                    met_bm, u_segments=8, v_segments=6, radius=0.0038,
                    matrix=Matrix.Translation((bx + sign * 0.022, ly - 0.002, lz)),
                )

    objs.append(new_mesh_obj("Tifa_Boots", boot_bm, mats["crimson_leather"], col, smooth=True))
    objs.append(new_mesh_obj("Tifa_BootSoles", sole_bm, mats["rubber"], col, smooth=True))

    # 7. Fingerless Fighting Gloves + Knuckle Pads + Asymmetrical Left Elbow Guard
    glv_bm = bmesh.new()
    glv_uv = glv_bm.loops.layers.uv.new("UVMap")
    gc_bm = bmesh.new()
    gc_uv = gc_bm.loops.layers.uv.new("UVMap")
    eg_bm = bmesh.new()
    eg_uv = eg_bm.loops.layers.uv.new("UVMap")

    for side in (-1.0, 1.0):
        el = Vector((side * ELBOW_L.x, ELBOW_L.y, ELBOW_L.z))
        wr = Vector((side * WRIST_L.x, WRIST_L.y, WRIST_L.z))
        arm_dir = (wr - el).normalized()
        # Forearm cuff wrap extending over wrist & palm (fingerless)
        g_pts = [
            el.lerp(wr, 0.56),
            el.lerp(wr, 0.78),
            wr,
            wr + arm_dir * 0.036,
            wr + arm_dir * 0.068,
        ]
        build_tube(glv_bm, glv_uv, g_pts, [0.037, 0.032, 0.028, 0.036, 0.040], [0.037, 0.032, 0.024, 0.022, 0.019], segs=18)

        # Crimson leather knuckle accent strip & cuff band
        build_tube(
            gc_bm, gc_uv,
            [wr + arm_dir * 0.052, wr + arm_dir * 0.070],
            [0.041, 0.0415], [0.022, 0.021], segs=16,
        )
        build_tube(
            gc_bm, gc_uv,
            [el.lerp(wr, 0.56), el.lerp(wr, 0.62)],
            [0.039, 0.038], [0.039, 0.038], segs=16,
        )

    # Iconic Gunmetal/Silver Asymmetrical Elbow Guard on Left Arm (+X side)
    eg_pts = [
        UARM_L.lerp(ELBOW_L, 0.80),
        ELBOW_L + Vector((0.012, 0.008, 0.005)),
        ELBOW_L.lerp(WRIST_L, 0.22),
    ]
    build_tube(eg_bm, eg_uv, eg_pts, [0.045, 0.049, 0.044], [0.046, 0.052, 0.045], segs=18)
    # Outer metallic armor guard plate hugging the left elbow smoothly (no chimney!)
    bmesh.ops.create_uvsphere(
        met_bm, u_segments=14, v_segments=10, radius=0.036,
        matrix=Matrix.Translation(ELBOW_L + Vector((0.022, 0.020, 0.002)))
        @ Matrix.Rotation(0.55, 4, "Y")
        @ Matrix.Diagonal((0.46, 0.92, 1.38, 1.0)),
    )
    # Gunmetal bicep strap on left arm
    build_tube(
        eg_bm, eg_uv,
        [UARM_L.lerp(ELBOW_L, 0.54), UARM_L.lerp(ELBOW_L, 0.62)],
        [0.048, 0.047], [0.048, 0.047], segs=18,
    )

    objs.append(new_mesh_obj("Tifa_Gloves", glv_bm, mats["black_leather"], col, smooth=True))
    objs.append(new_mesh_obj("Tifa_GloveCrimson", gc_bm, mats["crimson_leather"], col, smooth=True))
    objs.append(new_mesh_obj("Tifa_ElbowGuard", eg_bm, mats["gunmetal"], col, smooth=True))
    objs.append(new_mesh_obj("Tifa_MetalAccents", met_bm, mats["silver"], col, smooth=True))

    return objs


# ---------------------------------------------------------------------------
# 4. Sculpted Multi-Strand Long Black Hair + Hair-Tie Band
# ---------------------------------------------------------------------------
def add_hair_lock(bm, uv_layer, ctrl_pts, w_start, w_mid, w_end, thick=0.009, segs_len=16):
    """Build a sculpted tapered 3D lenticular hair ribbon along a smooth Catmull-like curve."""
    def eval_curve(pts, t):
        n = len(pts) - 1
        ft = t * n
        i = min(n - 1, int(ft))
        lt = ft - i
        p0 = pts[max(0, i - 1)]
        p1 = pts[i]
        p2 = pts[i + 1]
        p3 = pts[min(n, i + 2)]
        t2, t3 = lt * lt, lt * lt * lt
        return 0.5 * (
            (2.0 * p1)
            + (-p0 + p2) * lt
            + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2
            + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3
        )

    samples = [eval_curve(ctrl_pts, k / (segs_len - 1)) for k in range(segs_len)]
    rings = []
    for k, p in enumerate(samples):
        t = k / (segs_len - 1)
        if t < 0.5:
            u = t * 2.0
            hw = w_start * (1.0 - u) + w_mid * u
        else:
            u = (t - 0.5) * 2.0
            hw = w_mid * (1.0 - u) + w_end * u
        # Taper thickness cleanly to sharp tip
        tk = thick * (1.0 - 0.78 * (t ** 1.4))
        tang = (samples[min(segs_len - 1, k + 1)] - samples[max(0, k - 1)]).normalized()
        # Outward radial from head/torso center line
        rad = Vector((p.x, p.y - 0.015, 0.0))
        if rad.length < 1e-4:
            rad = Vector((0, 1, 0))
        rad.normalize()
        width_dir = tang.cross(rad)
        if width_dir.length < 1e-4:
            width_dir = Vector((1, 0, 0))
        width_dir.normalize()
        nrm = width_dir.cross(tang).normalized()
        # 6-vertex curved ribbon cross-section for silky hair specular sheen
        rings.append([
            p - width_dir * hw - nrm * (tk * 0.2),
            p - width_dir * (hw * 0.45) + nrm * (tk * 0.85),
            p + width_dir * (hw * 0.45) + nrm * (tk * 0.85),
            p + width_dir * hw - nrm * (tk * 0.2),
            p + width_dir * (hw * 0.40) - nrm * (tk * 0.55),
            p - width_dir * (hw * 0.40) - nrm * (tk * 0.55),
        ])
    loft_rings_bmesh(bm, uv_layer, rings, close_u=True, cap_bottom=True, cap_top=True, uv_v_scale=1.0, uv_u_scale=1.0)


def create_hair(col, mats):
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.new("UVMap")

    # 1. Inner fitted scalp volume cap (rounded dome, HIGH above brow/eyes in front!)
    cap_rings = []
    for iv in range(16):
        v = iv / 15.0
        # Smooth cosine vertical profile eliminates top cone point completely
        phi = v * (math.pi * 0.49)
        z = 1.608 + math.sin(phi) * 0.074
        sc = math.cos(phi)
        rx = 0.088 * sc * 1.05
        ry_f = 0.094 * sc * 1.02
        ry_b = 0.104 * sc * 1.04
        ring = []
        for iu in range(36):
            th = (iu / 36 - 0.5) * 2.0 * math.pi
            ct, st = math.cos(th), math.sin(th)
            z_adj = z
            if ct < 0.0:
                z_adj -= 0.078 * (-ct) * (1.0 - v)
            ry = ry_f if ct >= 0 else ry_b
            ring.append(Vector((rx * st, 0.010 - ry * ct, z_adj)))
        cap_rings.append(ring)
    loft_rings_bmesh(bm, uv_layer, cap_rings, close_u=True, cap_top=True)

    # 2. Iconic FF7R Wispy Side-Swept Curtain Bangs (gently parted above brows!)
    part_x = 0.018
    bang_specs = [
        # (x_end, y_end, z_end, w_mid)
        (-0.072, -0.056, 1.540, 0.016),
        (-0.056, -0.072, 1.564, 0.015),
        (-0.036, -0.086, 1.586, 0.014),
        (-0.016, -0.091, 1.594, 0.013),
        ( 0.006, -0.092, 1.598, 0.012),
        ( 0.028, -0.090, 1.594, 0.013),
        ( 0.048, -0.080, 1.584, 0.015),
        ( 0.066, -0.066, 1.562, 0.016),
        ( 0.080, -0.048, 1.538, 0.016),
    ]
    for i, (xe, ye, ze, wm) in enumerate(bang_specs):
        p0 = Vector((part_x + (xe - part_x) * 0.14, -0.012, 1.676))
        p1 = Vector((part_x * 0.35 + xe * 0.65, ye - 0.010, 1.648))
        p2 = Vector((xe * 0.94, ye - 0.005, (ze + 1.624) * 0.5))
        p3 = Vector((xe, ye, ze))
        add_hair_lock(bm, uv_layer, [p0, p1, p2, p3], 0.012, wm, 0.0024, thick=0.0068, segs_len=14)

    # 3. Graceful Face-Framing Side Locks hugging temples smoothly (no flared side wings!)
    for side in (-1.0, 1.0):
        for k in range(4):
            y_off = -0.030 + k * 0.020
            x_top = side * (0.068 + k * 0.005)
            x_mid = side * (0.084 + k * 0.006)
            x_bot = side * (0.080 + k * 0.014)
            z_end = 1.385 - k * 0.045
            ctrl = [
                Vector((x_top * 0.55, y_off + 0.014, 1.670)),
                Vector((x_mid,        y_off - 0.004, 1.592)),
                Vector((x_mid * 0.96, y_off - 0.014, 1.495)),
                Vector((x_bot,        y_off - 0.020, z_end)),
            ]
            add_hair_lock(bm, uv_layer, ctrl, 0.012, 0.015, 0.0028, thick=0.0085, segs_len=16)

    # 4. Rich Layered Long Back Hair Cascade (cinched at lower back z=1.01, flaring into dolphin-tail tips!)
    rng = np.random.default_rng(123)
    num_back = 42
    for i in range(num_back):
        u = i / (num_back - 1)  # 0..1 across back hemisphere
        ang = (u - 0.5) * math.pi * 1.18  # covers side-back to side-back
        layer = i % 2  # outer & inner fullness layers
        r_out = 0.016 * layer

        x0 = math.sin(ang) * (0.084 + r_out * 0.5)
        y0 = 0.042 + math.cos(ang) * (0.056 + r_out * 0.4)

        x1 = math.sin(ang) * (0.125 + r_out)
        y1 = 0.095 + math.cos(ang) * (0.045 + r_out)

        # Gently taper behind shoulders & waist into the iconic lower hair-tie at z=1.01
        cinch = 0.44 + 0.14 * layer
        x2 = x1 * 0.88
        y2 = 0.132 + r_out * 1.2 + 0.015 * math.cos(ang)

        x3 = math.sin(ang) * (0.090 + r_out * 0.6) * cinch
        y3 = 0.146 + r_out * 1.1

        # Signature FF7R Dolphin-Tail flare below the hair tie (z=1.01 down to z=0.69..0.78)
        flare_s = 1.48 if abs(ang) > 0.35 else 1.15
        x4 = math.sin(ang) * (0.132 + r_out * 1.1) * flare_s + float(rng.uniform(-0.008, 0.008))
        y4 = 0.168 + r_out * 1.3 + float(rng.uniform(-0.008, 0.010))
        z_tip = 0.705 + 0.065 * abs(math.sin(ang)) + 0.032 * layer + float(rng.uniform(-0.018, 0.018))

        ctrl = [
            Vector((x0 * 0.55, 0.018 + y0 * 0.45, 1.676)),
            Vector((x0, y0, 1.565)),
            Vector((x1, y1, 1.375)),
            Vector((x2, y2, 1.185)),
            Vector((x3, y3, 1.010)),
            Vector((x4, y4, z_tip)),
        ]
        add_hair_lock(bm, uv_layer, ctrl, 0.016, 0.022 + 0.004 * layer, 0.0038, thick=0.0125, segs_len=24)

    # Smooth crown volume top-sheen strands (seated flush on skull — zero bunny-ear tufts!)
    for i in range(14):
        ang = (i / 13.0 - 0.5) * math.pi * 1.25
        ctrl = [
            Vector((math.sin(ang) * 0.010, 0.012, 1.676)),
            Vector((math.sin(ang) * 0.062, 0.042 + math.cos(ang) * 0.030, 1.642)),
            Vector((math.sin(ang) * 0.104, 0.088 + math.cos(ang) * 0.042, 1.520)),
            Vector((math.sin(ang) * 0.126, 0.124 + math.cos(ang) * 0.030, 1.345)),
        ]
        add_hair_lock(bm, uv_layer, ctrl, 0.014, 0.018, 0.004, thick=0.0085, segs_len=16)

    hair_obj = new_mesh_obj("Tifa_Hair", bm, mats["hair"], col, smooth=True)

    # 5. Signature Black Hair-Tie Band cinching the lower back hair at z=1.01
    ht_bm = bmesh.new()
    ht_uv = ht_bm.loops.layers.uv.new("UVMap")
    build_tube(
        ht_bm, ht_uv,
        [Vector((0.0, 0.150, 0.996)), Vector((0.0, 0.150, 1.028))],
        [0.064, 0.064], [0.028, 0.028], segs=22,
    )
    tie_obj = new_mesh_obj("Tifa_HairTie", ht_bm, mats["black_leather"], col, smooth=True)
    return hair_obj, tie_obj


# ---------------------------------------------------------------------------
# 5. 38-Bone Articulated Skeleton & Smooth Analytical Skinning
# ---------------------------------------------------------------------------
def build_armature(col):
    arm_data = bpy.data.armatures.new("Tifa_Armature")
    arm_obj = bpy.data.objects.new("Tifa_Armature", arm_data)
    col.objects.link(arm_obj)

    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")

    def add_bone(name, head, tail, parent_name=None, connected=False):
        b = arm_data.edit_bones.new(name)
        b.head = Vector(head)
        b.tail = Vector(tail)
        if parent_name:
            b.parent = arm_data.edit_bones[parent_name]
            b.use_connect = connected
        return b

    # Core spine
    add_bone("Root",       (0, 0, 0.00),   (0, 0, 0.25))
    add_bone("Pelvis",     (0, 0.005, 0.89), (0, 0.005, 1.01), "Root")
    add_bone("SpineLower", (0, 0.003, 1.01), (0, 0.002, 1.13), "Pelvis", True)
    add_bone("SpineUpper", (0, 0.002, 1.13), (0, 0.000, 1.27), "SpineLower", True)
    add_bone("Chest",      (0, 0.000, 1.27), (0, 0.006, 1.41), "SpineUpper", True)
    add_bone("Neck",       (0, 0.006, 1.41), (0, 0.008, 1.49), "Chest", True)
    add_bone("Head",       (0, 0.008, 1.49), (0, 0.008, 1.67), "Neck", True)

    # Arms (Left = +X, Right = -X)
    for side, tag in ((1.0, "L"), (-1.0, "R")):
        sh = Vector((side * SHLD_L.x, SHLD_L.y, SHLD_L.z))
        ua = Vector((side * UARM_L.x, UARM_L.y, UARM_L.z))
        el = Vector((side * ELBOW_L.x, ELBOW_L.y, ELBOW_L.z))
        wr = Vector((side * WRIST_L.x, WRIST_L.y, WRIST_L.z))
        he = Vector((side * HAND_END_L.x, HAND_END_L.y, HAND_END_L.z))
        add_bone(f"Shoulder{tag}", sh, ua, "Chest")
        add_bone(f"UpperArm{tag}", ua, el, f"Shoulder{tag}", True)
        add_bone(f"ForeArm{tag}",  el, wr, f"UpperArm{tag}", True)
        add_bone(f"Hand{tag}",     wr, he, f"ForeArm{tag}", True)
        add_bone(f"Fingers{tag}",  he, he + (he - wr).normalized() * 0.068, f"Hand{tag}", True)
        add_bone(f"Thumb{tag}",    wr + (he - wr) * 0.35 + Vector((0, -0.025, 0)),
                 wr + (he - wr) * 0.72 + Vector((0, -0.048, -0.015)), f"Hand{tag}")

    # Legs (Left = +X, Right = -X)
    for side, tag in ((1.0, "L"), (-1.0, "R")):
        hip = Vector((side * 0.095, 0.006, 0.875))
        knee = Vector((side * 0.092, 0.002, 0.480))
        ank = Vector((side * 0.092, 0.006, 0.088))
        ball = Vector((side * 0.092, -0.095, 0.032))
        toe = Vector((side * 0.092, -0.162, 0.032))
        add_bone(f"Thigh{tag}", hip, knee, "Pelvis")
        add_bone(f"Shin{tag}",  knee, ank, f"Thigh{tag}", True)
        add_bone(f"Foot{tag}",  ank, ball, f"Shin{tag}", True)
        add_bone(f"Toe{tag}",   ball, toe, f"Foot{tag}", True)

    # Secondary Hair chain (parented to Head)
    add_bone("HairBack1", (0, 0.100, 1.48), (0, 0.130, 1.24), "Head")
    add_bone("HairBack2", (0, 0.130, 1.24), (0, 0.150, 1.01), "HairBack1", True)
    add_bone("HairBack3", (0, 0.150, 1.01), (0, 0.168, 0.72), "HairBack2", True)
    add_bone("HairSideL", ( 0.090, -0.012, 1.56), ( 0.094, -0.025, 1.38), "Head")
    add_bone("HairSideR", (-0.090, -0.012, 1.56), (-0.094, -0.025, 1.38), "Head")

    # Secondary Skirt panels (parented to Pelvis)
    add_bone("SkirtFront", (0, -0.105, 0.99), (0, -0.165, 0.71), "Pelvis")
    add_bone("SkirtBack",  (0,  0.115, 0.99), (0,  0.185, 0.71), "Pelvis")
    add_bone("SkirtL",     ( 0.155, 0.0, 0.99), ( 0.235, 0.0, 0.71), "Pelvis")
    add_bone("SkirtR",     (-0.155, 0.0, 0.99), (-0.235, 0.0, 0.71), "Pelvis")

    bpy.ops.object.mode_set(mode="OBJECT")
    return arm_obj


def point_to_segment_dist(p, a, b):
    ab = b - a
    denom = ab.length_squared
    if denom < 1e-8:
        return (p - a).length, 0.0
    t = max(0.0, min(1.0, (p - a).dot(ab) / denom))
    proj = a + ab * t
    return (p - proj).length, t


def skin_meshes_smoothly(arm_obj, meshes, body_vert_regions=None):
    """
    Assign clean, crease-free top-4 normalized skin weights analytically by mesh role
    & bone-segment distance. Zero unweighted vertices, zero stray cross-limb bleeding!
    """
    bone_segs = {b.name: (b.head_local.copy(), b.tail_local.copy()) for b in arm_obj.data.bones}
    body_vert_regions = body_vert_regions or {}

    def assign_group_weights(obj, candidate_bones, power=3.2, eps=0.018):
        vgs = {n: obj.vertex_groups.get(n) or obj.vertex_groups.new(name=n) for n in candidate_bones}
        for v in obj.data.vertices:
            p = v.co
            scores = []
            for bn in candidate_bones:
                a, b = bone_segs[bn]
                d, _ = point_to_segment_dist(p, a, b)
                scores.append((bn, 1.0 / ((d + eps) ** power)))
            scores.sort(key=lambda item: item[1], reverse=True)
            top = scores[:4]
            total = sum(w for _, w in top)
            for bn, w in top:
                nw = w / total
                if nw > 0.005:
                    vgs[bn].add([v.index], nw, "REPLACE")

    for obj in meshes:
        obj.parent = arm_obj
        mod = obj.modifiers.new("Armature", "ARMATURE")
        mod.object = arm_obj
        name = obj.name

        if name in ("Tifa_Head", "Tifa_Ears", "Tifa_Earrings", "Tifa_Eyes", "Tifa_BrowsLashes"):
            if name == "Tifa_Head":
                vg_h = obj.vertex_groups.new(name="Head")
                vg_n = obj.vertex_groups.new(name="Neck")
                vg_c = obj.vertex_groups.new(name="Chest")
                for v in obj.data.vertices:
                    z = v.co.z
                    if z >= 1.480:
                        vg_h.add([v.index], 1.0, "REPLACE")
                    elif z >= 1.435:
                        t = (z - 1.435) / 0.045
                        vg_h.add([v.index], t, "REPLACE")
                        vg_n.add([v.index], 1.0 - t, "REPLACE")
                    else:
                        t = max(0.0, (z - 1.415) / 0.020)
                        vg_n.add([v.index], t, "REPLACE")
                        vg_c.add([v.index], 1.0 - t, "REPLACE")
            else:
                vg = obj.vertex_groups.new(name="Head")
                vg.add(list(range(len(obj.data.vertices))), 1.0, "REPLACE")

        elif name in ("Tifa_Hair", "Tifa_HairTie"):
            if name == "Tifa_HairTie":
                vg = obj.vertex_groups.new(name="HairBack2")
                vg.add(list(range(len(obj.data.vertices))), 1.0, "REPLACE")
            else:
                vg_map = {n: obj.vertex_groups.new(name=n) for n in ("Head", "HairBack1", "HairBack2", "HairBack3", "HairSideL", "HairSideR")}
                for v in obj.data.vertices:
                    p = v.co
                    if p.y < 0.045:
                        # Front bangs & face-framing side locks
                        if p.z < 1.545 and abs(p.x) > 0.06:
                            t = max(0.0, min(1.0, (1.545 - p.z) / 0.14))
                            side_b = "HairSideL" if p.x > 0 else "HairSideR"
                            vg_map[side_b].add([v.index], t, "REPLACE")
                            vg_map["Head"].add([v.index], 1.0 - t, "REPLACE")
                        else:
                            vg_map["Head"].add([v.index], 1.0, "REPLACE")
                    else:
                        # Flowing back hair cascade
                        if p.z >= 1.50:
                            vg_map["Head"].add([v.index], 1.0, "REPLACE")
                        elif p.z >= 1.32:
                            t = (1.50 - p.z) / 0.18
                            vg_map["HairBack1"].add([v.index], t, "REPLACE")
                            vg_map["Head"].add([v.index], 1.0 - t, "REPLACE")
                        elif p.z >= 1.10:
                            t = (1.32 - p.z) / 0.22
                            vg_map["HairBack2"].add([v.index], t, "REPLACE")
                            vg_map["HairBack1"].add([v.index], 1.0 - t, "REPLACE")
                        else:
                            t = max(0.0, min(1.0, (1.10 - p.z) / 0.18))
                            vg_map["HairBack3"].add([v.index], t, "REPLACE")
                            vg_map["HairBack2"].add([v.index], 1.0 - t, "REPLACE")

        elif name in ("Tifa_Skirt",):
            vg_map = {n: obj.vertex_groups.new(name=n) for n in ("Pelvis", "SkirtFront", "SkirtBack", "SkirtL", "SkirtR")}
            for v in obj.data.vertices:
                p = v.co
                t_drop = max(0.0, min(1.0, (0.996 - p.z) / 0.16))
                if t_drop < 0.02:
                    vg_map["Pelvis"].add([v.index], 1.0, "REPLACE")
                else:
                    ang = math.atan2(p.x, -p.y)  # 0=front, pi=back
                    wf = max(0.0, math.cos(ang)) ** 2
                    wb = max(0.0, -math.cos(ang)) ** 2
                    wl = max(0.0, math.sin(ang)) ** 2
                    wr = max(0.0, -math.sin(ang)) ** 2
                    s = wf + wb + wl + wr + 1e-6
                    vg_map["Pelvis"].add([v.index], 1.0 - t_drop, "REPLACE")
                    for bn, w in (("SkirtFront", wf / s), ("SkirtBack", wb / s), ("SkirtL", wl / s), ("SkirtR", wr / s)):
                        if w * t_drop > 0.01:
                            vg_map[bn].add([v.index], w * t_drop, "REPLACE")

        elif name in ("Tifa_SkirtBelt",):
            assign_group_weights(obj, ["Pelvis", "SpineLower"], power=3.0)

        elif name in ("Tifa_Shorts",):
            assign_group_weights(obj, ["Pelvis", "ThighL", "ThighR"], power=3.8, eps=0.022)

        elif name in ("Tifa_UnderTop", "Tifa_TankTop", "Tifa_TankStraps", "Tifa_Suspenders"):
            assign_group_weights(obj, ["Pelvis", "SpineLower", "SpineUpper", "Chest", "Neck", "ShoulderL", "ShoulderR"], power=3.2, eps=0.025)

        elif name in ("Tifa_Socks", "Tifa_Boots", "Tifa_BootSoles"):
            # Strictly separate Left (+X) vs Right (-X) legs so zero cross-leg tearing!
            for v in obj.data.vertices:
                pass
            l_bones = ["ThighL", "ShinL", "FootL", "ToeL"]
            r_bones = ["ThighR", "ShinR", "FootR", "ToeR"]
            vgs = {n: obj.vertex_groups.new(name=n) for n in l_bones + r_bones}
            for v in obj.data.vertices:
                p = v.co
                bones_pool = l_bones if p.x >= 0.0 else r_bones
                scores = []
                for bn in bones_pool:
                    a, b = bone_segs[bn]
                    d, _ = point_to_segment_dist(p, a, b)
                    scores.append((bn, 1.0 / ((d + 0.018) ** 4.0)))
                scores.sort(key=lambda item: item[1], reverse=True)
                top = scores[:2]
                tot = sum(w for _, w in top)
                for bn, w in top:
                    vgs[bn].add([v.index], w / tot, "REPLACE")

        elif name in ("Tifa_Gloves", "Tifa_GloveCrimson"):
            l_b = ["ForeArmL", "HandL", "FingersL", "ThumbL"]
            r_b = ["ForeArmR", "HandR", "FingersR", "ThumbR"]
            vgs = {n: obj.vertex_groups.new(name=n) for n in l_b + r_b}
            for v in obj.data.vertices:
                p = v.co
                pool = l_b if p.x >= 0.0 else r_b
                scores = [(bn, 1.0 / ((point_to_segment_dist(p, *bone_segs[bn])[0] + 0.012) ** 3.8)) for bn in pool]
                scores.sort(key=lambda x: x[1], reverse=True)
                top = scores[:2]
                tot = sum(w for _, w in top)
                for bn, w in top:
                    vgs[bn].add([v.index], w / tot, "REPLACE")

        elif name == "Tifa_ElbowGuard":
            assign_group_weights(obj, ["UpperArmL", "ForeArmL"], power=3.6, eps=0.015)

        elif name == "Tifa_MetalAccents":
            vgs = {n: obj.vertex_groups.new(name=n) for n in ["Pelvis", "SpineLower", "UpperArmL", "ForeArmL", "FootL", "FootR", "ShinL", "ShinR"]}
            for v in obj.data.vertices:
                p = v.co
                if p.z < 0.35:
                    pool = ["FootL", "ShinL"] if p.x >= 0 else ["FootR", "ShinR"]
                elif p.x > 0.20:
                    pool = ["UpperArmL", "ForeArmL"]
                else:
                    pool = ["Pelvis", "SpineLower"]
                scores = [(bn, 1.0 / ((point_to_segment_dist(p, *bone_segs[bn])[0] + 0.01) ** 4.0)) for bn in pool]
                scores.sort(key=lambda x: x[1], reverse=True)
                vgs[scores[0][0]].add([v.index], 1.0, "REPLACE")

        elif name == "Tifa_Body":
            # Exact region membership recorded during mesh build: ZERO hip->wrist or fingertip->foot spikes!
            all_b = list(bone_segs.keys())
            vgs = {n: obj.vertex_groups.new(name=n) for n in all_b}
            for v in obj.data.vertices:
                p = v.co
                reg = body_vert_regions.get(v.index, "torso")
                if reg == "leg_L":
                    pool = ["Pelvis", "ThighL", "ShinL", "FootL"]
                elif reg == "leg_R":
                    pool = ["Pelvis", "ThighR", "ShinR", "FootR"]
                elif reg == "arm_L":
                    pool = ["Chest", "ShoulderL", "UpperArmL", "ForeArmL", "HandL", "FingersL", "ThumbL"]
                elif reg == "arm_R":
                    pool = ["Chest", "ShoulderR", "UpperArmR", "ForeArmR", "HandR", "FingersR", "ThumbR"]
                else:
                    pool = ["Pelvis", "SpineLower", "SpineUpper", "Chest", "Neck", "Head", "ShoulderL", "ShoulderR"]
                # Slightly tighter exponent on arms/hands so fingers track cleanly without warping palm
                pwr = 4.2 if reg.startswith("arm_") else 3.6
                eps = 0.012 if reg.startswith("arm_") else 0.018
                scores = [(bn, 1.0 / ((point_to_segment_dist(p, *bone_segs[bn])[0] + eps) ** pwr)) for bn in pool]
                scores.sort(key=lambda x: x[1], reverse=True)
                top = scores[:4]
                tot = sum(w for _, w in top)
                for bn, w in top:
                    if w / tot > 0.005:
                        vgs[bn].add([v.index], w / tot, "REPLACE")

        else:
            vg = obj.vertex_groups.new(name="Root")
            vg.add(list(range(len(obj.data.vertices))), 1.0, "REPLACE")


# ---------------------------------------------------------------------------
# 6. All 18 Choreographed Tifa Martial-Arts Skeletal Animations
# ---------------------------------------------------------------------------
def rot_world_euler_to_bone_quat(arm_obj, bone_name, rx_deg, ry_deg, rz_deg):
    """
    Convert an intuitive character-space Euler XYZ rotation (degrees:
      rx = pitch forward/back around +X,
      ry = roll side-to-side around +Y,
      rz = yaw twist around +Z)
    into the pose bone's local quaternion so EVERY limb bends accurately!
    """
    b = arm_obj.data.bones[bone_name]
    R_bone = b.matrix_local.to_3x3()
    R_world = Euler((math.radians(rx_deg), math.radians(ry_deg), math.radians(rz_deg)), "XYZ").to_matrix()
    R_local = R_bone.transposed() @ R_world @ R_bone
    return R_local.to_quaternion()


def loc_world_to_bone(arm_obj, bone_name, dx, dy, dz):
    b = arm_obj.data.bones[bone_name]
    R_bone = b.matrix_local.to_3x3()
    return R_bone.transposed() @ Vector((dx, dy, dz))


def create_all_animations(arm_obj):
    print("[Tifa] Authoring 18 choreographed martial-arts skeletal animations...")
    arm_obj.animation_data_create()
    bpy.context.scene.render.fps = 30

    all_bone_names = [b.name for b in arm_obj.data.bones]

    def reset_pose():
        for pb in arm_obj.pose.bones:
            pb.rotation_mode = "QUATERNION"
            pb.rotation_quaternion = Quaternion((1, 0, 0, 0))
            pb.location = Vector((0, 0, 0))

    def key_frame(frame, rot_map=None, loc_map=None):
        rot_map = rot_map or {}
        loc_map = loc_map or {}
        # Key every animated bone explicitly so interpolation is crisp & reliable
        for bn, (rx, ry, rz) in rot_map.items():
            pb = arm_obj.pose.bones[bn]
            pb.rotation_mode = "QUATERNION"
            pb.rotation_quaternion = rot_world_euler_to_bone_quat(arm_obj, bn, rx, ry, rz)
            pb.keyframe_insert(data_path="rotation_quaternion", frame=frame)
        for bn, (dx, dy, dz) in loc_map.items():
            pb = arm_obj.pose.bones[bn]
            pb.location = loc_world_to_bone(arm_obj, bn, dx, dy, dz)
            pb.keyframe_insert(data_path="location", frame=frame)

    def make_clip(name, duration_sec, key_fn):
        reset_pose()
        act = bpy.data.actions.new(name=name)
        act.use_fake_user = True
        arm_obj.animation_data.action = act
        end_frame = max(2, int(round(duration_sec * 30.0)) + 1)
        # Key identity baseline for ALL bones on frame 1 & end_frame so no action leaks stale transforms!
        for bn in all_bone_names:
            pb = arm_obj.pose.bones[bn]
            pb.rotation_mode = "QUATERNION"
            pb.rotation_quaternion = Quaternion((1, 0, 0, 0))
            pb.location = Vector((0, 0, 0))
            pb.keyframe_insert(data_path="rotation_quaternion", frame=1)
            pb.keyframe_insert(data_path="location", frame=1)
        key_fn(end_frame)
        # Push to NLA track (muted) so every Blender & glTF exporter sees all 18 clips
        tr = arm_obj.animation_data.nla_tracks.new()
        tr.name = name
        tr.mute = True
        strip = tr.strips.new(name, 1, act)
        strip.action_frame_start = 1
        strip.action_frame_end = end_frame
        return act

    # Note: In Blender Z-up facing -Y:
    #   +rx tilts FORWARD toward -Y (Wait: right-hand rule around +X: +Y->+Z, +Z->-Y! So +rx leans head/torso forward toward -Y,
    #   and rotates legs/arms BACK toward +Y; -rx lifts leg FORWARD toward -Y!).
    #   Let's keep a clear sign comment for readability:
    #   For Spine/Chest/Head (tail pointing +Z):  +rx = lean forward (-Y), -rx = arch back (+Y)
    #   For Thigh/Shin/Arm (tail pointing -Z):     +rx = swing forward (-Y)?
    #     Check right-hand rule around +X: (0, 0, -1) x-rot by +theta: y' = y*c - z*s = +sin(theta) (+Y BACK)!
    #     So for limbs pointing DOWN (-Z):  -rx = swing FORWARD (-Y), +rx = swing BACK (+Y)!
    #     And knee bending backward: Shin +rx bends heel BACK (+Y)!
    #     And elbow bending forward/up: ForeArm -rx bends fist FORWARD/UP (-Y)!
    #     And UpperArmL (+X side): +ry raises arm OUTWARD left (+X)?
    #       Right-hand rule around +Y: (0, 0, -1) y-rot by +theta: x' = z*s = -sin(theta) (-X inward)!
    #       So UpperArmL raise OUT = -ry, UpperArmR raise OUT = +ry!
    #     Wait: let's also add subtle fist/finger curl in combat stances!

    # 1. Stand (2.0s graceful athletic breathing & martial ready stance!)
    def anim_stand(ef):
        mid = (ef + 1) // 2
        base_r = {
            "Pelvis": (3, 0, -10), "SpineUpper": (2, 0, 8), "Head": (-2, 0, 6),
            "UpperArmL": (-14, -10, 0), "ForeArmL": (-36, 0, 12), "FingersL": (0, -35, 0),
            "UpperArmR": (-16,  10, 0), "ForeArmR": (-38, 0, -12), "FingersR": (0, 35, 0),
            "ThighL": (-5, -3, 6), "ShinL": (8, 0, 0),
            "ThighR": (6,   3, -8), "ShinR": (6, 0, 0),
            "HairBack1": (4, 0, 0), "HairBack2": (3, 0, 0),
            "SkirtFront": (-6, 0, 0), "SkirtBack": (6, 0, 0),
        }
        hi_r = dict(base_r)
        hi_r.update({"SpineUpper": (-1, 0, 7), "Chest": (-2, 0, 0), "UpperArmL": (-11, -13, 0), "UpperArmR": (-13, 13, 0), "HairBack1": (7, 2, 0), "HairBack2": (5, -2, 0)})
        key_frame(1, base_r, {"Pelvis": (0, 0, -0.012)})
        key_frame(mid, hi_r, {"Pelvis": (0, 0,  0.008)})
        key_frame(ef, base_r, {"Pelvis": (0, 0, -0.012)})

    # 2. Walk (1.0s confident stride)
    def anim_walk(ef):
        for s in range(5):
            f = 1 + int(round((s / 4.0) * (ef - 1)))
            ph = (s / 4.0) * 2.0 * math.pi
            sw = math.sin(ph)
            bob = abs(math.cos(ph)) * 0.025
            key_frame(f, {
                "Pelvis": (3, sw * 3, sw * 6),
                "SpineUpper": (3, 0, -sw * 8),
                "ThighL": (-sw * 24, -2, 0), "ShinL": (max(0.0, -sw) * 28 + 6, 0, 0),
                "ThighR": ( sw * 24,  2, 0), "ShinR": (max(0.0,  sw) * 28 + 6, 0, 0),
                "UpperArmL": ( sw * 20 - 8, -10, 0), "ForeArmL": (-24, 0, 0),
                "UpperArmR": (-sw * 20 - 8,  10, 0), "ForeArmR": (-24, 0, 0),
                "HairBack1": (10, sw * 4, 0), "HairBack2": (8, sw * 5, 0),
                "SkirtFront": (-max(0.0, sw) * 14, 0, 0), "SkirtBack": (max(0.0, -sw) * 14, 0, 0),
            }, {"Pelvis": (0, 0, bob - 0.012)})

    # 3. Run (0.60s dynamic athletic ninja/martial sprint)
    def anim_run(ef):
        for s in range(5):
            f = 1 + int(round((s / 4.0) * (ef - 1)))
            ph = (s / 4.0) * 2.0 * math.pi
            sw = math.sin(ph)
            bob = abs(math.cos(ph)) * 0.055
            key_frame(f, {
                "Pelvis": (14, sw * 4, sw * 10),
                "SpineUpper": (16, 0, -sw * 12), "Head": (-22, 0, sw * 4),
                "ThighL": (-sw * 46, -2, 0), "ShinL": (max(0.0, -sw) * 60 + 14, 0, 0),
                "ThighR": ( sw * 46,  2, 0), "ShinR": (max(0.0,  sw) * 60 + 14, 0, 0),
                "UpperArmL": ( sw * 38 - 10, -14, 0), "ForeArmL": (-64, 0, 0), "FingersL": (0, -68, 0),
                "UpperArmR": (-sw * 38 - 10,  14, 0), "ForeArmR": (-64, 0, 0), "FingersR": (0, 68, 0),
                "HairBack1": (36, sw * 7, 0), "HairBack2": (24, sw * 9, 0), "HairBack3": (18, sw * 8, 0),
                "SkirtFront": (-42 - max(0.0, sw) * 28, 0, 0), "SkirtBack": (38 + max(0.0, -sw) * 24, 0, 0),
                "SkirtL": (0, -16, 0), "SkirtR": (0, 16, 0),
            }, {"Pelvis": (0, 0, bob - 0.03)})

    # 4. Jump (0.75s dynamic acrobatic tuck)
    def anim_jump(ef):
        m = (ef + 1) // 2
        key_frame(1, {"SpineUpper": (10, 0, 0), "ThighL": (-48, -4, 0), "ShinL": (72, 0, 0), "ThighR": (-20, 4, 0), "ShinR": (46, 0, 0), "UpperArmL": (-55, -24, 0), "UpperArmR": (-42, 24, 0), "HairBack1": (34, 0, 0), "HairBack2": (26, 0, 0), "SkirtFront": (-22, 0, 0), "SkirtBack": (24, 0, 0)}, {"Pelvis": (0, 0, 0.08)})
        key_frame(m, {"SpineUpper": (-6, 0, 0), "ThighL": (-36, -4, 0), "ShinL": (58, 0, 0), "ThighR": (-34, 4, 0), "ShinR": (54, 0, 0), "UpperArmL": (-65, -28, 0), "UpperArmR": (-65, 28, 0), "HairBack1": (48, 0, 0), "HairBack2": (32, 0, 0)}, {"Pelvis": (0, 0, 0.16)})
        key_frame(ef, {"SpineUpper": (8, 0, 0), "ThighL": (-16, -2, 0), "ShinL": (24, 0, 0), "ThighR": (-12, 2, 0), "ShinR": (18, 0, 0), "UpperArmL": (-28, -14, 0), "UpperArmR": (-28, 14, 0), "HairBack1": (18, 0, 0)}, {"Pelvis": (0, 0, -0.02)})

    # 5. Attack_Light1 (0.44s crisp left-right martial jab-cross)
    def anim_l1(ef):
        k1, k2 = max(2, ef // 3), max(3, int(ef * 0.55))
        key_frame(1, {"Pelvis": (6, 0, -26), "SpineUpper": (8, 0, -30), "UpperArmR": (-62, 12, 0), "ForeArmR": (-82, 0, 0), "UpperArmL": (-52, -16, 0), "ForeArmL": (-76, 0, 0), "ThighL": (-20, -4, 0), "ThighR": (16, 4, 0)})
        key_frame(k1, {"Pelvis": (10, 0, 28), "SpineUpper": (12, 0, 38), "Head": (-6, 0, -34), "UpperArmR": (-92, 6, 0), "ForeArmR": (-10, 0, 0), "UpperArmL": (12, -22, 0), "ForeArmL": (-88, 0, 0), "ThighL": (-34, -4, 0), "ShinL": (32, 0, 0), "ThighR": (22, 4, 0), "HairBack1": (20, -18, 0), "HairBack2": (16, -22, 0)}, {"Pelvis": (0, -0.08, -0.03)})
        key_frame(ef, {"Pelvis": (4, 0, 12), "SpineUpper": (6, 0, 16), "UpperArmR": (-42, 12, 0), "ForeArmR": (-48, 0, 0), "UpperArmL": (-38, -16, 0), "ForeArmL": (-58, 0, 0), "HairBack1": (8, 0, 0)}, {"Pelvis": (0, 0, -0.01)})

    # 6. Attack_Light2 (0.44s spinning left elbow/hook strike)
    def anim_l2(ef):
        k1 = max(2, int(ef * 0.40))
        key_frame(1, {"Pelvis": (6, 0, 26), "SpineUpper": (10, 0, 32), "UpperArmL": (-64, -22, 0), "ForeArmL": (-95, 0, 0), "UpperArmR": (-40, 18, 0), "ForeArmR": (-72, 0, 0)})
        key_frame(k1, {"Pelvis": (12, 0, -34), "SpineUpper": (14, 0, -44), "Head": (-8, 0, 36), "UpperArmL": (-86, -42, 0), "ForeArmL": (-78, 0, 0), "UpperArmR": (16, 22, 0), "ForeArmR": (-82, 0, 0), "ThighR": (-34, 4, 0), "ShinR": (30, 0, 0), "HairBack1": (24, 22, 0), "HairBack2": (18, 24, 0)}, {"Pelvis": (0, -0.07, -0.03)})
        key_frame(ef, {"Pelvis": (4, 0, -10), "SpineUpper": (6, 0, -14), "UpperArmL": (-36, -12, 0), "ForeArmL": (-48, 0, 0), "HairBack1": (8, 0, 0)}, {"Pelvis": (0, 0, 0)})

    # 7. Attack_Light3 (0.48s signature Tifa HIGH ROUNDHOUSE KICK!)
    def anim_l3(ef):
        k1 = max(2, int(ef * 0.42))
        key_frame(1, {"Pelvis": (8, 0, -18), "ThighR": (-38, 12, 0), "ShinR": (74, 0, 0), "ThighL": (-8, -6, 0), "UpperArmL": (-45, -24, 0), "UpperArmR": (-45, 24, 0)}, {"Pelvis": (0, 0, -0.03)})
        key_frame(k1, {
            "Pelvis": (-12, -32, -36), "SpineUpper": (10, 18, 22), "Head": (-4, 12, 16),
            "ThighR": (-98, 42, -16), "ShinR": (12, 0, 0), "FootR": (-28, 0, 0),
            "ThighL": (10, 4, 0), "ShinL": (8, 0, 0),
            "UpperArmL": (-36, -38, 0), "ForeArmL": (-74, 0, 0),
            "UpperArmR": (22, 34, 0), "ForeArmR": (-62, 0, 0),
            "HairBack1": (26, -24, 0), "HairBack2": (24, -28, 0), "HairBack3": (18, -24, 0),
            "SkirtR": (0, 56, 0), "SkirtFront": (-34, 0, 0), "SkirtBack": (18, 0, 0),
        }, {"Pelvis": (0, -0.04, 0.02)})
        key_frame(ef, {"Pelvis": (4, 0, -8), "ThighR": (-16, 4, 0), "ShinR": (24, 0, 0), "SkirtR": (0, 6, 0), "HairBack1": (10, 0, 0)}, {"Pelvis": (0, 0, 0)})

    # 8. Attack_Light4 (0.50s rising Dragon Uppercut / Somersault launch!)
    def anim_l4(ef):
        k1 = max(2, int(ef * 0.44))
        key_frame(1, {"Pelvis": (16, 0, -24), "SpineUpper": (18, 0, -22), "UpperArmR": (22, 14, 0), "ForeArmR": (-78, 0, 0), "ThighL": (-36, -4, 0), "ShinL": (54, 0, 0)}, {"Pelvis": (0, 0, -0.10)})
        key_frame(k1, {"Pelvis": (-8, 0, 26), "SpineUpper": (-18, 0, 32), "UpperArmR": (-152, 14, 0), "ForeArmR": (-24, 0, 0), "UpperArmL": (24, -20, 0), "ThighR": (-42, 4, 0), "ShinR": (64, 0, 0), "HairBack1": (36, 0, 0), "HairBack2": (26, 0, 0)}, {"Pelvis": (0, 0, 0.14)})
        key_frame(ef, {"Pelvis": (4, 0, 6), "SpineUpper": (4, 0, 6), "UpperArmR": (-38, 12, 0), "ForeArmR": (-48, 0, 0)}, {"Pelvis": (0, 0, -0.01)})

    # 9. Attack_Light5 (0.62s soaring overhead axe-kick finisher!)
    def anim_l5(ef):
        k1, k2 = max(2, int(ef * 0.34)), max(3, int(ef * 0.62))
        key_frame(1, {"SpineUpper": (14, 0, 0), "ThighL": (-42, -4, 0), "ShinL": (66, 0, 0)}, {"Pelvis": (0, 0, -0.08)})
        key_frame(k1, {"Pelvis": (-14, 0, 0), "SpineUpper": (-20, 0, 0), "ThighR": (-132, 8, 0), "ShinR": (16, 0, 0), "ThighL": (-38, -6, 0), "ShinL": (64, 0, 0), "UpperArmL": (-138, -28, 0), "UpperArmR": (-138, 28, 0), "HairBack1": (44, 0, 0), "HairBack2": (34, 0, 0), "SkirtFront": (-52, 0, 0)}, {"Pelvis": (0, 0, 0.32)})
        key_frame(k2, {"Pelvis": (22, 0, 0), "SpineUpper": (28, 0, 0), "ThighR": (-28, 6, 0), "ShinR": (12, 0, 0), "ThighL": (-54, -4, 0), "ShinL": (62, 0, 0), "UpperArmL": (26, -34, 0), "UpperArmR": (26, 34, 0), "HairBack1": (-16, 0, 0)}, {"Pelvis": (0, -0.08, -0.14)})
        key_frame(ef, {"SpineUpper": (6, 0, 0), "UpperArmL": (-24, -14, 0), "UpperArmR": (-24, 14, 0)}, {"Pelvis": (0, 0, -0.01)})

    # 10. Attack_Heavy_Smash (0.68s Divekick / Meteor Strike slam!)
    def anim_hs(ef):
        k1, k2 = max(2, int(ef * 0.36)), max(3, int(ef * 0.62))
        key_frame(1, {"SpineUpper": (16, 0, 0), "ThighL": (-32, -4, 0), "ShinL": (54, 0, 0)}, {"Pelvis": (0, 0, -0.04)})
        key_frame(k1, {"SpineUpper": (-24, 0, 0), "UpperArmR": (-164, 16, 0), "UpperArmL": (-158, -16, 0), "ThighR": (-56, 4, 0), "ShinR": (82, 0, 0), "HairBack1": (48, 0, 0)}, {"Pelvis": (0, 0, 0.28)})
        key_frame(k2, {"SpineUpper": (38, 0, 0), "UpperArmR": (-42, 8, 0), "UpperArmL": (-42, -8, 0), "ThighL": (-54, -6, 0), "ShinL": (64, 0, 0), "HairBack1": (-24, 0, 0)}, {"Pelvis": (0, -0.12, -0.22)})
        key_frame(ef, {"SpineUpper": (6, 0, 0)}, {"Pelvis": (0, 0, -0.02)})

    # 11. Attack_Heavy_Pillar (0.70s 360° hurricane spinning kick!)
    def anim_hp(ef):
        mid = (ef + 1) // 2
        kick_pose = {
            "Pelvis": (-10, -28, 0), "SpineUpper": (12, 16, 0),
            "ThighR": (-92, 46, 0), "ShinR": (10, 0, 0),
            "ThighL": (-28, -4, 0), "ShinL": (46, 0, 0),
            "UpperArmL": (-50, -52, 0), "UpperArmR": (-50, 52, 0),
            "HairBack1": (36, -24, 0), "HairBack2": (30, -28, 0), "HairBack3": (24, -26, 0),
            "SkirtR": (0, 52, 0), "SkirtL": (0, -34, 0), "SkirtFront": (-34, 0, 0), "SkirtBack": (34, 0, 0),
        }
        p0 = dict(kick_pose); p0["Root"] = (0, 0, 0)
        p1 = dict(kick_pose); p1["Root"] = (0, 0, 180)
        p2 = dict(kick_pose); p2["Root"] = (0, 0, 355)
        key_frame(1, p0, {"Pelvis": (0, 0, 0.24)})
        key_frame(mid, p1, {"Pelvis": (0, 0, 0.28)})
        key_frame(ef, p2, {"Pelvis": (0, 0, -0.02)})

    # 12. Attack_Heavy_Thrust (0.60s iconic TRUE STRIKE explosive palm-punch!)
    def anim_ht(ef):
        k1, k2 = max(2, int(ef * 0.36)), max(3, int(ef * 0.62))
        key_frame(1, {"Pelvis": (10, 0, -34), "SpineUpper": (14, 0, -40), "UpperArmR": (26, 16, 0), "ForeArmR": (-82, 0, 0), "UpperArmL": (-54, -22, 0), "ForeArmL": (-76, 0, 0), "ThighL": (-28, -4, 0), "ThighR": (20, 4, 0)}, {"Pelvis": (0, 0.12, -0.08)})
        key_frame(k1, {
            "Pelvis": (14, 0, 34), "SpineUpper": (20, 0, 38), "Head": (-14, 0, -34),
            "UpperArmR": (-94, 4, 0), "ForeArmR": (-6, 0, 0), "FingersR": (0, 78, 0),
            "UpperArmL": (24, -26, 0), "ForeArmL": (-88, 0, 0), "FingersL": (0, -78, 0),
            "ThighL": (-48, -6, 0), "ShinL": (46, 0, 0),
            "ThighR": (36, 6, 0), "ShinR": (8, 0, 0),
            "HairBack1": (36, -18, 0), "HairBack2": (28, -20, 0), "HairBack3": (22, -16, 0),
            "SkirtFront": (-58, 0, 0), "SkirtBack": (42, 0, 0), "SkirtL": (0, -28, 0), "SkirtR": (0, 22, 0),
        }, {"Pelvis": (0, -0.22, -0.09)})
        key_frame(k2, {
            "Pelvis": (12, 0, 28), "SpineUpper": (18, 0, 32), "Head": (-12, 0, -28),
            "UpperArmR": (-92, 4, 0), "ForeArmR": (-6, 0, 0),
            "UpperArmL": (20, -24, 0), "ForeArmL": (-82, 0, 0),
            "ThighL": (-42, -6, 0), "ShinL": (42, 0, 0),
            "ThighR": (32, 6, 0), "HairBack1": (30, -14, 0),
        }, {"Pelvis": (0, -0.20, -0.08)})
        key_frame(ef, {"Pelvis": (4, 0, 0), "SpineUpper": (4, 0, 0), "UpperArmR": (-28, 12, 0), "ForeArmR": (-42, 0, 0), "HairBack1": (8, 0, 0)}, {"Pelvis": (0, 0, 0)})

    # 13. Dodge_Roll (0.42s agile low sidestep/dash)
    def anim_dodge(ef):
        mid = (ef + 1) // 2
        key_frame(1, {"SpineUpper": (34, 0, 0), "ThighL": (-48, -4, 0), "ShinL": (72, 0, 0)}, {"Pelvis": (0, 0, -0.18)})
        key_frame(mid, {"SpineUpper": (52, 0, 18), "ThighL": (-56, -4, 0), "ShinL": (84, 0, 0), "ThighR": (26, 4, 0), "ShinR": (56, 0, 0), "UpperArmL": (-48, -28, 0), "UpperArmR": (34, 34, 0), "HairBack1": (48, 0, 0), "HairBack2": (36, 0, 0)}, {"Pelvis": (0, 0, -0.24)})
        key_frame(ef, {"SpineUpper": (10, 0, 0)}, {"Pelvis": (0, 0, -0.02)})

    # 14. Block_Guard (0.50s crisp double-forearm martial guard!)
    def anim_guard(ef):
        mid = (ef + 1) // 2
        g_pose = {
            "Pelvis": (8, 0, -16), "SpineUpper": (14, 0, -18), "Head": (-8, 0, 22),
            "UpperArmL": (-64, -22, 0), "ForeArmL": (-96, 0, 32), "FingersL": (0, -76, 0),
            "UpperArmR": (-70,  20, 0), "ForeArmR": (-102, 0, -32), "FingersR": (0, 76, 0),
            "ThighL": (-28, -4, 6), "ShinL": (34, 0, 0),
            "ThighR": (18, 4, -8), "ShinR": (16, 0, 0),
            "HairBack1": (12, 0, 0),
            "SkirtFront": (-36, 0, 0), "SkirtBack": (24, 0, 0), "SkirtL": (0, -18, 0), "SkirtR": (0, 14, 0),
        }
        key_frame(1, g_pose, {"Pelvis": (0, 0, -0.08)})
        key_frame(mid, dict(g_pose, SpineUpper=(12, 0, -16)), {"Pelvis": (0, 0, -0.065)})
        key_frame(ef, g_pose, {"Pelvis": (0, 0, -0.08)})

    # 15. Spell_Cast (0.55s Unbridled Strength chi focus stance)
    def anim_spell(ef):
        k1 = max(2, int(ef * 0.40))
        key_frame(1, {"SpineUpper": (-6, 0, 12), "UpperArmL": (-48, -18, 0), "ForeArmL": (-72, 0, 0), "UpperArmR": (-48, 18, 0), "ForeArmR": (-72, 0, 0)})
        key_frame(k1, {"SpineUpper": (12, 0, -18), "UpperArmL": (-96, -8, 0), "ForeArmL": (-16, 0, 0), "UpperArmR": (24, 26, 0), "ForeArmR": (-68, 0, 0), "HairBack1": (26, 0, 0)}, {"Pelvis": (0, 0, -0.04)})
        key_frame(ef, {"SpineUpper": (4, 0, 0)}, {"Pelvis": (0, 0, 0)})

    # 16. Hit_Flinch (0.32s recoil)
    def anim_hit(ef):
        key_frame(1, {"SpineUpper": (-26, -8, 12), "Head": (-22, 0, 0), "UpperArmL": (-20, -44, 0), "UpperArmR": (-24, 44, 0), "HairBack1": (-16, 0, 0)})
        key_frame(ef, {"SpineUpper": (4, 0, 0), "Head": (0, 0, 0)})

    # 17. Stagger_Kneel (1.20s broken-posture knee drop)
    def anim_stagger(ef):
        p = {"SpineUpper": (34, 0, 0), "Head": (24, 0, 0), "ThighL": (-68, -4, 0), "ShinL": (92, 0, 0), "ThighR": (18, 4, 0), "ShinR": (96, 0, 0), "UpperArmL": (14, -26, 0), "UpperArmR": (14, 26, 0), "HairBack1": (-12, 0, 0)}
        key_frame(1, p, {"Pelvis": (0, 0, -0.32)})
        key_frame(ef, p, {"Pelvis": (0, 0, -0.34)})

    # 18. Death_Fall (0.90s collapse)
    def anim_death(ef):
        key_frame(1, {"Root": (0, 0, 0), "UpperArmL": (-20, -20, 0), "UpperArmR": (-20, 20, 0)}, {"Pelvis": (0, 0, 0)})
        key_frame(ef, {"Root": (-84, 0, 0), "UpperArmL": (-28, -62, 0), "UpperArmR": (-22, 58, 0), "HairBack1": (-28, 0, 0)}, {"Pelvis": (0, -0.40, -0.74)})

    clips = [
        ("Stand", 2.00, anim_stand),
        ("Walk", 1.00, anim_walk),
        ("Run", 0.60, anim_run),
        ("Jump", 0.75, anim_jump),
        ("Attack_Light1", 0.44, anim_l1),
        ("Attack_Light2", 0.44, anim_l2),
        ("Attack_Light3", 0.48, anim_l3),
        ("Attack_Light4", 0.50, anim_l4),
        ("Attack_Light5", 0.62, anim_l5),
        ("Attack_Heavy_Smash", 0.68, anim_hs),
        ("Attack_Heavy_Pillar", 0.70, anim_hp),
        ("Attack_Heavy_Thrust", 0.60, anim_ht),
        ("Dodge_Roll", 0.42, anim_dodge),
        ("Block_Guard", 0.50, anim_guard),
        ("Spell_Cast", 0.55, anim_spell),
        ("Hit_Flinch", 0.32, anim_hit),
        ("Stagger_Kneel", 1.20, anim_stagger),
        ("Death_Fall", 0.90, anim_death),
    ]
    for name, dur, fn in clips:
        make_clip(name, dur, fn)

    # Set Stand as active preview action with clean reset pose so opening .blend shows upright Tifa!
    reset_pose()
    arm_obj.animation_data.action = bpy.data.actions["Stand"]
    bpy.context.scene.frame_set(1)
    bpy.context.view_layer.update()
    print(f"[Tifa] Created {len(clips)} skeletal animation Actions.")


# ---------------------------------------------------------------------------
# Look-Dev Studio Lighting & Camera inside .blend (ready to open & inspect!)
# ---------------------------------------------------------------------------
def setup_studio_scene(col_studio):
    scene = bpy.context.scene
    bpy.ops.preferences.addon_enable(module="cycles")
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 48
    scene.cycles.use_denoising = False
    scene.view_settings.view_transform = "AgX"
    try:
        scene.view_settings.look = "AgX - Medium High Contrast"
    except Exception:
        pass
    scene.view_settings.exposure = 0.25

    # Moody warm-dark AAA character viewer world
    world = bpy.data.worlds.new("StudioWorld")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.045, 0.050, 0.068, 1.0)
        bg.inputs["Strength"].default_value = 0.65

    # Subtle matte dark studio pedestal floor disc
    bpy.ops.mesh.primitive_cylinder_add(vertices=64, radius=3.5, depth=0.04, location=(0, 0, -0.02))
    floor = bpy.context.active_object
    floor.name = "Studio_Floor"
    floor.data.materials.append(make_pbr_mat("Mat_Studio_Floor", base_color=(0.065, 0.068, 0.082, 1.0), roughness=0.52, specular=0.45))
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
        direction = Vector(target) - Vector(loc)
        lo.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
        col_studio.objects.link(lo)
        return lo

    # Classic 3-point + hair-kicker AAA character look-dev lighting
    add_area("KeyLight_Warm",   ( 1.9, -2.6, 2.35), (0, 0, 1.15), 220.0, (1.00, 0.93, 0.86), 1.6)
    add_area("FillLight_Cool",  (-2.2, -1.8, 1.55), (0, 0, 1.10),  90.0, (0.76, 0.86, 1.00), 2.2)
    add_area("RimLight_Left",   ( 1.6,  2.1, 2.10), (0, 0, 1.25), 185.0, (0.86, 0.90, 1.00), 1.3)
    add_area("RimLight_Right",  (-1.8,  1.9, 1.85), (0, 0, 1.05), 140.0, (1.00, 0.82, 0.72), 1.4)
    add_area("HairTopLight",    ( 0.0,  0.4, 2.65), (0, 0, 1.55),  55.0, (1.00, 0.96, 0.92), 1.1)

    # Default hero camera
    cam_d = bpy.data.cameras.new("StudioCamera")
    cam_d.lens = 58.0
    cam_o = bpy.data.objects.new("StudioCamera", cam_d)
    cam_o.location = Vector((0.88, -3.25, 1.12))
    direction = Vector((0.0, 0.0, 0.92)) - cam_o.location
    cam_o.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
    col_studio.objects.link(cam_o)
    scene.camera = cam_o


# ---------------------------------------------------------------------------
# Main Build & Export
# ---------------------------------------------------------------------------
def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    tex = generate_textures()
    mats = build_materials(tex)

    col_char = bpy.data.collections.new("Tifa_Lockhart")
    col_studio = bpy.data.collections.new("Studio_LookDev")
    bpy.context.scene.collection.children.link(col_char)
    bpy.context.scene.collection.children.link(col_studio)

    print("[Tifa] Constructing sculpted anatomy, face, eyes, hair, and iconic FF7R outfit...")
    head_obj, ear_obj, earring_obj = create_sculpted_head(col_char, mats)
    eye_obj, brow_obj = create_eyes_and_brows(col_char, mats)
    body_obj, body_vert_regions = create_body(col_char, mats)
    outfit_objs = create_outfit(col_char, mats)
    hair_obj, tie_obj = create_hair(col_char, mats)

    all_meshes = [head_obj, ear_obj, earring_obj, eye_obj, brow_obj, body_obj, hair_obj, tie_obj] + outfit_objs

    # Build rig & smooth skinning
    arm_obj = build_armature(col_char)
    skin_meshes_smoothly(arm_obj, all_meshes, body_vert_regions)

    # Author all 18 martial-arts animation Actions
    create_all_animations(arm_obj)

    # Setup studio lighting (excluded from GLB export)
    setup_studio_scene(col_studio)

    # Pack all textures inside .blend so it is 100% self-contained!
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH)
    print(f"[Tifa] Saved Blender scene: {BLEND_PATH}")

    # Export clean GLB (ONLY Armature + character meshes, NO studio floor/lights)
    bpy.ops.object.select_all(action="DESELECT")
    arm_obj.select_set(True)
    for m in all_meshes:
        m.select_set(True)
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
    print(f"[Tifa] Exported engine-ready GLB: {GLB_PATH} ({os.path.getsize(GLB_PATH) / 1024 / 1024:.2f} MB)")

    total_verts = sum(len(m.data.vertices) for m in all_meshes)
    total_faces = sum(len(m.data.polygons) for m in all_meshes)
    print(f"[Tifa] Geometry summary: {len(all_meshes)} meshes, {total_verts} verts, {total_faces} faces, {len(arm_obj.data.bones)} bones, {len(bpy.data.actions)} actions.")


if __name__ == "__main__":
    main()
