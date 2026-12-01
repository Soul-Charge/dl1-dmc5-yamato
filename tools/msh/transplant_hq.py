# -*- coding: utf-8 -*-
"""
transplant_hq.py -- transplant the MGRR pl1012 sword geometry into the DL1 RP6
first-person HQ weapon carrier "0426_wn_short_sword_c_hq" from weapons_PC.rpack.

Key reverse-engineering findings on #426 wn_short_sword_c_hq
------------------------------------------------------------
1. #426 is NOT stride 48.  msh_io.infer_vertex_stride() misclassified part03
   (403,680 B) as stride 48 because 403,680 is a multiple of 48 and every submesh
   uses local 0-based indices (max 2,002 < 8,410).
2. In reality, #426 has 10 Mesh nodes (type=1) packed into one part03/part04:
     node[5]  acid             : vdecl[0] stride 20 (FLOAT16_4 pos), 897 verts
     node[6]  body             : vdecl[1] stride 32 (DlVertex32),    938 verts  <-- sword body
     node[7]  critical         : vdecl[1] stride 32,                2003 verts
     node[8]  critical_damage  : vdecl[1] stride 32,                 494 verts
     node[9]  damage           : vdecl[1] stride 32,                 988 verts
     node[10] duralibity       : vdecl[1] stride 32,                1242 verts
     node[11] electric         : vdecl[1] stride 32,                1574 verts
     node[12] fire             : vdecl[1] stride 32,                1771 verts
     node[13] freeze           : vdecl[1] stride 32,                1980 verts
     node[15] poison           : vdecl[1] stride 32,                1043 verts
   Every submesh slice in part03 is zero-padded to a 160-byte boundary
   (lcm(20, 32) = 160, also a multiple of weapons_PC.rpack sec[6]'s 32 B alignment).
3. part04 (97,258 B = 48,629 u16) has 48,627 real indices (= 16,209 triangles)
   plus TWO 4-byte-alignment padding u16 zeros: one after node[6] body (3,171 u16)
   and one after node[11] electric (5,937 u16), so every subsequent submesh starts
   at a 4-byte aligned offset in part04.
4. vdecl[1] (class 0xA0000012 / 0xA0000009) is byte-for-byte identical to
   #5081 wn_short_sword_c's DlVertex32 (32 bytes):
     off  0 (12 B): POSITION  FLOAT3     3 x float32
     off 12 ( 4 B): NORMAL    BYTE4N     3 x int8 snorm + 127
     off 16 ( 4 B): TEXCOORD0 FLOAT16_2  2 x float16
     off 20 ( 4 B): TEXCOORD1 FLOAT16_2  2 x float16 (0, 0)
     off 24 ( 4 B): TANGENT   BYTE4N     3 x int8 snorm + handedness (127 or 129)
     off 28 ( 4 B): COLOR     D3DCOLOR   4 x uint8 (0, 0, 0, 0) -- no skinning weights
5. This tool replaces node[6] body with MGRR pl1012 (1,886 verts, 1,554 tris)
   for both body surfaces (surf0 wn_short_sword_c.mat and surf1 shadow_caster.mat),
   preserves all 9 blueprint attachment submeshes verbatim, updates their
   part03/part04 byte offsets in part00, keeps part00 size (12,032 B) and all
   relocation pointer slots untouched so part02 fixups remain 100% valid, and
   optionally replaces m_UniqueName in-place inside its 32-byte slot (0x80..0x9F).

Usage
-----
    python transplant_hq.py
    python transplant_hq.py --out-dir <WORK_DIR>/temp/20261124-hq-transplant
"""

from __future__ import absolute_import, print_function

import argparse
import hashlib
import json
import math
import os
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import msh_io
import transplant as tr

DEFAULT_HQ_DIR = r"<WORK_DIR>/temp/20261110-E-rpack/rp6out_weapons/Mesh"
DEFAULT_HQ_NAME = "0426_wn_short_sword_c_hq"
DEFAULT_MGRR_JSON = r"<WORK_DIR>/temp/20261123-pl1012-export/pl1012_ha.json"
DEFAULT_OUT_DIR = r"<WORK_DIR>/temp/20261124-hq-transplant"

SUBMESH_VBUF_ALIGN = 160   # lcm(20, 32), also multiple of rpack sec[6] 32 B alignment
SUBMESH_IBUF_ALIGN = 4     # 4-byte alignment between submeshes in part04
BODY_NODE_NAME = "body"
BODY_STRIDE = 32
UNIQUE_NAME_SLOT_SIZE = 32  # 0x80..0x9F in part00

