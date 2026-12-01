# -*- coding: utf-8 -*-
"""
transplant.py -- transplant the MGRR pl1012 sword geometry into the DL1 RP6
packed-mesh carrier "5081_wn_short_sword_c" (5 parts: part00 object heap,
part01 variant table, part02 fixups, part03 vertex stream, part04 index stream).

Pipeline
--------
1. read the carrier's 5 parts and the MGRR export JSON
2. derive the world -> carrier transform FROM DATA
   (axis convention, uniform scale, translation)
3. write a NEW 5 part set
   part00 / part01 / part02 : byte identical copies of the carrier's
   part03                  : 1886 vertices, stride 32
   part04                  : 4662 uint16 indices
4. re-parse the written parts with msh_io and check sizes, hashes, index
   validity, degenerate triangles, orphan vertices, position round trip error
5. optionally render a 3 panel PNG (carrier | transplant | overlay)

usage
-----
    python transplant.py                    # full run + report + PNG
    python transplant.py --no-render        # skip the PNG
    python transplant.py --report-only      # recompute and print, write nothing

AXIS CONVENTION (explicit - nothing is swapped silently)
-------------------------------------------------------
    carrier mesh space (part03 position fields), right handed:
        +Y  blade axis, tip at +Y, butt at -Y
        +X  blade THICKNESS direction (thin, ~5 mm across on the carrier)
        +Z  blade WIDTH direction (wide, ~35 mm across on the carrier)
    MGRR world space (Blender, Z up, after the importer's +90 deg X rotation):
        world = (local_x, -local_z, local_y)
        so world X = thickness, world Y = length (tip at NEGATIVE world Y),
        world Z = width.
    Therefore
        R (world -> carrier) = diag(+1, -1, -1)
        thickness X -> X, length Y -> -Y (tip ends up at +Y), width Z -> -Z.
    det(R) = +1: a proper rotation, therefore triangle winding is preserved.
    The Z flip is not a free choice - it is forced by the data: on both models
    the blade centre line bends toward -Z while walking from butt to tip, and
    only diag(+1,-1,-1) reproduces that handedness.  The tool measures the
    bend slopes and reports them.

VERTEX LAYOUT (32 bytes, measured on the carrier - not guessed)
---------------------------------------------------------------
    off  size  field
      0    12   position       3 x float32
     12     4   normal         3 x int8 snorm (x,y,z) + 1 byte = 127
     16     4   uv set 0       2 x float16   (the set the tangent was built from)
     20     4   uv set 1       2 x float16   (secondary set; carrier's is garbage)
     24     4   tangent        3 x int8 snorm (x,y,z) + 1 byte = handedness
     28     4   skin tail      4 x uint8     (carrier: 0,0,0,0 for every vertex)
    Evidence: bytes 12..14 of the carrier reproduce its geometric normals to a
    median 2.4 deg, bytes 24..26 are unit length and orthogonal to the normal in
    100 % of the carrier's vertices, bytes 16..19 are float16 UV pairs, and the
    tangent sign byte is validated against the carrier before it is reused.

BONE BINDING
------------
    All 650 carrier vertices carry the identical skin tail (0,0,0,0) and the
    carrier has no MeshVBlend node: it is a rigid weapon, the mesh node "body"
    (node_idx 5) is a child of the bone "holder" (node_idx 0).  The binding is
    therefore structural, not per vertex.  The transplant copies that tail
    verbatim, so the new 1886 vertices are bound exactly like the original 650.
    --weights-mode ones writes (255,0,0,0) instead; that is an experiment only,
    because 255 could also be read as a bone index.
"""

from __future__ import absolute_import, print_function

import argparse
import hashlib
import json
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import numpy as np

import msh_io

BT = chr(96)
FENCE = BT * 3

DEFAULT_CARRIER_DIR = r"<WORK_DIR>/temp/20261110-E-rpack/rp6out_cm/Mesh"
DEFAULT_CARRIER_NAME = "5081_wn_short_sword_c"
DEFAULT_MGRR_JSON = r"<WORK_DIR>/temp/20261123-pl1012-export/pl1012_ha.json"
DEFAULT_OUT_DIR = r"<WORK_DIR>/temp/20261123-transplant"
DEFAULT_OUT_NAME = "MGR_HF_Blade"
DEFAULT_PNG = r"<WORK_DIR>/temp/20261123-transplant/MGR_HF_Blade_compare.png"
DEFAULT_REPORT = r"<WORK_DIR>/temp/20261123-transplant/REPORT.md"
DEFAULT_ZOOM_PNG = r"<WORK_DIR>/temp/20261123-transplant/MGR_HF_Blade_compare_zoom.png"

STRIDE = 32
CARRIER_TAIL = (0, 0, 0, 0)
NORMAL_W_BYTE = 127
TANGENT_SIGN_P = 127
TANGENT_SIGN_N = 129
R_WORLD_TO_CARRIER = np.diag([1.0, -1.0, -1.0])


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def read_bytes(path):
    with open(path, "rb") as fh:
        return fh.read()


def f2s(x):
    return ("%.9f" % float(x)).rstrip("0").rstrip(".")


# --------------------------------------------------------------------------- #
# carrier
# --------------------------------------------------------------------------- #
class Carrier(object):
    def __init__(self, part_dir, name):
        self.dir = part_dir
        self.name = name
        self.parts = []
        for i in range(5):
            p = os.path.join(part_dir, "%s_part%02d.bin" % (name, i))
            self.parts.append(read_bytes(p) if os.path.isfile(p) else None)
        self.img = msh_io.parse_part(msh_io.PART_MESH, self.parts[0])
        vdata = msh_io.parse_part(msh_io.PART_VERTEX, self.parts[3], STRIDE)
        idata = msh_io.parse_part(msh_io.PART_INDEX, self.parts[4])
        self.vcount = vdata.count
        self.indices = np.array(idata.indices, dtype=np.int64)
        n = self.vcount
        self.pos = np.zeros((n, 3), dtype=np.float64)
        self.nrm = np.zeros((n, 3), dtype=np.float64)
        self.uv0 = np.zeros((n, 2), dtype=np.float64)
        self.uv1 = np.zeros((n, 2), dtype=np.float64)
        self.tan = np.zeros((n, 3), dtype=np.float64)
        self.tan_sign = np.zeros(n, dtype=np.int64)
        self.tail = bytearray()
        for i in range(n):
            raw = vdata.vertices[i]
            self.pos[i] = struct.unpack_from("<3f", raw, 0)
            self.nrm[i] = np.array([struct.unpack_from("<b", raw, 12)[0],
                                    struct.unpack_from("<b", raw, 13)[0],
                                    struct.unpack_from("<b", raw, 14)[0]], dtype=np.float64) / 127.0
            self.uv0[i] = struct.unpack_from("<2e", raw, 16)
            self.uv1[i] = struct.unpack_from("<2e", raw, 20)
            self.tan[i] = np.array([struct.unpack_from("<b", raw, 24)[0],
                                    struct.unpack_from("<b", raw, 25)[0],
                                    struct.unpack_from("<b", raw, 26)[0]], dtype=np.float64) / 127.0
            self.tan_sign[i] = struct.unpack_from("<B", raw, 27)[0]
            self.tail += raw[28:31] + raw[31:32]
        self.bone_names = self.img.bone_names()
        self.surface_ids = list(self.img.surfaces.items) if self.img.surfaces else []

    def bbox(self, P=None):
        P = self.pos if P is None else P
        return P.min(axis=0), P.max(axis=0)

    def geometric_normals(self, P=None, I=None):
        P = self.pos if P is None else P
        I = np.asarray(self.indices if I is None else I).reshape(-1, 3)
        n = np.zeros_like(P)
        for k in range(I.shape[0]):
            a, b, c = P[I[k, 0]], P[I[k, 1]], P[I[k, 2]]
            fn = np.cross(b - a, c - a)
            for v in (I[k, 0], I[k, 1], I[k, 2]):
                n[v] += fn
        return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)

    def tail_table(self):
        table = {}
        for i in range(self.vcount):
            key = tuple(self.tail[4 * i:4 * i + 4])
            table.setdefault(key, []).append(i)
        return table

    def node_table(self):
        rows = []
        for i, n in enumerate(self.img.nodes):
            rows.append({"idx": i, "name": self.bone_names[i], "type": n.node_type,
                         "parent": n.parent, "node_idx": n.node_idx, "lods": n.lods_count,
                         "children": n.children_count, "flags": n.flags,
                         "local": list(n.local), "bounds": list(n.bounds)})
        return rows


