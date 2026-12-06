#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_shrine_assets.py -- Build & offline-verify the DMC5 Vergil White Plastic Chair
(dmc5_plastic_chair.msh + 3-part PBR textures) and Sheathed Yamato
(dmc5_yamato_sheathed.msh, reusing dmc5_yamato atlas materials) for the DL1 Tower Rooftop shrine.

Coordinate conventions (right-handed, det(R) = +1.0, preserves triangle winding):
  1. dmc5_plastic_chair.msh:
       - Source: DMC5 Vergil chair mod (sm1130_vergilchair_01.mesh.1808282334 sub#4, 937v / 1268t)
       - Raw DMC5 backrest is at +Z, seat faces -Z.
       - Rotated 180 deg around Y: backrest at -Z, seat faces +Z, left armrest at +X, right at -X.
       - X/Z centered at 0, feet resting flush on Y = 0.000m, uniform scale = 0.78 (~0.977m tall).
       - Carrier: furniture_chair_aluminium_a (stride 20, real-time shadow_caster.mat + chair collision hull).
  2. dmc5_yamato_sheathed.msh:
       - Source: build/dmc5_assets/meshes/wp08_000_yamato_full.npz (hilt + cord + tsuba + habaki + scabbard + sageo)
       - Exact 1:1 scale with equipped Yamato (0.855534 -> ~1.315m total length).
       - Upright standing frame: Kojiri (scabbard bottom tip) at (0, 0, 0), hilt/kashira pointing UP (+Y).
       - Carrier: wn_short_sword_c (stride 32, reuses dmc5_yamato{,_hl,_blood,_blood_hl}.mat).
"""

from __future__ import annotations

import argparse
import json
import os
import struct
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Tuple

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
for p in (
    str(HERE),
    str(REPO_ROOT / "tools" / "rp6"),
    str(REPO_ROOT / "tools" / "dmc5_extract"),
    str(REPO_ROOT / "tools" / "tex"),
):
    if p not in sys.path:
        sys.path.insert(0, p)

import build_yamato_msh as ymsh  # noqa: E402
import extract_meshes_and_textures as dmc_ext  # noqa: E402
import kpka_pak  # noqa: E402
import msh_io  # noqa: E402
import rpack  # noqa: E402
import transplant as tr  # noqa: E402
import transplant_hq as hq  # noqa: E402
from rp6_tex import FMT_DXT5, FMT_NAMES, decode_3part_to_image, encode_image_to_3part  # noqa: E402

DEFAULT_CHAIR_MESH = (
    r"E:\Games\DMC\DMC5mod\Fluffy Mod Manager-64-3-016-1695479253\Games\DMC5\Mods"
    r"\Vergil chair\natives\x64\props\mesh\sm1130_vergilchair_01\sm1130_vergilchair_01.mesh.1808282334"
)
DEFAULT_DMC5_DIR = r"G:\SteamLibrary\steamapps\common\Devil May Cry 5"
BLENDER_EXE = r"D:\Blender453LTSC\blender.exe"

CHAIR_SCALE = 0.78
YAMATO_SCALE = (ymsh.TARGET_TSUBA_Y - ymsh.TARGET_BUTT_Y) / (ymsh.DMC5_TSUBA_Z - ymsh.DMC5_BUTT_Z)

# Upright standing sheathed Yamato rotation: det(R) = +1.0
# X_dl1 = +X_dmc5, Y_dl1 = -Z_dmc5 (kojiri down, hilt up), Z_dl1 = +Y_dmc5
R_DMC5_TO_UPRIGHT_SHEATHED = np.array(
    [
        [1.0, 0.0, 0.0],
        [0.0, 0.0, -1.0],
        [0.0, 1.0, 0.0],
    ],
    dtype=np.float64,
)

# Rotate chair 180 deg around Y: backrest -> -Z, seat faces -> +Z, left armrest -> +X
R_CHAIR_Y180 = np.array(
    [
        [-1.0, 0.0, 0.0],
        [0.0, 1.0, 0.0],
        [0.0, 0.0, -1.0],
    ],
    dtype=np.float64,
)


def decode_dds_pair_with_blender(dds_specs: List[Tuple[str, Path, Path, bool]], cache_dir: Path) -> None:
    """Decode DX10 BC7 .dds files to lossless RGBA8 .png via existing blender_convert_and_verify.py."""
    if all(png.is_file() for _, _, png, _ in dds_specs):
        return
    assert Path(BLENDER_EXE).is_file(), f"Missing Blender executable: {BLENDER_EXE}"
    blender_script = REPO_ROOT / "tools" / "dmc5_extract" / "blender_convert_and_verify.py"
    assert blender_script.is_file(), f"Missing {blender_script}"
    job_spec = {
        "textures": [
            {"name": nm, "dds_path": str(dds), "png_path": str(png), "is_srgb": is_srgb}
            for nm, dds, png, is_srgb in dds_specs
        ],
        "meshes": [],
        "report_path": str(cache_dir / "blender_chair_tex_report.json"),
    }
    spec_path = cache_dir / "_blender_chair_tex_spec.json"
    spec_path.write_text(json.dumps(job_spec, indent=2), encoding="utf-8")
    subprocess.run(
        [BLENDER_EXE, "-b", "--factory-startup", "--python", str(blender_script), "--", str(spec_path)],
        check=True,
    )
    for _, _, png, _ in dds_specs:
        assert png.is_file(), f"Blender failed to decode PNG: {png}"


def extract_and_build_chair_textures(dmc5_dir: Path, shrine_cache: Path, tex_out_dir: Path) -> dict:
    """Extract DMC5 sm0035_CharA 512x512 BC7 textures and encode DL1 3-part chair PBR textures."""
    dds_dir = shrine_cache / "dds"
    png_dir = shrine_cache / "textures"
    dds_dir.mkdir(parents=True, exist_ok=True)
    png_dir.mkdir(parents=True, exist_ok=True)

    albm_dds = dds_dir / "sm0035_CharA_A_ALBM.dds"
    nrmr_dds = dds_dir / "sm0035_CharA_A_NRMR.dds"
    albm_png = png_dir / "sm0035_CharA_A_ALBM.png"
    nrmr_png = png_dir / "sm0035_CharA_A_NRMR.png"

    if not (albm_png.is_file() and nrmr_png.is_file()):
        paks = kpka_pak.PakArchiveSet(str(dmc5_dir))
        for asset_path, out_dds in (
            ("natives/x64/streaming/props/mesh/textures/sm0035_CharA_A_ALBM.tex.11", albm_dds),
            ("natives/x64/streaming/props/mesh/textures/sm0035_CharA_A_NRMR.tex.11", nrmr_dds),
        ):
            res = paks.resolve_asset(asset_path)
            assert res is not None, f"Failed to resolve {asset_path} in {dmc5_dir}"
            _, _, _, tex_bytes = res
            dds_bytes, meta = dmc_ext.wrap_tex11_to_dx10_dds(tex_bytes)
            out_dds.write_bytes(dds_bytes)
            print(f"  [DMC5] Wrapped {out_dds.name} ({meta['orig_width']}x{meta['orig_height']})")
        decode_dds_pair_with_blender(
            [
                ("sm0035_CharA_A_ALBM", albm_dds, albm_png, True),
                ("sm0035_CharA_A_NRMR", nrmr_dds, nrmr_png, False),
            ],
            shrine_cache,
        )

    albm = np.array(Image.open(str(albm_png)).convert("RGBA"), dtype=np.float32)
    nrmr = np.array(Image.open(str(nrmr_png)).convert("RGBA"), dtype=np.float32)

    # White Monobloc plastic: preserve weathered grime detail, lift slightly for crisp iconic white
    base_rgb = albm[:, :, :3]
    # Keep natural slight warm/dirty scuffs while ensuring clean white plastic readability under sunset
    rgb_lifted = np.clip(base_rgb * 1.06 + 10.0, 28.0, 242.0)
    rough = np.clip(nrmr[:, :, 3] / 255.0, 0.0, 1.0)
    # Subtle matte-satin plastic sheen in dif.A (chair_rattan_a / 2-tex dielectric shader)
    gloss = np.clip((1.0 - rough) * 140.0 + 38.0, 32.0, 175.0)

    dif_u8 = np.empty_like(albm, dtype=np.uint8)
    dif_u8[:, :, :3] = np.round(rgb_lifted).astype(np.uint8)
    dif_u8[:, :, 3] = np.round(gloss).astype(np.uint8)

    nrm_u8 = np.empty_like(nrmr, dtype=np.uint8)
    nrm_u8[:, :, :3] = np.round(np.clip(nrmr[:, :, :3], 0.0, 255.0)).astype(np.uint8)
    nrm_u8[:, :, 3] = 255

    parts_dir = tex_out_dir / "rpack_parts"
    prev_dir = tex_out_dir / "previews"
    parts_dir.mkdir(parents=True, exist_ok=True)
    prev_dir.mkdir(parents=True, exist_ok=True)

    rep = {}
    for name, img_u8, is_dxt5nm in (
        ("dmc5_plastic_chair_dif", dif_u8, False),
        ("dmc5_plastic_chair_nrm", nrm_u8, True),
    ):
        pil_img = Image.fromarray(img_u8, "RGBA")
        p20, p21, p22 = encode_image_to_3part(pil_img, fmt=FMT_DXT5, dxt5nm=is_dxt5nm)
        (parts_dir / f"{name}.0x20.bin").write_bytes(p20)
        (parts_dir / f"{name}.0x21.bin").write_bytes(p21)
        (parts_dir / f"{name}.0x22.bin").write_bytes(p22)
        dec, hdr = decode_3part_to_image(p20, p21, p22)
        Image.fromarray(np.array(dec, dtype=np.uint8)[:, :, :3], "RGB").save(str(prev_dir / f"{name}_rgb.png"))
        assert p21.endswith(p22) and len(p20) == 151
        rep[name] = {"size": [hdr.width, hdr.height], "mips": hdr.mip_count, "fmt": FMT_NAMES[hdr.fmt]}
        print(f"  [TEX] {name:26s} {hdr.width}x{hdr.height} mips={hdr.mip_count} OK")
    return rep


def build_vertex_stream_20(P: np.ndarray, N: np.ndarray, UV: np.ndarray, T: np.ndarray, B: np.ndarray) -> bytes:
    """Pack DL1 stride-20 static prop vertex buffer: half4 POS + byte4n NRM + half2 UV0 + byte4n TAN."""
    out = bytearray()
    for i in range(P.shape[0]):
        n = N[i]
        nl = float(np.linalg.norm(n))
        if nl > 1e-9:
            n = n / nl
        t = T[i]
        tl = float(np.linalg.norm(t))
        if tl > 1e-9:
            t = t / tl
        hand = float(np.dot(np.cross(n, t), B[i]))
        sign = tr.TANGENT_SIGN_P if hand >= 0.0 else tr.TANGENT_SIGN_N
        uv = np.clip(np.where(np.isfinite(UV[i]), UV[i], 0.0), -8.0, 8.0)

        v = bytearray()
        v += struct.pack("<4e", float(P[i, 0]), float(P[i, 1]), float(P[i, 2]), 1.0)
        for k in range(3):
            v += struct.pack("<b", int(round(max(-1.0, min(1.0, float(n[k]))) * 127.0)))
        v += struct.pack("<B", tr.NORMAL_W_BYTE)
        v += struct.pack("<2e", float(uv[0]), float(uv[1]))
        for k in range(3):
            v += struct.pack("<b", int(round(max(-1.0, min(1.0, float(t[k]))) * 127.0)))
        v += struct.pack("<B", sign)
        assert len(v) == 20
        out += v
    pad = hq.align_up(len(out), 32) - len(out)
    out += b"\x00" * pad
    return bytes(out)


def build_plastic_chair_mesh(cm_rpack: Path, chair_mesh_path: Path, out_dir: Path) -> dict:
    """Build dmc5_plastic_chair 5-part DL1 mesh using furniture_chair_aluminium_a carrier (stride 20)."""
    carrier_parts = ymsh.extract_carrier_parts(cm_rpack, "furniture_chair_aluminium_a")
    p0_o, p1_o, p2_o, p3_o, p4_o = carrier_parts
    img_o = msh_io.parse_part(msh_io.PART_MESH, p0_o)
    decls_o = hq.parse_vdecls(p0_o, img_o)
    groups_o = hq.parse_submeshes(p0_o, img_o, decls_o, len(p3_o), len(p4_o))
    assert len(groups_o) == 1 and groups_o[0]["stride"] == 20
    bg_o = groups_o[0]

    raw_mesh = dmc_ext.parse_re_mesh_lod0(chair_mesh_path.read_bytes())
    sm = [s for s in raw_mesh["submeshes"] if s["vertex_count"] > 10][0]
    pos_raw = sm["positions"].astype(np.float64)
    nrm_raw = sm["normals"].astype(np.float64)
    uv_dx = sm["uv0_dx"].astype(np.float64)
    tris = sm["triangles"].astype(np.int64)

    # Center X/Z, keep feet flush at Y = 0, rotate 180 deg around Y so seat faces +Z and left armrest is +X
    cx = 0.5 * (pos_raw[:, 0].min() + pos_raw[:, 0].max())
    cz = 0.5 * (pos_raw[:, 2].min() + pos_raw[:, 2].max())
    ymin = float(pos_raw[:, 1].min())
    p_centered = pos_raw.copy()
    p_centered[:, 0] -= cx
    p_centered[:, 1] -= ymin
    p_centered[:, 2] -= cz

    assert abs(float(np.linalg.det(R_CHAIR_Y180)) - 1.0) < 1e-9
    new_P = ((R_CHAIR_Y180 @ p_centered.T).T) * CHAIR_SCALE
    nrm_rot = (R_CHAIR_Y180 @ nrm_raw.T).T

    flat_I = tris.reshape(-1)
    new_N, new_T, new_B, fixed_n, fixed_t = ymsh.sanitize_normals_and_tangents(new_P, nrm_rot, flat_I, uv_dx)
    p3_n = build_vertex_stream_20(new_P, new_N, uv_dx, new_T, new_B)

    idx_bytes = struct.pack("<%dH" % flat_I.size, *[int(x) for x in flat_I])
    # Surface 0 = dmc5_plastic_chair.mat (visible), Surface 1 = shadow_caster.mat (exact real-time chair shadow!)
    p4_raw = idx_bytes + idx_bytes
    p4_n = p4_raw + b"\x00" * (hq.align_up(len(p4_raw), 4) - len(p4_raw))

    p0_buf = bytearray(p0_o)
    pmin, pmax = new_P.min(axis=0), new_P.max(axis=0)
    b_org = 0.5 * (pmin + pmax)
    b_sp = 0.5 * (pmax - pmin)
    struct.pack_into(
        "<6f",
        p0_buf,
        bg_o["node_off"] + 0x60,
        float(b_org[0]),
        float(b_org[1]),
        float(b_org[2]),
        float(b_sp[0]),
        float(b_sp[1]),
        float(b_sp[2]),
    )
    struct.pack_into("<I", p0_buf, bg_o["rg_off"] + 0x28, int(new_P.shape[0]))
    struct.pack_into("<2I", p0_buf, bg_o["icnt_off"], int(flat_I.size), int(flat_I.size))
    hq.patch_unique_name(p0_buf, img_o, "dmc5_plastic_chair.msh")

    # Replace furniture_chair_aluminium_a.mat -> dmc5_plastic_chair.mat (keep shadow_caster.mat untouched!)
    old_mat = b"furniture_chair_aluminium_a.mat\x00"
    new_mat = b"dmc5_plastic_chair.mat\x00"
    assert len(new_mat) <= len(old_mat)
    midx = p0_buf.find(old_mat)
    assert midx >= 0 and p0_buf.find(old_mat, midx + 1) < 0
    p0_buf[midx : midx + len(old_mat)] = new_mat + b"\x00" * (len(old_mat) - len(new_mat))

    # Strip m_CollTree1 (dkcP Dynamic ODE rigid-body hull) & "Dynamic" skin preset so the
    # rooftop plastic chair never creates a falling ODE dynamic body (m_CollTree0 static mesh kept!)
    ct1_off = msh_io.ptr_target(img_o.header.p("m_CollTree1"))
    assert ct1_off is not None and ct1_off > 0
    struct.pack_into("<Q", p0_buf, 6 * 8, 0)
    p0_n = bytes(p0_buf)

    p1_buf = bytearray(p1_o)
    dyn_tag = b"Dynamic\x00"
    didx = p1_buf.find(dyn_tag)
    assert didx >= 0
    p1_buf[didx : didx + len(dyn_tag)] = b"Plastic\x00"
    p1_n = bytes(p1_buf)

    fx = msh_io.parse_part(msh_io.PART_FIXUPS, p2_o)
    fx.resolves = [r for r in fx.resolves if r.offset != ct1_off]
    fx.num_resolves = len(fx.resolves)
    fx.pointer_resolve_offsets = [po for po in fx.pointer_resolve_offsets if po != 6 * 8]
    fx.num_pointer_resolves = len(fx.pointer_resolve_offsets)
    p2_n = fx.to_bytes()

    parts_n = [p0_n, p1_n, p2_n, p3_n, p4_n]
    out_dir.mkdir(parents=True, exist_ok=True)
    for i, d in enumerate(parts_n):
        (out_dir / f"dmc5_plastic_chair_part{i:02d}.bin").write_bytes(d)

    fx_v = msh_io.parse_part(msh_io.PART_FIXUPS, p2_n)
    ptr_ok = all(p0_n[po : po + 8] == p0_o[po : po + 8] for po in fx_v.pointer_resolve_offsets)
    rt_ok = all(msh_io.parse_part(i, d, 20).to_bytes() == d for i, d in enumerate(parts_n))
    hdr_v = msh_io.MeshHeader(p0_n)
    assert (
        len(p0_n) == len(p0_o)
        and hdr_v.p("m_CollTree1") == 0
        and b"Dynamic" not in p1_n
        and ptr_ok
        and rt_ok
        and (len(p3_n) % 32 == 0)
        and (len(p4_n) % 4 == 0)
    )

    # Measure key landmarks in final DL1 chair local space (+Z forward, +X left, +Y up)
    arm_mask = (new_P[:, 1] >= 0.50) & (new_P[:, 1] <= 0.75) & (new_P[:, 0] > 0.22)
    seat_mask = (new_P[:, 1] >= 0.34) & (new_P[:, 1] <= 0.52)
    back_mask = new_P[:, 1] >= 0.75
    landmarks = {
        "bbox_min": [round(float(x), 4) for x in pmin],
        "bbox_max": [round(float(x), 4) for x in pmax],
        "size": [round(float(x), 4) for x in (pmax - pmin)],
        "left_armrest_x_max": round(float(new_P[arm_mask, 0].max()), 4) if arm_mask.any() else 0.0,
        "left_armrest_y_max": round(float(new_P[arm_mask, 1].max()), 4) if arm_mask.any() else 0.0,
        "left_armrest_z_span": [round(float(new_P[arm_mask, 2].min()), 4), round(float(new_P[arm_mask, 2].max()), 4)] if arm_mask.any() else [0.0, 0.0],
        "seat_y_mean": round(float(new_P[seat_mask, 1].mean()), 4) if seat_mask.any() else 0.0,
        "backrest_z_range": [round(float(new_P[back_mask, 2].min()), 4), round(float(new_P[back_mask, 2].max()), 4)] if back_mask.any() else [0.0, 0.0],
    }
    print(f"  [MSH] dmc5_plastic_chair OK: {new_P.shape[0]}v / {tris.shape[0]}t | size={landmarks['size']} | left_arm_x={landmarks['left_armrest_x_max']} y={landmarks['left_armrest_y_max']}")
    return {
        "name": "dmc5_plastic_chair",
        "v_cnt": int(new_P.shape[0]),
        "tri_cnt": int(tris.shape[0]),
        "sizes": [len(x) for x in parts_n],
        "fixed_normals": fixed_n,
        "fixed_tangents": fixed_t,
        "landmarks": landmarks,
        "checks_all_passed": True,
    }


def build_sheathed_yamato_mesh(cm_rpack: Path, full_npz_path: Path, out_dir: Path) -> dict:
    """Build dmc5_yamato_sheathed 5-part DL1 mesh (upright, Kojiri at Y=0, hilt UP along +Y)."""
    carrier_parts = ymsh.extract_carrier_parts(cm_rpack, "wn_short_sword_c")
    p0_o, p1_o, p2_o, p3_o, p4_o = carrier_parts
    img_o = msh_io.parse_part(msh_io.PART_MESH, p0_o)
    decls_o = hq.parse_vdecls(p0_o, img_o)
    groups_o = hq.parse_submeshes(p0_o, img_o, decls_o, len(p3_o), len(p4_o))
    bg_o = groups_o[0]

    z = np.load(str(full_npz_path), allow_pickle=True)
    pos_all = z["positions"].astype(np.float64)
    nrm_all = z["normals"].astype(np.float64)
    uv_all = z["uv0_dx"].astype(np.float64)
    tris_all = z["triangles"].astype(np.int64)
    subs_all = json.loads(str(z["submeshes_json"]))

    # Include hilt cord + hilt/tsuba/habaki + scabbard/sageo; exclude hidden interior blade to prevent z-fighting
    keep_subs = [s for s in subs_all if "blade" not in s["label"].lower()]
    pos_list, nrm_list, uv_list, tri_list, new_subs = [], [], [], [], []
    v_cursor = 0
    for s in keep_subs:
        v0, vc = int(s["vertex_start"]), int(s["vertex_count"])
        t0, tc = int(s["triangle_start"]), int(s["triangle_count"])
        pos_list.append(pos_all[v0 : v0 + vc])
        nrm_list.append(nrm_all[v0 : v0 + vc])
        uv_list.append(uv_all[v0 : v0 + vc])
        local_tris = tris_all[t0 : t0 + tc] - v0 + v_cursor
        assert local_tris.min() >= v_cursor and local_tris.max() < v_cursor + vc
        tri_list.append(local_tris)
        new_subs.append({"vertex_start": v_cursor, "vertex_count": vc, "material_name": s["material_name"]})
        v_cursor += vc

    pos_dmc5 = np.vstack(pos_list)
    nrm_dmc5 = np.vstack(nrm_list)
    uv_dx = np.vstack(uv_list)
    tris = np.vstack(tri_list)

    assert abs(float(np.linalg.det(R_DMC5_TO_UPRIGHT_SHEATHED)) - 1.0) < 1e-9
    v_rot = (R_DMC5_TO_UPRIGHT_SHEATHED @ pos_dmc5.T).T * YAMATO_SCALE
    n_rot = (R_DMC5_TO_UPRIGHT_SHEATHED @ nrm_dmc5.T).T

    # Place Kojiri (scabbard bottom tip, min Y) at (0, 0, 0)
    y_min = float(v_rot[:, 1].min())
    tip_mask = v_rot[:, 1] <= (y_min + 0.03)
    tx = float(np.median(v_rot[tip_mask, 0]))
    tz = float(np.median(v_rot[tip_mask, 2]))
    new_P = v_rot - np.array([tx, y_min, tz], dtype=np.float64)[None, :]

    new_UV = ymsh.remap_yamato_atlas_uv(uv_dx, new_subs)
    flat_I = tris.reshape(-1)
    new_N, new_T, new_B, fixed_n, fixed_t = ymsh.sanitize_normals_and_tangents(new_P, n_rot, flat_I, new_UV)
    p3_n = tr.build_vertex_stream(new_P, new_N, new_UV, new_T, new_B, weights_mode="carrier")
    assert len(p3_n) == new_P.shape[0] * 32

    idx_bytes = struct.pack("<%dH" % flat_I.size, *[int(x) for x in flat_I])
    p4_raw = idx_bytes + idx_bytes
    p4_n = p4_raw + b"\x00" * (hq.align_up(len(p4_raw), 4) - len(p4_raw))

    p0_buf = bytearray(p0_o)
    pmin, pmax = new_P.min(axis=0), new_P.max(axis=0)
    b_org = 0.5 * (pmin + pmax)
    b_sp = 0.5 * (pmax - pmin)
    struct.pack_into(
        "<6f",
        p0_buf,
        bg_o["node_off"] + 0x60,
        float(b_org[0]),
        float(b_org[1]),
        float(b_org[2]),
        float(b_sp[0]),
        float(b_sp[1]),
        float(b_sp[2]),
    )
    struct.pack_into("<I", p0_buf, bg_o["rg_off"] + 0x28, int(new_P.shape[0]))
    struct.pack_into("<2I", p0_buf, bg_o["icnt_off"], int(flat_I.size), int(flat_I.size))
    hq.patch_unique_name(p0_buf, img_o, "dmc5_yamato_sheathed.msh")
    p0_n = ymsh.patch_part00_materials(bytes(p0_buf), "dmc5_yamato")

    parts_n = [p0_n, p1_o, p2_o, p3_n, p4_n]
    out_dir.mkdir(parents=True, exist_ok=True)
    for i, d in enumerate(parts_n):
        (out_dir / f"dmc5_yamato_sheathed_part{i:02d}.bin").write_bytes(d)

    fx = msh_io.parse_part(msh_io.PART_FIXUPS, p2_o)
    ptr_ok = all(p0_n[po : po + 8] == p0_o[po : po + 8] for po in fx.pointer_resolve_offsets)
    rt_ok = all(msh_io.parse_part(i, d, 32).to_bytes() == d for i, d in enumerate(parts_n))
    assert len(p0_n) == len(p0_o) and ptr_ok and rt_ok and (len(p3_n) % 32 == 0) and (len(p4_n) % 4 == 0)

    print(
        f"  [MSH] dmc5_yamato_sheathed OK: {new_P.shape[0]}v / {tris.shape[0]}t | "
        f"bbox={[round(float(x), 3) for x in pmin]}..{[round(float(x), 3) for x in pmax]}"
    )
    return {
        "name": "dmc5_yamato_sheathed",
        "v_cnt": int(new_P.shape[0]),
        "tri_cnt": int(tris.shape[0]),
        "sizes": [len(x) for x in parts_n],
        "bbox_min": [round(float(x), 4) for x in pmin],
        "bbox_max": [round(float(x), 4) for x in pmax],
        "fixed_normals": fixed_n,
        "fixed_tangents": fixed_t,
        "checks_all_passed": True,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--dmc5-dir", default=DEFAULT_DMC5_DIR)
    ap.add_argument("--chair-mesh", default=DEFAULT_CHAIR_MESH)
    ap.add_argument("--out-msh-dir", default=str(REPO_ROOT / "build" / "msh" / "shrine"))
    ap.add_argument("--out-tex-dir", default=str(REPO_ROOT / "build" / "tex"))
    args = ap.parse_args()

    game_data = Path(args.game_root) / "DW" / "Data"
    cm_src = game_data / "common_meshes_PC.rpack.backup-vanilla"
    if not cm_src.is_file():
        cm_src = game_data / "common_meshes_PC.rpack"

    out_msh = Path(args.out_msh_dir)
    out_tex = Path(args.out_tex_dir)
    shrine_cache = REPO_ROOT / "build" / "dmc5_assets" / "shrine"

    print("[1/3] Extracting & encoding DMC5 sm0035_CharA white plastic chair textures ...")
    tex_rep = extract_and_build_chair_textures(Path(args.dmc5_dir), shrine_cache, out_tex)

    print("[2/3] Building dmc5_plastic_chair.msh (carrier=furniture_chair_aluminium_a, stride=20) ...")
    chair_rep = build_plastic_chair_mesh(cm_src, Path(args.chair_mesh), out_msh)

    print("[3/3] Building dmc5_yamato_sheathed.msh (carrier=wn_short_sword_c, stride=32) ...")
    sheathed_rep = build_sheathed_yamato_mesh(
        cm_src,
        REPO_ROOT / "build" / "dmc5_assets" / "meshes" / "wp08_000_yamato_full.npz",
        out_msh,
    )

    summary = {"textures": tex_rep, "chair": chair_rep, "sheathed_yamato": sheathed_rep}
    (out_msh / "shrine_mesh_summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(f"[OK] Saved summary -> {out_msh / 'shrine_mesh_summary.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