# D3DDECLTYPE byte sizes observed in DL1 VertexElement (0xA0000009)
VDECL_TYPE_SIZE = {
    0: 4,    # FLOAT1
    1: 8,    # FLOAT2
    2: 12,   # FLOAT3
    3: 16,   # FLOAT4
    4: 4,    # D3DCOLOR / UBYTE4N
    5: 4,    # UBYTE4
    6: 4,    # SHORT2
    7: 8,    # SHORT4
    8: 4,    # UBYTE4N
    9: 4,    # SHORT2N
    10: 8,   # SHORT4N
    11: 4,   # USHORT2N
    12: 8,   # USHORT4N
    15: 4,   # FLOAT16_2
    16: 8,   # FLOAT16_4
    31: 4,   # BYTE4N (snorm8x4)
}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def read_bytes(path):
    with open(path, "rb") as fh:
        return fh.read()


def write_bytes(path, data):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


def align_up(n, align):
    return ((n + align - 1) // align) * align


def parse_vdecls(p0, img):
    """Parse vertex declarations from m_MeshEntity (class 0xA0000012 / 0xA0000009)."""
    me_off = msh_io.ptr_target(img.header.p("m_MeshEntity"))
    n_decl = img.header.c("m_Unknown_7")
    decls = []
    if me_off is None or n_decl == 0:
        return decls
    for k in range(n_decl):
        ptr_elem, n_elem, _unk = struct.unpack_from("<QII", p0, me_off + k * 16)
        e_off = msh_io.ptr_target(ptr_elem)
        elems = []
        stride = 0
        for j in range(n_elem):
            dtype, usage, usage_idx, stream = struct.unpack_from("<4B", p0, e_off + j * 4)
            sz = VDECL_TYPE_SIZE.get(dtype)
            if sz is None:
                raise ValueError("Unknown vertex element type %d" % dtype)
            elems.append({"type": dtype, "usage": usage, "usage_idx": usage_idx,
                          "stream": stream, "offset": stride, "size": sz})
            stride += sz
        decls.append({"index": k, "stride": stride, "elements": elems})
    return decls


def parse_submeshes(p0, img, decls, p3_len, p4_len):
    """Parse all Mesh submesh render groups (0xA0000004 / 0xA0000006) in node order."""
    bnames = img.bone_names()
    node_array_off = msh_io.ptr_target(img.header.p("m_Nodes"))
    groups = []
    for i, node in enumerate(img.nodes):
        nf_off = msh_io.ptr_target(node.node_format_raw)
        if nf_off is None:
            continue
        _p_a, p_rg, p_mat, _p_a5 = struct.unpack_from("<4Q", p0, nf_off)
        _u20, surf_cnt = struct.unpack_from("<HH", p0, nf_off + 32)
        rg_off = msh_io.ptr_target(p_rg)
        mat_off = msh_io.ptr_target(p_mat)
        icnt_off = msh_io.ptr_target(struct.unpack_from("<Q", p0, rg_off)[0])
        v_byte_off, _u1c, _u20r, _u24r, v_cnt, i_byte_off = struct.unpack_from("<6I", p0, rg_off + 0x18)
        rg_scnt, vdecl_idx, _rg_pad = struct.unpack_from("<HHI", p0, rg_off + 0x30)
        assert rg_scnt == surf_cnt, (rg_scnt, surf_cnt)
        icnts = list(struct.unpack_from("<%dI" % surf_cnt, p0, icnt_off))
        mat_ids = list(struct.unpack_from("<%dH" % surf_cnt, p0, mat_off))
        stride = decls[vdecl_idx]["stride"] if vdecl_idx < len(decls) else 32
        groups.append({
            "node_idx": i,
            "node_off": node_array_off + i * msh_io.NODE_SIZE,
            "name": bnames[i],
            "nf_off": nf_off,
            "rg_off": rg_off,
            "icnt_off": icnt_off,
            "mat_off": mat_off,
            "surf_cnt": surf_cnt,
            "vdecl_idx": vdecl_idx,
            "stride": stride,
            "v_byte_off": v_byte_off,
            "v_cnt": v_cnt,
            "i_byte_off": i_byte_off,
            "icnts": icnts,
            "mat_ids": mat_ids,
            "bounds": list(node.bounds),
        })

    # Verify ordering matches part03 / part04 layout and record byte spans
    for idx, g in enumerate(groups):
        next_v = groups[idx + 1]["v_byte_off"] if idx + 1 < len(groups) else p3_len
        next_i = groups[idx + 1]["i_byte_off"] if idx + 1 < len(groups) else p4_len
        g["v_span"] = next_v - g["v_byte_off"]
        g["i_span"] = next_i - g["i_byte_off"]
        assert g["v_span"] >= g["v_cnt"] * g["stride"], g
        assert g["i_span"] >= sum(g["icnts"]) * 2, g
    return groups


class HQCarrierBodyAdapter(object):
    """Minimal adapter so transplant.derive_transform() can operate on #426's body submesh."""

    def __init__(self, pos):
        self.pos = pos


def extract_body_positions(p3, body_group):
    assert body_group["stride"] == BODY_STRIDE
    v_off = body_group["v_byte_off"]
    v_cnt = body_group["v_cnt"]
    pos = np.zeros((v_cnt, 3), dtype=np.float64)
    for k in range(v_cnt):
        pos[k] = struct.unpack_from("<3f", p3, v_off + k * BODY_STRIDE)
    return pos


def patch_unique_name(buf, img, new_unique_name):
    """Replace m_UniqueName in-place inside its 32-byte slot (0x80..0x9F)."""
    if not new_unique_name:
        return
    name_off = msh_io.ptr_target(img.header.p("m_UniqueName"))
    nodes_off = msh_io.ptr_target(img.header.p("m_Nodes"))
    slot_size = nodes_off - name_off
    encoded = new_unique_name.encode("ascii") + b"\x00"
    if len(encoded) > slot_size:
        raise ValueError("m_UniqueName %r (%d B with NUL) exceeds %d-byte slot" %
                         (new_unique_name, len(encoded), slot_size))
    padded = encoded + b"\x00" * (slot_size - len(encoded))
    buf[name_off:name_off + slot_size] = padded


def transplant_hq(hq_dir, hq_name, mgrr_json, out_dir, out_prefix,
                  unique_name=None, shadow_mode="duplicate", scale_override=None):
    """
    Transplant MGRR pl1012 into #426 wn_short_sword_c_hq.

    shadow_mode:
      - "duplicate": both body surfaces (wn_short_sword_c.mat & shadow_caster.mat)
                     use the 4,662 pl1012 indices (1,554 tris each, 1,886 shared verts).
      - "zero":      surf0 uses 4,662 pl1012 indices, surf1 (shadow_caster) gets 0.
    """
    parts = [read_bytes(os.path.join(hq_dir, "%s_part%02d.bin" % (hq_name, i))) for i in range(5)]
    p0_orig, p1_orig, p2_orig, p3_orig, p4_orig = parts

    img = msh_io.parse_part(msh_io.PART_MESH, p0_orig)
    decls = parse_vdecls(p0_orig, img)
    groups = parse_submeshes(p0_orig, img, decls, len(p3_orig), len(p4_orig))

    body_idx = None
    for idx, g in enumerate(groups):
        if g["name"] == BODY_NODE_NAME:
            body_idx = idx
            break
    if body_idx is None:
        raise RuntimeError("No %r submesh found in %s" % (BODY_NODE_NAME, hq_name))
    body_g = groups[body_idx]
    assert body_g["stride"] == BODY_STRIDE, "Expected stride 32 for body, got %d" % body_g["stride"]
    assert body_g["surf_cnt"] == 2, "Expected 2 surfaces on body, got %d" % body_g["surf_cnt"]

    # Derive MGRR -> #426 body transform from data (identical math to transplant.py)
    body_pos = extract_body_positions(p3_orig, body_g)
    mgrr = tr.load_mgrr(mgrr_json)
    Mtx, new_P, xf_info = tr.derive_transform(
        HQCarrierBodyAdapter(body_pos), mgrr, scale_override=scale_override)

    R = tr.R_WORLD_TO_CARRIER
    new_N = (R.dot(mgrr["normals"].T)).T
    new_N /= np.maximum(np.linalg.norm(new_N, axis=1, keepdims=True), 1e-12)
    new_UV = mgrr["uv"]
    new_I_arr = mgrr["tris"].reshape(-1).astype(np.int64)
    new_T, new_B = tr.tangent_frame(new_P, new_I_arr, new_UV)
    new_T = tr.gram_schmidt(new_T, new_N)

    # Encode new body vertices (DlVertex32, stride 32)
    new_body_v_raw = tr.build_vertex_stream(new_P, new_N, new_UV, new_T, new_B, weights_mode="carrier")
    new_v_cnt = new_P.shape[0]
    assert len(new_body_v_raw) == new_v_cnt * BODY_STRIDE
    new_body_v_padded = new_body_v_raw + b"\x00" * (align_up(len(new_body_v_raw), SUBMESH_VBUF_ALIGN) - len(new_body_v_raw))

    # Encode new body indices
    pl_idx_bytes = struct.pack("<%dH" % new_I_arr.size, *[int(x) for x in new_I_arr])
    if shadow_mode == "duplicate":
        new_body_icnts = [int(new_I_arr.size), int(new_I_arr.size)]
        new_body_i_raw = pl_idx_bytes + pl_idx_bytes
    elif shadow_mode == "zero":
        new_body_icnts = [int(new_I_arr.size), 0]
        new_body_i_raw = pl_idx_bytes
    else:
        raise ValueError("Unknown shadow_mode %r" % (shadow_mode,))
    new_body_i_padded = new_body_i_raw + b"\x00" * (align_up(len(new_body_i_raw), SUBMESH_IBUF_ALIGN) - len(new_body_i_raw))

    # Rebuild part03 and part04 preserving all 9 non-body submeshes verbatim
    p3_chunks = []
    p4_chunks = []
    new_v_offsets = {}
    new_i_offsets = {}
    cur_v = 0
    cur_i = 0
    for idx, g in enumerate(groups):
        new_v_offsets[idx] = cur_v
        new_i_offsets[idx] = cur_i
        if idx == body_idx:
            p3_chunks.append(new_body_v_padded)
            cur_v += len(new_body_v_padded)
            p4_chunks.append(new_body_i_padded)
            cur_i += len(new_body_i_padded)
        else:
            v_slice = p3_orig[g["v_byte_off"]:g["v_byte_off"] + g["v_span"]]
            i_slice = p4_orig[g["i_byte_off"]:g["i_byte_off"] + g["i_span"]]
            p3_chunks.append(v_slice)
            cur_v += len(v_slice)
            p4_chunks.append(i_slice)
            cur_i += len(i_slice)

    p3_new = b"".join(p3_chunks)
    p4_new = b"".join(p4_chunks)

    # Patch part00 in-place (exact same byte length, zero pointer modifications)
    p0_buf = bytearray(p0_orig)

    # 1. Update body node m_Bounds (+0x60: origin 3xf32 + span 3xf32)
    pmin = new_P.min(axis=0)
    pmax = new_P.max(axis=0)
    b_org = 0.5 * (pmin + pmax)
    b_sp = 0.5 * (pmax - pmin)
    struct.pack_into("<6f", p0_buf, body_g["node_off"] + 0x60,
                     float(b_org[0]), float(b_org[1]), float(b_org[2]),
                     float(b_sp[0]), float(b_sp[1]), float(b_sp[2]))

    # 2. Update all 10 submeshes' 0xA0000006 offsets + body vertex/index counts
    for idx, g in enumerate(groups):
        rg_off = g["rg_off"]
        struct.pack_into("<I", p0_buf, rg_off + 0x18, new_v_offsets[idx])
        struct.pack_into("<I", p0_buf, rg_off + 0x2C, new_i_offsets[idx])
        if idx == body_idx:
            struct.pack_into("<I", p0_buf, rg_off + 0x28, new_v_cnt)
            struct.pack_into("<2I", p0_buf, g["icnt_off"], new_body_icnts[0], new_body_icnts[1])

    # 3. Optionally patch m_UniqueName in-place
    if unique_name is not None:
        patch_unique_name(p0_buf, img, unique_name)

    p0_new = bytes(p0_buf)
    p1_new = p1_orig
    p2_new = p2_orig

    # Write 5 parts
    os.makedirs(out_dir, exist_ok=True)
    new_parts = [p0_new, p1_new, p2_new, p3_new, p4_new]
    out_paths = []
    for i, data in enumerate(new_parts):
        fp = os.path.join(out_dir, "%s_part%02d.bin" % (out_prefix, i))
        write_bytes(fp, data)
        out_paths.append(fp)

    # Full offline verification
    ver = verify_hq_parts(parts, new_parts, body_idx, new_v_cnt, new_body_icnts,
                          expected_unique_name=unique_name)
    return {
        "out_dir": out_dir,
        "out_prefix": out_prefix,
        "out_paths": out_paths,
        "unique_name": unique_name or img.name.split(b"\x00", 1)[0].decode("ascii"),
        "transform": xf_info,
        "verification": ver,
    }


def verify_hq_parts(orig_parts, new_parts, body_idx, expect_body_v, expect_body_icnts,
                    expected_unique_name=None):
    """Comprehensive offline integrity verification of the 5 transplanted HQ parts."""
    p0_o, p1_o, p2_o, p3_o, p4_o = orig_parts
    p0_n, p1_n, p2_n, p3_n, p4_n = new_parts

    res = {
        "sizes_orig": [len(x) for x in orig_parts],
        "sizes_new": [len(x) for x in new_parts],
        "sha256_new": [sha256(x) for x in new_parts],
        "checks": {},
    }
    chk = res["checks"]

    # 1. part00 length & part02 fixups integrity
    fx = msh_io.parse_part(msh_io.PART_FIXUPS, p2_n)
    chk["part00_size_unchanged"] = (len(p0_n) == len(p0_o) == fx.memory_size)
    chk["part01_byte_identical"] = (p1_n == p1_o)
    chk["part02_byte_identical"] = (p2_n == p2_o)

    ptr_untouched = True
    for po in fx.pointer_resolve_offsets:
        if p0_n[po:po + 8] != p0_o[po:po + 8]:
            ptr_untouched = False
            break
    chk["all_pointer_slots_untouched"] = ptr_untouched
    res["pointer_resolve_count"] = fx.num_pointer_resolves
    res["object_resolve_count"] = fx.num_resolves

    # 2. msh_io lossless roundtrip on all 5 parts
    rt = []
    for i, data in enumerate(new_parts):
        rt.append(msh_io.parse_part(i, data, 32).to_bytes() == data)
    chk["msh_io_roundtrip_all_5"] = all(rt)

    # 3. UniqueName check
    img_o = msh_io.parse_part(msh_io.PART_MESH, p0_o)
    img_n = msh_io.parse_part(msh_io.PART_MESH, p0_n)
    actual_name = img_n.name.split(b"\x00", 1)[0].decode("ascii")
    res["actual_unique_name"] = actual_name
    if expected_unique_name is not None:
        chk["unique_name_matches"] = (actual_name == expected_unique_name)
    else:
        chk["unique_name_matches"] = (img_n.name == img_o.name)

    # 4. part03 / part04 alignment checks (weapons_PC.rpack sec[6] = 32 B, sec[7] = 2 B)
    chk["part03_align_32"] = (len(p3_n) % 32 == 0)
    chk["part03_align_160"] = (len(p3_n) % 160 == 0)
    chk["part04_align_2"] = (len(p4_n) % 2 == 0)

    # 5. Submesh table consistency & verbatim preservation of the 9 non-body submeshes
    decls_o = parse_vdecls(p0_o, img_o)
    decls_n = parse_vdecls(p0_n, img_n)
    groups_o = parse_submeshes(p0_o, img_o, decls_o, len(p3_o), len(p4_o))
    groups_n = parse_submeshes(p0_n, img_n, decls_n, len(p3_n), len(p4_n))
    chk["submesh_count_10"] = (len(groups_n) == 10)

    other_v_ok = True
    other_i_ok = True
    all_idx_in_range = True
    total_real_icnt = 0
    total_pad_u16 = 0
    for idx, (go, gn) in enumerate(zip(groups_o, groups_n)):
        v_slice_n = p3_n[gn["v_byte_off"]:gn["v_byte_off"] + gn["v_span"]]
        i_slice_n = p4_n[gn["i_byte_off"]:gn["i_byte_off"] + gn["i_span"]]
        sum_ic = sum(gn["icnts"])
        total_real_icnt += sum_ic
        u16_span = len(i_slice_n) // 2
        pad_u16 = u16_span - sum_ic
        total_pad_u16 += pad_u16
        # verify padding u16s are zero
        if pad_u16 > 0:
            pad_vals = struct.unpack_from("<%dH" % pad_u16, i_slice_n, sum_ic * 2)
            if any(x != 0 for x in pad_vals):
                all_idx_in_range = False
        # verify all real indices < v_cnt
        if sum_ic > 0:
            idxs = struct.unpack_from("<%dH" % sum_ic, i_slice_n, 0)
            if max(idxs) >= gn["v_cnt"]:
                all_idx_in_range = False
        if idx != body_idx:
            v_slice_o = p3_o[go["v_byte_off"]:go["v_byte_off"] + go["v_span"]]
            i_slice_o = p4_o[go["i_byte_off"]:go["i_byte_off"] + go["i_span"]]
            if v_slice_n != v_slice_o:
                other_v_ok = False
            if i_slice_n != i_slice_o:
                other_i_ok = False

    chk["non_body_9_submeshes_vbuf_identical"] = other_v_ok
    chk["non_body_9_submeshes_ibuf_identical"] = other_i_ok
    chk["all_10_submeshes_indices_in_range"] = all_idx_in_range
    chk["part04_u16_sum_exact"] = (total_real_icnt + total_pad_u16 == len(p4_n) // 2)
    res["total_real_indices"] = total_real_icnt
    res["total_triangles_all_submeshes"] = total_real_icnt // 3
    res["total_pad_u16"] = total_pad_u16
    res["part04_total_u16"] = len(p4_n) // 2

    # 6. Deep validation of the transplanted body submesh
    bg_o = groups_o[body_idx]
    bg_n = groups_n[body_idx]
    chk["body_vcount_exact"] = (bg_n["v_cnt"] == expect_body_v)
    chk["body_icnts_exact"] = (bg_n["icnts"] == expect_body_icnts)

    v_off = bg_n["v_byte_off"]
    pos = np.zeros((bg_n["v_cnt"], 3), dtype=np.float64)
    nrm_w_vals = set()
    tan_w_vals = set()
    color_vals = set()
    nrm_lens = []
    tan_lens = []
    nt_dots = []
    uv_finite = True
    for k in range(bg_n["v_cnt"]):
        raw = p3_n[v_off + k * 32:v_off + (k + 1) * 32]
        p = struct.unpack_from("<3f", raw, 0)
        pos[k] = p
        nx, ny, nz, nw = struct.unpack_from("<bbbB", raw, 12)
        nrm_w_vals.add(nw)
        nv = np.array([nx, ny, nz], dtype=np.float64) / 127.0
        nrm_lens.append(float(np.linalg.norm(nv)))
        u0, v0, u1, v1 = struct.unpack_from("<4e", raw, 16)
        if not all(math.isfinite(x) for x in (u0, v0, u1, v1)):
            uv_finite = False
        tx, ty, tz, tw = struct.unpack_from("<bbbB", raw, 24)
        tan_w_vals.add(tw)
        tv = np.array([tx, ty, tz], dtype=np.float64) / 127.0
        tan_lens.append(float(np.linalg.norm(tv)))
        nt_dots.append(abs(float(np.dot(nv, tv))))
        color_vals.add(raw[28:32])

    chk["body_pos_finite"] = bool(np.all(np.isfinite(pos)))
    chk["body_uv_finite"] = uv_finite
    chk["body_nrm_w_is_127"] = (nrm_w_vals == {127})
    chk["body_tan_w_valid"] = tan_w_vals.issubset({127, 129})
    chk["body_color_tail_zero"] = (color_vals == {b"\x00\x00\x00\x00"})

    # Compare body bbox against original #426 body AABB
    orig_org = np.array(bg_o["bounds"][:3])
    orig_sp = np.array(bg_o["bounds"][3:])
    orig_min = orig_org - orig_sp
    orig_max = orig_org + orig_sp
    new_min = pos.min(axis=0)
    new_max = pos.max(axis=0)
    tol = 1e-4
    inside_orig_aabb = bool(np.all(new_min >= orig_min - tol) and np.all(new_max <= orig_max + tol))
    res["orig_body_aabb_min"] = [round(float(x), 6) for x in orig_min]
    res["orig_body_aabb_max"] = [round(float(x), 6) for x in orig_max]
    res["new_body_bbox_min"] = [round(float(x), 6) for x in new_min]
    res["new_body_bbox_max"] = [round(float(x), 6) for x in new_max]
    chk["body_inside_orig_aabb"] = inside_orig_aabb

    # Body surf0 index checks: < 1886, no degenerate tris, no orphan verts
    i_off = bg_n["i_byte_off"]
    s0_cnt = bg_n["icnts"][0]
    s0_idx = np.array(struct.unpack_from("<%dH" % s0_cnt, p4_n, i_off), dtype=np.int64)
    tri = s0_idx.reshape(-1, 3)
    degen = int(((tri[:, 0] == tri[:, 1]) | (tri[:, 1] == tri[:, 2]) | (tri[:, 0] == tri[:, 2])).sum())
    used = np.unique(s0_idx)
    chk["body_surf0_indices_lt_1886"] = bool(s0_idx.min() >= 0 and s0_idx.max() < expect_body_v)
    chk["body_surf0_no_degenerate_tris"] = (degen == 0)
    chk["body_surf0_no_orphan_verts"] = (used.size == expect_body_v)

    res["body_stats"] = {
        "nrm_len_min": round(min(nrm_lens), 4),
        "nrm_len_max": round(max(nrm_lens), 4),
        "tan_len_min": round(min(tan_lens), 4),
        "tan_len_max": round(max(tan_lens), 4),
        "max_abs_dot_n_t": round(max(nt_dots), 4),
        "surf0_index_min": int(s0_idx.min()),
        "surf0_index_max": int(s0_idx.max()),
        "surf0_degenerate_tris": degen,
        "surf0_referenced_verts": int(used.size),
    }
    res["all_passed"] = all(chk.values())
    return res


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--hq-dir", default=DEFAULT_HQ_DIR)
    ap.add_argument("--hq-name", default=DEFAULT_HQ_NAME)
    ap.add_argument("--mgrr-json", default=DEFAULT_MGRR_JSON)
    ap.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    ap.add_argument("--unique-name", default=None,
                    help="Override m_UniqueName in part00 (e.g. mgr_hf_blade_hq.msh). "
                         "If omitted, produces BOTH original-name and renamed sets.")
    ap.add_argument("--shadow-mode", choices=("duplicate", "zero"), default="duplicate",
                    help="How to populate body surf1 (shadow_caster.mat). Default: duplicate.")
    ap.add_argument("--scale", type=float, default=None,
                    help="Override uniform scale (anchors handle butt to carrier butt)")
    args = ap.parse_args(argv)

    runs = []
    if args.unique_name is not None:
        runs.append((os.path.join(args.out_dir, "custom"), "0426_wn_short_sword_c_hq", args.unique_name))
    else:
        runs.append((os.path.join(args.out_dir, "keep_name"), "0426_wn_short_sword_c_hq", None))
        runs.append((os.path.join(args.out_dir, "renamed_mgr_hf_blade_hq"), "mgr_hf_blade_hq", "mgr_hf_blade_hq.msh"))

    reports = []
    all_ok = True
    for sub_dir, prefix, uname in runs:
        rep = transplant_hq(args.hq_dir, args.hq_name, args.mgrr_json,
                            sub_dir, prefix, unique_name=uname,
                            shadow_mode=args.shadow_mode, scale_override=args.scale)
        if args.scale is not None:
            rep["verification"]["checks"].pop("body_inside_orig_aabb", None)
            rep["verification"]["all_passed"] = all(rep["verification"]["checks"].values())
        reports.append(rep)
        v = rep["verification"]
        print("=" * 80)
        print("SET: %s  (m_UniqueName=%r)" % (sub_dir, rep["unique_name"]))
        print("  orig sizes: %s" % v["sizes_orig"])
        print("  new  sizes: %s" % v["sizes_new"])
        print("  orig body AABB: min=%s max=%s" % (v["orig_body_aabb_min"], v["orig_body_aabb_max"]))
        print("  new  body BBox: min=%s max=%s" % (v["new_body_bbox_min"], v["new_body_bbox_max"]))
        print("  part04 u16: total=%d = real %d (%d tris) + pad %d" % (
            v["part04_total_u16"], v["total_real_indices"],
            v["total_triangles_all_submeshes"], v["total_pad_u16"]))
        print("  body stats: %s" % v["body_stats"])
        failed = [k for k, ok in v["checks"].items() if not ok]
        print("  CHECKS: %d/%d passed  %s" % (
            sum(1 for ok in v["checks"].values() if ok), len(v["checks"]),
            ("ALL PASSED" if not failed else "FAILED: " + ", ".join(failed))))
        if failed:
            all_ok = False

    summary_path = os.path.join(args.out_dir, "transplant_hq_summary.json")
    write_bytes(summary_path, json.dumps(reports, indent=2).encode("utf-8"))
    print("\nSummary written to: %s" % summary_path)
    return 0 if all_ok else 2


if __name__ == "__main__":
    sys.exit(main())