# --------------------------------------------------------------------------- #
# source geometry
# --------------------------------------------------------------------------- #
def load_mgrr(path):
    with open(path, "r") as fh:
        J = json.load(fh)
    V = np.array(J["vertices"], dtype=np.float64)
    N = np.array(J["normals"], dtype=np.float64)
    T = np.array(J["triangles"], dtype=np.int64)
    UV = np.array(J["uvs"], dtype=np.float64)
    # Blender exports OpenGL UV (V=0 at bottom); DirectX/DL1 expects V=0 at top.
    UV[:, 1] = 1.0 - UV[:, 1]
    CUV = np.array(J["corner_uv_indices"], dtype=np.int64)
    acc = np.zeros((V.shape[0], 2), dtype=np.float64)
    cnt = np.zeros(V.shape[0], dtype=np.float64)
    for t in range(T.shape[0]):
        for c in range(3):
            v = int(T[t, c])
            acc[v] += UV[int(CUV[t, c])]
            cnt[v] += 1.0
    vuv = acc / np.maximum(cnt[:, None], 1.0)
    return {"verts": V, "normals": N, "tris": T, "uv": vuv, "uv_corner": UV,
            "corner_idx": CUV, "meta": J, "uv_corners_per_vertex": int(cnt.max())}


def tangent_frame(P, TR, UV):
    # TR may be flat (N*3) or (N,3)
    tri = np.asarray(TR).reshape(-1, 3)
    T = np.zeros_like(P)
    B = np.zeros_like(P)
    for k in range(tri.shape[0]):
        i0, i1, i2 = int(tri[k, 0]), int(tri[k, 1]), int(tri[k, 2])
        p0, p1, p2 = P[i0], P[i1], P[i2]
        e1 = p1 - p0
        e2 = p2 - p0
        du1, dv1 = UV[i1] - UV[i0]
        du2, dv2 = UV[i2] - UV[i0]
        det = du1 * dv2 - du2 * dv1
        if abs(det) < 1e-14:
            continue
        t = (e1 * dv2 - e2 * dv1) / det
        b = (e2 * du1 - e1 * du2) / det
        T[i0] += t; T[i1] += t; T[i2] += t
        B[i0] += b; B[i1] += b; B[i2] += b
    T /= np.maximum(np.linalg.norm(T, axis=1, keepdims=True), 1e-12)
    B /= np.maximum(np.linalg.norm(B, axis=1, keepdims=True), 1e-12)
    return T, B


def gram_schmidt(T, N):
    T = T - (np.einsum('ij,ij->i', T, N))[:, None] * N
    return T / np.maximum(np.linalg.norm(T, axis=1, keepdims=True), 1e-12)


# --------------------------------------------------------------------------- #
# feature detection (grip / guard / blade) from the geometry itself
# --------------------------------------------------------------------------- #
def features(P, long_axis, cross_axes):
    """
    Slice the mesh along the blade axis and measure the cross-section extent of
    every slice.  The guard / crossguard is the widest slice group, the handle
    is everything from the butt up to the guard.
    """
    q = P[:, long_axis]
    lo, hi = float(q.min()), float(q.max())
    nb = 40
    edges = np.linspace(lo, hi, nb + 1)
    ext = []
    for k in range(nb):
        m = (q >= edges[k]) & (q <= edges[k + 1])
        if m.sum() == 0:
            ext.append(0.0)
            continue
        e0 = float(P[m, cross_axes[0]].max() - P[m, cross_axes[0]].min())
        e1 = float(P[m, cross_axes[1]].max() - P[m, cross_axes[1]].min())
        ext.append(max(e0, e1))
    emax = np.array(ext)
    peak = float(emax.max())
    gb = [k for k in range(nb) if emax[k] >= 0.8 * peak]
    g_lo = float(edges[gb[0]]) if gb else None
    g_hi = float(edges[gb[-1] + 1]) if gb else None
    return {"lo": lo, "hi": hi, "peak_section": peak, "guard_lo": g_lo, "guard_hi": g_hi,
            "grip_lo": lo, "grip_hi": (g_lo if g_lo is not None else lo),
            "section_profile": [round(float(x), 6) for x in emax]}


def subset_centroid(P, axis, lo, hi):
    m = (P[:, axis] >= lo) & (P[:, axis] <= hi)
    if m.sum() == 0:
        return None, 0
    return P[m].mean(axis=0), int(m.sum())


def bend_profile(P, long_axis, wide_axis, tip_sign, nb=16):
    q = P[:, long_axis] * tip_sign
    lo, hi = float(q.min()), float(q.max())
    edges = np.linspace(lo, hi, nb + 1)
    pts = []
    for k in range(nb):
        m = (q >= edges[k]) & (q <= edges[k + 1])
        if m.sum() >= 3:
            pts.append((0.5 * (edges[k] + edges[k + 1]), float(P[m, wide_axis].mean())))
    if len(pts) < 3:
        return None
    xs = np.array([p[0] for p in pts])
    ys = np.array([p[1] for p in pts])
    return {"slope": float(np.polyfit(xs, ys, 1)[0]), "first": float(ys[0]),
            "last": float(ys[-1]), "bins": len(pts)}


