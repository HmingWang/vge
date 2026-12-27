#!/usr/bin/env python3
"""
Reconstruct a high-detail PBR textured 3D mesh (.glb) from a clean A-pose character image.
Tries active Hugging Face Spaces with proper multi-step endpoint chaining:
  1. microsoft/TRELLIS.2      (TRELLIS.2-4B high-fidelity PBR GLB!)
  2. VAST-AI/TripoSG          (start_session -> run_segmentation -> image_to_3d -> run_texture)
  3. tencent/Hunyuan3D-2.1    (shape_generation only if textured spaces fail)
"""
import argparse
import os
import shutil
import sys
import traceback
from gradio_client import Client, handle_file


def extract_glb_path(result):
    if isinstance(result, str):
        if os.path.exists(result) and result.lower().endswith((".glb", ".gltf", ".obj")):
            return result
        return None
    if isinstance(result, dict):
        for k in ("path", "value", "url", "name"):
            v = result.get(k)
            if isinstance(v, str) and os.path.exists(v) and v.lower().endswith((".glb", ".gltf", ".obj")):
                return v
        for v in result.values():
            p = extract_glb_path(v)
            if p:
                return p
    if isinstance(result, (list, tuple)):
        fallback = None
        for item in result:
            p = extract_glb_path(item)
            if p:
                if p.lower().endswith(".glb"):
                    return p
                fallback = fallback or p
        return fallback
    return None


def inspect_endpoints(client):
    info = client.view_api(return_format="dict")
    return info.get("named_endpoints", {}) if isinstance(info, dict) else {}


def print_endpoints(space_id, endpoints):
    print(f"\n[I23D] === {space_id} ({len(endpoints)} endpoints) ===")
    for name, ep in endpoints.items():
        params = [
            f"{p.get('parameter_name')}:{p.get('python_type',{}).get('type','?')}={p.get('parameter_default')}"
            for p in ep.get("parameters", [])
        ]
        print(f"  {name}({', '.join(params)})")


def fill_defaults(ep, overrides):
    kwargs = {}
    for p in ep.get("parameters", []):
        pn = p.get("parameter_name")
        if not pn:
            continue
        if pn in overrides:
            kwargs[pn] = overrides[pn]
        elif p.get("parameter_has_default"):
            kwargs[pn] = p.get("parameter_default")
        else:
            pt = str(p.get("python_type", {}).get("type", "")).lower()
            kwargs[pn] = "" if "str" in pt else (False if "bool" in pt else (0 if "int" in pt else (1.0 if "float" in pt else None)))
    return kwargs


def try_trellis2(image_path, out_path, token=None):
    space_id = "microsoft/TRELLIS.2"
    print(f"\n[I23D] Connecting to {space_id} ...")
    client = Client(space_id, token=token) if token else Client(space_id)
    endpoints = inspect_endpoints(client)
    print_endpoints(space_id, endpoints)

    if "/start_session" in endpoints:
        try:
            client.predict(api_name="/start_session")
            print("[I23D] /start_session OK")
        except Exception as e:
            print(f"[I23D] /start_session skipped: {e}")

    img_input = handle_file(image_path)
    if "/preprocess_image" in endpoints:
        try:
            r = client.predict(input=img_input, api_name="/preprocess_image")
        except TypeError:
            r = client.predict(img_input, api_name="/preprocess_image")
        print("[I23D] /preprocess_image OK:", str(r)[:200])
        if isinstance(r, str) and os.path.exists(r):
            img_input = handle_file(r)
        elif isinstance(r, dict) and r.get("path") and os.path.exists(r["path"]):
            img_input = handle_file(r["path"])

    # Run image_to_3d
    gen_name = next((n for n in ("/image_to_3d", "/generate_3d") if n in endpoints), None)
    if not gen_name:
        raise RuntimeError("No image_to_3d endpoint on TRELLIS.2")
    ep = endpoints[gen_name]
    ov = {"seed": 42, "randomize_seed": False, "resolution": "1024"}
    for p in ep.get("parameters", []):
        pn = p.get("parameter_name", "")
        if "image" in pn.lower() or pn.lower() == "input":
            ov[pn] = img_input
    kw = fill_defaults(ep, ov)
    print(f"[I23D] Calling {space_id} {gen_name} with keys={list(kw.keys())} ...")
    res = client.predict(api_name=gen_name, **kw)
    print("[I23D] gen result:", str(res)[:300])
    glb = extract_glb_path(res)
    if glb:
        shutil.copy2(glb, out_path)
        print(f"[I23D] SUCCESS (TRELLIS.2): {out_path} ({os.path.getsize(out_path)/1024/1024:.2f} MB)")
        return True

    # Extract GLB if separate step
    if "/extract_glb" in endpoints:
        ex_ep = endpoints["/extract_glb"]
        ex_ov = {"decimation_target": 50000, "texture_size": 2048}
        ex_kw = fill_defaults(ex_ep, ex_ov)
        print(f"[I23D] Calling {space_id} /extract_glb with {ex_kw} ...")
        ex_res = client.predict(api_name="/extract_glb", **ex_kw)
        print("[I23D] extract_glb result:", str(ex_res)[:300])
        glb = extract_glb_path(ex_res)
        if glb:
            shutil.copy2(glb, out_path)
            print(f"[I23D] SUCCESS (TRELLIS.2 extract_glb): {out_path} ({os.path.getsize(out_path)/1024/1024:.2f} MB)")
            return True
    raise RuntimeError("No GLB extracted from TRELLIS.2")


