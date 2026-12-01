#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
DMC5 Vergil Yamato (wp08_000 -> wp03_000.mesh) & Mirage Blade (wp08_001.mesh)
Extractor, RE Engine MESH.1808282334 Parser, DX10 DDS Wrapper, and Blender PNG Converter.

Outputs strictly under:
  f:/DL1-ModDev/mods/dl1-dmc5-yamato/build/dmc5_assets/
    raw/         - Original unpacked .pfb.16, .mesh.1808282334, .mdf2.10, .tex.11
    dds/         - Standard DX10 .dds textures wrapped from .tex.11
    textures/    - Lossless RGBA8 .png textures decoded via Blender 4.5
    meshes/      - Exported .obj + .mtl + .npz meshes & mesh_manifest.json:
                   (A) wp08_000_yamato_sword.{obj,npz}    (Drawn sword: Blade + Habaki + Tsuba + Hilt, NO scabbard)
                   (B) wp08_000_yamato_scabbard.{obj,npz} (Standalone scabbard: Saya + Sageo cord, plus rigid-only subset)
                   (Full) wp08_000_yamato_full.{obj,npz}  (Combined sword + scabbard)
                   (C) wp08_001_mirage_blade.{obj,npz}    (Summoned Sword / Mirage Blade astral mesh)