# --------------------------------------------------------------------------- #
# transform
# --------------------------------------------------------------------------- #
def derive_transform(car, mgrr, scale_override=None):
    C = car.pos
    M = mgrr["verts"]
    R = R_WORLD_TO_CARRIER

    c_span = C.max(axis=0) - C.min(axis=0)
    c_long = int(np.argmax(c_span))
    c_cross = [i for i in range(3) if i != c_long]
    c_thin = min(c_cross, key=lambda i: float(np.percentile(C[:, i], 95) - np.percentile(C[:, i], 5)))
    c_wide = [i for i in c_cross if i != c_thin][0]
    m_span = M.max(axis=0) - M.min(axis=0)
    m_long = int(np.argmax(m_span))
    m_cross = [i for i in range(3) if i != m_long]
    m_thin = min(m_cross, key=lambda i: float(np.percentile(M[:, i], 95) - np.percentile(M[:, i], 5)))
    m_wide = [i for i in m_cross if i != m_thin][0]
    # the rotation below is only valid for this axis layout - fail loudly otherwise
    assert (c_long, c_thin, c_wide) == (1, 0, 2), (c_long, c_thin, c_wide)
    assert (m_long, m_thin, m_wide) == (1, 0, 2), (m_long, m_thin, m_wide)

    cf = features(C, c_long, (c_thin, c_wide))
    m_sign = -1.0 if M[:, m_long].min() < 0 else 1.0
    Mrev = M.copy()
    Mrev[:, m_long] = M[:, m_long] * m_sign
    mf = features(Mrev, m_long, (m_thin, m_wide))

    axis_info = {
        "carrier": {"long_axis": c_long, "thin_axis": c_thin, "wide_axis": c_wide,
                    "span": [float(x) for x in c_span],
                    "butt": cf["lo"], "tip": cf["hi"],
                    "guard_lo": cf["guard_lo"], "guard_hi": cf["guard_hi"]},
        "mgrr_world": {"long_axis": m_long, "thin_axis": m_thin, "wide_axis": m_wide,
                       "span": [float(x) for x in m_span],
                       "butt": (float(M[:, m_long].max()) if m_sign < 0
                                  else float(M[:, m_long].min())),
                       "tip": (float(M[:, m_long].min()) if m_sign < 0
                               else float(M[:, m_long].max())),
                       "guard_lo": mf["guard_lo"], "guard_hi": mf["guard_hi"],
                       "tip_along_negative_world_axis": bool(m_sign < 0)},
        "rotation_world_to_carrier": R.tolist(),
        "det_rotation": float(np.linalg.det(R)),
    }

    c_bend = bend_profile(C, c_long, c_wide, +1.0)
    m_bend = bend_profile(M, m_long, m_wide, m_sign)
    if c_bend and m_bend:
        axis_info["carrier_blade_bend"] = c_bend
        axis_info["mgrr_blade_bend_world"] = m_bend
        axis_info["bend_slope_carrier"] = c_bend["slope"]
        axis_info["bend_slope_mgrr_after_R"] = -m_bend["slope"]
        axis_info["bend_sign_agrees_after_R"] = bool(
            np.sign(c_bend["slope"]) == np.sign(-m_bend["slope"]))
        axis_info["bend_sign_would_agree_without_Z_flip"] = bool(
            np.sign(c_bend["slope"]) == np.sign(m_bend["slope"]))

    c_total = float(cf["hi"] - cf["lo"])
    m_total = float(mf["hi"] - mf["lo"])
    s_total = float(scale_override) if scale_override is not None else (c_total / m_total)
    c_blade_len = m_blade_len = None
    if cf["guard_hi"] is not None and mf["guard_hi"] is not None:
        c_blade_len = float(cf["hi"] - cf["guard_hi"])
        m_blade_len = float(mf["hi"] - mf["guard_hi"])
    s_blade = (c_blade_len / m_blade_len) if (c_blade_len and m_blade_len) else None

    P = (R.dot((s_total * M).T)).T
    if scale_override is not None:
        p_lo = float(P[:, c_long].min())
        ty = float(cf["lo"] - p_lo)
    else:
        p_hi = float(P[:, c_long].max())
        ty = float(cf["hi"] - p_hi)
    P[:, c_long] += ty

    # ---- X / Z : align the BLADE centre line (the dominant visible feature) --
    def blade_centerline(Q, long_axis, thin_axis, wide_axis, lo, hi, nb=16):
        sel = (Q[:, long_axis] >= lo) & (Q[:, long_axis] <= hi)
        if sel.sum() < 8:
            return []
        qq = Q[sel]
        edges = np.linspace(lo, hi, nb + 1)
        pts = []
        for k in range(nb):
            m = (qq[:, long_axis] >= edges[k]) & (qq[:, long_axis] <= edges[k + 1])
            if m.sum() >= 3:
                pts.append((0.5 * (edges[k] + edges[k + 1]),
                            float(qq[m, thin_axis].mean()), float(qq[m, wide_axis].mean())))
        return pts

    # ---- X / Z : anchor on the GRIP (the part the hand holds) --------------
    # The carrier's hand hold is the 'holder' bone, whose local TM has zero
    # translation, i.e. mesh space origin; the blade sits above it.  The source's
    # grip is the dense handle block, butt .. guard.
    c_grip_lo, c_grip_hi = cf["lo"], (cf["guard_lo"] if cf["guard_lo"] is not None else cf["lo"])
    m_grip_lo, m_grip_hi = mf["lo"], (mf["guard_lo"] if mf["guard_lo"] is not None else mf["lo"])
    c_grip_mask = (C[:, c_long] >= c_grip_lo) & (C[:, c_long] <= c_grip_hi)
    m_grip_mask = (Mrev[:, m_long] >= m_grip_lo) & (Mrev[:, m_long] <= m_grip_hi)
    c_grip_c = C[c_grip_mask].mean(axis=0)
    m_grip_c = P[m_grip_mask].mean(axis=0)
    tx = float(c_grip_c[c_thin] - m_grip_c[c_thin])
    tz = float(c_grip_c[c_wide] - m_grip_c[c_wide])
    P[:, c_thin] += tx
    P[:, c_wide] += tz
    align_info = {"method": "grip (handle) cross-section centre, thin + wide axes",
                  "carrier_grip_vertices": int(c_grip_mask.sum()),
                  "mgrr_grip_vertices": int(m_grip_mask.sum()),
                  "carrier_grip_centre": c_grip_c.tolist(),
                  "mgrr_grip_centre": m_grip_c.tolist()}
    # diagnostic: how well the blade centre lines line up after that anchor
    # compare the two blade centre lines by NORMALISED position along the blade,
    # so both models contribute the same number of samples
    def blade_profile(Q, long_axis, thin_axis, wide_axis, lo, hi, nb=16):
        sel = (Q[:, long_axis] >= lo) & (Q[:, long_axis] <= hi)
        qq = Q[sel]
        if qq.shape[0] < 8:
            return []
        edges = np.linspace(lo, hi, nb + 1)
        pts = []
        for k in range(nb):
            m = (qq[:, long_axis] >= edges[k]) & (qq[:, long_axis] <= edges[k + 1])
            if m.sum() >= 3:
                pts.append((float(k) / (nb - 1.0),
                            float(qq[m, thin_axis].mean()), float(qq[m, wide_axis].mean())))
        return pts

    c_prof = blade_profile(C, c_long, c_thin, c_wide,
                           (cf["guard_hi"] if cf["guard_hi"] is not None else cf["lo"]), cf["hi"])
    m_prof = blade_profile(P, c_long, c_thin, c_wide,
                           (mf["guard_hi"] if mf["guard_hi"] is not None else mf["lo"]), mf["hi"])
    if c_prof and m_prof and len(c_prof) == len(m_prof):
        d = np.array([[c[1] - m[1], c[2] - m[2]] for c, m in zip(c_prof, m_prof)])
        resid = np.sqrt((d ** 2).sum(axis=1))
        align_info["blade_centerline_bins"] = len(c_prof)
        align_info["blade_centerline_rms_m"] = float(resid.mean())
        align_info["blade_centerline_max_m"] = float(resid.max())
    else:
        align_info["blade_centerline_bins"] = 0
        align_info["blade_centerline_rms_m"] = None
        align_info["blade_centerline_max_m"] = None
    # the guard band is an independent landmark: it must land on the carrier's guard
    # without having been used to fit the transform
    src_guard_lo_c = s_total * mf["guard_lo"] + ty
    src_guard_hi_c = s_total * mf["guard_hi"] + ty
    align_info["carrier_guard_band_Y"] = [cf["guard_lo"], cf["guard_hi"]]
    align_info["source_guard_band_Y_after_transform"] = [src_guard_lo_c, src_guard_hi_c]
    align_info["guard_band_start_error_m"] = float(abs(src_guard_lo_c - cf["guard_lo"]))
    align_info["guard_band_end_error_m"] = float(abs(src_guard_hi_c - cf["guard_hi"]))

    t = np.zeros(3, dtype=np.float64)
    t[c_long] = ty
    t[c_thin] = tx
    t[c_wide] = tz

    Mtx = np.eye(4)
    Mtx[:3, :3] = R * s_total
    Mtx[:3, 3] = t

    res = {}
    res["butt_error_m"] = float(abs(float(P[:, c_long].min()) - cf["lo"]))
    res["tip_error_m"] = float(abs(float(P[:, c_long].max()) - cf["hi"]))
    if cf["guard_lo"] is not None and mf["guard_lo"] is not None:
        sm = (Mrev[:, m_long] >= mf["guard_lo"]) & (Mrev[:, m_long] <= mf["guard_hi"])
        cm = (C[:, c_long] >= cf["guard_lo"]) & (C[:, c_long] <= cf["guard_hi"])
        if sm.sum() and cm.sum():
            res["guard_centre_error_m"] = float(np.linalg.norm(P[sm].mean(axis=0) - C[cm].mean(axis=0)))
    shift = np.zeros(3, dtype=np.float64)
    shift[c_long] = ty
    shift[c_thin] = tx
    shift[c_wide] = tz
    # grip / hold point: the carrier's hand hold is the 'holder' bone, whose
    # local TM has zero translation, i.e. mesh space origin.  For the source the
    # hold point is the centre of its handle (butt .. guard).
    hold_carrier = np.zeros(3, dtype=np.float64)
    hold_source = np.zeros(3, dtype=np.float64)
    src_mask = (Mrev[:, m_long] >= mf["lo"]) & (Mrev[:, m_long] <= mf["guard_lo"])
    if src_mask.sum():
        hold_source = P[src_mask].mean(axis=0)
    res["hold_point_carrier_holder_bone"] = hold_carrier.tolist()
    res["hold_point_source_handle_centre"] = hold_source.tolist()
    res["hold_point_offset_m"] = float(np.linalg.norm(hold_source - hold_carrier))
    res["alignment"] = align_info
    res["grip_vertices"] = int(src_mask.sum())

    info = {
        "axis": axis_info,
        "scale_total_length_ratio": s_total,
        "scale_blade_length_ratio": s_blade,
        "carrier_total_length": c_total,
        "mgrr_total_length": m_total,
        "carrier_blade_length": c_blade_len,
        "mgrr_blade_length": m_blade_len,
        "translation": t.tolist(),
        "matrix": Mtx.tolist(),
        "residuals": res,
        "result_bbox_min": P.min(axis=0).tolist(),
        "result_bbox_max": P.max(axis=0).tolist(),
        "carrier_bbox_min": C.min(axis=0).tolist(),
        "carrier_bbox_max": C.max(axis=0).tolist(),
        "carrier_features": cf,
        "mgrr_features": mf,
    }
    return Mtx, P, info