def try_triposg_chained(image_path, out_path, token=None):
    space_id = "VAST-AI/TripoSG"
    print(f"\n[I23D] Connecting to {space_id} ...")
    client = Client(space_id, token=token) if token else Client(space_id)
    endpoints = inspect_endpoints(client)
    print_endpoints(space_id, endpoints)

    if "/start_session" in endpoints:
        client.predict(api_name="/start_session")
        print("[I23D] TripoSG /start_session OK")

    img_seg = handle_file(image_path)
    if "/run_segmentation" in endpoints:
        try:
            r_seg = client.predict(image=img_seg, api_name="/run_segmentation")
            print("[I23D] TripoSG /run_segmentation OK:", str(r_seg)[:200])
            if isinstance(r_seg, str) and os.path.exists(r_seg):
                img_seg = handle_file(r_seg)
            elif isinstance(r_seg, dict) and r_seg.get("path") and os.path.exists(r_seg["path"]):
                img_seg = handle_file(r_seg["path"])
        except Exception as e:
            print(f"[I23D] TripoSG /run_segmentation failed: {e}")

    print("[I23D] TripoSG /image_to_3d ...")
    r_mesh = client.predict(
        image=img_seg,
        seed=42,
        num_inference_steps=30,
        guidance_scale=7.0,
        simplify=True,
        target_face_num=50000,
        api_name="/image_to_3d",
    )
    print("[I23D] TripoSG /image_to_3d OK:", str(r_mesh)[:250])
    mesh_path = extract_glb_path(r_mesh)
    if not mesh_path:
        raise RuntimeError("TripoSG did not return a mesh file")

    # Apply multi-view PBR texture!
    if "/run_texture" in endpoints:
        try:
            print("[I23D] TripoSG /run_texture ...")
            r_tex = client.predict(
                image=img_seg,
                mesh_path=handle_file(mesh_path),
                seed=42,
                api_name="/run_texture",
            )
            print("[I23D] TripoSG /run_texture OK:", str(r_tex)[:250])
            tex_path = extract_glb_path(r_tex)
            if tex_path:
                shutil.copy2(tex_path, out_path)
                print(f"[I23D] SUCCESS (TripoSG textured): {out_path} ({os.path.getsize(out_path)/1024/1024:.2f} MB)")
                return True
        except Exception as e:
            print(f"[I23D] TripoSG /run_texture failed ({e}), keeping untextured mesh only as fallback")
    shutil.copy2(mesh_path, out_path)
    print(f"[I23D] SUCCESS (TripoSG geometry): {out_path} ({os.path.getsize(out_path)/1024/1024:.2f} MB)")
    return True


def try_hunyuan_shape_only(space_id, image_path, out_path, token=None):
    print(f"\n[I23D] Connecting to {space_id} (/shape_generation) ...")
    client = Client(space_id, token=token) if token else Client(space_id)
    endpoints = inspect_endpoints(client)
    ep = endpoints["/shape_generation"]
    ov = {
        "image": handle_file(image_path),
        "steps": 25,
        "guidance_scale": 5.5,
        "seed": 42,
        "octree_resolution": 384,
        "check_box_rembg": True,
        "randomize_seed": False,
    }
    kw = fill_defaults(ep, ov)
    res = client.predict(api_name="/shape_generation", **kw)
    glb = extract_glb_path(res)
    if glb:
        shutil.copy2(glb, out_path)
        print(f"[I23D] SUCCESS (Hunyuan shape): {out_path} ({os.path.getsize(out_path)/1024/1024:.2f} MB)")
        return True
    raise RuntimeError(f"No GLB returned from {space_id} /shape_generation")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    out_path = os.path.abspath(args.out)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    token = os.environ.get("HF_TOKEN") or None

    attempts = [
        ("microsoft/TRELLIS.2", lambda: try_trellis2(args.image, out_path, token)),
        ("VAST-AI/TripoSG", lambda: try_triposg_chained(args.image, out_path, token)),
        ("tencent/Hunyuan3D-2.1 (shape)", lambda: try_hunyuan_shape_only("tencent/Hunyuan3D-2.1", args.image, out_path, token)),
    ]
    errs = []
    for label, fn in attempts:
        try:
            if fn():
                print(f"[I23D] DONE via {label}")
                return 0
        except Exception as e:
            msg = f"{label}: {type(e).__name__}: {e}"
            print(f"[I23D] FAILED -> {msg}")
            traceback.print_exc(limit=3)
            errs.append(msg)
    print("\n[I23D] ALL ATTEMPTS FAILED:")
    for e in errs:
        print("  -", e)
    return 1


if __name__ == "__main__":
    sys.exit(main())
