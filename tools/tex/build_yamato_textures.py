#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_textures.py -- Build & offline-verify DL1 3-part textures (0x20/0x21/0x22)
and ABDM materials for DMC5 Yamato (cold tamahagane steel + antique bronze-gold tsuba +
white silk tsuka-ito wrap + gold-carved hilt meyon) AND Vergil dimensional slash FX textures (strict 0-border).
"""

from __future__ import annotations

import argparse
import json
import math
import os
import sys
from pathlib import Path
from typing import Dict, List, Tuple

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from mp_mat import AbdmFile, MaterialSpec  # noqa: E402
from rp6_tex import (  # noqa: E402
    FMT_DXT5,
    FMT_NAMES,
    decode_3part_to_image,
    encode_image_to_3part,
)


def paste_with_clamp_pad(canvas: np.ndarray, patch: np.ndarray, x0: int, y0: int, pad: int) -> None:
    """Paste patch (H, W, C) at (x0, y0) and extrude border texels outward by pad pixels to prevent mip bleed."""
    ph, pw = patch.shape[:2]
    canvas[y0 : y0 + ph, x0 : x0 + pw] = patch
    for d in range(1, pad + 1):
        if x0 - d >= 0:
            canvas[y0 : y0 + ph, x0 - d] = patch[:, 0]
        if x0 + pw - 1 + d < canvas.shape[1]:
            canvas[y0 : y0 + ph, x0 + pw - 1 + d] = patch[:, -1]
    for d in range(1, pad + 1):
        xl = max(0, x0 - pad)
        xr = min(canvas.shape[1], x0 + pw + pad)
        if y0 - d >= 0:
            canvas[y0 - d, xl:xr] = canvas[y0, xl:xr]
        if y0 + ph - 1 + d < canvas.shape[0]:
            canvas[y0 + ph - 1 + d, xl:xr] = canvas[y0 + ph - 1, xl:xr]


def load_rgba_resize_no_premul(path: Path, size: Tuple[int, int]) -> np.ndarray:
    """Load an RGBA image and resize it WITHOUT alpha premultiplication.

    Pillow's RGBA resize() premultiplies RGB by A internally, so fully transparent
    texels (A=0) collapse to black. The DMC5 Yamato white tsuka-ito hilt wrap ships
    as ALBM non-metal pixels with A=0 and white/ivory RGB, so the premultiplied
    path blackened the whole wrap (RGB ~ [3,3,3]). Resizing RGB and A as two
    independent channel groups keeps the wrap's true base color intact.

    Returns a (H, W, 4) np.float32 array in the source's 0..255 range.
    """
    with Image.open(str(path)) as im:
        rgba = im.convert("RGBA")
        ch = rgba.split()
        rgb = Image.merge("RGB", ch[:3]).resize(size, Image.LANCZOS)
        alpha = ch[3].resize(size, Image.LANCZOS)
        out = np.zeros((size[1], size[0], 4), dtype=np.float32)
        out[:, :, :3] = np.asarray(rgb, dtype=np.float32)
        out[:, :, 3] = np.asarray(alpha, dtype=np.float32)
        return out


def build_yamato_weapon_maps(tex_dir: Path) -> Dict[str, Tuple[Image.Image, int, bool]]:
    """Compose unified 1024x1024 m000 + m001 PBR conductor maps for DL1 wn_sword_scifi shader."""
    albm0 = load_rgba_resize_no_premul(tex_dir / "wp03_000_ALBM.png", (752, 1024))
    nrmr0 = load_rgba_resize_no_premul(tex_dir / "wp03_000_NRMR.png", (752, 1024))
    atos0 = load_rgba_resize_no_premul(tex_dir / "wp03_000_ATOS.png", (752, 1024))

    albm1 = load_rgba_resize_no_premul(tex_dir / "wp03_001_ALBM.png", (224, 224))
    nrmr1 = load_rgba_resize_no_premul(tex_dir / "wp03_001_NRMR.png", (224, 224))
    atos1 = load_rgba_resize_no_premul(tex_dir / "wp03_001_ATOS.png", (224, 224))

    albm = np.zeros((1024, 1024, 4), dtype=np.float32)
    nrmr = np.zeros((1024, 1024, 4), dtype=np.float32)
    nrmr[:, :, 0] = 128.0
    nrmr[:, :, 1] = 128.0
    nrmr[:, :, 2] = 255.0
    nrmr[:, :, 3] = 200.0
    atos = np.full((1024, 1024, 4), 255.0, dtype=np.float32)

    paste_with_clamp_pad(albm, albm0, 8, 0, pad=8)
    paste_with_clamp_pad(nrmr, nrmr0, 8, 0, pad=8)
    paste_with_clamp_pad(atos, atos0, 8, 0, pad=8)

    paste_with_clamp_pad(albm, albm1, 784, 16, pad=12)
    paste_with_clamp_pad(nrmr, nrmr1, 784, 16, pad=12)
    paste_with_clamp_pad(atos, atos1, 784, 16, pad=12)

    base_rgb = albm[:, :, :3]
    metal = np.clip(albm[:, :, 3] / 255.0, 0.0, 1.0)
    rough = np.clip(nrmr[:, :, 3] / 255.0, 0.0, 1.0)
    ao = np.clip(atos[:, :, 2] / 255.0, 0.25, 1.0)
    smooth = 1.0 - rough

    # Identify UV regions:
    # - m001 island (pasted at x=784, y=16, 224x224 -> x in [784..1008], y in [16..240]) is the
    #   gold-carved hilt ornament (meyon), NOT a silk cord: it must follow the normal
    #   metal / gold-fitting logic, so no cord override is applied to it anymore.
    # - Blade UV island in m000: u_dx in [0.016..0.51], v_dx in [0.01..0.83] -> x in [16..400], y in [8..860], high metal (>0.85) & neutral silver hue
    chroma = np.max(base_rgb, axis=2) - np.min(base_rgb, axis=2)
    blade_box = np.zeros((1024, 1024), dtype=bool)
    blade_box[8:860, 16:402] = True
    is_steel_blade = blade_box & (metal > 0.82) & (chroma < 38.0)
    is_gold_fitting = (~is_steel_blade) & (metal > 0.60) & ((base_rgb[:, :, 0] - base_rgb[:, :, 2]) > 18.0)

    # 1. Diffuse RGB + Env Reflection Mask A (anti-plastic PBR->CE6 conductor conversion):
    # Metals darken diffuse base so colored specular + cubemap reflection carry the metallic sheen!
    dielectric_rgb = base_rgb * (0.35 + 0.65 * ao[:, :, None]) * 1.08
    metal_dif_rgb = base_rgb * (0.28 + 0.22 * rough[:, :, None]) * ao[:, :, None]
    dif_rgb = dielectric_rgb * (1.0 - metal[:, :, None] * 0.72) + metal_dif_rgb * (metal[:, :, None] * 0.72)

    # Give Yamato's steel blade a crisp cold silver-indigo undertone + brighter hamon wave
    lum_blade = (0.299 * base_rgb[:, :, 0] + 0.587 * base_rgb[:, :, 1] + 0.114 * base_rgb[:, :, 2]) / 255.0
    hamon = np.clip((lum_blade - 0.55) / 0.32, 0.0, 1.0)
    dif_rgb[:, :, 0] = np.where(is_steel_blade, 44.0 + 78.0 * hamon, dif_rgb[:, :, 0])
    dif_rgb[:, :, 1] = np.where(is_steel_blade, 49.0 + 84.0 * hamon, dif_rgb[:, :, 1])
    dif_rgb[:, :, 2] = np.where(is_steel_blade, 58.0 + 94.0 * hamon, dif_rgb[:, :, 2])

    # White silk tsuka-ito wrap (m000 non-metal zone, ALBM A=0): a pure dielectric, so the
    # standard dielectric_rgb path above already yields its ivory-white base color.

    # Env cubemap reflection mask in dif.A
    dif_a = 45.0 + metal * smooth * 175.0
    dif_a = np.where(is_gold_fitting, 155.0 + smooth * 55.0, dif_a)
    dif_a = np.where(is_steel_blade, 198.0 + 44.0 * smooth, dif_a)

    dif_u8 = np.empty((1024, 1024, 4), dtype=np.uint8)
    dif_u8[:, :, :3] = np.round(np.clip(dif_rgb, 0.0, 255.0)).astype(np.uint8)
    dif_u8[:, :, 3] = np.round(np.clip(dif_a, 0.0, 255.0)).astype(np.uint8)

    # 2. Specular (RGB = conductor F0, A = glossiness)
    spc_rgb = 46.0 + metal[:, :, None] * (base_rgb * 0.92 + 24.0 - 46.0)
    spc_rgb[:, :, 0] = np.where(is_steel_blade, 202.0 + 42.0 * hamon, spc_rgb[:, :, 0])
    spc_rgb[:, :, 1] = np.where(is_steel_blade, 212.0 + 38.0 * hamon, spc_rgb[:, :, 1])
    spc_rgb[:, :, 2] = np.where(is_steel_blade, 228.0 + 26.0 * hamon, spc_rgb[:, :, 2])

    gloss = np.clip(64.0 + smooth * 184.0, 48.0, 248.0)
    gloss = np.where(is_steel_blade, 226.0 + 20.0 * hamon, gloss)

    spc_u8 = np.empty((1024, 1024, 4), dtype=np.uint8)
    spc_u8[:, :, :3] = np.round(np.clip(spc_rgb, 0.0, 255.0)).astype(np.uint8)
    spc_u8[:, :, 3] = np.round(np.clip(gloss, 0.0, 255.0)).astype(np.uint8)

    # 3. Normal map (RGB from NRMR, A=255 -> encoded via dxt5nm=True)
    nrm_u8 = np.empty((1024, 1024, 4), dtype=np.uint8)
    nrm_u8[:, :, :3] = np.round(np.clip(nrmr[:, :, :3], 0.0, 255.0)).astype(np.uint8)
    nrm_u8[:, :, 3] = 255

    # 4. Emissive map: strictly 0 on hilt/tsuba/wrap (no plastic leak!), faint icy astral edge glint on hamon
    ems_u8 = np.zeros((1024, 1024, 4), dtype=np.uint8)
    edge_gleam = np.where(is_steel_blade, (hamon ** 2.2), 0.0)
    ems_u8[:, :, 0] = np.round(np.clip(edge_gleam * 10.0, 0.0, 255.0)).astype(np.uint8)
    ems_u8[:, :, 1] = np.round(np.clip(edge_gleam * 24.0, 0.0, 255.0)).astype(np.uint8)
    ems_u8[:, :, 2] = np.round(np.clip(edge_gleam * 46.0, 0.0, 255.0)).astype(np.uint8)
    ems_u8[:, :, 3] = 255

    return {
        "dmc5_yamato_dif": (Image.fromarray(dif_u8, "RGBA"), FMT_DXT5, False),
        "dmc5_yamato_nrm": (Image.fromarray(nrm_u8, "RGBA"), FMT_DXT5, True),
        "dmc5_yamato_spc": (Image.fromarray(spc_u8, "RGBA"), FMT_DXT5, False),
        "dmc5_yamato_ems": (Image.fromarray(ems_u8, "RGBA"), FMT_DXT5, False),
    }


def _zero_border_guard(arr_f32: np.ndarray, pad: int = 12, zero_px: int = 4) -> np.ndarray:
    """Smoothly fade outer pad pixels and strictly zero outer zero_px border so DXT5 blocks have 0 border!"""
    h, w = arr_f32.shape[:2]
    y = np.arange(h, dtype=np.float32)[:, None]
    x = np.arange(w, dtype=np.float32)[None, :]
    dy = np.minimum(y, (h - 1) - y)
    dx = np.minimum(x, (w - 1) - x)
    d = np.minimum(dx, dy)
    m = np.clip((d - float(zero_px)) / max(1.0, float(pad - zero_px)), 0.0, 1.0)
    m = m * m * (3.0 - 2.0 * m)
    m[d <= zero_px] = 0.0
    return arr_f32 * m


def build_yamato_fx_maps() -> Dict[str, Tuple[Image.Image, int, bool]]:
    """Generate crisp procedural Vergil dimensional crescent arc & spatial glass-crack FX textures (strict 0 border)."""
    # 1. dmc5_fx_yamato_arc (512x512 Additive): razor-sharp crescent arc for 3D StandardDef slashes & Judgement Cut!
    S = 512
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    nx = (xx - S * 0.5) / (S * 0.5)
    ny = (yy - S * 0.5) / (S * 0.5)
    r = np.sqrt(nx * nx + ny * ny)
    ang = np.arctan2(ny, nx)  # -pi .. pi

    # Sweep crescent across upper-half arc (-0.84*pi .. -0.16*pi, centered at -0.5*pi top)
    ang_dist = np.abs(ang + 0.5 * math.pi)
    ang_env = np.clip(1.0 - (ang_dist / (0.44 * math.pi)) ** 1.7, 0.0, 1.0)
    # Razor outer rim at r = 0.80, sleek brushed tangential energy wake inward to r = 0.46 (no zebra comb teeth!)
    outer_rim = np.exp(-((r - 0.80) / 0.020) ** 2)
    inner_wake = np.exp(-((r - 0.68) / 0.12) ** 2) * np.clip((0.81 - r) / 0.08, 0.0, 1.0)
    brushed = 0.82 + 0.18 * np.sin(r * 42.0 + ang * 3.0) ** 2
    arc_val = (outer_rim * 1.18 + inner_wake * 0.52 * brushed) * ang_env
    arc_val = _zero_border_guard(np.clip(arc_val, 0.0, 1.0), pad=16, zero_px=6)
    arc_val = np.where(arc_val < (3.0 / 255.0), 0.0, arc_val)

    arc_u8 = np.full((S, S, 4), 255, dtype=np.uint8)
    arc_u8[:, :, :3] = np.round(arc_val * 255.0).astype(np.uint8)[:, :, None]

    # 2. dmc5_fx_space_crack (512x512 Additive): sleek organic curved DMC5 dimensional rift wisps (ZERO wireframe polygon web!)
    crack = np.zeros((S, S), dtype=np.float32)
    # 5 tapered curved slash arcs slicing across the sphere at varied radii/angles + soft central astral distortion glow
    arc_defs = [
        (0.08, -0.10, 0.56, -0.35, 1.05, 0.016, 1.00),
        (-0.12, 0.06, 0.52, 1.25, 2.55, 0.015, 0.92),
        (0.05, 0.14, 0.48, -2.50, -1.15, 0.014, 0.88),
        (-0.06, -0.04, 0.36, 0.35, 1.95, 0.013, 0.80),
        (0.02, 0.04, 0.64, -1.85, -0.55, 0.014, 0.85),
    ]
    for cx0, cy0, rad0, a_start, a_end, thick, gain in arc_defs:
        dx = nx - cx0
        dy = ny - cy0
        rr = np.sqrt(dx * dx + dy * dy)
        aa = np.arctan2(dy, dx)
        a_mid = 0.5 * (a_start + a_end)
        a_half = 0.5 * abs(a_end - a_start)
        da = np.abs(np.arctan2(np.sin(aa - a_mid), np.cos(aa - a_mid)))
        taper = np.clip(1.0 - (da / max(0.05, a_half)) ** 1.6, 0.0, 1.0)
        core_l = np.exp(-((rr - rad0) / thick) ** 2)
        halo_l = 0.32 * np.exp(-((rr - rad0) / (thick * 4.0)) ** 2)
        crack = np.maximum(crack, (core_l + halo_l) * taper * gain)

    # Subtle radial spatial shimmer glow at rift core
    center_glow = 0.24 * np.exp(-((r / 0.28) ** 2))
    radial_fade = np.clip(1.0 - (r / 0.86) ** 2.6, 0.0, 1.0)
    crack = _zero_border_guard(np.clip((crack + center_glow) * radial_fade, 0.0, 1.0), pad=18, zero_px=6)
    crack = np.where(crack < (3.0 / 255.0), 0.0, crack)
    crack_u8 = np.full((S, S, 4), 255, dtype=np.uint8)
    crack_u8[:, :, :3] = np.round(crack * 255.0).astype(np.uint8)[:, :, None]

    # 3. dmc5_fx_void_core (256x256 AlphaBlend): soft dark indigo-black vacuum core for Judgement Cut sphere!
    S2 = 256
    yy2, xx2 = np.mgrid[0:S2, 0:S2].astype(np.float32)
    r2 = np.sqrt(((xx2 - S2 * 0.5) / (S2 * 0.5)) ** 2 + ((yy2 - S2 * 0.5) / (S2 * 0.5)) ** 2)
    core_a = np.clip(1.0 - (r2 / 0.84) ** 2.2, 0.0, 1.0)
    # Subtle hollow ring intensification near r=0.58 like DMC5 gravitational lens shell
    shell = 0.65 * core_a + 0.35 * np.exp(-((r2 - 0.58) / 0.14) ** 2)
    shell = _zero_border_guard(np.clip(shell, 0.0, 1.0), pad=14, zero_px=5)
    shell = np.where(shell < (3.0 / 255.0), 0.0, shell)
    void_u8 = np.zeros((S2, S2, 4), dtype=np.uint8)
    void_u8[:, :, :3] = 220  # Neutral light gray modulated by dark purple-black Color() in ParticleDef
    void_u8[:, :, 3] = np.round(shell * 255.0).astype(np.uint8)

    return {
        "dmc5_fx_yamato_arc": (Image.fromarray(arc_u8, "RGBA"), FMT_DXT5, False),
        "dmc5_fx_space_crack": (Image.fromarray(crack_u8, "RGBA"), FMT_DXT5, False),
        "dmc5_fx_void_core": (Image.fromarray(void_u8, "RGBA"), FMT_DXT5, False),
    }


def get_yamato_material_specs() -> List[MaterialSpec]:
    specs: List[MaterialSpec] = []
    # Weapon 4-texture metallic + subtle hamon emissive family
    for suf in ("", "_hl", "_blood", "_blood_hl"):
        specs.append(
            MaterialSpec(
                new_name=f"dmc5_yamato{suf}.mat",
                template_name=f"wn_sword_scifi{suf}.mat",
                tex_map={
                    "wn_sword_scifi_ems.dds": "dmc5_yamato_ems.dds",
                    "wn_sword_scifi_dif.dds": "dmc5_yamato_dif.dds",
                    "wn_sword_scifi_nrm.dds": "dmc5_yamato_nrm.dds",
                    "wn_sword_scifi_spc.dds": "dmc5_yamato_spc.dds",
                },
            )
        )
    # Shrine prop material: Vergil's iconic weathered white plastic chair (dielectric 2-tex PBR)
    specs.append(
        MaterialSpec(
            new_name="dmc5_plastic_chair.mat",
            template_name="chair_rattan_a.mat",
            tex_map={
                "chair_rattan_a.dds": "dmc5_plastic_chair_dif.dds",
                "chair_rattan_a_nrm.dds": "dmc5_plastic_chair_nrm.dds",
            },
        )
    )
    # FX materials (Additive + Daylight _sun auto-exposure + AlphaBlend void core)
    specs.extend(
        [
            MaterialSpec("dmc5_fx_yamato_arc.mat", "flare_di_particleadd.mat", {"Flare_DI.dds": "dmc5_fx_yamato_arc.dds"}),
            MaterialSpec("dmc5_fx_yamato_arc_sun.mat", "electric_bolt_sun.mat", {"electric_bolt.dds": "dmc5_fx_yamato_arc.dds"}),
            MaterialSpec("dmc5_fx_space_crack.mat", "flare_di_particleadd.mat", {"Flare_DI.dds": "dmc5_fx_space_crack.dds"}),
            MaterialSpec("dmc5_fx_space_crack_sun.mat", "electric_bolt_sun.mat", {"electric_bolt.dds": "dmc5_fx_space_crack.dds"}),
            MaterialSpec("dmc5_fx_void_core.mat", "anim_smoke64_lowblend_hc.mat", {"anim_smoke_64.dds": "dmc5_fx_void_core.dds"}),
        ]
    )
    return specs


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--assets-dir", default=str(REPO_ROOT / "build" / "dmc5_assets"))
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "build" / "tex"))
    args = ap.parse_args()

    tex_src = Path(args.assets_dir) / "textures"
    out_dir = Path(args.out_dir)
    parts_dir = out_dir / "rpack_parts"
    prev_dir = out_dir / "previews"
    parts_dir.mkdir(parents=True, exist_ok=True)
    prev_dir.mkdir(parents=True, exist_ok=True)

    all_maps: Dict[str, Tuple[Image.Image, int, bool]] = {}
    all_maps.update(build_yamato_weapon_maps(tex_src))
    all_maps.update(build_yamato_fx_maps())

    report_tex = {}
    for name, (img, fmt, is_dxt5nm) in all_maps.items():
        p20, p21, p22 = encode_image_to_3part(img, fmt=fmt, dxt5nm=is_dxt5nm)
        (parts_dir / f"{name}.0x20.bin").write_bytes(p20)
        (parts_dir / f"{name}.0x21.bin").write_bytes(p21)
        (parts_dir / f"{name}.0x22.bin").write_bytes(p22)

        dec, hdr = decode_3part_to_image(p20, p21, p22)
        arr = np.array(dec, dtype=np.uint8)
        Image.fromarray(arr[:, :, :3], "RGB").save(str(prev_dir / f"{name}_rgb.png"))

        # Strict MOD-06 zero-border verification on all FX textures!
        if name.startswith("dmc5_fx_"):
            b_rgb = np.concatenate([arr[0, :, :3], arr[-1, :, :3], arr[:, 0, :3], arr[:, -1, :3]])
            b_a = np.concatenate([arr[0, :, 3], arr[-1, :, 3], arr[:, 0, 3], arr[:, -1, 3]])
            if name == "dmc5_fx_void_core":
                assert int(b_a.max()) == 0, f"{name} border alpha={b_a.max()} != 0"
            else:
                assert int(b_rgb.max()) == 0, f"{name} border rgb={b_rgb.max()} != 0"

        assert p21.endswith(p22) and len(p20) == 151
        report_tex[name] = {
            "size": [hdr.width, hdr.height],
            "mips": hdr.mip_count,
            "fmt": FMT_NAMES[hdr.fmt],
            "bytes": [len(p20), len(p21), len(p22)],
        }
        print(f"  [TEX] {name:24s} {hdr.width}x{hdr.height} mips={hdr.mip_count} OK")

    # Verify ABDM patching against vanilla optimized_dx11.mp.backup-vanilla
    mp_src = Path(args.game_root) / "DW" / "Data" / "optimized_dx11.mp.backup-vanilla"
    if not mp_src.is_file():
        mp_src = Path(args.game_root) / "DW" / "Data" / "optimized_dx11.mp"
    specs = get_yamato_material_specs()
    abdm = AbdmFile(str(mp_src))
    mp_out = out_dir / "optimized_dx11.mp"
    mp_rep = abdm.write_patched(str(mp_out), specs)
    v_mp = AbdmFile(str(mp_out))
    for s in specs:
        assert v_mp.lookup_material_binary(s.new_name) is not None
    print(f"  [ABDM] Verified {len(specs)} materials (+{len(mp_rep['added_strings'])} strings) in {mp_out.name}")

    # Export declarative material specs JSON for yamato_patcher / bundle builder
    specs_json = [
        {"new_name": s.new_name, "template_name": s.template_name, "tex_map": s.tex_map}
        for s in specs
    ]
    (out_dir / "material_specs.json").write_text(json.dumps(specs_json, indent=2), encoding="utf-8")
    (out_dir / "textures_report.json").write_text(json.dumps(report_tex, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