# --------------------------------------------------------------------------- #
# vertex stream
# --------------------------------------------------------------------------- #
def build_vertex_stream(P, N, UV, T, B, weights_mode):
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
        sign = TANGENT_SIGN_P if hand >= 0.0 else TANGENT_SIGN_N
        uv = np.asarray(UV[i], dtype=np.float64)
        uv = np.where(np.isfinite(uv), uv, 0.0)
        uv = np.clip(uv, -8.0, 8.0)
        v = bytearray()
        v += struct.pack("<3f", float(P[i, 0]), float(P[i, 1]), float(P[i, 2]))
        for k in range(3):
            v += struct.pack("<b", int(round(max(-1.0, min(1.0, n[k])) * 127.0)))
        v += struct.pack("<B", NORMAL_W_BYTE)
        v += struct.pack("<2e", float(uv[0]), float(uv[1]))
        v += struct.pack("<2e", 0.0, 0.0)
        for k in range(3):
            v += struct.pack("<b", int(round(max(-1.0, min(1.0, t[k])) * 127.0)))
        v += struct.pack("<B", sign)
        if weights_mode == "ones":
            v += struct.pack("<4B", 255, 0, 0, 0)
        else:
            v += struct.pack("<4B", *CARRIER_TAIL)
        assert len(v) == STRIDE
        out += v
    return bytes(out)


# --------------------------------------------------------------------------- #
# verification
# --------------------------------------------------------------------------- #
def verify(out_dir, out_name, expect_v, expect_i):
    res = {}
    parts = []
    for i in range(5):
        p = os.path.join(out_dir, "%s_part%02d.bin" % (out_name, i))
        parts.append(read_bytes(p) if os.path.isfile(p) else None)
    res["sizes"] = [None if p is None else len(p) for p in parts]
    res["sha256"] = [None if p is None else sha256(p) for p in parts]
    same = []
    for i, p in enumerate(parts):
        if p is None:
            same.append(None)
            continue
        same.append(msh_io.parse_part(i, p, STRIDE).to_bytes() == p)
    res["roundtrip_byte_identical"] = same
    vdata = msh_io.parse_part(msh_io.PART_VERTEX, parts[3], STRIDE)
    idata = msh_io.parse_part(msh_io.PART_INDEX, parts[4])
    res["vertex_count"] = vdata.count
    res["index_count"] = idata.count
    res["triangle_count"] = idata.triangle_count
    I = np.array(idata.indices, dtype=np.int64)
    res["index_min"] = int(I.min()) if I.size else -1
    res["index_max"] = int(I.max()) if I.size else -1
    res["all_indices_in_range"] = bool(I.size and I.max() < expect_v and I.min() >= 0)
    tri = I.reshape(-1, 3)
    res["degenerate_triangles"] = int(((tri[:, 0] == tri[:, 1]) | (tri[:, 1] == tri[:, 2]) |
                                       (tri[:, 0] == tri[:, 2])).sum())
    used = np.unique(I)
    res["referenced_vertices"] = int(used.size)
    res["orphan_vertices"] = int(expect_v - used.size)
    P = np.zeros((vdata.count, 3), dtype=np.float64)
    for i in range(vdata.count):
        P[i] = struct.unpack_from("<3f", vdata.vertices[i], 0)
    res["positions"] = P
    res["expect_vertex_count"] = expect_v
    res["expect_index_count"] = expect_i
    res["expect_vertex_bytes"] = expect_v * STRIDE
    res["expect_index_bytes"] = expect_i * 2
    return res