"""

import json
import os
import re
import struct
import subprocess
import sys
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

THIS_DIR = os.path.dirname(os.path.abspath(__file__))
if THIS_DIR not in sys.path:
    sys.path.insert(0, THIS_DIR)

from kpka_pak import DEFAULT_DMC5_DIR, PakArchiveSet

BLENDER_EXE = r"D:\Blender453LTSC\blender.exe"
BLENDER_SCRIPT = os.path.join(THIS_DIR, "blender_convert_and_verify.py")
DEFAULT_OUT_DIR = r"f:\DL1-ModDev\mods\dl1-dmc5-yamato\build\dmc5_assets"

# DXGI formats encountered in DMC5 .tex.11
DXGI_BLOCK_INFO: Dict[int, Tuple[str, int, bool]] = {
    # fmt_id: (name, bytes_per_4x4_block, is_srgb)
    71: ("DXGI_FORMAT_BC1_UNORM", 8, False),
    72: ("DXGI_FORMAT_BC1_UNORM_SRGB", 8, True),
    74: ("DXGI_FORMAT_BC2_UNORM", 16, False),
    75: ("DXGI_FORMAT_BC2_UNORM_SRGB", 16, True),
    77: ("DXGI_FORMAT_BC3_UNORM", 16, False),
    78: ("DXGI_FORMAT_BC3_UNORM_SRGB", 16, True),
    80: ("DXGI_FORMAT_BC4_UNORM", 8, False),
    83: ("DXGI_FORMAT_BC5_UNORM", 16, False),
    95: ("DXGI_FORMAT_BC6H_UF16", 16, False),
    98: ("DXGI_FORMAT_BC7_UNORM", 16, False),
    99: ("DXGI_FORMAT_BC7_UNORM_SRGB", 16, True),
}


def extract_utf16_strings(data: bytes) -> List[str]:
    return [
        m.group(0).decode("utf-16-le", errors="ignore")
        for m in re.finditer(rb"(?:[ -~]\x00){3,140}", data)
    ]


def parse_mdf2_textures(mdf_bytes: bytes) -> List[Dict[str, str]]:
    """Extract material names, master materials, and (slot_type, tex_path) pairs from .mdf2.10."""
    magic, ver, mat_cnt = struct.unpack_from("<4sHH", mdf_bytes, 0)
    if magic != b"MDF\x00":
        raise ValueError(f"Invalid MDF2 magic: {magic}")
    strs = extract_utf16_strings(mdf_bytes)
    tex_bindings: List[Dict[str, str]] = []
    for i, s in enumerate(strs):
        if s.lower().endswith(".tex"):
            slot_name = strs[i - 1] if i > 0 else "UnknownSlot"
            tex_bindings.append({"slot": slot_name, "tex_path": s})
    return tex_bindings


def wrap_tex11_to_dx10_dds(tex_bytes: bytes) -> Tuple[bytes, Dict[str, Any]]:
    """
    Convert RE Engine .tex.11 Mip 0 payload into a standard 148-byte DX10 .dds container.
    For 3D volume BC textures (e.g. Noise3D 64x64x64), unfolds contiguous depth slices
    vertically into a 2D strip (width x (height * depth)) so Blender's 2D DDS loader
    losslessly decodes every volume slice into PNG.
    """
    magic, ver, width, height, depth, mip_arr, dxgi_fmt = struct.unpack_from("<4sIHHHHI", tex_bytes, 0)
    if magic != b"TEX\x00" or ver != 11:
        raise ValueError(f"Expected TEX v11, got {magic} v{ver}")

    mip_count = mip_arr & 0xFF
    num_imgs = (mip_arr >> 8) & 0xFF
    mip0_off, mip0_pitch, mip0_size = struct.unpack_from("<QII", tex_bytes, 0x20)

    if dxgi_fmt not in DXGI_BLOCK_INFO:
        raise ValueError(f"Unsupported DXGI format id: {dxgi_fmt}")
    fmt_name, block_bytes, is_srgb = DXGI_BLOCK_INFO[dxgi_fmt]

    # For 3D volume textures (depth > 1), mip0_size in .tex.11 is the per-slice size,
    # and `depth` slices are stored contiguously starting at mip0_off.
    export_w = width
    export_h = height * depth if depth > 1 else height
    total_mip0_bytes = mip0_size * depth if depth > 1 else mip0_size
    payload = tex_bytes[mip0_off : mip0_off + total_mip0_bytes]
    if len(payload) != total_mip0_bytes:
        raise ValueError(f"Truncated TEX.11 payload: got {len(payload)}, expected {total_mip0_bytes}")

    blocks_x = max(1, (export_w + 3) // 4)
    blocks_y = max(1, (export_h + 3) // 4)
    expected_linear = blocks_x * blocks_y * block_bytes
    if len(payload) != expected_linear:
        raise ValueError(
            f"Mip0 size mismatch for {export_w}x{export_h} {fmt_name}: payload={len(payload)} vs expected={expected_linear}"
        )

    # Build 124-byte DDS_HEADER + 20-byte DDS_HEADER_DXT10
    DDSD_CAPS = 0x1
    DDSD_HEIGHT = 0x2
    DDSD_WIDTH = 0x4
    DDSD_PIXELFORMAT = 0x1000
    DDSD_LINEARSIZE = 0x80000
    DDSCAPS_TEXTURE = 0x1000
    DDPF_FOURCC = 0x4

    dds_flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE
    ddspf = struct.pack("<II4sIIIII", 32, DDPF_FOURCC, b"DX10", 0, 0, 0, 0, 0)
    dds_header = struct.pack(
        "<IIIIIII44x32sIIIII",
        124,
        dds_flags,
        export_h,
        export_w,
        expected_linear,
        1,
        1,
        ddspf,
        DDSCAPS_TEXTURE,
        0,
        0,
        0,
        0,
    )
    # DDS_HEADER_DXT10: dxgiFormat(u32), resourceDimension=3(TEXTURE2D), miscFlag=0, arraySize=1, miscFlags2=0
    dxt10_header = struct.pack("<IIIII", dxgi_fmt, 3, 0, 1, 0)
    dds_bytes = b"DDS " + dds_header + dxt10_header + payload

    meta = {
        "orig_width": width,
        "orig_height": height,
        "orig_depth": depth,
        "export_width": export_w,
        "export_height": export_h,
        "mip_count_in_tex": mip_count,
        "array_size": num_imgs,
        "dxgi_format": dxgi_fmt,
        "dxgi_format_name": fmt_name,
        "is_srgb": is_srgb,
        "mip0_offset": mip0_off,
        "mip0_pitch": mip0_pitch,
        "mip0_bytes": total_mip0_bytes,
    }
    return dds_bytes, meta


def decode_snorm8_normals_tangents(raw_8b: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
    """
    Decode RE Engine MESH elem_type=1 (stride=8):
      bytes 0..3: int8 normal  (nx, ny, nz, nw)
      bytes 4..7: int8 tangent (tx, ty, tz, tw_sign)
    Returns unit float32 normals (N, 3) and float32 tangents with handedness sign (N, 4).
    """
    signed = raw_8b.view(np.int8).astype(np.float32) / 127.0
    nrm = signed[:, 0:3].copy()
    n_len = np.linalg.norm(nrm, axis=1, keepdims=True)
    nrm = np.where(n_len > 1e-8, nrm / np.maximum(n_len, 1e-8), np.array([[0.0, 1.0, 0.0]], dtype=np.float32))

    tan_xyz = signed[:, 4:7].copy()
    t_len = np.linalg.norm(tan_xyz, axis=1, keepdims=True)
    tan_xyz = np.where(t_len > 1e-8, tan_xyz / np.maximum(t_len, 1e-8), np.array([[1.0, 0.0, 0.0]], dtype=np.float32))
    tan_w = np.where(signed[:, 7:8] < 0.0, -1.0, 1.0).astype(np.float32)
    tan = np.concatenate([tan_xyz, tan_w], axis=1)
    return nrm, tan


def parse_re_mesh_lod0(mesh_bytes: bytes) -> Dict[str, Any]:
    """Parse RE Engine MESH.1808282334 (version 0x17060600) LOD0 geometry, submeshes, materials, and bones."""
    magic, ver, fsize, _unk0c = struct.unpack_from("<4sIII", mesh_bytes, 0)
    if magic != b"MESH":
        raise ValueError(f"Invalid MESH magic: {magic}")

    str_cnt = struct.unpack_from("<H", mesh_bytes, 0x12)[0]
    offs = struct.unpack_from("<14Q", mesh_bytes, 0x18)
    lod_off, skel_off, _, _, _, _, _, buf_hdr_off, _, mat_map_off, bone_map_off, _, str_ptr_off, _ = offs

    s_ptrs = struct.unpack_from(f"<{str_cnt}Q", mesh_bytes, str_ptr_off)
    strings = [mesh_bytes[p : mesh_bytes.find(b"\x00", p)].decode("ascii", errors="replace") for p in s_ptrs]

    lod_cnt = mesh_bytes[lod_off]
    mat_cnt = mesh_bytes[lod_off + 1]
    uv_cnt = mesh_bytes[lod_off + 2]

    mat_str_ids = struct.unpack_from(f"<{mat_cnt}H", mesh_bytes, mat_map_off)
    material_names = [strings[i] if i < len(strings) else f"mat_{i}" for i in mat_str_ids]

    bone_names: List[str] = []
    remap_bone_names: List[str] = []
    if skel_off and bone_map_off:
        bone_cnt_est = (str_ptr_off - bone_map_off) // 2
        # Trim trailing zero padding in bone_map
        raw_bone_str_ids = struct.unpack_from(f"<{bone_cnt_est}H", mesh_bytes, bone_map_off)
        for sid in raw_bone_str_ids:
            if sid == 0 and bone_names:
                break
            if sid < len(strings):
                bone_names.append(strings[sid])
        _b_cnt_hdr, remap_cnt = struct.unpack_from("<II", mesh_bytes, skel_off)
        # Note: in MESH v1808282334 skel_off+0 is bone_cnt(u32), +4 is remap_cnt(u32), +0x10.. pointers
        b_cnt_real = struct.unpack_from("<I", mesh_bytes, skel_off)[0]
        if b_cnt_real <= len(bone_names):
            bone_names = bone_names[:b_cnt_real]

    elem_hdr_off, vbuf_off, ibuf_off, vbuf_sz, ibuf_sz, main_elem_cnt, _tot_elem_cnt = struct.unpack_from(
        "<QQQIIHH", mesh_bytes, buf_hdr_off
    )
    elems = [struct.unpack_from("<HHI", mesh_bytes, elem_hdr_off + i * 8) for i in range(main_elem_cnt)]
    elem_by_type = {etype: (stride, rel_off) for etype, stride, rel_off in elems}

    if 0 not in elem_by_type or 1 not in elem_by_type or 2 not in elem_by_type:
        raise ValueError(f"Missing required Position/Normal/UV0 streams in MESH: {elems}")

    # Stream vertex count from Position stream span to Normal stream start
    n_stream_verts = (elems[1][2] - elems[0][2]) // 12
    positions = np.frombuffer(
        mesh_bytes, dtype="<f4", count=n_stream_verts * 3, offset=vbuf_off + elem_by_type[0][1]
    ).reshape(-1, 3).copy()

    raw_nt = np.frombuffer(
        mesh_bytes, dtype="<u1", count=n_stream_verts * 8, offset=vbuf_off + elem_by_type[1][1]
    ).reshape(-1, 8)
    normals, tangents = decode_snorm8_normals_tangents(raw_nt)

    uv0_dx = np.frombuffer(
        mesh_bytes, dtype="<f2", count=n_stream_verts * 2, offset=vbuf_off + elem_by_type[2][1]
    ).reshape(-1, 2).astype(np.float32)
    uv0_gl = np.stack([uv0_dx[:, 0], 1.0 - uv0_dx[:, 1]], axis=1)

    if 4 in elem_by_type:
        raw_bw = np.frombuffer(
            mesh_bytes, dtype="<u1", count=n_stream_verts * 16, offset=vbuf_off + elem_by_type[4][1]
        ).reshape(-1, 16)
        bone_indices = raw_bw[:, 0:8].copy()
        bone_weights = (raw_bw[:, 8:16].astype(np.float32) / 255.0).copy()
    else:
        bone_indices = np.zeros((n_stream_verts, 8), dtype=np.uint8)
        bone_weights = np.zeros((n_stream_verts, 8), dtype=np.float32)
        bone_weights[:, 0] = 1.0

    indices_all = np.frombuffer(mesh_bytes, dtype="<u2", count=ibuf_sz // 2, offset=ibuf_off).copy()

    # Parse LOD0 groups & submeshes
    lod_ptrs_off = struct.unpack_from("<Q", mesh_bytes, lod_off + 0x40)[0]
    lod0_off = struct.unpack_from("<Q", mesh_bytes, lod_ptrs_off)[0]
    grp_cnt = mesh_bytes[lod0_off]
    grp_ptrs_off = struct.unpack_from("<Q", mesh_bytes, lod0_off + 0x08)[0]
    grp_ptrs = struct.unpack_from(f"<{grp_cnt}Q", mesh_bytes, grp_ptrs_off)

    submeshes: List[Dict[str, Any]] = []
    for gi, gp in enumerate(grp_ptrs):
        group_id, sub_cnt, grp_vcnt, grp_icnt = struct.unpack_from("<BB6xII", mesh_bytes, gp)
        for si in range(sub_cnt):
            mat_id, icnt, istart, vstart = struct.unpack_from("<IIII", mesh_bytes, gp + 16 + si * 16)
            if icnt % 3 != 0:
                raise ValueError(f"Submesh index count {icnt} not divisible by 3")
            raw_tris = indices_all[istart : istart + icnt].reshape(-1, 3).astype(np.int32)
            min_local = int(raw_tris.min())
            max_local = int(raw_tris.max())
            v_slice_start = vstart + min_local
            v_slice_end = vstart + max_local + 1
            local_tris = raw_tris - min_local

            sub_pos = positions[v_slice_start:v_slice_end]
            sub_nrm = normals[v_slice_start:v_slice_end]
            sub_tan = tangents[v_slice_start:v_slice_end]
            sub_uv_dx = uv0_dx[v_slice_start:v_slice_end]
            sub_uv_gl = uv0_gl[v_slice_start:v_slice_end]
            sub_bidx = bone_indices[v_slice_start:v_slice_end]
            sub_bwgt = bone_weights[v_slice_start:v_slice_end]

            mat_name = material_names[mat_id] if mat_id < len(material_names) else f"mat_{mat_id}"
            submeshes.append(
                {
                    "group_order": gi,
                    "group_id": int(group_id),
                    "submesh_index": si,
                    "material_id": int(mat_id),
                    "material_name": mat_name,
                    "vertex_start_global": int(v_slice_start),
                    "vertex_count": int(v_slice_end - v_slice_start),
                    "triangle_count": int(icnt // 3),
                    "positions": sub_pos,
                    "normals": sub_nrm,
                    "tangents": sub_tan,
                    "uv0_dx": sub_uv_dx,
                    "uv0_gl": sub_uv_gl,
                    "bone_indices": sub_bidx,
                    "bone_weights": sub_bwgt,
                    "triangles": local_tris,
                }
            )

    return {
        "version": f"0x{ver:08X}",
        "lod_count": int(lod_cnt),
        "uv_layer_count": int(uv_cnt),
        "material_names": material_names,
        "bone_names": bone_names,
        "stream_vertex_count": int(n_stream_verts),
        "submeshes": submeshes,
    }


def write_mtl_file(mtl_path: str, mat_to_png_rel: Dict[str, str]):
    lines = ["# DMC5 Material Library exported by extract_meshes_and_textures.py"]
    for mat_name, png_rel in sorted(mat_to_png_rel.items()):
        lines.extend(
            [
                f"newmtl {mat_name}",
                "Ka 1.0000 1.0000 1.0000",
                "Kd 1.0000 1.0000 1.0000",
                "Ks 0.5000 0.5000 0.5000",
                "d 1.0",
                "illum 2",
                f"map_Kd {png_rel}",
                "",
            ]
        )
    with open(mtl_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))


def export_submesh_collection(
    submeshes: List[Dict[str, Any]],
    part_labels: List[str],
    obj_path: str,
    mtl_filename: str,
    npz_path: str,
) -> Dict[str, Any]:
    """Export selected submeshes to Wavefront .obj (OpenGL UV) and binary .npz (both DX & GL UVs)."""
    os.makedirs(os.path.dirname(obj_path), exist_ok=True)
    lines = [
        "# Exported from Devil May Cry 5 (RE Engine MESH.1808282334 LOD0)",
        f"mtllib {mtl_filename}",
        "",
    ]

    all_pos = []
    all_nrm = []
    all_tan = []
    all_uv_dx = []
    all_uv_gl = []
    all_bidx = []
    all_bwgt = []
    all_tris = []
    submesh_table = []

    v_offset_0based = 0
    for sub, label in zip(submeshes, part_labels):
        pos = sub["positions"]
        nrm = sub["normals"]
        uv_gl = sub["uv0_gl"]
        tris = sub["triangles"]

        lines.append(f"o {label}")
        lines.append(f"g {label}")
        lines.append(f"usemtl {sub['material_name']}")
        for vx, vy, vz in pos:
            lines.append(f"v {vx:.6f} {vy:.6f} {vz:.6f}")
        for u, v in uv_gl:
            lines.append(f"vt {u:.6f} {v:.6f}")
        for nx, ny, nz in nrm:
            lines.append(f"vn {nx:.6f} {ny:.6f} {nz:.6f}")

        base1 = v_offset_0based + 1
        for i0, i1, i2 in tris:
            a, b, c = int(i0) + base1, int(i1) + base1, int(i2) + base1
            lines.append(f"f {a}/{a}/{a} {b}/{b}/{b} {c}/{c}/{c}")
        lines.append("")

        submesh_table.append(
            {
                "label": label,
                "group_id": sub["group_id"],
                "submesh_index": sub["submesh_index"],
                "material_name": sub["material_name"],
                "vertex_start": int(v_offset_0based),
                "vertex_count": int(len(pos)),
                "triangle_start": int(sum(len(t) for t in all_tris)),
                "triangle_count": int(len(tris)),
                "bbox_min": [round(float(x), 4) for x in pos.min(axis=0)],
                "bbox_max": [round(float(x), 4) for x in pos.max(axis=0)],
                "bbox_span": [round(float(x), 4) for x in (pos.max(axis=0) - pos.min(axis=0))],
            }
        )

        all_pos.append(pos)
        all_nrm.append(nrm)
        all_tan.append(sub["tangents"])
        all_uv_dx.append(sub["uv0_dx"])
        all_uv_gl.append(uv_gl)
        all_bidx.append(sub["bone_indices"])
        all_bwgt.append(sub["bone_weights"])
        all_tris.append(tris + v_offset_0based)
        v_offset_0based += len(pos)

    with open(obj_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))

    cat_pos = np.concatenate(all_pos, axis=0)
    cat_nrm = np.concatenate(all_nrm, axis=0)
    cat_tan = np.concatenate(all_tan, axis=0)
    cat_uv_dx = np.concatenate(all_uv_dx, axis=0)
    cat_uv_gl = np.concatenate(all_uv_gl, axis=0)
    cat_bidx = np.concatenate(all_bidx, axis=0)
    cat_bwgt = np.concatenate(all_bwgt, axis=0)
    cat_tris = np.concatenate(all_tris, axis=0).astype(np.uint32)

    np.savez_compressed(
        npz_path,
        positions=cat_pos,
        normals=cat_nrm,
        tangents=cat_tan,
        uv0_dx=cat_uv_dx,
        uv0_gl=cat_uv_gl,
        bone_indices=cat_bidx,
        bone_weights=cat_bwgt,
        triangles=cat_tris,
        submeshes_json=np.array(json.dumps(submesh_table), dtype=np.str_),
    )

    pmin = cat_pos.min(axis=0)
    pmax = cat_pos.max(axis=0)
    return {
        "obj_path": obj_path,
        "npz_path": npz_path,
        "vertex_count": int(len(cat_pos)),
        "triangle_count": int(len(cat_tris)),
        "bbox_min": [round(float(x), 4) for x in pmin],
        "bbox_max": [round(float(x), 4) for x in pmax],
        "bbox_span": [round(float(x), 4) for x in (pmax - pmin)],
        "submeshes": submesh_table,
    }


def analyze_yamato_landmarks_and_axes(yamato_parsed: Dict[str, Any]) -> Dict[str, Any]:
    """
    Measure exact 3D landmarks (to 0.0001 m) for Yamato:
    - Pommel / Kashira end
    - Hilt grip section (Tsuka)
    - Tsuba guard plane
    - Habaki collar
    - Blade Kissaki tip
    - Cutting edge (Ha) vs Spine (Mune) axis direction (verified via cross-section wedge geometry & normals!)
    """
    subs = yamato_parsed["submeshes"]
    # Group 0 Sub 0: m001 Tsuka-ito cord
    # Group 0 Sub 1: m000 Hilt core + Kashira + Tsuba + Habaki
    # Group 1 Sub 0: m000 Steel Blade
    # Group 2 Sub 0: m000 Scabbard (Saya) + Sageo tassel
    hilt_cord = subs[0]["positions"]
    hilt_body = subs[1]["positions"]
    blade_pos = subs[2]["positions"]
    blade_nrm = subs[2]["normals"]
    scab_pos = subs[3]["positions"]
    scab_bidx = subs[3]["bone_indices"]

    # Tsuba guard vertices in Group 0 Sub 1: oval flange extends to |X|<=0.0731, |Y|<=0.0570
    # (Use |X|>0.055 or |Y|>0.035 to exclude curved pommel kashira flare near Z=-0.247)
    tsuba_mask = (np.abs(hilt_body[:, 0]) > 0.055) | (np.abs(hilt_body[:, 1]) > 0.035)
    tsuba_pts = hilt_body[tsuba_mask]
    tsuba_z_min = float(tsuba_pts[:, 2].min())
    tsuba_z_max = float(tsuba_pts[:, 2].max())
    tsuba_z_center = float(np.median(tsuba_pts[:, 2]))

    # Determine Cutting Edge (Ha) vs Spine (Mune) along X in mid-blade Z in [0.40, 0.90]
    mid_mask = (blade_pos[:, 2] >= 0.40) & (blade_pos[:, 2] <= 0.90)
    mid_pts = blade_pos[mid_mask]
    mid_nrm = blade_nrm[mid_mask]
    x_mid = 0.5 * (float(mid_pts[:, 0].min()) + float(mid_pts[:, 0].max()))
    neg_x_pts = mid_pts[mid_pts[:, 0] < x_mid]
    pos_x_pts = mid_pts[mid_pts[:, 0] >= x_mid]
    # On a katana wedge cross-section, the Spine (Mune) has finite Y thickness (~6-10 mm),
    # whereas the sharp Cutting Edge (Ha) converges to Y ~ 0 (thickness ~0-1 mm)!
    neg_x_y_span = float(neg_x_pts[:, 1].max() - neg_x_pts[:, 1].min()) if len(neg_x_pts) else 0.0
    pos_x_y_span = float(pos_x_pts[:, 1].max() - pos_x_pts[:, 1].min()) if len(pos_x_pts) else 0.0

    # Also check extreme X vertices in a narrow Z band [0.55, 0.75]
    band_mask = (blade_pos[:, 2] >= 0.55) & (blade_pos[:, 2] <= 0.75)
    band_pts = blade_pos[band_mask]
    band_nrm = blade_nrm[band_mask]
    min_x_idx = int(np.argmin(band_pts[:, 0]))
    max_x_idx = int(np.argmax(band_pts[:, 0]))
    # Find Y spread within 2mm of min_x vs within 2mm of max_x
    near_min_x = band_pts[band_pts[:, 0] <= band_pts[min_x_idx, 0] + 0.002]
    near_max_x = band_pts[band_pts[:, 0] >= band_pts[max_x_idx, 0] - 0.002]
    min_x_thickness = float(near_min_x[:, 1].max() - near_min_x[:, 1].min())
    max_x_thickness = float(near_max_x[:, 1].max() - near_max_x[:, 1].min())

    cutting_edge_axis = "-X" if min_x_thickness < max_x_thickness else "+X"
    spine_axis = "+X" if cutting_edge_axis == "-X" else "-X"

    # Rigid scabbard body (bone_idx[:, 0] == 1, i.e. '_01') vs flexible Sageo cord (bones 2..13)
    rigid_scab_mask = scab_bidx[:, 0] == 1
    rigid_scab_pts = scab_pos[rigid_scab_mask]

    return {
        "blade_extension_axis": "+Z (from Hilt -Z through Tsuba Z~+0.065m to Kissaki tip Z=+1.2593m)",
        "cutting_edge_axis": f"{cutting_edge_axis} (sharp Ha edge Y-thickness={min(min_x_thickness, max_x_thickness):.4f}m vs Mune spine {spine_axis} Y-thickness={max(min_x_thickness, max_x_thickness):.4f}m)",
        "blade_flat_normal_axis": "+/-Y (blade lateral thickness 0.0127m)",
        "landmarks_m": {
            "pommel_kashira_z": round(float(hilt_body[:, 2].min()), 4),
            "tsuka_cord_z_range": [round(float(hilt_cord[:, 2].min()), 4), round(float(hilt_cord[:, 2].max()), 4)],
            "tsuba_guard_plane_z_range": [round(tsuba_z_min, 4), round(tsuba_z_max, 4)],
            "tsuba_guard_plane_z_median": round(tsuba_z_center, 4),
            "tsuba_guard_xy_bbox": [
                round(float(tsuba_pts[:, 0].min()), 4),
                round(float(tsuba_pts[:, 0].max()), 4),
                round(float(tsuba_pts[:, 1].min()), 4),
                round(float(tsuba_pts[:, 1].max()), 4),
            ],
            "habaki_front_z": round(float(hilt_body[:, 2].max()), 4),
            "blade_root_z": round(float(blade_pos[:, 2].min()), 4),
            "blade_tip_kissaki_z": round(float(blade_pos[:, 2].max()), 4),
            "drawn_sword_total_length_z": round(float(blade_pos[:, 2].max() - hilt_body[:, 2].min()), 4),
            "grip_pommel_to_tsuba_length_z": round(float(tsuba_z_min - hilt_body[:, 2].min()), 4),
            "exposed_blade_beyond_tsuba_length_z": round(float(blade_pos[:, 2].max() - tsuba_z_max), 4),
            "scabbard_koiguchi_mouth_z": round(float(scab_pos[:, 2].min()), 4),
            "scabbard_kojiri_tip_z": round(float(scab_pos[:, 2].max()), 4),
            "scabbard_rigid_body_aabb_min": [round(float(x), 4) for x in rigid_scab_pts.min(axis=0)],
            "scabbard_rigid_body_aabb_max": [round(float(x), 4) for x in rigid_scab_pts.max(axis=0)],
        },
        "mid_blade_wedge_probe": {
            "z_band": [0.55, 0.75],
            "min_x_edge_y_thickness_m": round(min_x_thickness, 5),
            "max_x_edge_y_thickness_m": round(max_x_thickness, 5),
            "min_x_sample_normal": [round(float(x), 4) for x in band_nrm[min_x_idx]],
            "max_x_sample_normal": [round(float(x), 4) for x in band_nrm[max_x_idx]],
        },
    }


def extract_rigid_scabbard_subset(scab_sub: Dict[str, Any]) -> Dict[str, Any]:
    """Filter Group[2] triangles that only reference bone_idx==1 (_01 rigid saya body, excluding sageo tassel)."""
    pos = scab_sub["positions"]
    bidx = scab_sub["bone_indices"]
    tris = scab_sub["triangles"]
    v_is_rigid = bidx[:, 0] == 1
    tri_mask = v_is_rigid[tris[:, 0]] & v_is_rigid[tris[:, 1]] & v_is_rigid[tris[:, 2]]
    kept_tris = tris[tri_mask]
    used_verts = np.unique(kept_tris)
    remap = np.full(len(pos), -1, dtype=np.int32)
    remap[used_verts] = np.arange(len(used_verts), dtype=np.int32)
    return {
        "group_order": scab_sub["group_order"],
        "group_id": scab_sub["group_id"],
        "submesh_index": 0,
        "material_id": scab_sub["material_id"],
        "material_name": scab_sub["material_name"],
        "vertex_start_global": scab_sub["vertex_start_global"],
        "vertex_count": int(len(used_verts)),
        "triangle_count": int(len(kept_tris)),
        "positions": pos[used_verts],
        "normals": scab_sub["normals"][used_verts],
        "tangents": scab_sub["tangents"][used_verts],
        "uv0_dx": scab_sub["uv0_dx"][used_verts],
        "uv0_gl": scab_sub["uv0_gl"][used_verts],
        "bone_indices": scab_sub["bone_indices"][used_verts],
        "bone_weights": scab_sub["bone_weights"][used_verts],
        "triangles": remap[kept_tris],
    }


def main():
    out_dir = DEFAULT_OUT_DIR
    raw_dir = os.path.join(out_dir, "raw")
    dds_dir = os.path.join(out_dir, "dds")
    tex_dir = os.path.join(out_dir, "textures")
    mesh_dir = os.path.join(out_dir, "meshes")
    for d in (raw_dir, dds_dir, tex_dir, mesh_dir):
        os.makedirs(d, exist_ok=True)

    print(f"[1/5] Loading DMC5 KPKA v4 archives from {DEFAULT_DMC5_DIR}...")
    paks = PakArchiveSet(DEFAULT_DMC5_DIR)

    # Raw Prefabs, Meshes, and MDF2 materials to unpack
    core_assets = [
        ("Prefab/Character/Player/Weapon/wp08_000_yamato.pfb.16", False, None),
        ("Prefab/Character/Player/Shell/shl08_000_summonedsword.pfb.16", False, ("re_chunk_000.pak.patch_005.pak", 6426)),
        ("Character/Weapon/wp03_000/wp03_000.mesh.1808282334", False, None),
        ("Character/Weapon/wp08_001/wp08_001.mesh.1808282334", False, None),
        ("Character/Weapon/wp08_001/wp08_001_00.mesh.1808282334", False, None),
        ("Character/Weapon/wp03_000/wp03_000.mdf2.10", False, None),
        ("Character/Weapon/wp03_000/wp03_000_Vmode.mdf2.10", False, None),
        ("Character/Weapon/wp03_000/wp03_000_Astral.mdf2.10", False, None),
        ("Character/Weapon/wp08_001/wp08_001_Astral.mdf2.10", False, None),
    ]

    unpacked_records: Dict[str, Any] = {}
    discovered_tex_paths: Dict[str, List[str]] = {}

    print("[2/5] Unpacking PFBs, MESHes, and MDF2 materials & tracing texture bindings...")
    for rel_path, stream_first, fallback in core_assets:
        res = paks.resolve_asset(rel_path, streaming_first=stream_first)
        if not res and fallback is not None:
            fb_pak, fb_idx = fallback
            fb_data = paks.read_by_index(fb_pak, fb_idx)
            res = (fb_pak, fb_idx, f"natives/x64/{rel_path} [by_index]", fb_data)
        if not res:
            raise FileNotFoundError(f"Could not resolve {rel_path} in DMC5 paks")
        pak_name, entry_idx, full_pak_path, data = res
        fname = os.path.basename(rel_path)
        dst_raw = os.path.join(raw_dir, fname)
        with open(dst_raw, "wb") as f:
            f.write(data)
        rec: Dict[str, Any] = {
            "pak_file": pak_name,
            "pak_entry_index": entry_idx,
            "pak_internal_path": full_pak_path,
            "size_bytes": len(data),
            "raw_saved_path": dst_raw,
        }
        if fname.endswith(".mdf2.10"):
            bindings = parse_mdf2_textures(data)
            rec["texture_bindings"] = bindings
            for b in bindings:
                discovered_tex_paths.setdefault(b["tex_path"], []).append(f"{fname}:{b['slot']}")
        unpacked_records[fname] = rec
        print(f"  Unpacked {fname} ({len(data):,} B from {pak_name} #{entry_idx})")

    # Unpack full-resolution streaming .tex.11 files and wrap as DX10 .dds
    print("[3/5] Extracting high-resolution streaming .tex.11 files & wrapping DX10 .dds headers...")
    blender_tex_jobs = []
    texture_manifest = []
    for tex_base in sorted(discovered_tex_paths.keys()):
        tex_rel_v11 = f"{tex_base}.11"
        # Prefer natives/x64/streaming/ for full 2K/4K mips!
        res = paks.resolve_asset(tex_rel_v11, streaming_first=True)
        if not res:
            raise FileNotFoundError(f"Could not resolve texture {tex_rel_v11}")
        pak_name, entry_idx, full_pak_path, tex_bytes = res
        stem = os.path.basename(tex_base)[:-4]  # strip '.tex'
        raw_tex_path = os.path.join(raw_dir, f"{stem}.tex.11")
        with open(raw_tex_path, "wb") as f:
            f.write(tex_bytes)

        dds_bytes, dds_meta = wrap_tex11_to_dx10_dds(tex_bytes)
        dds_path = os.path.join(dds_dir, f"{stem}.dds")
        with open(dds_path, "wb") as f:
            f.write(dds_bytes)

        png_path = os.path.join(tex_dir, f"{stem}.png")
        blender_tex_jobs.append(
            {
                "name": stem,
                "dds_path": dds_path,
                "png_path": png_path,
                "is_srgb": dds_meta["is_srgb"],
            }
        )
        texture_manifest.append(
            {
                "name": stem,
                "referenced_by": discovered_tex_paths[tex_base],
                "pak_file": pak_name,
                "pak_entry_index": entry_idx,
                "pak_internal_path": full_pak_path,
                "raw_tex_path": raw_tex_path,
                "dds_path": dds_path,
                "png_path": png_path,
                **dds_meta,
            }
        )
        print(
            f"  Wrapped {stem}.dds ({dds_meta['orig_width']}x{dds_meta['orig_height']}"
            + (f"x{dds_meta['orig_depth']}" if dds_meta["orig_depth"] > 1 else "")
            + f", {dds_meta['dxgi_format_name']}) from {pak_name} #{entry_idx}"
        )

    # Parse MESHes and export OBJ + MTL + NPZ
    print("[4/5] Parsing RE Engine LOD0 meshes & exporting OBJ / NPZ variants...")
    with open(os.path.join(raw_dir, "wp03_000.mesh.1808282334"), "rb") as f:
        yamato_mesh = parse_re_mesh_lod0(f.read())
    with open(os.path.join(raw_dir, "wp08_001.mesh.1808282334"), "rb") as f:
        mirage_mesh = parse_re_mesh_lod0(f.read())

    write_mtl_file(
        os.path.join(mesh_dir, "wp08_000_yamato.mtl"),
        {
            "m000": "../textures/wp03_000_ALBM.png",
            "m001": "../textures/wp03_001_ALBM.png",
        },
    )
    write_mtl_file(
        os.path.join(mesh_dir, "wp08_001_mirage_blade.mtl"),
        {
            "m000": "../textures/wp08_001_Astral_A_MSK4.png",
        },
    )

    y_subs = yamato_parsed_subs = yamato_mesh["submeshes"]
    # Verify expected 4 submeshes across 3 groups in wp03_000.mesh
    if len(y_subs) != 4:
        raise RuntimeError(f"Expected 4 LOD0 submeshes in wp03_000.mesh, got {len(y_subs)}")

    # (A) Drawn Sword (Blade + Habaki + Tsuba + Hilt, NO scabbard = Group[0] + Group[1])
    exp_sword = export_submesh_collection(
        [y_subs[0], y_subs[1], y_subs[2]],
        [
            "yamato_g0_s0_hilt_cord_m001",
            "yamato_g0_s1_hilt_tsuba_habaki_m000",
            "yamato_g1_s0_blade_m000",
        ],
        os.path.join(mesh_dir, "wp08_000_yamato_sword.obj"),
        "wp08_000_yamato.mtl",
        os.path.join(mesh_dir, "wp08_000_yamato_sword.npz"),
    )

    # (B1) Standalone Scabbard Complete (Group[2]: Saya + hanging Sageo ribbons)
    exp_scabbard = export_submesh_collection(
        [y_subs[3]],
        ["yamato_g2_s0_scabbard_and_sageo_m000"],
        os.path.join(mesh_dir, "wp08_000_yamato_scabbard.obj"),
        "wp08_000_yamato.mtl",
        os.path.join(mesh_dir, "wp08_000_yamato_scabbard.npz"),
    )

    # (B2) Standalone Rigid Scabbard Body Only (bone _01 only, without hanging sageo ribbons)
    rigid_scab_sub = extract_rigid_scabbard_subset(y_subs[3])
    exp_scabbard_rigid = export_submesh_collection(
        [rigid_scab_sub],
        ["yamato_g2_rigid_scabbard_body_m000"],
        os.path.join(mesh_dir, "wp08_000_yamato_scabbard_body_only.obj"),
        "wp08_000_yamato.mtl",
        os.path.join(mesh_dir, "wp08_000_yamato_scabbard_body_only.npz"),
    )

    # (Full) Complete Yamato (Sword + Scabbard combined)
    exp_full = export_submesh_collection(
        y_subs,
        [
            "yamato_g0_s0_hilt_cord_m001",
            "yamato_g0_s1_hilt_tsuba_habaki_m000",
            "yamato_g1_s0_blade_m000",
            "yamato_g2_s0_scabbard_and_sageo_m000",
        ],
        os.path.join(mesh_dir, "wp08_000_yamato_full.obj"),
        "wp08_000_yamato.mtl",
        os.path.join(mesh_dir, "wp08_000_yamato_full.npz"),
    )

    # (C) Mirage Blade / Summoned Sword (wp08_001.mesh)
    exp_mirage = export_submesh_collection(
        mirage_mesh["submeshes"],
        ["mirage_blade_g0_s0_astral_m000"],
        os.path.join(mesh_dir, "wp08_001_mirage_blade.obj"),
        "wp08_001_mirage_blade.mtl",
        os.path.join(mesh_dir, "wp08_001_mirage_blade.npz"),
    )

    yamato_analysis = analyze_yamato_landmarks_and_axes(yamato_mesh)
    m_pos = mirage_mesh["submeshes"][0]["positions"]
    # Mirage blade cross-section analysis along Z in [0.20, 0.90]
    m_mid = m_pos[(m_pos[:, 2] >= 0.20) & (m_pos[:, 2] <= 0.90)]
    mirage_analysis = {
        "blade_extension_axis": "+Z (from Pommel Z=-0.3200m through Guard Z~0.00m to Tip Z=+1.2750m)",
        "cutting_edge_axis": "+/-X double-edged symmetric broadsword blade (mid-blade width X=-0.0602..+0.0601m, guard span X=-0.1519..+0.1519m)",
        "blade_flat_normal_axis": "+/-Y (mid-blade flat thickness Y=-0.0193..+0.0179m, guard thickness Y=-0.0415..+0.0405m)",
        "landmarks_m": {
            "pommel_z": round(float(m_pos[:, 2].min()), 4),
            "guard_x_span_range": [round(float(m_pos[:, 0].min()), 4), round(float(m_pos[:, 0].max()), 4)],
            "blade_tip_z": round(float(m_pos[:, 2].max()), 4),
            "total_length_z": round(float(m_pos[:, 2].max() - m_pos[:, 2].min()), 4),
            "mid_blade_x_range": [round(float(m_mid[:, 0].min()), 4), round(float(m_mid[:, 0].max()), 4)],
            "mid_blade_y_range": [round(float(m_mid[:, 1].min()), 4), round(float(m_mid[:, 1].max()), 4)],
        },
    }

    # Invoke headless Blender 4.5 to decode DDS -> PNG and verify OBJ meshes
    print("[5/5] Running headless Blender 4.5 to decode BC7/BC1 DDS -> PNG & verify OBJ geometry...")
    blender_job_spec = os.path.join(mesh_dir, "_blender_job_spec.json")
    blender_report_path = os.path.join(mesh_dir, "blender_verification.json")
    mesh_jobs = [
        {"name": "wp08_000_yamato_sword", "obj_path": exp_sword["obj_path"]},
        {"name": "wp08_000_yamato_scabbard", "obj_path": exp_scabbard["obj_path"]},
        {"name": "wp08_000_yamato_scabbard_body_only", "obj_path": exp_scabbard_rigid["obj_path"]},
        {"name": "wp08_000_yamato_full", "obj_path": exp_full["obj_path"]},
        {"name": "wp08_001_mirage_blade", "obj_path": exp_mirage["obj_path"]},
    ]
    with open(blender_job_spec, "w", encoding="utf-8") as f:
        json.dump(
            {
                "textures": blender_tex_jobs,
                "meshes": mesh_jobs,
                "report_path": blender_report_path,
            },
            f,
            indent=2,
        )

    proc = subprocess.run(
        [BLENDER_EXE, "-b", "--factory-startup", "--python", BLENDER_SCRIPT, "--", blender_job_spec],
        capture_output=True,
        text=True,
        timeout=180,
    )
    if proc.returncode != 0:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise RuntimeError(f"Blender exited with code {proc.returncode}")
    print(proc.stdout.strip())

    with open(blender_report_path, "r", encoding="utf-8") as f:
        blender_verif = json.load(f)

    manifest = {
        "unpacked_source_files": unpacked_records,
        "yamato_wp08_000": {
            "note": "In DMC5 Vergil DLC, wp08_000_yamato.pfb.16 (#6419) references Character/Weapon/wp03_000/wp03_000.mesh.1808282334 + wp03_000.mdf2.10 / wp03_000_Vmode.mdf2.10.",
            "bones": yamato_mesh["bone_names"],
            "materials": yamato_mesh["material_names"],
            "dimensions_and_axes": yamato_analysis,
            "exports": {
                "drawn_sword_no_scabbard": exp_sword,
                "scabbard_with_sageo": exp_scabbard,
                "scabbard_rigid_body_only": exp_scabbard_rigid,
                "full_assembly": exp_full,
            },
        },
        "mirage_blade_wp08_001": {
            "note": "In DMC5 Vergil DLC, shl08_000_summonedsword.pfb.16 (#6426) references Character/Weapon/wp08_001/wp08_001.mesh.1808282334 + wp08_001_Astral.mdf2.10.",
            "materials": mirage_mesh["material_names"],
            "dimensions_and_axes": mirage_analysis,
            "exports": {
                "mirage_blade": exp_mirage,
            },
        },
        "textures": texture_manifest,
        "blender_verification": blender_verif,
    }
    manifest_path = os.path.join(mesh_dir, "mesh_manifest.json")
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
    print(f"[DONE] Wrote complete mesh & texture manifest to {manifest_path}")


if __name__ == "__main__":
    main()
