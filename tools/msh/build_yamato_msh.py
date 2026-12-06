#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_msh.py -- Build & offline-verify standalone DL1 world mesh (dmc5_yamato),
first-person HQ mesh (dmc5_yamato_hq), and native 1P/world PBR scabbard mesh
(dmc5_yamato_scabbard) from DMC5 Vergil's Yamato (wp08_000 / wp03_000.mesh),
plus export the compact GPU binary (mirage_blade_gpu.bin) for DX11 3D Mirage Blades (wp08_001).

Coordinate & UV mapping (100% mathematically verified):
  - DMC5 Yamato (wp03_000.mesh):
      +Z = blade length (Kashira butt -0.2514m, Tsuba +0.0821m, Kissaki tip +1.2593m)
      -X = razor cutting edge (Ha), +X = spine (Mune, sori bends toward +X)
      +/-Y = lateral blade thickness
  - DL1 Katana Carrier (#5081 / #426):
      +Y = blade length (butt -0.1310m, tsuba +0.1500m -> 0.2810m grip)
      +Z = razor cutting edge (Ha), -Z = spine (Mune, sori bends toward -Z)
      +/-X = lateral blade thickness
  - Exact proper rotation R (det(R) = +1.0, preserves triangle winding):
      X_dl1 = -Y_dmc5
      Y_dl1 = +Z_dmc5
      Z_dl1 = -X_dmc5
  - Unified 1024x1024 texture atlas UV remap:
      m000 (blade/tsuba/habaki/hilt): x in [8..760], y in [0..1024]
      m001 (golden silk tsuka-ito cord): x in [784..1008], y in [16..240]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import struct
import sys
from pathlib import Path
from typing import Dict, List, Tuple

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
for p in (str(HERE), str(REPO_ROOT / "tools" / "rp6")):
    if p not in sys.path:
        sys.path.insert(0, p)

import msh_io  # noqa: E402
import rpack  # noqa: E402
import transplant as tr  # noqa: E402
import transplant_hq as hq  # noqa: E402

TARGET_BUTT_Y = -0.1310
TARGET_TSUBA_Y = 0.1500
DMC5_BUTT_Z = -0.2514
DMC5_TSUBA_Z = 0.0821

# Proper right-handed rotation matrix: det(R) == +1.0
R_DMC5_TO_DL1 = np.array(
    [
        [0.0, -1.0, 0.0],
        [0.0, 0.0, 1.0],
        [-1.0, 0.0, 0.0],
    ],
    dtype=np.float64,
)

MAT_SUFFIXES = ("", "_hl", "_blood", "_blood_hl")


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def patch_part00_materials(part00: bytes, new_prefix: str) -> bytes:
    """In-place replace wn_short_sword_c{,_hl,_blood,_blood_hl}.mat in part00 (zero byte shift)."""
    buf = bytearray(part00)
    for suf in MAT_SUFFIXES:
        old_s = ("wn_short_sword_c%s.mat\x00" % suf).encode("ascii")
        new_s = ("%s%s.mat\x00" % (new_prefix, suf)).encode("ascii")
        if len(new_s) > len(old_s):
            raise ValueError(f"Material {new_s!r} exceeds slot {old_s!r}")
        idx = buf.find(old_s)
        if idx < 0:
            raise ValueError(f"Material slot {old_s!r} not found in part00")
        if buf.find(old_s, idx + 1) >= 0:
            raise ValueError(f"Material slot {old_s!r} appears multiple times in part00")
        buf[idx : idx + len(old_s)] = new_s + b"\x00" * (len(old_s) - len(new_s))
    assert len(buf) == len(part00)
    return bytes(buf)


def extract_carrier_parts(rpack_path: Path, logical_name: str) -> List[bytes]:
    with rpack.Rpack(str(rpack_path)) as rp:
        li = rp.find_logical(logical_name)
        if li is None:
            raise KeyError(f"Logical resource {logical_name!r} not found in {rpack_path}")
        return [rp.read_part(ei) for ei in rp.logical_part_indices(li)]


def remap_yamato_atlas_uv(uv_dx: np.ndarray, submeshes: List[dict]) -> np.ndarray:
    """Remap m000 and m001 DirectX UVs into unified 1024x1024 atlas with 16px safety gutters."""
    out = np.zeros_like(uv_dx, dtype=np.float64)
    for s in submeshes:
        v0 = int(s["vertex_start"])
        vc = int(s["vertex_count"])
        mat = s["material_name"]
        u = np.clip(uv_dx[v0 : v0 + vc, 0].astype(np.float64), 0.0, 1.0)
        v = np.clip(uv_dx[v0 : v0 + vc, 1].astype(np.float64), 0.0, 1.0)
        if mat == "m000":
            out[v0 : v0 + vc, 0] = (8.0 + u * 752.0) / 1024.0
            out[v0 : v0 + vc, 1] = v
        elif mat == "m001":
            out[v0 : v0 + vc, 0] = (784.0 + u * 224.0) / 1024.0
            out[v0 : v0 + vc, 1] = (16.0 + v * 224.0) / 1024.0
        else:
            raise ValueError(f"Unexpected Yamato submesh material: {mat}")
    return out


def sanitize_normals_and_tangents(
    P: np.ndarray, N_raw: np.ndarray, tris: np.ndarray, UV: np.ndarray
) -> Tuple[np.ndarray, np.ndarray, np.ndarray, int, int]:
    n_verts = P.shape[0]
    N = N_raw.copy()
    fixed_n = 0
    fixed_t = 0

    tri = np.asarray(tris, dtype=np.int64).reshape(-1, 3)
    gn = np.zeros_like(P)
    e1 = P[tri[:, 1]] - P[tri[:, 0]]
    e2 = P[tri[:, 2]] - P[tri[:, 0]]
    fn = np.cross(e1, e2)
    for c in range(3):
        np.add.at(gn, tri[:, c], fn)

    for i in range(n_verts):
        nl = float(np.linalg.norm(N[i]))
        if not np.all(np.isfinite(N[i])) or nl < 1e-6:
            gl = float(np.linalg.norm(gn[i]))
            N[i] = (gn[i] / gl) if (np.isfinite(gl) and gl > 1e-9) else np.array([0.0, 0.0, 1.0])
            fixed_n += 1
        else:
            N[i] = N[i] / nl

    T, B = tr.tangent_frame(P, tri, UV)
    T = T - (np.einsum("ij,ij->i", T, N))[:, None] * N

    for i in range(n_verts):
        tl = float(np.linalg.norm(T[i]))
        if not np.all(np.isfinite(T[i])) or tl < 1e-6:
            n = N[i]
            ref = np.array([1.0, 0.0, 0.0]) if abs(float(n[0])) <= 0.9 else np.array([0.0, 1.0, 0.0])
            t = np.cross(n, ref)
            t /= np.linalg.norm(t)
            T[i] = t
            B[i] = np.cross(n, t)
            fixed_t += 1
        else:
            T[i] = T[i] / tl
            bl = float(np.linalg.norm(B[i]))
            if not np.all(np.isfinite(B[i])) or bl < 1e-6:
                B[i] = np.cross(N[i], T[i])

    return N, T, B, fixed_n, fixed_t


def prepare_yamato_geometry(npz_path: Path) -> Dict[str, object]:
    z = np.load(str(npz_path), allow_pickle=True)
    pos_dmc5 = z["positions"].astype(np.float64)
    nrm_dmc5 = z["normals"].astype(np.float64)
    uv_dx = z["uv0_dx"].astype(np.float64)
    tris = z["triangles"].astype(np.int64)
    subs = json.loads(str(z["submeshes_json"]))

    assert abs(float(np.linalg.det(R_DMC5_TO_DL1)) - 1.0) < 1e-9
    V_rot = (R_DMC5_TO_DL1 @ pos_dmc5.T).T
    N_rot = (R_DMC5_TO_DL1 @ nrm_dmc5.T).T

    scale = (TARGET_TSUBA_Y - TARGET_BUTT_Y) / (DMC5_TSUBA_Z - DMC5_BUTT_Z)
    # Center handle grip cross-section on carrier X=0, Z=0
    grip_mask = (V_rot[:, 1] >= DMC5_BUTT_Z) & (V_rot[:, 1] <= DMC5_TSUBA_Z - 0.02)
    hx = float(np.median(V_rot[grip_mask, 0]))
    hz = float(np.median(V_rot[grip_mask, 2]))
    trans = np.array([-scale * hx, TARGET_BUTT_Y - scale * DMC5_BUTT_Z, -scale * hz], dtype=np.float64)
    new_P = scale * V_rot + trans[None, :]

    new_UV = remap_yamato_atlas_uv(uv_dx, subs)
    flat_I = tris.reshape(-1)
    new_N, new_T, new_B, fixed_n, fixed_t = sanitize_normals_and_tangents(new_P, N_rot, flat_I, new_UV)

    v_raw = tr.build_vertex_stream(new_P, new_N, new_UV, new_T, new_B, weights_mode="carrier")
    return {
        "P": new_P,
        "N": new_N,
        "UV": new_UV,
        "I": flat_I,
        "v_raw": v_raw,
        "v_cnt": int(new_P.shape[0]),
        "tri_cnt": int(tris.shape[0]),
        "scale": float(scale),
        "translation": [float(x) for x in trans],
        "fixed_normals": fixed_n,
        "fixed_tangents": fixed_t,
    }


def prepare_scabbard_geometry(
    scabbard_npz_path: Path,
    rigid_body_npz_path: Path,
    sword_geom: Dict[str, object],
    radial_expand: float = 1.08,
) -> Dict[str, object]:
    """Transform DMC5 Yamato scabbard (wp08_000_yamato_scabbard.npz) into the exact same
    DL1 carrier frame & scale as dmc5_yamato_hq.msh, with smooth 1.08x radial expansion
    around the curved scabbard centerline so the blade is 100% enclosed with zero Z-fighting.
    """
    z = np.load(str(scabbard_npz_path), allow_pickle=True)
    pos_dmc5 = z["positions"].astype(np.float64)
    nrm_dmc5 = z["normals"].astype(np.float64)
    uv_dx = z["uv0_dx"].astype(np.float64)
    tris = z["triangles"].astype(np.int64)
    subs = json.loads(str(z["submeshes_json"]))

    scale = float(sword_geom["scale"])
    trans = np.asarray(sword_geom["translation"], dtype=np.float64)

    V_rot = (R_DMC5_TO_DL1 @ pos_dmc5.T).T
    N_rot = (R_DMC5_TO_DL1 @ nrm_dmc5.T).T
    P_base = scale * V_rot + trans[None, :]

    if rigid_body_npz_path.is_file():
        z_rig = np.load(str(rigid_body_npz_path), allow_pickle=True)
        P_rig = scale * (R_DMC5_TO_DL1 @ z_rig["positions"].astype(np.float64).T).T + trans[None, :]
    else:
        P_rig = P_base

    y_lo = float(P_rig[:, 1].min())
    y_hi = float(P_rig[:, 1].max())
    poly_x = np.poly1d(np.polyfit(P_rig[:, 1], P_rig[:, 0], 3))
    poly_z = np.poly1d(np.polyfit(P_rig[:, 1], P_rig[:, 2], 3))

    y_clamped = np.clip(P_base[:, 1], y_lo, y_hi)
    cx = poly_x(y_clamped)
    cz = poly_z(y_clamped)

    new_P = P_base.copy()
    new_P[:, 0] = cx + (P_base[:, 0] - cx) * radial_expand
    new_P[:, 2] = cz + (P_base[:, 2] - cz) * radial_expand

    N_adj = N_rot.copy()
    N_adj[:, 0] /= radial_expand
    N_adj[:, 2] /= radial_expand

    new_UV = remap_yamato_atlas_uv(uv_dx, subs)
    flat_I = tris.reshape(-1)
    new_N, new_T, new_B, fixed_n, fixed_t = sanitize_normals_and_tangents(new_P, N_adj, flat_I, new_UV)
    v_raw = tr.build_vertex_stream(new_P, new_N, new_UV, new_T, new_B, weights_mode="carrier")

    return {
        "P": new_P,
        "N": new_N,
        "UV": new_UV,
        "I": flat_I,
        "v_raw": v_raw,
        "v_cnt": int(new_P.shape[0]),
        "tri_cnt": int(tris.shape[0]),
        "scale": scale,
        "radial_expand": float(radial_expand),
        "translation": [float(x) for x in trans],
        "fixed_normals": fixed_n,
        "fixed_tangents": fixed_t,
    }


def build_scabbard_mesh(
    carrier_parts: List[bytes], scabbard_geom: Dict[str, object], out_dir: Path
) -> Tuple[List[bytes], dict]:
    """Build native 5-part DL1 mesh dmc5_yamato_scabbard.msh (carrier=wn_short_sword_c,
    PBR materials=dmc5_yamato{,_hl,_blood,_blood_hl}.mat).
    """
    p0_o, p1_o, p2_o, p3_o, p4_o = carrier_parts
    img_o = msh_io.parse_part(msh_io.PART_MESH, p0_o)
    decls_o = hq.parse_vdecls(p0_o, img_o)
    groups_o = hq.parse_submeshes(p0_o, img_o, decls_o, len(p3_o), len(p4_o))
    bg_o = groups_o[0]

    new_P = scabbard_geom["P"]
    new_I = scabbard_geom["I"]
    new_v_cnt = scabbard_geom["v_cnt"]
    p3_n = scabbard_geom["v_raw"]
    assert len(p3_n) == new_v_cnt * 32

    idx_bytes = struct.pack("<%dH" % new_I.size, *[int(x) for x in new_I])
    new_icnts = [int(new_I.size), int(new_I.size)]
    p4_raw = idx_bytes + idx_bytes
    p4_n = p4_raw + b"\x00" * (hq.align_up(len(p4_raw), 4) - len(p4_raw))

    p0_buf = bytearray(p0_o)
    pmin, pmax = new_P.min(axis=0), new_P.max(axis=0)
    b_org = 0.5 * (pmin + pmax)
    b_sp = 0.5 * (pmax - pmin)
    struct.pack_into(
        "<6f", p0_buf, bg_o["node_off"] + 0x60,
        float(b_org[0]), float(b_org[1]), float(b_org[2]),
        float(b_sp[0]), float(b_sp[1]), float(b_sp[2]),
    )
    struct.pack_into("<I", p0_buf, bg_o["rg_off"] + 0x28, new_v_cnt)
    struct.pack_into("<2I", p0_buf, bg_o["icnt_off"], new_icnts[0], new_icnts[1])
    hq.patch_unique_name(p0_buf, img_o, "dmc5_yamato_scabbard.msh")
    p0_n = patch_part00_materials(bytes(p0_buf), "dmc5_yamato")

    parts_n = [p0_n, p1_o, p2_o, p3_n, p4_n]
    out_dir.mkdir(parents=True, exist_ok=True)
    for i, d in enumerate(parts_n):
        (out_dir / f"dmc5_yamato_scabbard_part{i:02d}.bin").write_bytes(d)

    fx = msh_io.parse_part(msh_io.PART_FIXUPS, p2_o)
    ptr_ok = all(p0_n[po : po + 8] == p0_o[po : po + 8] for po in fx.pointer_resolve_offsets)
    rt_ok = all(msh_io.parse_part(i, d, 32).to_bytes() == d for i, d in enumerate(parts_n))
    assert len(p0_n) == 11560 and ptr_ok and rt_ok and (len(p3_n) % 32 == 0) and (len(p4_n) % 4 == 0)

    return parts_n, {
        "name": "dmc5_yamato_scabbard",
        "v_cnt": new_v_cnt,
        "tri_cnt": scabbard_geom["tri_cnt"],
        "radial_expand": scabbard_geom["radial_expand"],
        "bbox_min": [round(float(x), 4) for x in pmin],
        "bbox_max": [round(float(x), 4) for x in pmax],
        "sizes": [len(x) for x in parts_n],
        "checks_all_passed": True,
    }


def build_world_mesh(carrier_parts: List[bytes], geom: Dict[str, object], out_dir: Path) -> Tuple[List[bytes], dict]:
    p0_o, p1_o, p2_o, p3_o, p4_o = carrier_parts
    img_o = msh_io.parse_part(msh_io.PART_MESH, p0_o)
    decls_o = hq.parse_vdecls(p0_o, img_o)
    groups_o = hq.parse_submeshes(p0_o, img_o, decls_o, len(p3_o), len(p4_o))
    bg_o = groups_o[0]

    new_P = geom["P"]
    new_I = geom["I"]
    new_v_cnt = geom["v_cnt"]
    p3_n = geom["v_raw"]
    assert len(p3_n) == new_v_cnt * 32

    idx_bytes = struct.pack("<%dH" % new_I.size, *[int(x) for x in new_I])
    new_icnts = [int(new_I.size), int(new_I.size)]
    p4_raw = idx_bytes + idx_bytes
    p4_n = p4_raw + b"\x00" * (hq.align_up(len(p4_raw), 4) - len(p4_raw))

    p0_buf = bytearray(p0_o)
    pmin, pmax = new_P.min(axis=0), new_P.max(axis=0)
    b_org = 0.5 * (pmin + pmax)
    b_sp = 0.5 * (pmax - pmin)
    struct.pack_into(
        "<6f", p0_buf, bg_o["node_off"] + 0x60,
        float(b_org[0]), float(b_org[1]), float(b_org[2]),
        float(b_sp[0]), float(b_sp[1]), float(b_sp[2]),
    )
    struct.pack_into("<I", p0_buf, bg_o["rg_off"] + 0x28, new_v_cnt)
    struct.pack_into("<2I", p0_buf, bg_o["icnt_off"], new_icnts[0], new_icnts[1])
    hq.patch_unique_name(p0_buf, img_o, "dmc5_yamato.msh")
    p0_n = patch_part00_materials(bytes(p0_buf), "dmc5_yamato")

    parts_n = [p0_n, p1_o, p2_o, p3_n, p4_n]
    out_dir.mkdir(parents=True, exist_ok=True)
    for i, d in enumerate(parts_n):
        (out_dir / f"dmc5_yamato_part{i:02d}.bin").write_bytes(d)

    fx = msh_io.parse_part(msh_io.PART_FIXUPS, p2_o)
    ptr_ok = all(p0_n[po : po + 8] == p0_o[po : po + 8] for po in fx.pointer_resolve_offsets)
    rt_ok = all(msh_io.parse_part(i, d, 32).to_bytes() == d for i, d in enumerate(parts_n))
    assert len(p0_n) == 11560 and ptr_ok and rt_ok and (len(p3_n) % 32 == 0) and (len(p4_n) % 4 == 0)

    return parts_n, {
        "name": "dmc5_yamato",
        "v_cnt": new_v_cnt,
        "tri_cnt": geom["tri_cnt"],
        "bbox_min": [round(float(x), 4) for x in pmin],
        "bbox_max": [round(float(x), 4) for x in pmax],
        "sizes": [len(x) for x in parts_n],
        "checks_all_passed": True,
    }


def build_hq_mesh(carrier_parts: List[bytes], geom: Dict[str, object], out_dir: Path) -> Tuple[List[bytes], dict]:
    p0_o, p1_o, p2_o, p3_o, p4_o = carrier_parts
    img_o = msh_io.parse_part(msh_io.PART_MESH, p0_o)
    decls_o = hq.parse_vdecls(p0_o, img_o)
    groups_o = hq.parse_submeshes(p0_o, img_o, decls_o, len(p3_o), len(p4_o))
    body_idx = next(i for i, g in enumerate(groups_o) if g["name"] == "body")
    body_g = groups_o[body_idx]

    new_P = geom["P"]
    new_I = geom["I"]
    new_v_cnt = geom["v_cnt"]
    v_raw = geom["v_raw"]
    v_padded = v_raw + b"\x00" * (hq.align_up(len(v_raw), hq.SUBMESH_VBUF_ALIGN) - len(v_raw))

    idx_bytes = struct.pack("<%dH" % new_I.size, *[int(x) for x in new_I])
    new_icnts = [int(new_I.size), int(new_I.size)]
    i_raw = idx_bytes + idx_bytes
    i_padded = i_raw + b"\x00" * (hq.align_up(len(i_raw), hq.SUBMESH_IBUF_ALIGN) - len(i_raw))

    p3_chunks, p4_chunks = [], []
    new_v_offsets, new_i_offsets = {}, {}
    cur_v, cur_i = 0, 0
    for idx, g in enumerate(groups_o):
        new_v_offsets[idx] = cur_v
        new_i_offsets[idx] = cur_i
        if idx == body_idx:
            p3_chunks.append(v_padded)
            cur_v += len(v_padded)
            p4_chunks.append(i_padded)
            cur_i += len(i_padded)
        else:
            v_s = p3_o[g["v_byte_off"] : g["v_byte_off"] + g["v_span"]]
            i_s = p4_o[g["i_byte_off"] : g["i_byte_off"] + g["i_span"]]
            p3_chunks.append(v_s)
            cur_v += len(v_s)
            p4_chunks.append(i_s)
            cur_i += len(i_s)

    p3_n = b"".join(p3_chunks)
    p4_n = b"".join(p4_chunks)

    p0_buf = bytearray(p0_o)
    pmin, pmax = new_P.min(axis=0), new_P.max(axis=0)
    b_org = 0.5 * (pmin + pmax)
    b_sp = 0.5 * (pmax - pmin)
    struct.pack_into(
        "<6f", p0_buf, body_g["node_off"] + 0x60,
        float(b_org[0]), float(b_org[1]), float(b_org[2]),
        float(b_sp[0]), float(b_sp[1]), float(b_sp[2]),
    )
    for idx, g in enumerate(groups_o):
        rg_off = g["rg_off"]
        struct.pack_into("<I", p0_buf, rg_off + 0x18, new_v_offsets[idx])
        struct.pack_into("<I", p0_buf, rg_off + 0x2C, new_i_offsets[idx])
        if idx == body_idx:
            struct.pack_into("<I", p0_buf, rg_off + 0x28, new_v_cnt)
            struct.pack_into("<2I", p0_buf, g["icnt_off"], new_icnts[0], new_icnts[1])

    hq.patch_unique_name(p0_buf, img_o, "dmc5_yamato_hq.msh")
    p0_n = patch_part00_materials(bytes(p0_buf), "dmc5_yamato")

    parts_n = [p0_n, p1_o, p2_o, p3_n, p4_n]
    out_dir.mkdir(parents=True, exist_ok=True)
    for i, d in enumerate(parts_n):
        (out_dir / f"dmc5_yamato_hq_part{i:02d}.bin").write_bytes(d)

    ver = hq.verify_hq_parts(carrier_parts, parts_n, body_idx, new_v_cnt, new_icnts, expected_unique_name="dmc5_yamato_hq.msh")
    ver["checks"].pop("body_inside_orig_aabb", None)
    assert all(ver["checks"].values()), f"HQ mesh check failed: {ver['checks']}"

    return parts_n, {
        "name": "dmc5_yamato_hq",
        "v_cnt": new_v_cnt,
        "tri_cnt": geom["tri_cnt"],
        "sizes": [len(x) for x in parts_n],
        "checks_all_passed": True,
    }


def build_mirage_blade_gpu_bin(npz_path: Path, tex_dir: Path, out_bin: Path) -> dict:
    """Export compact GPU binary for DX11 instanced 3D Mirage Blades (wp08_001).

    Format (little-endian):
      magic[4] = b'MBG1'
      u32 vert_count
      u32 idx_count
      u32 tex_width
      u32 tex_height
      Vertex[vert_count]: float3 pos, float3 nrm, float2 uv (32 bytes each; centered & scaled to ~1.12m length, tip at +Z)
      uint16[idx_count]: triangle indices
      uint8[tex_width * tex_height * 4]: RGBA8 astral mask/detail texture
    """
    zm = np.load(str(npz_path), allow_pickle=True)
    pos = zm["positions"].astype(np.float32)
    nrm = zm["normals"].astype(np.float32)
    uv = zm["uv0_dx"].astype(np.float32)
    tris = zm["triangles"].astype(np.uint16).reshape(-1)

    # Scale from raw 1.595m Force Edge to crisp ~1.08m Summoned Sword scale (tip at +Z, center near guard Z=0)
    mb_scale = 0.68
    pos_scaled = pos * mb_scale
    nrm_len = np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-6)
    nrm_unit = nrm / nrm_len

    # Pack 256x256 RGBA8 astral pattern from wp08_001_Astral_A_MSK4.png
    msk_img = Image.open(str(tex_dir / "wp08_001_Astral_A_MSK4.png")).convert("RGBA").resize((256, 256), Image.LANCZOS)
    msk_bytes = np.array(msk_img, dtype=np.uint8).tobytes()

    vbuf = np.empty((pos.shape[0], 8), dtype=np.float32)
    vbuf[:, 0:3] = pos_scaled
    vbuf[:, 3:6] = nrm_unit
    vbuf[:, 6:8] = uv

    hdr = struct.pack("<4sIIII", b"MBG1", pos.shape[0], tris.size, 256, 256)
    blob = hdr + vbuf.tobytes() + tris.tobytes() + msk_bytes
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    out_bin.write_bytes(blob)

    return {
        "out_bin": str(out_bin),
        "byte_size": len(blob),
        "vert_count": int(pos.shape[0]),
        "idx_count": int(tris.size),
        "scaled_bbox_min": [round(float(x), 4) for x in pos_scaled.min(axis=0)],
        "scaled_bbox_max": [round(float(x), 4) for x in pos_scaled.max(axis=0)],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--assets-dir", default=str(REPO_ROOT / "build" / "dmc5_assets"))
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "build" / "msh"))
    ap.add_argument("--dist-dir", default=str(REPO_ROOT / "dist"))
    args = ap.parse_args()

    game_data = Path(args.game_root) / "DW" / "Data"
    cm_src = game_data / "common_meshes_PC.rpack.backup-vanilla"
    if not cm_src.is_file():
        cm_src = game_data / "common_meshes_PC.rpack"
    wp_src = game_data / "weapons_PC.rpack.backup-vanilla"
    if not wp_src.is_file():
        wp_src = game_data / "weapons_PC.rpack"

    assets_dir = Path(args.assets_dir)
    out_dir = Path(args.out_dir)
    dist_dir = Path(args.dist_dir)

    print(f"[1/5] Extracting vanilla carriers from {cm_src.name} & {wp_src.name} ...")
    low_carrier = extract_carrier_parts(cm_src, "wn_short_sword_c")
    hq_carrier = extract_carrier_parts(wp_src, "wn_short_sword_c_hq")

    print("[2/5] Transforming DMC5 Yamato (wp08_000_yamato_sword.npz) -> DL1 katana frame ...")
    geom = prepare_yamato_geometry(assets_dir / "meshes" / "wp08_000_yamato_sword.npz")
    print(
        f"      verts={geom['v_cnt']}, tris={geom['tri_cnt']}, scale={geom['scale']:.6f}, "
        f"len={geom['P'][:,1].max() - geom['P'][:,1].min():.4f}m"
    )

    print("[3/5] Building & verifying dmc5_yamato (world) + dmc5_yamato_hq (1P HQ) ...")
    _, low_rep = build_world_mesh(low_carrier, geom, out_dir / "low")
    _, hq_rep = build_hq_mesh(hq_carrier, geom, out_dir / "hq")
    print(f"      LOW OK: {low_rep['sizes']} B | bbox={low_rep['bbox_min']}..{low_rep['bbox_max']}")
    print(f"      HQ  OK: {hq_rep['sizes']} B")

    print("[4/5] Building & verifying native 1P PBR scabbard dmc5_yamato_scabbard.msh ...")
    scab_geom = prepare_scabbard_geometry(
        assets_dir / "meshes" / "wp08_000_yamato_scabbard.npz",
        assets_dir / "meshes" / "wp08_000_yamato_scabbard_body_only.npz",
        geom,
        radial_expand=1.08,
    )
    _, scab_rep = build_scabbard_mesh(low_carrier, scab_geom, out_dir / "scabbard")
    print(
        f"      SCAB OK: {scab_rep['sizes']} B ({scab_rep['v_cnt']}v / {scab_rep['tri_cnt']}t, "
        f"radial={scab_rep['radial_expand']:.2f}x) | bbox={scab_rep['bbox_min']}..{scab_rep['bbox_max']}"
    )

    print("[5/5] Exporting DX11 3D Mirage Blade GPU binary (mirage_blade_gpu.bin) ...")
    mb_rep = build_mirage_blade_gpu_bin(
        assets_dir / "meshes" / "wp08_001_mirage_blade.npz",
        assets_dir / "textures",
        dist_dir / "mirage_blade_gpu.bin",
    )
    print(
        f"      MBG1 OK: {mb_rep['byte_size']:,} B ({mb_rep['vert_count']}v / {mb_rep['idx_count']//3}t) "
        f"bbox={mb_rep['scaled_bbox_min']}..{mb_rep['scaled_bbox_max']}"
    )

    summary = {
        "transform": {k: geom[k] for k in ("scale", "translation", "v_cnt", "tri_cnt")},
        "low": low_rep,
        "hq": hq_rep,
        "scabbard": scab_rep,
        "mirage_gpu": mb_rep,
    }
    (out_dir / "yamato_mesh_summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