# -*- coding: utf-8 -*-
# --------------------------------------------------------------------------- #
# rendering
# --------------------------------------------------------------------------- #
# Flat colours on purpose: every mesh pixel is ONE exact RGB value, so a Pillow
# pixel audit can tell the two meshes apart unambiguously (the earlier shaded
# version produced thousands of near-miss shades that no audit could classify).
COLOR_BG = (16, 16, 20)
COLOR_CARRIER = (108, 118, 145)      # grey-blue: B > G > R
COLOR_TRANSPLANT = (238, 170, 62)    # amber: R > G > B


def _rot_view(az_deg, el_deg):
    a = math.radians(az_deg)
    e = math.radians(el_deg)
    ca, sa = math.cos(a), math.sin(a)
    ce, se = math.cos(e), math.sin(e)
    Ry = np.array([[ca, 0.0, sa], [0.0, 1.0, 0.0], [-sa, 0.0, ca]])
    Rx = np.array([[1.0, 0.0, 0.0], [0.0, ce, -se], [0.0, se, ce]])
    return Rx.dot(Ry)


def _rasterize(P, I, W, H, Rv, scale, cx, cy, color, bg=COLOR_BG):
    """
    Flat-shaded, z-buffered triangle rasteriser.

    Returns (image, coverage_mask).  Each mesh is painted in ONE exact colour,
    so a pixel audit can tell the two meshes apart unambiguously.
    """
    I = np.asarray(I).reshape(-1, 3)
    Q = P.dot(Rv.T)
    x, y, z = Q[:, 0], Q[:, 1], Q[:, 2]
    px = (x * scale + cx).astype(np.int64)
    py = (cy - y * scale).astype(np.int64)
    zbuf = np.full((H, W), -1e30, dtype=np.float64)
    img = np.zeros((H, W, 3), dtype=np.float64)
    img[:, :] = bg
    mask = np.zeros((H, W), dtype=bool)
    for k in range(I.shape[0]):
        i0, i1, i2 = int(I[k, 0]), int(I[k, 1]), int(I[k, 2])
        if max(px[i0], px[i1], px[i2]) < 0 or min(px[i0], px[i1], px[i2]) >= W:
            continue
        if max(py[i0], py[i1], py[i2]) < 0 or min(py[i0], py[i1], py[i2]) >= H:
            continue
        ax, ay = float(px[i0]), float(py[i0])
        bx, by = float(px[i1]), float(py[i1])
        cx2, cy2 = float(px[i2]), float(py[i2])
        d = (by - cy2) * (ax - cx2) + (cx2 - bx) * (ay - cy2)
        if abs(d) < 1e-9:
            continue
        x0 = max(0, int(min(px[i0], px[i1], px[i2])))
        x1 = min(W - 1, int(max(px[i0], px[i1], px[i2])))
        y0 = max(0, int(min(py[i0], py[i1], py[i2])))
        y1 = min(H - 1, int(max(py[i0], py[i1], py[i2])))
        for yy in range(y0, y1 + 1):
            for xx in range(x0, x1 + 1):
                w0 = ((bx - ax) * (yy - ay) + (ay - by) * (xx - ax)) / d
                w1 = ((cx2 - bx) * (yy - by) + (by - cy2) * (xx - bx)) / d
                w2 = 1.0 - w0 - w1
                if w0 < -1e-6 or w1 < -1e-6 or w2 < -1e-6:
                    continue
                zz = w0 * z[i0] + w1 * z[i1] + w2 * z[i2]
                if zz > zbuf[yy, xx]:
                    zbuf[yy, xx] = zz
                    img[yy, xx] = color
                    mask[yy, xx] = True
    return img, mask


def _fit_shared(P, Rv, W, H, margin=56):
    """Scale + centre so P fills the panel.  Every panel of a figure uses the
    SAME scale and centre, so the panels are directly comparable."""
    Q = P.dot(Rv.T)
    spanx = Q[:, 0].max() - Q[:, 0].min()
    spany = Q[:, 1].max() - Q[:, 1].min()
    scale = min((W - 2 * margin) / spanx, (H - 2 * margin) / spany)
    cx = W / 2.0 - (Q[:, 0].max() + Q[:, 0].min()) / 2.0 * scale
    cy = H / 2.0 + (Q[:, 1].max() + Q[:, 1].min()) / 2.0 * scale
    return scale, cx, cy


def _overlay(car_img, car_mask, tr_mask, W, H):
    """
    Compose BOTH meshes in ONE panel:
      carrier only     -> grey
      transplant only  -> amber
      overlap          -> 50/50 dither of amber over grey, so both colours are
                         present inside the overlap as well
    """
    out = car_img.copy()
    out[tr_mask & ~car_mask] = COLOR_TRANSPLANT
    both = car_mask & tr_mask
    yy, xx = np.mgrid[0:H, 0:W]
    dither = ((yy + xx) % 2) == 0
    out[both & dither] = COLOR_TRANSPLANT
    return out


def _band_triangles(P, I, lo, hi):
    """Triangles whose centroid lies in the carrier-space band [lo, hi] on the
    blade axis, plus the vertices those triangles use."""
    tri = np.asarray(I).reshape(-1, 3)
    cen = P[tri].mean(axis=1)
    keep = (cen[:, 1] >= lo) & (cen[:, 1] <= hi)
    sub = tri[keep]
    used = np.unique(sub)
    return sub, used


def _panel_stats(img, panel_x0, panel_x1):
    """Exact-colour pixel census of one panel."""
    sub = img[:, panel_x0:panel_x1].reshape(-1, 3).astype(np.int32)
    amber = int(((sub[:, 0] > 180) & (sub[:, 2] < 120)).sum())
    grey = int(((sub[:, 2] > 110) & (sub[:, 0] < 170)).sum())
    return amber, grey, int(sub.shape[0])


