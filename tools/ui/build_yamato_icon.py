#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_icon.py -- Render an authentic 3D studio shop/inventory icon for DMC5 Yamato
using Blender 4.5 LTS (transparent background, 45-deg diagonal tip top-left / hilt bottom-right)
and encode into 3-part BC3/DXT5 (dmc5_yamato#default) for menu_shop_items_PC.rpack.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageEnhance

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import make_shop_preview as msp  # noqa: E402

BLENDER_EXE = Path(r"D:\Blender453LTSC\blender.exe")

BLENDER_RENDER_PY = r"""
import bpy, os, sys, math

argv = sys.argv[sys.argv.index("--") + 1:]
sword_obj_path, scab_obj_path, tex_dir, out_png = argv[0], argv[1], argv[2], argv[3]

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = 'CYCLES'
scene.cycles.device = 'CPU'
scene.cycles.samples = 32
scene.render.resolution_x = 768
scene.render.resolution_y = 768
scene.render.film_transparent = True
scene.render.image_settings.file_format = 'PNG'
scene.render.image_settings.color_mode = 'RGBA'
scene.view_settings.view_transform = 'Standard'

def make_mat(name, albm_png, metallic_boost=1.0, rough_val=0.22):
    mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new('ShaderNodeOutputMaterial')
    bsdf = nt.nodes.new('ShaderNodeBsdfPrincipled')
    tex = nt.nodes.new('ShaderNodeTexImage')
    tex.image = bpy.data.images.load(albm_png)
    nt.links.new(tex.outputs['Color'], bsdf.inputs['Base Color'])
    nt.links.new(tex.outputs['Alpha'], bsdf.inputs['Metallic'])
    bsdf.inputs['Roughness'].default_value = rough_val
    nt.links.new(bsdf.outputs['BSDF'], out.inputs['Surface'])
    return mat

mat_m000 = make_mat("YamatoMain", os.path.join(tex_dir, "wp03_000_ALBM.png"), rough_val=0.18)
mat_m001 = make_mat("YamatoCord", os.path.join(tex_dir, "wp03_001_ALBM.png"), rough_val=0.55)

bpy.ops.wm.obj_import(filepath=sword_obj_path, forward_axis='Y', up_axis='Z')
sword_objs = list(bpy.context.selected_objects)
for o in sword_objs:
    if o.type == 'MESH':
        for i, slot in enumerate(o.material_slots):
            if slot.material and "m001" in slot.material.name:
                o.material_slots[i].material = mat_m001
            else:
                o.material_slots[i].material = mat_m000
        # Rotate so flat side faces camera (+Y -> camera at -Y looking +Y), blade (+Z) angled to top-left!
        # Wait: imported with forward=Y, up=Z preserves OBJ X,Y,Z directly:
        #   blade axis = +Z, cutting edge = -X, flat normal = -Y!
        # Camera at (0, -3.0, 0.45) looking toward +Y sees: right=+X, up=+Z!
        # Rotating around Y by -45 deg puts +Z (tip) at top-left (-X, +Z) and -X (cutting edge) facing bottom-left!
        o.rotation_euler = (0.0, -math.radians(45.0), 0.0)
        o.location = (0.03, 0.0, 0.02)

bpy.ops.wm.obj_import(filepath=scab_obj_path, forward_axis='Y', up_axis='Z')
scab_objs = list(bpy.context.selected_objects)
for o in scab_objs:
    if o.type == 'MESH':
        for i in range(len(o.material_slots)):
            o.material_slots[i].material = mat_m000
        o.rotation_euler = (0.0, -math.radians(43.0), 0.0)
        o.location = (-0.05, 0.08, -0.05)

# Orthographic camera looking along +Y
cam_data = bpy.data.cameras.new("IconCam")
cam_data.type = 'ORTHO'
cam_data.ortho_scale = 1.62
cam_obj = bpy.data.objects.new("IconCam", cam_data)
scene.collection.objects.link(cam_obj)
cam_obj.location = (-0.34, -3.0, 0.36)
cam_obj.rotation_euler = (math.radians(90.0), 0.0, 0.0)
scene.camera = cam_obj

# Crisp 3-point studio lighting (cool sky key + warm gold rim + fill)
def add_area(name, loc, rot_deg, energy, color, size=2.5):
    ld = bpy.data.lights.new(name, type='AREA')
    ld.energy = energy
    ld.color = color
    ld.size = size
    lo = bpy.data.objects.new(name, ld)
    scene.collection.objects.link(lo)
    lo.location = loc
    lo.rotation_euler = tuple(math.radians(a) for a in rot_deg)

add_area("KeyLight",  (-1.4, -2.2, 1.8), (58, 0, -28), 180.0, (0.90, 0.95, 1.00), 2.8)
add_area("WarmFill",  ( 1.5, -2.0, 0.4), (78, 0,  35), 110.0, (1.00, 0.94, 0.84), 2.4)
add_area("ColdRim",   (-0.5,  1.2, 1.6), (120, 0, 180), 140.0, (0.65, 0.85, 1.00), 2.2)

world = bpy.data.worlds.new("StudioWorld")
world.use_nodes = True
bg = world.node_tree.nodes.get("Background")
if bg:
    bg.inputs[0].default_value = (0.22, 0.25, 0.30, 1.0)
    bg.inputs[1].default_value = 0.85
scene.world = world

scene.render.filepath = out_png
bpy.ops.render.render(write_still=True)
print("RENDER_OK:", out_png)
"""


def fit_diagonal_256(raw_png: Path) -> Image.Image:
    im = Image.open(str(raw_png)).convert("RGBA")
    arr = np.array(im, dtype=np.uint8)
    ys, xs = np.where(arr[:, :, 3] > 12)
    if ys.size == 0:
        raise RuntimeError("Rendered icon is completely transparent!")
    y0, y1 = int(ys.min()), int(ys.max()) + 1
    x0, x1 = int(xs.min()), int(xs.max()) + 1
    crop = im.crop((x0, y0, x1, y1))

    # Boost crispness & contrast slightly for 256x256 inventory legibility
    rgb = ImageEnhance.Contrast(crop.convert("RGB")).enhance(1.14)
    rgb = ImageEnhance.Brightness(rgb).enhance(1.10)
    crop = Image.merge("RGBA", (*rgb.split(), crop.split()[3]))

    # Fit inside 218x218 box (~85% of 256x256 canvas per MOD-02)
    target_box = 218
    cw, ch = crop.size
    scale = min(target_box / float(cw), target_box / float(ch))
    nw = max(1, int(round(cw * scale)))
    nh = max(1, int(round(ch * scale)))
    resized = crop.resize((nw, nh), Image.LANCZOS)

    canvas = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    ox = (256 - nw) // 2
    oy = (256 - nh) // 2
    canvas.paste(resized, (ox, oy), resized)
    return canvas


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--assets-dir", default=str(REPO_ROOT / "build" / "dmc5_assets"))
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "build" / "ui"))
    args = ap.parse_args()

    assets_dir = Path(args.assets_dir)
    out_dir = Path(args.out_dir)
    parts_dir = out_dir / "rpack_parts"
    parts_dir.mkdir(parents=True, exist_ok=True)

    script_file = out_dir / "_blender_render_icon.py"
    script_file.write_text(BLENDER_RENDER_PY, encoding="utf-8")
    raw_png = out_dir / "yamato_studio_raw.png"

    sword_obj = assets_dir / "meshes" / "wp08_000_yamato_sword.obj"
    scab_obj = assets_dir / "meshes" / "wp08_000_yamato_scabbard_body_only.obj"
    tex_dir = assets_dir / "textures"

    cmd = [
        str(BLENDER_EXE),
        "-b",
        "--factory-startup",
        "--python",
        str(script_file),
        "--",
        str(sword_obj),
        str(scab_obj),
        str(tex_dir),
        str(raw_png),
    ]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    if r.returncode != 0 or not raw_png.is_file():
        raise RuntimeError(f"Blender icon render failed (rc={r.returncode}):\n{r.stdout}\n{r.stderr}")

    icon_256 = fit_diagonal_256(raw_png)
    icon_png_path = out_dir / "dmc5_yamato_icon_256.png"
    icon_256.save(str(icon_png_path))

    p0, p1, p2 = msp.build_texture_parts(icon_256)
    item_key = "dmc5_yamato#default"
    (parts_dir / f"{item_key}.0x20.bin").write_bytes(p0)
    (parts_dir / f"{item_key}.0x21.bin").write_bytes(p1)
    (parts_dir / f"{item_key}.0x22.bin").write_bytes(p2)

    dec = msp.decode_bc3(p1[:65536], 256, 256)
    Image.fromarray(dec, "RGBA").save(str(out_dir / "dmc5_yamato_icon_bc3_decoded.png"))
    print(f"[ICON] Built & verified {item_key}: parts=({len(p0)}, {len(p1)}, {len(p2)}) B -> {parts_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
