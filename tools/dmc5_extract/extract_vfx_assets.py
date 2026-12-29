#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
DMC5 Vergil Judgement Cut (JC / JJC) & Judgement Cut End (JCE, incl. Boss pl0300 / em5900)
VFX Asset Extractor & DX11 GPU Bundle Packer (`dist/yamato_vfx_gpu.bin`).

Extracts lossless native DMC5 VFX meshes (.mesh.1808282334) and textures (.tex.11) from
the local Devil May Cry 5 installation (using RE Engine KPKA v4 + Blender 4.5 BC7 decoder),
verifies every mesh and texture, and packs the compact DX11 runtime bundle `YFX1`
used by `msacm32.dll` (`yamato_renderer.cpp`).
"""

from __future__ import annotations

import hashlib
import json
import os
import struct
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, List, Tuple

import numpy as np
from PIL import Image

THIS_DIR = Path(__file__).resolve().parent
REPO_ROOT = THIS_DIR.parents[1]
if str(THIS_DIR) not in sys.path:
    sys.path.insert(0, str(THIS_DIR))

from kpka_pak import DEFAULT_DMC5_DIR, PakArchiveSet
from extract_meshes_and_textures import (
    BLENDER_EXE,
    BLENDER_SCRIPT,
    parse_re_mesh_lod0,
    export_submesh_collection,
    wrap_tex11_to_dx10_dds,
)

OUT_ROOT = REPO_ROOT / "build" / "dmc5_vfx"
DIST_BIN = REPO_ROOT / "dist" / "yamato_vfx_gpu.bin"
DMC5_ASSETS_DIR = REPO_ROOT / "build" / "dmc5_assets"
DIST_SCABBARD_BIN = REPO_ROOT / "dist" / "scabbard_gpu.bin"

# 6 authentic DMC5 VFX 3D meshes (JC / JJC / Boss pl0300 JCE)
VFX_MESHES: List[Tuple[str, str]] = [
    ("jc_common_shell", "VFX/Mesh/Mesh_Common/mesh_03_common_0000_01.mesh.1808282334"),
    ("jc_prim_sphere", "VFX/Mesh/MESH_Primitive/mesh_03_primitive_sphere00_00.mesh.1808282334"),
    ("jce_field_pipe", "VFX/Mesh/MESH_Primitive/mesh_03_primitive_pipe00_00.mesh.1808282334"),
    ("jce_glass_debris", "VFX/Mesh/MESH_Debris/glass00/mesh_capcom_debris_glass00_00.mesh.1808282334"),
    ("jce_electric01", "VFX/Mesh/MESH_Electric/electric01/mesh_03_magic_electric01_00.mesh.1808282334"),
    ("jce_electric02", "VFX/Mesh/MESH_Electric/electric02/mesh_03_magic_electric02_00.mesh.1808282334"),
]

# 17 authentic DMC5 VFX/UI textures (BC1/BC4/BC7 decoded via Blender; fmt=10 float16 decoded via numpy)
VFX_TEXTURES: List[Tuple[str, str]] = [
    ("crystal_0001", "VFX/Texture/TEX_Other/tex_capcom_other_crystal_0001_ALPG.tex.11"),
    ("smoke_0002", "VFX/Texture/TEX_Smoke/tex_capcom_smoke_00_0002_ALPG.tex.11"),
    ("pl0300_fractal", "VFX/Mesh/MESH_Character/pl0300/mesh_03_pl0300_fractal_000_05_00_MSK4.tex.11"),
    ("vector_dist_radial", "VFX/Texture/TEX_Vector/tex_capcom_vector_distortion_radial_00_MSK4.tex.11"),
    ("light_ring_0009", "VFX/Texture/TEX_Light/tex_capcom_light_ring_0009_ALPG.tex.11"),
    ("light_lens_0042", "VFX/Texture/TEX_Light/tex_capcom_light_lens_0042_ALPG.tex.11"),
    ("light_lens_0025", "VFX/Texture/TEX_Light/tex_capcom_light_lens_0025_ALPG.tex.11"),
    ("light_glint_0005", "VFX/Texture/TEX_Light/tex_capcom_light_glint_0005_ALPG.tex.11"),
    # Phase 2 JCE + extra reference textures (extracted to build/dmc5_vfx/textures/ now!)
    ("crystal_0000", "VFX/Texture/TEX_Other/tex_capcom_other_crystal_0000_ALPG.tex.11"),
    ("glass_0000", "VFX/Texture/TEX_Other/tex_capcom_other_glass_0000_ALPG.tex.11"),
    ("glass_debris_alb", "VFX/Mesh/MESH_Debris/glass00/mesh_capcom_debris_glass00_00_01_ALB.tex.11"),
    ("glass_debris_nrm", "VFX/Mesh/MESH_Debris/glass00/mesh_capcom_debris_glass00_00_01_NRM.tex.11"),
    ("light_lens_0002", "VFX/Texture/TEX_Light/tex_capcom_light_lens_0002_ALPG.tex.11"),
    ("water_caustics", "VFX/Texture/TEX_Water/tex_capcom_water_caustics_0000_ALPG.tex.11"),
    ("magic_circle", "VFX/Texture/TEX_Magic/tex_03_magic_001_0001_ALPG.tex.11"),
    ("electrical_0001", "VFX/Texture/TEX_Electrical/tex_capcom_electrical_00_0001_ALPG.tex.11"),
    # Lock-on Enemy_HP_Target_V2 procedural ring noise (UI/Mesh/ui1008/Enemy_HP_Target.mdf2 -> _Texture2D_1)
    ("lockon_noise_alp", "UI/MasterMaterial/tex/Noise_ALP.tex.11"),
    # Phase 3 Progression & Authentic DMC5 Vergil DT Gauge + Red/Purple Orb GUI Icons
    # (verified from UI/GUI/ui1000/gui/ui1027.gui.270020 & UI/GUI/ui2000/tex/ui_2020_00.uvs.7)
    ("ui_2020_06_iam",    "UI/GUI/ui2000/tex/ui_2020_06_IAM.tex.11"),
    ("dt_gauge_out_atos", "UI/Mesh/ui1011/tex/DT_GaugeOut_ATOS.tex.11"),
    ("dt_gauge_out_nrmr", "UI/Mesh/ui1011/tex/DT_GaugeOut_NRMR.tex.11"),
    ("dt_gauge_in_alp",   "UI/Mesh/ui1011/tex/DT_Gauge_ALP.tex.11"),
    ("dt_noise_iam",      "UI/Mesh/ui1011/tex/DTNoise_IAM.tex.11"),
    ("dt_atos_fx",        "UI/MasterMaterial/tex/DT_ATOS.tex.11"),
    ("ui0007_iam",        "UI/GUI/ui0000/tex/ui0007_IAM.tex.11"),
    # Phase 5 Authentic DMC5 Stylish Rank UI (ui1014.gui.270020 & SRT3_*.mesh/mdf2)
    ("ui1014_iam",         "UI/GUI/ui1000/tex/ui1014_IAM.tex.11"),
    ("sr_gradation_bm",    "UI/Mesh/ui1014/tex/SR_Gradation_BM.tex.11"),
    ("sr_gauge_noise_iam", "UI/Mesh/ui1014/tex/GaugeNoise_IAM.tex.11"),
    ("sr_ui_gage_alb",     "UI/Mesh/ui1004/tex/UI_gage_ALB.tex.11"),
    ("sr_w_nrm",           "UI/Mesh/ui1005/tex/SR_w_NRM.tex.11"),
]

# GPU bundle slots packed into dist/yamato_vfx_gpu.bin ("YFX1")
# Order is fixed contract with yamato_renderer.cpp enum VfxTexSlot:
#   0: crystal_0001 (512x128)        - 8x2 razor crystal shard needles (RGB specular + A mask)
#   1: smoke_0002 (256x256)          - 8x8 swirling void-rift smoke flipbook (A mask)
#   2: pl0300_fractal (256x256)      - Boss Vergil dual-channel fractal turbulence (RG noise, A band)
#   3: vector_dist_radial (256x256)  - Capcom radial spatial distortion vector field (RG dir, A torus mask)
#   4: light_ring_0009 (256x256)     - Capcom razor-sharp tapered 270-deg slash ring (A mask)
#   5: light_lens_0042 (256x256)     - Capcom swept curved multi-streak slash crescent (A mask)
#   6: light_lens_0025 (256x256)     - Capcom dual-arc rainbow prism dispersion halo (RGB + A)
#   7: light_glint_0005 (256x256)    - Capcom radial starburst flare (A mask)
#   8: light_lens_0002 (256x256)     - Capcom 360-deg radial rainbow diffraction comb ring (RGB + A)
#   9: crystal_0000 (512x256)        - 8x4 faceted crystal/glass confetti chips (RGB specular + A mask)
#  10: glass_0000 (512x512)          - Capcom radial & spiderweb glass fracture crack map (RGB + A)
#  11: electrical_0001 (1024x1024)   - 8x8 crackling Vergil cyan lightning arc flipbook (RGB + A)
#  12: glass_debris_alb (128x128)    - Capcom 3D glass shard surface albedo texture (RGBA)
#  13: lockon_noise_alp (256x256)    - Capcom UI/MasterMaterial/tex/Noise_ALP seamless cloud/vein noise
#  14: ui_red_orb (128x128)          - Capcom DMC5 Red Orb GUI icon (Premultiplied RGBA, ui_2020_06_IAM pat[68])
#  15: ui_purple_orb (128x128)       - Capcom DMC5 Purple Orb GUI icon (Premultiplied RGBA, ui_2020_06_IAM pat[70])
#  16: dt_frame_atos_256 (256x256)   - Capcom DT_GaugeOut_ATOS 1:1 center crop [128..384] (R=frame cut, GB=cloud, A=bevel SDF)
#  17: dt_frame_nrmr_128 (128x128)   - Capcom DT_GaugeOut_NRMR 1:1 center crop [64..192] (RG=3D bevel normal, A=crystal roughness)
#  18: dt_fill_mask_256 (256x256)    - Capcom DT_Gauge_ALP 1:1 center crop [128..384] (Premul RGBA solid 50-deg fill mask)
#  19: dt_plasma_noise_128 (128x128) - Capcom DTNoise_IAM native 128x128 seamless scrolling DT plasma turbulence
#  20: dt_edge_wisps_256 (256x256)   - Capcom DT_ATOS 256x256 (R=rail glow band, GBA=3-layer scrolling flame wisps)
#  21: dt_rune_glow_128 (128x128)    - Capcom ui0007_IAM pat[4] 120x120 centered in 128x128 (Premul RGBA full/Noto rune bloom)
#  22: water_caustics (512x256)       - Capcom JCE Phase 1 ground caustics swirl (8x4 flipbook, A mask)
#  23: magic_circle (512x512)         - Capcom JCE magic circle fog (RGB + A)
#  24: glass_debris_nrm (128x128)     - Capcom 3D glass shard surface normal map (RG = normal xy, B = normal z)
#  25: ui_blue_orb (128x128)          - Capcom DMC5 Blue Orb GUI icon (Premultiplied RGBA, ui_2020_06_IAM pat[72] tile4)
#                                        Appended last so slots 0..24 stay byte-identical to legacy
#                                        25-slot packages (an old .bin simply has no slot 25).
GPU_TEX_SLOTS: List[Tuple[str, Tuple[int, int]]] = [
    ("crystal_0001", (512, 128)),
    ("smoke_0002", (256, 256)),
    ("pl0300_fractal", (256, 256)),
    ("vector_dist_radial", (256, 256)),
    ("light_ring_0009", (256, 256)),
    ("light_lens_0042", (256, 256)),
    ("light_lens_0025", (256, 256)),
    ("light_glint_0005", (256, 256)),
    ("light_lens_0002", (256, 256)),
    ("crystal_0000", (512, 256)),
    ("glass_0000", (512, 512)),
    ("electrical_0001", (1024, 1024)),
    ("glass_debris_alb", (128, 128)),
    ("lockon_noise_alp", (256, 256)),
    ("ui_red_orb", (128, 128)),
    ("ui_purple_orb", (128, 128)),
    ("dt_frame_atos_256", (256, 256)),
    ("dt_frame_nrmr_128", (128, 128)),
    ("dt_fill_mask_256", (256, 256)),
    ("dt_plasma_noise_128", (128, 128)),
    ("dt_edge_wisps_256", (256, 256)),
    ("dt_rune_glow_128", (128, 128)),
    # Phase 4 Judgement Cut End (JCE) native textures (slots 22..24) - kept at their legacy
    # positions so pre-Blue-Orb 25-slot .bin packages stay 100% compatible.
    ("water_caustics", (512, 256)),
    ("magic_circle", (512, 512)),
    ("glass_debris_nrm", (128, 128)),
    # Blue Orb is APPENDED last (slot 25): appending never shifts slots 0..24, so an older
    # 25-slot .bin still resolves every JCE slot exactly as before (its slot 25 is absent,
    # so YfxTextureTable::Get(25) returns nullptr -> safe procedural fallback).
    ("ui_blue_orb", (128, 128)),      # slot 25: Capcom DMC5 Blue Orb GUI icon (Premultiplied RGBA, ui_2020_06_IAM pat[72] tile4)
    # Phase 5 Authentic DMC5 Stylish Rank UI (APPENDED at slots 26..28; zero shift to 0..25!)
    ("ui_style_words", (1024, 1024)),       # slot 26: ui1014_IAM Premultiplied RGBA8 (7 rank wordmark titles)
    ("ui_style_emblem_frame", (1024, 512)), # slot 27: 4x2 SRT3_{D..SSS} 3D metallic bevel frame atlas (Premul RGBA8)
    ("ui_style_emblem_fill", (1024, 512)),  # slot 28: 4x2 SRT3_{D..SSS} liquid-flame inner fill atlas (Premul RGBA8)
]


def build_ui_derived_textures(tex_dir: Path) -> Dict[str, Any]:
    """
    Slice and package authentic DMC5 UI textures (slots 14..21 + slot 25 Blue Orb) from lossless
    Blender-decoded Capcom source PNGs in `tex_dir`, enforcing clean Premultiplied RGBA (`R,G,B <= A`) on
    color/sprite slots and 1:1 native texel precision on centered DT gauge crops.
    """
    derived_meta: Dict[str, Any] = {}

    def _clamp_premul(arr: np.ndarray) -> Tuple[np.ndarray, int]:
        out = arr.copy()
        a = out[:, :, 3:4]
        clamped_mask = out[:, :, :3] > a
        clamped_cnt = int(clamped_mask.sum())
        out[:, :, :3] = np.minimum(out[:, :, :3], a)
        return out, clamped_cnt

    # 1. Slot 14, 15 & 25: Red Orb (pat[68]), Purple Orb (pat[70]) & Blue Orb (pat[72]) from
    #    ui_2020_06_IAM.png (512x512, already premultiplied). The 4x4 tile grid is indexed
    #    pat[68 + row * 4 + col]; Blue Orb = tile4 (row 1, col 0) = x=[0..128), y=[128..256).
    orbs_arr = np.array(Image.open(tex_dir / "ui_2020_06_iam.png").convert("RGBA"))
    assert orbs_arr.shape == (512, 512, 4), f"Unexpected ui_2020_06_iam shape: {orbs_arr.shape}"
    for slug, (x0, y0, x1, y1), pat_id in [
        ("ui_red_orb", (0, 0, 128, 128), 68),
        ("ui_purple_orb", (256, 0, 384, 128), 70),
        ("ui_blue_orb", (0, 128, 128, 256), 72),
    ]:
        tile, clamped = _clamp_premul(orbs_arr[y0:y1, x0:x1])
        Image.fromarray(tile, mode="RGBA").save(tex_dir / f"{slug}.png")
        ys, xs = np.where(tile[:, :, 3] > 4)
        derived_meta[slug] = {
            "source": "UI/GUI/ui2000/tex/ui_2020_06_IAM.tex.11",
            "uvs": f"UI/GUI/ui2000/tex/ui_2020_00.uvs.7 pat[{pat_id}]",
            "crop_px": [x0, y0, x1, y1],
            "size": [128, 128],
            "format": "premultiplied_rgba8",
            "premul_clamped_channels": clamped,
            "tight_bbox_px": [int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1],
        }

    # 2. Slot 16: dt_frame_atos_256 (1:1 lossless center crop [128..384, 128..384] of 512x512 DT_GaugeOut_ATOS)
    atos_arr = np.array(Image.open(tex_dir / "dt_gauge_out_atos.png").convert("RGBA"))
    assert atos_arr.shape == (512, 512, 4)
    atos_crop = atos_arr[128:384, 128:384].copy()
    Image.fromarray(atos_crop, mode="RGBA").save(tex_dir / "dt_frame_atos_256.png")
    derived_meta["dt_frame_atos_256"] = {
        "source": "UI/Mesh/ui1011/tex/DT_GaugeOut_ATOS.tex.11",
        "crop_px": [128, 128, 384, 384],
        "size": [256, 256],
        "format": "linear_rgba8_atos",
        "channels": {"R": "frame_cutout_mask", "G": "crystal_cloud_fine", "B": "crystal_cloud_med", "A": "bevel_sdf_soft"},
    }

    # 3. Slot 17: dt_frame_nrmr_128 (1:1 lossless center crop [64..192, 64..192] of 256x256 DT_GaugeOut_NRMR)
    nrmr_arr = np.array(Image.open(tex_dir / "dt_gauge_out_nrmr.png").convert("RGBA"))
    assert nrmr_arr.shape == (256, 256, 4)
    nrmr_crop = nrmr_arr[64:192, 64:192].copy()
    Image.fromarray(nrmr_crop, mode="RGBA").save(tex_dir / "dt_frame_nrmr_128.png")
    derived_meta["dt_frame_nrmr_128"] = {
        "source": "UI/Mesh/ui1011/tex/DT_GaugeOut_NRMR.tex.11",
        "crop_px": [64, 64, 192, 192],
        "size": [128, 128],
        "format": "linear_rgba8_nrmr",
        "channels": {"RG": "tangent_bevel_normal_xy", "B": "normal_z", "A": "crystal_roughness"},
    }

    # 4. Slot 18: dt_fill_mask_256 (1:1 lossless center crop [128..384, 128..384] of 512x512 DT_Gauge_ALP -> Premul RGBA)
    fill_arr = np.array(Image.open(tex_dir / "dt_gauge_in_alp.png").convert("RGBA"))
    assert fill_arr.shape == (512, 512, 4)
    fm = fill_arr[128:384, 128:384, 0]
    fill_premul = np.stack([fm, fm, fm, fm], axis=-1)
    Image.fromarray(fill_premul, mode="RGBA").save(tex_dir / "dt_fill_mask_256.png")
    derived_meta["dt_fill_mask_256"] = {
        "source": "UI/Mesh/ui1011/tex/DT_Gauge_ALP.tex.11",
        "crop_px": [128, 128, 384, 384],
        "size": [256, 256],
        "format": "premultiplied_rgba8_mask",
        "channels": {"RGBA": "solid_50deg_inner_fill_mask"},
    }

    # 5. Slot 19: dt_plasma_noise_128 (native 1:1 128x128 DTNoise_IAM)
    noise_im = Image.open(tex_dir / "dt_noise_iam.png").convert("RGBA")
    assert noise_im.size == (128, 128)
    noise_im.save(tex_dir / "dt_plasma_noise_128.png")
    derived_meta["dt_plasma_noise_128"] = {
        "source": "UI/Mesh/ui1011/tex/DTNoise_IAM.tex.11",
        "size": [128, 128],
        "format": "tileable_rgba8_noise",
    }

    # 6. Slot 20: dt_edge_wisps_256 (512x512 -> 256x256 Lanczos DT_ATOS)
    fx_im = Image.open(tex_dir / "dt_atos_fx.png").convert("RGBA").resize((256, 256), Image.LANCZOS)
    fx_im.save(tex_dir / "dt_edge_wisps_256.png")
    derived_meta["dt_edge_wisps_256"] = {
        "source": "UI/MasterMaterial/tex/DT_ATOS.tex.11",
        "size": [256, 256],
        "format": "linear_rgba8_fx",
        "channels": {"R": "horizontal_glow_band", "GBA": "scrolling_flame_wisps_3layer"},
    }

    # 7. Slot 21: dt_rune_glow_128 (ui0007_IAM pat[4] 120x120 centered +4,+4 in 128x128 Premultiplied RGBA)
    u7_arr = np.array(Image.open(tex_dir / "ui0007_iam.png").convert("RGBA"))
    assert u7_arr.shape == (256, 512, 4)
    pat4, clamped_g = _clamp_premul(u7_arr[0:120, 220:340])
    glow_128 = np.zeros((128, 128, 4), dtype=np.uint8)
    glow_128[4:124, 4:124] = pat4
    Image.fromarray(glow_128, mode="RGBA").save(tex_dir / "dt_rune_glow_128.png")
    derived_meta["dt_rune_glow_128"] = {
        "source": "UI/GUI/ui0000/tex/ui0007_IAM.tex.11",
        "uvs": "UI/GUI/ui0000/tex/ui0007.uvs.7 pat[4]",
        "crop_px": [220, 0, 340, 120],
        "padded_offset_px": [4, 4],
        "size": [128, 128],
        "format": "premultiplied_rgba8",
        "premul_clamped_channels": clamped_g,
    }

    # 8. Slots 26..28: DMC5 Stylish Rank UI atlases (ui_style_words, ui_style_emblem_frame, ui_style_emblem_fill)
    words_src_p = tex_dir / "ui1014_iam.png"
    if words_src_p.is_file():
        words_arr = np.array(Image.open(words_src_p).convert("RGBA"))
        if words_arr.shape == (1024, 1024, 4):
            words_premul, clamped_w = _clamp_premul(words_arr)
            Image.fromarray(words_premul, mode="RGBA").save(tex_dir / "ui_style_words.png")
            derived_meta["ui_style_words"] = {
                "source": "UI/GUI/ui1000/tex/ui1014_IAM.tex.11",
                "uvs": "UI/GUI/ui1000/tex/ui1014.uvs.7",
                "size": [1024, 1024],
                "format": "premultiplied_rgba8",
                "premul_clamped_channels": clamped_w,
            }
    style_meta_p = OUT_ROOT / "raw_style" / "style_emblems_meta.json"
    if style_meta_p.is_file():
        derived_meta["style_emblems"] = json.loads(style_meta_p.read_text(encoding="utf-8"))

    return derived_meta


def decode_tex11_r16g16b16a16f(tex_bytes: bytes, out_png: Path) -> Dict[str, Any]:
    """Decode uncompressed DXGI_FORMAT_R16G16B16A16_FLOAT (fmt=10) directly to RGBA8 PNG."""
    magic, ver, width, height, depth, mip_arr, dxgi_fmt = struct.unpack_from("<4sIHHHHI", tex_bytes, 0)
    assert magic == b"TEX\x00" and ver == 11 and dxgi_fmt == 10
    mip0_off, mip0_pitch, mip0_size = struct.unpack_from("<QII", tex_bytes, 0x20)
    row_bytes = width * 8  # 4 x float16
    raw = tex_bytes[mip0_off : mip0_off + mip0_size]
    # Handle row pitch padding if pitch > row_bytes
    if mip0_pitch >= row_bytes and mip0_pitch * height <= len(raw):
        arr2d = np.frombuffer(raw[: mip0_pitch * height], dtype=np.uint8).reshape(height, mip0_pitch)
        f16 = arr2d[:, :row_bytes].copy().view(np.float16).reshape(height, width, 4).astype(np.float32)
    else:
        f16 = np.frombuffer(raw[: width * height * 8], dtype=np.float16).reshape(height, width, 4).astype(np.float32)

    f16 = np.nan_to_num(f16, nan=0.0, posinf=1.0, neginf=-1.0)
    mn = float(f16[:, :, :2].min())
    mx = float(f16[:, :, :2].max())
    # If RG vector field is signed [-1, 1], encode to [0, 1] as 0.5 + 0.5 * v; else clamp [0, 1]
    is_signed = mn < -0.05
    out = np.zeros((height, width, 4), dtype=np.float32)
    if is_signed:
        scale = max(1.0, abs(mn), abs(mx))
        out[:, :, 0] = np.clip(0.5 + 0.5 * (f16[:, :, 0] / scale), 0.0, 1.0)
        out[:, :, 1] = np.clip(0.5 + 0.5 * (f16[:, :, 1] / scale), 0.0, 1.0)
        out[:, :, 2] = np.clip(f16[:, :, 2], 0.0, 1.0)
        out[:, :, 3] = np.clip(f16[:, :, 3], 0.0, 1.0)
    else:
        out = np.clip(f16, 0.0, 1.0)

    u8 = (out * 255.0 + 0.5).astype(np.uint8)
    out_png.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(u8, mode="RGBA").save(out_png)
    return {
        "orig_width": width,
        "orig_height": height,
        "dxgi_format": dxgi_fmt,
        "dxgi_format_name": "DXGI_FORMAT_R16G16B16A16_FLOAT",
        "rg_min": round(mn, 4),
        "rg_max": round(mx, 4),
        "encoded_signed_to_unorm": is_signed,
        "png_path": str(out_png),
    }


def _pack_normalized_mesh(
    name: str,
    pos: np.ndarray,
    nrm: np.ndarray,
    uv: np.ndarray,
    tris: np.ndarray,
) -> Tuple[str, int, int, bytes, bytes, float]:
    """Center a mesh at origin, normalize radius to 1.0, and serialize Vertex3D + uint16 indices."""
    p = pos.astype(np.float32).copy()
    n = nrm.astype(np.float32).copy()
    u = uv.astype(np.float32).copy()
    t = tris.astype(np.uint16).reshape(-1)
    center = 0.5 * (p.min(axis=0) + p.max(axis=0))
    p -= center
    max_r = float(np.linalg.norm(p, axis=1).max())
    if max_r > 1e-5:
        p /= max_r
    nlen = np.linalg.norm(n, axis=1, keepdims=True)
    bad = nlen[:, 0] < 1e-4
    n_fallback = np.where(np.linalg.norm(p, axis=1, keepdims=True) > 1e-5, p, np.array([[0.0, 1.0, 0.0]], dtype=np.float32))
    n = np.where(bad[:, None], n_fallback, n / np.maximum(nlen, 1e-5))
    nlen2 = np.linalg.norm(n, axis=1, keepdims=True)
    n /= np.maximum(nlen2, 1e-5)

    vtx_cnt = int(len(p))
    idx_cnt = int(len(t))
    vtx_arr = np.empty((vtx_cnt, 8), dtype=np.float32)
    vtx_arr[:, 0:3] = p
    vtx_arr[:, 3:6] = n
    vtx_arr[:, 6:8] = u
    return name, vtx_cnt, idx_cnt, vtx_arr.tobytes(), t.tobytes(), max_r


def pack_yfx1_bundle(tex_dir: Path, mesh_dir: Path, out_bin: Path) -> Dict[str, Any]:
    """
    Pack compact `YFX1` DX11 GPU binary:
      Header (16 bytes):
        magic[4]   = b'YFX1'
        version    = u32(1)
        texCount   = u32(len(GPU_TEX_SLOTS))
        meshCount  = u32(9)   # slot 0: jc_prim_sphere, slots 1..8: jce_glass_debris_s0..s7
      Texture Directory (texCount * 16 bytes):
        width(u32), height(u32), dataOffset(u32), dataBytes(u32)
      Mesh Directory (meshCount * 24 bytes):
        vtxCount(u32), idxCount(u32), vtxOffset(u32), vtxBytes(u32), idxOffset(u32), idxBytes(u32)
      Payloads:
        RGBA8 texture payloads + Vertex3D(px,py,pz,nx,ny,nz,u,v -> 32B) + uint16 indices
    """
    tex_blobs: List[Tuple[str, int, int, bytes]] = []
    for name, (tw, th) in GPU_TEX_SLOTS:
        pp = tex_dir / f"{name}.png"
        im = Image.open(pp).convert("RGBA")
        if im.size != (tw, th):
            im = im.resize((tw, th), Image.LANCZOS)
        raw = im.tobytes()
        assert len(raw) == tw * th * 4
        tex_blobs.append((name, tw, th, raw))

    # Mesh slot 0: unit-normalized smooth sphere mesh from extracted DMC5 jc_prim_sphere.npz
    mesh_blobs: List[Tuple[str, int, int, bytes, bytes, float]] = []
    npz = np.load(mesh_dir / "jc_prim_sphere.npz")
    mesh_blobs.append(_pack_normalized_mesh(
        "jc_prim_sphere",
        npz["positions"],
        npz["normals"],
        npz["uv0_dx"],
        npz["triangles"],
    ))

    # Mesh slots 1..8: 8 individual 3D fractured glass debris shards from jce_glass_debris.npz
    deb_npz = np.load(mesh_dir / "jce_glass_debris.npz", allow_pickle=True)
    deb_subs = json.loads(str(deb_npz["submeshes_json"]))
    deb_pos = deb_npz["positions"]
    deb_nrm = deb_npz["normals"]
    deb_uv = deb_npz["uv0_dx"]
    deb_tris = deb_npz["triangles"]
    for sub in deb_subs:
        vs, vc = int(sub["vertex_start"]), int(sub["vertex_count"])
        ts, tc = int(sub["triangle_start"]), int(sub["triangle_count"])
        sub_tris = deb_tris[ts : ts + tc].astype(np.int64) - vs
        assert int(sub_tris.min()) >= 0 and int(sub_tris.max()) < vc
        mesh_blobs.append(_pack_normalized_mesh(
            sub["label"],
            deb_pos[vs : vs + vc],
            deb_nrm[vs : vs + vc],
            deb_uv[vs : vs + vc],
            sub_tris,
        ))

    # Mesh slots 9..11: JCE Boss pl0300 cylindrical domain pipe + 3D branching electric arcs
    for extra_mname in ("jce_field_pipe", "jce_electric01", "jce_electric02"):
        enpz = np.load(mesh_dir / f"{extra_mname}.npz")
        mesh_blobs.append(_pack_normalized_mesh(
            extra_mname,
            enpz["positions"],
            enpz["normals"],
            enpz["uv0_dx"],
            enpz["triangles"],
        ))

    tex_cnt = len(tex_blobs)
    mesh_cnt = len(mesh_blobs)
    header_sz = 16 + tex_cnt * 16 + mesh_cnt * 24
    # Align payload start to 16 bytes
    cur_off = (header_sz + 15) & ~15

    tex_dir_entries = []
    payloads = [b"\x00" * (cur_off - header_sz)]
    for name, tw, th, raw in tex_blobs:
        tex_dir_entries.append((tw, th, cur_off, len(raw)))
        payloads.append(raw)
        cur_off += len(raw)

    mesh_dir_entries = []
    for name, vtx_cnt, idx_cnt, vtx_bytes, idx_bytes, _ in mesh_blobs:
        # Align vertex payload start to 4 bytes
        pad = ((cur_off + 3) & ~3) - cur_off
        if pad:
            payloads.append(b"\x00" * pad)
            cur_off += pad
        vtx_off = cur_off
        payloads.append(vtx_bytes)
        cur_off += len(vtx_bytes)
        idx_off = cur_off
        payloads.append(idx_bytes)
        cur_off += len(idx_bytes)
        mesh_dir_entries.append((vtx_cnt, idx_cnt, vtx_off, len(vtx_bytes), idx_off, len(idx_bytes)))

    hdr = bytearray()
    hdr += struct.pack("<4sIII", b"YFX1", 1, tex_cnt, mesh_cnt)
    for tw, th, off, sz in tex_dir_entries:
        hdr += struct.pack("<IIII", tw, th, off, sz)
    for vtx_cnt, idx_cnt, vtx_off, vtx_sz, idx_off, idx_sz in mesh_dir_entries:
        hdr += struct.pack("<IIIIII", vtx_cnt, idx_cnt, vtx_off, vtx_sz, idx_off, idx_sz)

    out_bin.parent.mkdir(parents=True, exist_ok=True)
    blob = bytes(hdr) + b"".join(payloads)
    out_bin.write_bytes(blob)
    sha = hashlib.sha256(blob).hexdigest().upper()
    return {
        "path": str(out_bin),
        "bytes": len(blob),
        "sha256": sha,
        "textures": [
            {"slot": i, "name": n, "width": w, "height": h, "bytes": len(r)}
            for i, (n, w, h, r) in enumerate(tex_blobs)
        ],
        "meshes": [
            {"slot": i, "name": n, "vertices": vc, "indices": ic, "orig_max_r": round(mr, 4)}
            for i, (n, vc, ic, _, _, mr) in enumerate(mesh_blobs)
        ],
    }


def pack_scabbard_ysc1(assets_dir: Path, out_bin: Path, radial_expand: float = 1.12, tex_size: Tuple[int, int] = (1024, 1024)) -> Dict[str, Any]:
    """Pack Capcom wp08_000_yamato_scabbard.npz + wp03_000_ALBM.png (m000) into dist/scabbard_gpu.bin ('YSC1')."""
    scab_npz = np.load(str(assets_dir / "meshes" / "wp08_000_yamato_scabbard.npz"), allow_pickle=True)
    pos = scab_npz["positions"].astype(np.float64)
    nrm = scab_npz["normals"].astype(np.float64)
    uv = np.clip(scab_npz["uv0_dx"].astype(np.float64), 0.0, 1.0)
    tris = scab_npz["triangles"].astype(np.uint16).reshape(-1)

    assert pos.shape[0] <= 65535 and tris.size % 3 == 0
    assert np.all(np.isfinite(pos)) and np.all(np.isfinite(nrm)) and np.all(np.isfinite(uv))

    # Identical right-handed coordinate map (det = +1) & scale/origin alignment as build_yamato_msh.py
    R_dmc5_to_dl1 = np.array(
        [[0.0, -1.0, 0.0], [0.0, 0.0, 1.0], [-1.0, 0.0, 0.0]],
        dtype=np.float64,
    )
    dmc5_butt_z, dmc5_tsuba_z = -0.2514, 0.0821
    target_butt_y, target_tsuba_y = -0.1310, 0.1500
    scale = (target_tsuba_y - target_butt_y) / (dmc5_tsuba_z - dmc5_butt_z)

    sword_path = assets_dir / "meshes" / "wp08_000_yamato_sword.npz"
    if sword_path.is_file():
        sz = np.load(str(sword_path), allow_pickle=True)
        vs = (R_dmc5_to_dl1 @ sz["positions"].astype(np.float64).T).T
        grip_mask = (vs[:, 1] >= dmc5_butt_z) & (vs[:, 1] <= dmc5_tsuba_z - 0.02)
        hx = float(np.median(vs[grip_mask, 0]))
        hz = float(np.median(vs[grip_mask, 2]))
    else:
        hx, hz = -0.0004507, -0.0077068
    trans = np.array([-scale * hx, target_butt_y - scale * dmc5_butt_z, -scale * hz], dtype=np.float64)

    v_dl1 = scale * (R_dmc5_to_dl1 @ pos.T).T + trans[None, :]
    n_dl1 = (R_dmc5_to_dl1 @ nrm.T).T

    # Radial 1.12x X/Z expansion around carrier axis so scabbard cleanly encloses 1P blade with zero Z-fighting
    v_dl1[:, 0] *= radial_expand
    v_dl1[:, 2] *= radial_expand
    n_dl1[:, 0] /= radial_expand
    n_dl1[:, 2] /= radial_expand
    n_len = np.maximum(np.linalg.norm(n_dl1, axis=1, keepdims=True), 1e-6)
    n_dl1 = n_dl1 / n_len

    # Verify winding consistency against vertex normals
    t3 = tris.astype(np.int64).reshape(-1, 3)
    fn = np.cross(v_dl1[t3[:, 1]] - v_dl1[t3[:, 0]], v_dl1[t3[:, 2]] - v_dl1[t3[:, 0]])
    vn = n_dl1[t3[:, 0]] + n_dl1[t3[:, 1]] + n_dl1[t3[:, 2]]
    assert float(np.mean(np.einsum("ij,ij->i", fn, vn) > 0.0)) > 0.90

    tex_w, tex_h = tex_size
    tex_dir = assets_dir / "textures"
    albm_img = Image.open(str(tex_dir / "wp03_000_ALBM.png")).convert("RGBA").resize((tex_w, tex_h), Image.LANCZOS)
    albm_arr = np.array(albm_img, dtype=np.float32)

    # Gently bake wp03_000_ATOS.png AO (B channel) into RGB while keeping A = RE Engine metallic mask
    atos_path = tex_dir / "wp03_000_ATOS.png"
    if atos_path.is_file():
        atos_arr = np.array(
            Image.open(str(atos_path)).convert("RGBA").resize((tex_w, tex_h), Image.LANCZOS),
            dtype=np.float32,
        )
        ao = np.clip(atos_arr[:, :, 2] / 255.0, 0.20, 1.0)
        albm_arr[:, :, :3] = np.clip(albm_arr[:, :, :3] * (0.58 + 0.42 * ao[:, :, None]), 0.0, 255.0)
    tex_bytes = albm_arr.astype(np.uint8).tobytes()

    vbuf = np.empty((pos.shape[0], 8), dtype=np.float32)
    vbuf[:, 0:3] = v_dl1.astype(np.float32)
    vbuf[:, 3:6] = n_dl1.astype(np.float32)
    vbuf[:, 6:8] = uv.astype(np.float32)

    hdr = struct.pack("<4sIIII", b"YSC1", pos.shape[0], tris.size, tex_w, tex_h)
    blob = hdr + vbuf.tobytes() + tris.tobytes() + tex_bytes
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    out_bin.write_bytes(blob)
    sha = hashlib.sha256(blob).hexdigest().upper()
    return {
        "path": str(out_bin),
        "bytes": len(blob),
        "sha256": sha,
        "verts": int(pos.shape[0]),
        "indices": int(tris.size),
        "tex_size": [tex_w, tex_h],
        "bbox_min": [round(float(x), 4) for x in v_dl1.min(axis=0)],
        "bbox_max": [round(float(x), 4) for x in v_dl1.max(axis=0)],
    }


def main() -> int:
    pack_only = "--pack-only" in sys.argv
    scabbard_only = "--scabbard-only" in sys.argv
    vfx_only = "--vfx-only" in sys.argv
    raw_dir = OUT_ROOT / "raw"
    dds_dir = OUT_ROOT / "dds"
    tex_dir = OUT_ROOT / "textures"
    mesh_dir = OUT_ROOT / "meshes"
    for d in (raw_dir, dds_dir, tex_dir, mesh_dir):
        d.mkdir(parents=True, exist_ok=True)

    if scabbard_only:
        s_rep = pack_scabbard_ysc1(DMC5_ASSETS_DIR, DIST_SCABBARD_BIN)
        print(
            f"[OK] Packed {s_rep['path']} ({s_rep['bytes']:,} bytes, {s_rep['verts']}v/{s_rep['indices']//3}t, "
            f"bbox={s_rep['bbox_min']}..{s_rep['bbox_max']}, SHA256={s_rep['sha256']})"
        )
        return 0

    if pack_only:
        ui_derived = build_ui_derived_textures(tex_dir)
        pack_rep = pack_yfx1_bundle(tex_dir, mesh_dir, DIST_BIN)
        mf_path = OUT_ROOT / "vfx_manifest.json"
        if mf_path.exists():
            mf = json.loads(mf_path.read_text(encoding="utf-8"))
            mf["ui_derived_textures"] = ui_derived
            mf["gpu_bundle"] = pack_rep
            mf_path.write_text(json.dumps(mf, indent=2, ensure_ascii=False), encoding="utf-8")
        print(f"[OK] Repacked {pack_rep['path']} ({pack_rep['bytes']:,} bytes, SHA256={pack_rep['sha256']})")
        if not vfx_only and (DMC5_ASSETS_DIR / "meshes" / "wp08_000_yamato_scabbard.npz").is_file():
            s_rep = pack_scabbard_ysc1(DMC5_ASSETS_DIR, DIST_SCABBARD_BIN)
            print(
                f"[OK] Packed {s_rep['path']} ({s_rep['bytes']:,} bytes, {s_rep['verts']}v/{s_rep['indices']//3}t, "
                f"bbox={s_rep['bbox_min']}..{s_rep['bbox_max']}, SHA256={s_rep['sha256']})"
            )
        return 0

    paks = PakArchiveSet(DEFAULT_DMC5_DIR)
    print(f"[1/4] Extracting {len(VFX_MESHES)} DMC5 VFX 3D meshes...")
    mesh_specs_for_blender = []
    mesh_meta: Dict[str, Any] = {}
    for slug, rel in VFX_MESHES:
        res = paks.resolve_asset(rel, streaming_first=False)
        if not res:
            raise RuntimeError(f"Missing DMC5 mesh: {rel}")
        pn, idx, full_p, data = res
        (raw_dir / f"{slug}.mesh.1808282334").write_bytes(data)
        parsed = parse_re_mesh_lod0(data)
        obj_p = mesh_dir / f"{slug}.obj"
        npz_p = mesh_dir / f"{slug}.npz"
        part_labels = [f"{slug}_s{i}" for i in range(len(parsed["submeshes"]))]
        rep = export_submesh_collection(parsed["submeshes"], part_labels, str(obj_p), f"{slug}.mtl", str(npz_p))
        mesh_meta[slug] = {"pak": pn, "source": full_p, "bytes": len(data), "summary": rep}
        mesh_specs_for_blender.append({"name": slug, "obj_path": str(obj_p)})
        print(f"  [MESH] {slug:18s} <- {pn:28s} | verts={rep['vertex_count']:5d}, tris={rep['triangle_count']:5d}")

    print(f"\n[2/4] Extracting {len(VFX_TEXTURES)} DMC5 VFX textures...")
    tex_specs_for_blender = []
    tex_meta: Dict[str, Any] = {}
    for slug, rel in VFX_TEXTURES:
        res = paks.resolve_asset(rel, streaming_first=True)
        if not res:
            raise RuntimeError(f"Missing DMC5 tex: {rel}")
        pn, idx, full_p, data = res
        (raw_dir / f"{slug}.tex.11").write_bytes(data)
        _, _, w, h, d, ma, dxgi_fmt = struct.unpack_from("<4sIHHHHI", data, 0)
        png_p = tex_dir / f"{slug}.png"
        if dxgi_fmt == 10:
            meta = decode_tex11_r16g16b16a16f(data, png_p)
            meta["pak"] = pn
            meta["source"] = full_p
            tex_meta[slug] = meta
            print(f"  [TEX ] {slug:18s} <- {pn:28s} | {w:4d}x{h:4d} fmt=10 (float16 -> direct PNG)")
        else:
            dds_bytes, meta = wrap_tex11_to_dx10_dds(data)
            dds_p = dds_dir / f"{slug}.dds"
            dds_p.write_bytes(dds_bytes)
            meta["pak"] = pn
            meta["source"] = full_p
            tex_meta[slug] = meta
            tex_specs_for_blender.append({
                "name": slug,
                "dds_path": str(dds_p),
                "png_path": str(png_p),
                "is_srgb": meta["is_srgb"],
            })
            print(f"  [TEX ] {slug:18s} <- {pn:28s} | {w:4d}x{h:4d} fmt={dxgi_fmt:2d} ({meta['dxgi_format_name']})")

    print(f"\n[3/4] Running headless Blender 4.5 to decode {len(tex_specs_for_blender)} BC textures & verify {len(mesh_specs_for_blender)} meshes...")
    spec_path = OUT_ROOT / "blender_vfx_job.json"
    rep_path = OUT_ROOT / "blender_vfx_report.json"
    spec_path.write_text(
        json.dumps(
            {"textures": tex_specs_for_blender, "meshes": mesh_specs_for_blender, "report_path": str(rep_path)},
            indent=2,
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    subprocess.run([BLENDER_EXE, "--background", "--python", BLENDER_SCRIPT, "--", str(spec_path)], check=True)
    brep = json.loads(rep_path.read_text(encoding="utf-8"))
    for t in brep["textures_converted"]:
        assert not t["has_nan"], f"NaN in texture {t['name']}"
    for m in brep["meshes_verified"]:
        assert m["nan_vertices"] == 0 and m["nan_normals"] == 0, f"NaN in mesh {m['name']}"

    print(f"\n[4/4] Building derived DMC5 UI textures & packing DX11 GPU runtime bundle -> {DIST_BIN} ...")
    ui_derived = build_ui_derived_textures(tex_dir)
    pack_rep = pack_yfx1_bundle(tex_dir, mesh_dir, DIST_BIN)
    manifest = {
        "source_game": DEFAULT_DMC5_DIR,
        "meshes": mesh_meta,
        "textures": tex_meta,
        "ui_derived_textures": ui_derived,
        "blender_report": brep,
        "gpu_bundle": pack_rep,
    }
    (OUT_ROOT / "vfx_manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[OK] Packed {pack_rep['path']} ({pack_rep['bytes']:,} bytes, SHA256={pack_rep['sha256']})")
    if not vfx_only and (DMC5_ASSETS_DIR / "meshes" / "wp08_000_yamato_scabbard.npz").is_file():
        s_rep = pack_scabbard_ysc1(DMC5_ASSETS_DIR, DIST_SCABBARD_BIN)
        print(
            f"[OK] Packed {s_rep['path']} ({s_rep['bytes']:,} bytes, {s_rep['verts']}v/{s_rep['indices']//3}t, "
            f"bbox={s_rep['bbox_min']}..{s_rep['bbox_max']}, SHA256={s_rep['sha256']})"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