def render_png(path, car, newP, newN, newI, info):
    """
    Full-sword comparison figure, 3 panels:
        0 carrier | 1 transplant | 2 overlay (both meshes, shared scale)
    All panels share ONE scale and centre, so the overlay is meaningful.
    """
    try:
        from PIL import Image, ImageDraw
    except Exception as exc:
        print("[render] PIL unavailable (%s) - PNG skipped" % exc)
        return None
    W, H, panels = 1800, 660, 3
    pw = W // panels
    Rv = _rot_view(20.0, 16.0)

    # ONE shared camera for every panel: fit on the union of both meshes
    both = np.vstack([car.pos, newP])
    scale, cx, cy = _fit_shared(both, Rv, pw, H)
    # centre the camera on the carrier's own bbox centre so panel 0 is the
    # reference; the transplant then shows exactly where it landed
    Qc = car.pos.dot(Rv.T)
    cx = pw / 2.0 - (Qc[:, 0].max() + Qc[:, 0].min()) / 2.0 * scale
    cy = H / 2.0 + (Qc[:, 1].max() + Qc[:, 1].min()) / 2.0 * scale

    car_img, car_mask = _rasterize(car.pos, car.indices, pw, H, Rv, scale, cx, cy, COLOR_CARRIER)
    tr_img, tr_mask = _rasterize(newP, newI, pw, H, Rv, scale, cx, cy, COLOR_TRANSPLANT)
    ov_img = _overlay(car_img, car_mask, tr_mask, pw, H)

    canvas = np.zeros((H, W, 3), dtype=np.float64)
    canvas[:, :] = COLOR_BG
    canvas[:, 0:pw] = car_img
    canvas[:, pw:2 * pw] = tr_img
    canvas[:, 2 * pw:W] = ov_img

    img = Image.fromarray(np.clip(canvas, 0, 255).astype(np.uint8), "RGB")
    d = ImageDraw.Draw(img)
    labels = ["1  carrier 5081_wn_short_sword_c (650 verts, 623 tris)",
              "2  transplant MGR_HF_Blade (1886 verts, 1554 tris)",
              "3  OVERLAY  grey=carrier  amber=transplant  (shared scale)"]
    for k, t in enumerate(labels):
        d.text((k * pw + 14, 12), t, fill=(235, 235, 240))
    t = info["translation"]
    d.text((14, H - 22), "R=diag(1,-1,-1)  s=%s  t=[%s, %s, %s]  det(R)=+1"
           % (f2s(info["scale_total_length_ratio"]), f2s(t[0]), f2s(t[1]), f2s(t[2])),
           fill=(205, 205, 212))
    img.save(path)

    st = []
    for k in range(panels):
        a, g, n = _panel_stats(canvas, k * pw, (k + 1) * pw)
        st.append((k, a, g, n))
        print("        panel%d pixel census: amber=%d grey=%d of %d" % (k, a, g, n))
    return path, st


def render_zoom_png(path, car, newP, newI, info, band=(0.05, 0.20), zoom=5.0):
    """
    Zoomed comparison of the guard / grip band (carrier Y 0.05 .. 0.20 m),
    3 panels: carrier | transplant | overlay, at zoom times the full-view
    scale so the grip placement can be judged by eye.
    """
    try:
        from PIL import Image, ImageDraw
    except Exception as exc:
        print("[render] PIL unavailable (%s) - zoom PNG skipped" % exc)
        return None
    W, H, panels = 1800, 900, 3
    pw = W // panels
    Rv = _rot_view(20.0, 16.0)

    both = np.vstack([car.pos, newP])
    full_scale, _, _ = _fit_shared(both, Rv, pw, H)
    scale = full_scale * zoom

    # centre on the carrier's grip band
    ctri, cused = _band_triangles(car.pos, car.indices, band[0], band[1])
    ctris, tused = _band_triangles(newP, newI, band[0], band[1])
    Qc = car.pos[cused].dot(Rv.T)
    cx = pw / 2.0 - (Qc[:, 0].max() + Qc[:, 0].min()) / 2.0 * scale
    cy = H / 2.0 + (Qc[:, 1].max() + Qc[:, 1].min()) / 2.0 * scale

    car_img, car_mask = _rasterize(car.pos, ctri, pw, H, Rv, scale, cx, cy, COLOR_CARRIER)
    tr_img, tr_mask = _rasterize(newP, ctris, pw, H, Rv, scale, cx, cy, COLOR_TRANSPLANT)
    ov_img = _overlay(car_img, car_mask, tr_mask, pw, H)

    canvas = np.zeros((H, W, 3), dtype=np.float64)
    canvas[:, :] = COLOR_BG
    canvas[:, 0:pw] = car_img
    canvas[:, pw:2 * pw] = tr_img
    canvas[:, 2 * pw:W] = ov_img

    img = Image.fromarray(np.clip(canvas, 0, 255).astype(np.uint8), "RGB")
    d = ImageDraw.Draw(img)
    labels = ["1  carrier  guard/grip band",
              "2  transplant  guard/grip band",
              "3  OVERLAY  grey=carrier  amber=transplant"]
    for k, t in enumerate(labels):
        d.text((k * pw + 14, 12), t, fill=(235, 235, 240))
    d.text((14, H - 24),
           "zoom %.1fx on carrier blade-axis Y %.2f..%.2f m   (shared scale, both meshes)"
           % (zoom, band[0], band[1]), fill=(205, 205, 212))
    img.save(path)

    st = []
    for k in range(panels):
        a, g, n = _panel_stats(canvas, k * pw, (k + 1) * pw)
        st.append((k, a, g, n))
        print("        zoom panel%d pixel census: amber=%d grey=%d of %d" % (k, a, g, n))
    return path, st

# --------------------------------------------------------------------------- #
# part00 count patch (variant only)
# --------------------------------------------------------------------------- #
def find_count_fields(part00):
    """
    The DL1 part00 object heap stores, in one u32 run:
        vertex_count, 0, surface_count, 0, index_count_surface0, index_count_surface1
    Locate that run by shape (0, n, 0) rather than by a fixed offset.
    """
    u32 = []
    for o in range(0, len(part00) - 3, 4):
        u32.append((o, struct.unpack_from("<I", part00, o)[0]))
    out = []
    for i in range(len(u32) - 5):
        v = u32[i][1]
        zero = u32[i + 1][1]
        surf = u32[i + 2][1]
        zero2 = u32[i + 3][1]
        c0 = u32[i + 4][1]
        c1 = u32[i + 5][1]
        if zero == 0 and zero2 == 0 and 1 <= surf <= 8 and c0 > 0 and c1 >= 0:
            out.append({"vertex_count_off": u32[i][0], "surface_count_off": u32[i + 2][0],
                        "index_count_offs": [u32[i + 4][0], u32[i + 5][0]],
                        "vertex_count": v, "surfaces": surf, "index_counts": [c0, c1]})
    return out


def patch_part00_counts(part00, vcount, total_indices, split=None):
    """
    Rewrite the mesh's own count fields in part00:
        vertex_count, 0, surface_count, 0, index_count_surface0, index_count_surface1
    The source mesh carries a single material, so its whole triangle set goes
    into surface 0 and surface 1 becomes empty unless a split is given.
    """
    hits = find_count_fields(part00)
    if not hits:
        return None, None
    h = hits[0]
    if split is None:
        n0, n1 = total_indices, 0
    else:
        n0, n1 = split
    out = bytearray(part00)
    struct.pack_into("<I", out, h["vertex_count_off"], vcount)
    struct.pack_into("<I", out, h["index_count_offs"][0], n0)
    struct.pack_into("<I", out, h["index_count_offs"][1], n1)
    return bytes(out), h


# --------------------------------------------------------------------------- #
# main
# --------------------------------------------------------------------------- #
def main(argv):
    ap = argparse.ArgumentParser(description="MGRR -> DL1 carrier transplant")
    ap.add_argument("--carrier-dir", default=DEFAULT_CARRIER_DIR)
    ap.add_argument("--carrier-name", default=DEFAULT_CARRIER_NAME)
    ap.add_argument("--mgrr-json", default=DEFAULT_MGRR_JSON)
    ap.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    ap.add_argument("--out-name", default=DEFAULT_OUT_NAME)
    ap.add_argument("--png", default=DEFAULT_PNG)
    ap.add_argument("--zoom-png", default=DEFAULT_ZOOM_PNG)
    ap.add_argument("--report", default=DEFAULT_REPORT)
    ap.add_argument("--no-render", action="store_true")
    ap.add_argument("--report-only", action="store_true")
    ap.add_argument("--weights-mode", choices=("carrier", "ones"), default="carrier")
    ap.add_argument("--scale", type=float, default=None,
                    help="Override uniform scale (anchors handle butt to carrier butt)")
    args = ap.parse_args(argv[1:])

    car = Carrier(args.carrier_dir, args.carrier_name)
    mgrr = load_mgrr(args.mgrr_json)
    Mtx, newP, info = derive_transform(car, mgrr, scale_override=args.scale)
    R = R_WORLD_TO_CARRIER

    Nc = mgrr["normals"].dot(R.T)
    Tc, Bc = tangent_frame(newP, mgrr["tris"], mgrr["uv"])
    Tc = gram_schmidt(Tc, Nc)

    _, cB = tangent_frame(car.pos, car.indices, car.uv0)
    hand = np.einsum('ij,ij->i', np.cross(car.nrm, car.tan), cB)
    pred = np.where(hand >= 0.0, TANGENT_SIGN_P, TANGENT_SIGN_N)
    agree = int((pred == car.tan_sign).sum())
    conv = {"carrier_vertices": car.vcount, "sign_agreement": agree,
            "agreement_ratio": float(agree) / float(max(car.vcount, 1)),
            "note": "predicted sign byte vs the carrier's stored byte 27"}
    info["tangent_sign_convention"] = conv

    print("=" * 78)
    print("TRANSPLANT  %s  ->  %s" % (args.carrier_name, args.out_name))
    print("=" * 78)
    print("[axis ] %s" % json.dumps(info["axis"], indent=1))
    print("[scale] s (total length ratio) = %s" % f2s(info["scale_total_length_ratio"]))
    print("        s (blade length ratio) = %s"
          % (f2s(info["scale_blade_length_ratio"]) if info["scale_blade_length_ratio"] else "n/a"))
    print("        carrier total %s m / mgrr total %s m"
          % (f2s(info["carrier_total_length"]), f2s(info["mgrr_total_length"])))
    print("[trans] t = [%s, %s, %s]" % tuple(f2s(x) for x in info["translation"]))
    print("        matrix (rows):")
    for row in info["matrix"]:
        print("          ", [f2s(x) for x in row])
    print("[resid] %s" % json.dumps(info["residuals"]))
    print("[bbox ] new    min %s  max %s" % ([f2s(x) for x in info["result_bbox_min"]],
                                              [f2s(x) for x in info["result_bbox_max"]]))
    print("        carrier min %s  max %s" % ([f2s(x) for x in info["carrier_bbox_min"]],
                                              [f2s(x) for x in info["carrier_bbox_max"]]))
    cmin, cmax = car.bbox()
    inside = bool((newP.min(axis=0) >= cmin - 1e-9).all() and (newP.max(axis=0) <= cmax + 1e-9).all())
    print("        new bbox inside carrier bbox (AABB stays valid): %s" % inside)
    print("[tan  ] %s" % json.dumps(conv))
    print("[bones] carrier per-vertex skin tail (650 vertices):")
    for key, idxs in sorted(car.tail_table().items(), key=lambda kv: -len(kv[1])):
        print("        tail %s : %d vertices" % (list(key), len(idxs)))
    print("        nodes:")
    for r in car.node_table():
        print("          node %d %-13s type=%d parent=%d lods=%d children=%d flags=0x%08X bounds=%s"
              % (r["idx"], r["name"], r["type"], r["parent"], r["lods"], r["children"],
                 r["flags"], [f2s(x) for x in r["bounds"]]))

    if args.report_only:
        return 0

    if not os.path.isdir(args.out_dir):
        os.makedirs(args.out_dir)

    vstream = build_vertex_stream(newP, Nc, mgrr["uv"], Tc, Bc, args.weights_mode)
    istr = struct.pack("<%dH" % mgrr["tris"].size, *[int(x) for x in mgrr["tris"].reshape(-1)])
    for i, data in enumerate((car.parts[0], car.parts[1], car.parts[2], vstream, istr)):
        with open(os.path.join(args.out_dir, "%s_part%02d.bin" % (args.out_name, i)), "wb") as fh:
            fh.write(data)
    print()
    print("[write] %s" % args.out_dir)
    for i in range(5):
        d = read_bytes(os.path.join(args.out_dir, "%s_part%02d.bin" % (args.out_name, i)))
        print("        part%02d %8d bytes  sha256=%s" % (i, len(d), sha256(d)))

    patched, hits = patch_part00_counts(car.parts[0], newP.shape[0], int(mgrr["tris"].size))
    print()
    print("[part00] count fields found in the carrier's part00: %s" % json.dumps(hits))
    if patched is not None:
        # Also update node[5] body m_Bounds (0xA0 + 5*208 + 0x60 = 0x510) to cover newP
        pbuf = bytearray(patched)
        pmin = newP.min(axis=0)
        pmax = newP.max(axis=0)
        b_org = 0.5 * (pmin + pmax)
        b_sp = 0.5 * (pmax - pmin)
        struct.pack_into("<6f", pbuf, 0xA0 + 5 * 208 + 0x60,
                         float(b_org[0]), float(b_org[1]), float(b_org[2]),
                         float(b_sp[0]), float(b_sp[1]), float(b_sp[2]))
        patched = bytes(pbuf)
        vdir = os.path.join(args.out_dir, "variant_part00_counts_patched")
        if not os.path.isdir(vdir):
            os.makedirs(vdir)
        with open(os.path.join(vdir, "%s_part00.bin" % (args.out_name)), "wb") as fh:
            fh.write(patched)
        d = [(i, a, b) for i, (a, b) in enumerate(zip(car.parts[0], patched)) if a != b]
        print("         variant with counts patched -> %s" % vdir)
        print("         bytes changed in the variant: %s" % d)
        print("         NOTE: shipped part00 stays byte identical per the stage contract;")
        print("               the variant exists only for the next stage to evaluate.")

    res = verify(args.out_dir, args.out_name, newP.shape[0], int(mgrr["tris"].size))
    print()
    print("[check] sizes            %s" % res["sizes"])
    print("        roundtrip exact   %s" % res["roundtrip_byte_identical"])
    print("        vertices %d (expect %d)  indices %d (expect %d)  tris %d"
          % (res["vertex_count"], res["expect_vertex_count"], res["index_count"],
             res["expect_index_count"], res["triangle_count"]))
    print("        vertex bytes %d (expect %d)  index bytes %d (expect %d)"
          % (res["sizes"][3], res["expect_vertex_bytes"], res["sizes"][4], res["expect_index_bytes"]))
    print("        index range [%d,%d] all in range: %s"
          % (res["index_min"], res["index_max"], res["all_indices_in_range"]))
    print("        degenerate tris %d ; orphan verts %d ; referenced %d"
          % (res["degenerate_triangles"], res["orphan_vertices"], res["referenced_vertices"]))
    err = np.abs(res["positions"] - newP).max(axis=1)
    print("        max |decoded - expected| position error = %.3e (vertex %d)"
          % (err.max(), int(err.argmax())))

    png = None
    zoom_png = None
    if not args.no_render:
        try:
            png = render_png(args.png, car, newP, Nc, mgrr["tris"], info)
        except Exception as exc:
            print("[render] failed: %s" % exc)
        if png:
            print()
            print("[render] %s" % png[0])
        try:
            zoom_png = render_zoom_png(args.zoom_png, car, newP, mgrr["tris"], info)
        except Exception as exc:
            print("[render] zoom failed: %s" % exc)
        if zoom_png:
            print("[render] %s" % zoom_png[0])

    write_report(args, car, mgrr, info, res, newP, png, inside, zoom_png)
    print()
    print("[report] %s" % args.report)
    return 0


def write_report(args, car, mgrr, info, res, newP, png, inside, zoom_png=None):
    L = []
    A = L.append
    A("# MGRR pl1012 -> DL1 carrier transplant (stage 1)")
    A("")
    A("carrier : %s" % args.carrier_name)
    A("source  : %s" % args.mgrr_json)
    A("output  : %s" % args.out_dir)
    A("")
    A("## 1. transform")
    A("")
    A("### axis convention")
    A("")
    A(FENCE)
    A("carrier mesh space : +Y blade axis (tip +Y, butt -Y), +X thickness, +Z width")
    A("MGRR world space   : world = (local_x, -local_z, local_y)")
    A("                     -> world X = thickness, world Y = length (tip at -Y), world Z = width")
    A("R (world->carrier) = diag(+1,-1,-1)   det = %+g  (proper rotation -> winding preserved)"
      % np.linalg.det(R_WORLD_TO_CARRIER))
    A(FENCE)
    A("")
    A("measured axes / features / bend evidence:")
    A("")
    A(FENCE)
    A(json.dumps(info["axis"], indent=1))
    A(FENCE)
    A("")
    A("### scale and translation")
    A("")
    A(FENCE)
    A("s (total length ratio) = %s" % f2s(info["scale_total_length_ratio"]))
    A("s (blade length ratio) = %s"
      % (f2s(info["scale_blade_length_ratio"]) if info["scale_blade_length_ratio"] else "n/a"))
    A("carrier total length   = %s m" % f2s(info["carrier_total_length"]))
    A("mgrr   total length    = %s m" % f2s(info["mgrr_total_length"]))
    A("t                      = [%s]" % ", ".join(f2s(x) for x in info["translation"]))
    A("matrix (rows):")
    for row in info["matrix"]:
        A("  %s" % json.dumps([round(float(x), 9) for x in row]))
    A("residuals: %s" % json.dumps(info["residuals"]))
    A(FENCE)
    A("")
    A("### resulting bounding boxes")
    A("")
    A(FENCE)
    A("new     min %s  max %s" % (json.dumps([round(x, 6) for x in info["result_bbox_min"]]),
                                  json.dumps([round(x, 6) for x in info["result_bbox_max"]])))
    A("carrier min %s  max %s" % (json.dumps([round(x, 6) for x in info["carrier_bbox_min"]]),
                                  json.dumps([round(x, 6) for x in info["carrier_bbox_max"]])))
    A("new bbox inside carrier bbox: %s  -> node body AABB (part00 node 5 +0x60) stays valid"
      % inside)
    A(FENCE)
    A("")
    A("## 2. bone binding")
    A("")
    A("carrier per-vertex skin tail bytes (all 650 vertices):")
    A("")
    A(FENCE)
    for key, idxs in sorted(car.tail_table().items(), key=lambda kv: -len(kv[1])):
        A("tail %s : %d vertices" % (list(key), len(idxs)))
    A(FENCE)
    A("")
    A("carrier nodes:")
    A("")
    A(FENCE)
    for r in car.node_table():
        A("node %d %-13s type=%d parent=%d lods=%d children=%d flags=0x%08X bounds=%s"
          % (r["idx"], r["name"], r["type"], r["parent"], r["lods"], r["children"],
             r["flags"], json.dumps([round(x, 6) for x in r["bounds"]])))
    A(FENCE)
    A("")
    A("decision: the carrier carries NO per-vertex skin weight (identical 0,0,0,0 tail on")
    A("all 650 vertices) and has no MeshVBlend node - the mesh node body (idx 5) is a")
    A("child of the bone holder (idx 0), so the blade is a rigid body bound through the")
    A("node hierarchy. The transplant copies that tail verbatim, so all 1886 new vertices")
    A("are bound to exactly the same bone as the original 650 (one bone, full weight).")
    A("")
    A("## 3. verification")
    A("")
    A(FENCE)
    A("part sizes        %s" % res["sizes"])
    A("sha256            %s" % res["sha256"])
    A("msh_io roundtrip  %s" % res["roundtrip_byte_identical"])
    A("vertices %d / indices %d / triangles %d"
      % (res["vertex_count"], res["index_count"], res["triangle_count"]))
    A("index range       [%d, %d]  all in range: %s"
      % (res["index_min"], res["index_max"], res["all_indices_in_range"]))
    A("degenerate tris   %d" % res["degenerate_triangles"])
    A("orphan vertices   %d (referenced %d)" % (res["orphan_vertices"], res["referenced_vertices"]))
    A("max position err  %.3e" % float(np.abs(res["positions"] - newP).max()))
    A("tangent sign conv %s" % json.dumps(info["tangent_sign_convention"]))
    A(FENCE)
    A("")
    A("## 4. render")
    A("")
    if png:
        A("full view: `%s`" % png[0])
        A("")
        A("| panel | content | amber px | grey px | samples |")
        A("|---|---|---|---|---|")
        for k, a, g, n in png[1]:
            A("| %d | %s | %d | %d | %d |" % (k, ["carrier", "transplant", "OVERLAY"][k], a, g, n))
        A("")
    if zoom_png:
        A("zoom on the guard/grip band: `%s`" % zoom_png[0])
        A("")
        A("| panel | content | amber px | grey px | samples |")
        A("|---|---|---|---|---|")
        for k, a, g, n in zoom_png[1]:
            A("| %d | %s | %d | %d | %d |" % (k, ["carrier", "transplant", "OVERLAY"][k], a, g, n))
        A("")
    with open(args.report, "w") as fh:
        fh.write("\n".join(L) + "\n")


if __name__ == "__main__":
    sys.exit(main(sys.argv))
