#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Bake authentic DMC5 3D Stylish Rank emblems (UI/Mesh/ui1014/SRT3_{D,C,B,A,S,SS,SSS}.mesh.1808282334)
into two aligned 1024x512 (4x2 grid of 256x256 cells) Premultiplied RGBA8 texture atlases:
  - ui_style_emblem_frame.png (Slot 27): Dark glass backing + sculpted 3D bevel metallic/crystal frame
  - ui_style_emblem_fill.png  (Slot 28): Vivid liquid-flame inner fill (1:1 aligned to frame for vertical fill clipping)
Also derives:
  - ui_style_words.png        (Slot 26): Premul-clamped ui1014_IAM.png (1024x1024)
"""

from __future__ import annotations

import json
import math
from pathlib import Path
from typing import Any, Dict, List, Tuple

import numpy as np
from PIL import Image

RANKS = ["D", "C", "B", "A", "S", "SS", "SSS"]
CELL_PX = 256
ATLAS_W = CELL_PX * 4  # 1024
ATLAS_H = CELL_PX * 2  # 512
SSAA = 2  # 2x2 supersampling (512x512 per cell -> Lanczos down to 256x256)

# Colors faithfully grounded in SRT3_{D..SSS}.mdf2.10 (FakeSpecular, AfterChangeColor, FlameColor)
# B and A share identical MDF2 base values in DMC5 (differentiated in-game by blue-cyan vs ice-indigo lighting),
# so we keep A slightly crisper sky-electric blue while keeping S/SS/SSS fiery gold->amber->crimson.
RANK_PALETTES: Dict[str, Dict[str, Tuple[float, float, float]]] = {
    "D": {
        "frame_dark": (0.14, 0.19, 0.27),
        "frame_mid":  (0.46, 0.56, 0.68),
        "frame_spec": (0.624, 0.925, 1.000),
        "frame_rim":  (0.55, 0.78, 0.96),
        "fill_bot":   (0.22, 0.36, 0.68),
        "fill_mid":   (0.376, 0.549, 0.890),
        "fill_top":   (0.62, 0.76, 0.98),
        "fill_flame": (0.549, 0.667, 0.902),
    },
    "C": {
        "frame_dark": (0.12, 0.22, 0.30),
        "frame_mid":  (0.42, 0.64, 0.78),
        "frame_spec": (0.624, 0.988, 1.000),
        "frame_rim":  (0.48, 0.86, 1.00),
        "fill_bot":   (0.18, 0.44, 0.86),
        "fill_mid":   (0.400, 0.604, 1.000),
        "fill_top":   (0.76, 0.88, 1.00),
        "fill_flame": (0.718, 0.788, 0.922),
    },
    "B": {
        "frame_dark": (0.10, 0.20, 0.34),
        "frame_mid":  (0.28, 0.52, 0.82),
        "frame_spec": (0.624, 0.957, 1.000),
        "frame_rim":  (0.36, 0.74, 1.00),
        "fill_bot":   (0.020, 0.200, 0.720),
        "fill_mid":   (0.080, 0.350, 0.920),
        "fill_top":   (0.400, 0.640, 1.000),
        "fill_flame": (0.310, 0.486, 0.933),
    },
    "A": {
        "frame_dark": (0.11, 0.24, 0.32),
        "frame_mid":  (0.30, 0.62, 0.78),
        "frame_spec": (0.624, 0.988, 1.000),
        "frame_rim":  (0.44, 0.92, 1.00),
        "fill_bot":   (0.04, 0.26, 0.86),
        "fill_mid":   (0.14, 0.46, 0.98),
        "fill_top":   (0.56, 0.84, 1.00),
        "fill_flame": (0.42, 0.70, 1.00),
    },
    "S": {
        "frame_dark": (0.28, 0.16, 0.04),
        "frame_mid":  (0.76, 0.52, 0.14),
        "frame_spec": (1.000, 0.820, 0.320),
        "frame_rim":  (1.000, 0.686, 0.051),
        "fill_bot":   (0.68, 0.36, 0.02),
        "fill_mid":   (0.92, 0.64, 0.04),
        "fill_top":   (1.00, 0.90, 0.52),
        "fill_flame": (1.000, 0.808, 0.471),
    },
    "SS": {
        "frame_dark": (0.32, 0.14, 0.03),
        "frame_mid":  (0.84, 0.48, 0.08),
        "frame_spec": (1.000, 0.780, 0.240),
        "frame_rim":  (1.000, 0.667, 0.000),
        "fill_bot":   (0.78, 0.28, 0.02),
        "fill_mid":   (0.98, 0.54, 0.04),
        "fill_top":   (1.00, 0.86, 0.44),
        "fill_flame": (1.000, 0.812, 0.482),
    },
    "SSS": {
        "frame_dark": (0.36, 0.10, 0.03),
        "frame_mid":  (0.92, 0.42, 0.08),
        "frame_spec": (1.000, 0.740, 0.280),
        "frame_rim":  (1.000, 0.460, 0.060),
        "fill_bot":   (0.78, 0.10, 0.02),
        "fill_mid":   (0.973, 0.345, 0.031),
        "fill_top":   (1.00, 0.78, 0.42),
        "fill_flame": (1.000, 0.663, 0.490),
    },
}


def clamp_premul(arr: np.ndarray) -> Tuple[np.ndarray, int]:
    out = arr.copy()
    a = out[:, :, 3:4]
    cnt = int((out[:, :, :3] > a).sum())
    out[:, :, :3] = np.minimum(out[:, :, :3], a)
    return out, cnt


def _bilerp_sample(img: np.ndarray, u: np.ndarray, v: np.ndarray, wrap: bool = False) -> np.ndarray:
    h, w = img.shape[:2]
    if wrap:
        x = np.mod(u, 1.0) * (w - 1)
        y = np.mod(v, 1.0) * (h - 1)
    else:
        x = np.clip(u, 0.0, 1.0) * (w - 1)
        y = np.clip(v, 0.0, 1.0) * (h - 1)
    x0 = np.floor(x).astype(np.int32)
    y0 = np.floor(y).astype(np.int32)
    x1 = np.minimum(x0 + 1, w - 1)
    y1 = np.minimum(y0 + 1, h - 1)
    fx = (x - x0)[..., None]
    fy = (y - y0)[..., None]
    return (
        img[y0, x0] * (1 - fx) * (1 - fy)
        + img[y0, x1] * fx * (1 - fy)
        + img[y1, x0] * (1 - fx) * fy
        + img[y1, x1] * fx * fy
    )


def _rasterize_submesh(
    pos: np.ndarray,
    nrm: np.ndarray,
    uv: np.ndarray,
    tris: np.ndarray,
    cx: float,
    cz: float,
    scale: float,
    res: int,
    flip_x: bool = False,
    flip_z: bool = False,
    cull_back: bool = False,
) -> Dict[str, np.ndarray]:
    """Orthographic software rasterizer looking from +Y towards -Y (XZ front plane)."""
    zbuf = np.full((res, res), -1e9, dtype=np.float32)
    nbuf = np.zeros((res, res, 3), dtype=np.float32)
    uvbuf = np.zeros((res, res, 2), dtype=np.float32)
    mask = np.zeros((res, res), dtype=bool)
    posbuf = np.zeros((res, res, 3), dtype=np.float32)

    px_x = (pos[:, 0] - cx) * scale * (-1.0 if flip_x else 1.0) + (res * 0.5)
    # Image Y grows downward; mesh +Z is UP
    px_y = (pos[:, 2] - cz) * scale * (1.0 if flip_z else -1.0) + (res * 0.5)
    depth = pos[:, 1].astype(np.float32)

    sx = -1.0 if flip_x else 1.0
    sz = -1.0 if flip_z else 1.0
    n_adj = np.stack([nrm[:, 0] * sx, nrm[:, 1], nrm[:, 2] * sz], axis=1).astype(np.float32)

    for tri in tris:
        i0, i1, i2 = int(tri[0]), int(tri[1]), int(tri[2])
        x0, y0, d0 = float(px_x[i0]), float(px_y[i0]), float(depth[i0])
        x1, y1, d1 = float(px_x[i1]), float(px_y[i1]), float(depth[i1])
        x2, y2, d2 = float(px_x[i2]), float(px_y[i2]), float(depth[i2])

        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(area) < 1e-6:
            continue
        if cull_back:
            avg_ny = float(n_adj[i0, 1] + n_adj[i1, 1] + n_adj[i2, 1]) / 3.0
            if avg_ny < -0.15:
                continue

        minx = max(0, int(math.floor(min(x0, x1, x2))))
        maxx = min(res - 1, int(math.ceil(max(x0, x1, x2))))
        miny = max(0, int(math.floor(min(y0, y1, y2))))
        maxy = min(res - 1, int(math.ceil(max(y0, y1, y2))))
        if minx > maxx or miny > maxy:
            continue

        xs = np.arange(minx, maxx + 1, dtype=np.float32) + 0.5
        ys = np.arange(miny, maxy + 1, dtype=np.float32) + 0.5
        gx, gy = np.meshgrid(xs, ys)

        inv_a = 1.0 / area
        w0 = ((x1 - gx) * (y2 - gy) - (x2 - gx) * (y1 - gy)) * inv_a
        w1 = ((x2 - gx) * (y0 - gy) - (x0 - gx) * (y2 - gy)) * inv_a
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -1e-4) & (w1 >= -1e-4) & (w2 >= -1e-4)
        if not np.any(inside):
            continue

        zd = w0 * d0 + w1 * d1 + w2 * d2
        sub_z = zbuf[miny : maxy + 1, minx : maxx + 1]
        hit = inside & (zd > sub_z)
        if not np.any(hit):
            continue

        sub_z[hit] = zd[hit]
        mask[miny : maxy + 1, minx : maxx + 1][hit] = True

        n_interp = (
            w0[..., None] * n_adj[i0]
            + w1[..., None] * n_adj[i1]
            + w2[..., None] * n_adj[i2]
        )
        nl = np.maximum(np.linalg.norm(n_interp, axis=-1, keepdims=True), 1e-6)
        n_interp /= nl
        nbuf[miny : maxy + 1, minx : maxx + 1][hit] = n_interp[hit]

        uv_interp = w0[..., None] * uv[i0] + w1[..., None] * uv[i1] + w2[..., None] * uv[i2]
        uvbuf[miny : maxy + 1, minx : maxx + 1][hit] = uv_interp[hit]

        p_interp = w0[..., None] * pos[i0] + w1[..., None] * pos[i1] + w2[..., None] * pos[i2]
        posbuf[miny : maxy + 1, minx : maxx + 1][hit] = p_interp[hit]

    return {"mask": mask, "depth": zbuf, "nrm": nbuf, "uv": uvbuf, "pos": posbuf}


def _normalize_dir(v: Tuple[float, float, float]) -> np.ndarray:
    a = np.array(v, dtype=np.float32)
    return a / np.linalg.norm(a)


def _shade_frame(
    r_frame: Dict[str, np.ndarray],
    r_fill: Dict[str, np.ndarray],
    pal: Dict[str, Tuple[float, float, float]],
    noise_tex: np.ndarray,
    gage_tex: np.ndarray,
) -> np.ndarray:
    res = r_frame["mask"].shape[0]
    rgba = np.zeros((res, res, 4), dtype=np.float32)

    L1 = _normalize_dir((-0.42, 0.72, 0.55))
    L2 = _normalize_dir((0.55, 0.58, -0.58))
    V = np.array([0.0, 1.0, 0.0], dtype=np.float32)
    H1 = _normalize_dir(tuple(L1 + V))
    H2 = _normalize_dir(tuple(L2 + V))

    c_dark = np.array(pal["frame_dark"], dtype=np.float32)
    c_mid = np.array(pal["frame_mid"], dtype=np.float32)
    c_spec = np.array(pal["frame_spec"], dtype=np.float32)
    c_rim = np.array(pal["frame_rim"], dtype=np.float32)

    # 1) Dark translucent glass backing inside sub[1] so empty rank looks authentic & readable
    fm = r_fill["mask"]
    if np.any(fm):
        ys, xs = np.where(fm)
        ny = (ys.astype(np.float32) - ys.min()) / max(1.0, float(ys.max() - ys.min()))
        uv_f = r_fill["uv"][fm]
        n_s = _bilerp_sample(noise_tex, uv_f[:, 0] * 1.4, uv_f[:, 1] * 1.4, wrap=True)[..., 0]
        # Subtle dark brushed glass gradient
        back_col = c_dark[None, :] * (0.48 + 0.36 * (1.0 - ny[:, None])) + c_mid[None, :] * (0.10 + 0.10 * n_s[:, None])
        rgba[fm, :3] = np.clip(back_col, 0.0, 1.0)
        rgba[fm, 3] = 0.84

    # 2) Sculpted 3D metallic/crystal bezel frame (sub[0]) composited on top
    m = r_frame["mask"]
    if np.any(m):
        # For bevel frames that overlap fill pixels slightly behind the front plane,
        # keep frame only where it is in front of OR not covered by fill, so the liquid-flame
        # fill window stays completely open and unobstructed!
        # Wait: sub[1] sits cleanly in the recessed groove at y = min(pos_y). Let's check
        # with frame drawn everywhere, then later fill is composited ON TOP using sub[1] mask.
        n = r_frame["nrm"][m].copy()
        # Keep double-sided / grazing bevel normals facing viewer gently
        n[:, 1] = np.abs(n[:, 1])
        nl = np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6)
        n /= nl

        uv_m = r_frame["uv"][m]
        gage = _bilerp_sample(gage_tex, uv_m[:, 0] * 1.2, uv_m[:, 1] * 1.2, wrap=True)
        noise = _bilerp_sample(noise_tex, uv_m[:, 0] * 1.6, uv_m[:, 1] * 1.6, wrap=True)[..., 0]
        grain = 0.72 + 0.38 * gage[..., 0]

        ndotl1 = np.clip(n @ L1, 0.0, 1.0)
        ndotl2 = np.clip(n @ L2, 0.0, 1.0)
        spec1 = np.power(np.clip(n @ H1, 0.0, 1.0), 28.0)
        spec2 = np.power(np.clip(n @ H2, 0.0, 1.0), 42.0) * 0.55
        fres = np.power(np.clip(1.0 - np.abs(n[:, 1]), 0.0, 1.0), 1.8)

        # Combine dark core bevel, metallic sheen, crisp sharp specular & rim edge glow
        col = (
            c_dark[None, :] * (0.42 + 0.35 * (1.0 - ndotl1[:, None]))
            + c_mid[None, :] * (0.45 * ndotl1[:, None] + 0.25 * ndotl2[:, None]) * grain[:, None]
            + c_rim[None, :] * (0.72 * fres[:, None] * (0.65 + 0.35 * noise[:, None]))
            + c_spec[None, :] * ((spec1 * 1.15 + spec2)[:, None])
        )
        # Subtle bright outer bevel rim catch-light
        col += np.array([0.92, 0.96, 1.0], dtype=np.float32)[None, :] * (spec1[:, None] ** 2) * 0.45
        rgba[m, :3] = np.clip(col, 0.0, 1.0)
        rgba[m, 3] = 1.0

    # Convert to premultiplied straight RGB * A
    rgba[:, :, :3] *= rgba[:, :, 3:4]
    return np.clip(rgba * 255.0 + 0.5, 0.0, 255.0).astype(np.uint8)


def _shade_fill(
    r_fill: Dict[str, np.ndarray],
    pal: Dict[str, Tuple[float, float, float]],
    noise_tex: np.ndarray,
    grad_tex: np.ndarray,
) -> Tuple[np.ndarray, Tuple[int, int]]:
    res = r_fill["mask"].shape[0]
    rgba = np.zeros((res, res, 4), dtype=np.float32)
    fm = r_fill["mask"]
    if not np.any(fm):
        return np.zeros((res, res, 4), dtype=np.uint8), (0, res)

    ys, xs = np.where(fm)
    y0, y1 = int(ys.min()), int(ys.max()) + 1
    # Vertical normalized coordinate: 0 = top, 1 = bottom
    t_v = np.clip((ys.astype(np.float32) - y0) / max(1.0, float(y1 - y0 - 1)), 0.0, 1.0)
    t_x = np.clip((xs.astype(np.float32) - xs.min()) / max(1.0, float(xs.max() - xs.min())), 0.0, 1.0)

    c_bot = np.array(pal["fill_bot"], dtype=np.float32)
    c_mid = np.array(pal["fill_mid"], dtype=np.float32)
    c_top = np.array(pal["fill_top"], dtype=np.float32)
    c_flm = np.array(pal["fill_flame"], dtype=np.float32)

    uv_f = r_fill["uv"][fm]
    n1 = _bilerp_sample(noise_tex, uv_f[:, 0] * 1.8 + 0.13, uv_f[:, 1] * 1.8 + 0.07, wrap=True)[..., 0]
    n2 = _bilerp_sample(noise_tex, uv_f[:, 0] * 3.1 + 0.41, uv_f[:, 1] * 3.1 + 0.29, wrap=True)[..., 0]
    turbulence = np.clip(0.6 * n1 + 0.4 * n2, 0.0, 1.0)
    grad_luma = _bilerp_sample(grad_tex, np.full_like(t_v, 0.5), 1.0 - t_v, wrap=False)[..., 0]

    # Smooth 3-stop vertical gradient (top brightest hot -> mid saturated -> bottom deep)
    base = np.where(
        (t_v < 0.48)[:, None],
        c_top[None, :] * (1.0 - t_v[:, None] / 0.48) + c_mid[None, :] * (t_v[:, None] / 0.48),
        c_mid[None, :] * (1.0 - (t_v[:, None] - 0.48) / 0.52) + c_bot[None, :] * ((t_v[:, None] - 0.48) / 0.52),
    )

    # Diagonal liquid-flame energy veins matching DMC5 shader feel
    ridge = np.clip(1.0 - np.abs(turbulence - 0.52) * 3.6, 0.0, 1.0)
    col = (
        base * (0.76 + 0.34 * turbulence[:, None] + 0.16 * grad_luma[:, None])
        + c_flm[None, :] * (ridge[:, None] * 0.45)
        + np.array([1.0, 0.98, 0.94], dtype=np.float32)[None, :] * (np.power(ridge, 3.0)[:, None] * 0.22 * (1.0 - 0.5 * t_v[:, None]))
    )
    # Subtle inner edge darkening from 3D normal curvature
    n = r_fill["nrm"][fm]
    face_lit = 0.85 + 0.20 * np.clip(np.abs(n[:, 1]), 0.0, 1.0)
    col *= face_lit[:, None]

    # Apply subtle inner crisp edge highlight near left/right strokes
    rgba[fm, :3] = np.clip(col, 0.0, 1.0)
    rgba[fm, 3] = 1.0
    # Premultiplied alpha (already a=1 on opaque pixels)
    return np.clip(rgba * 255.0 + 0.5, 0.0, 255.0).astype(np.uint8), (y0, y1)


def _pad_alpha_glow(frame_rgba: np.ndarray, pal: Dict[str, Tuple[float, float, float]]) -> np.ndarray:
    """Add a crisp subtle outer silhouette drop-rim / dark contour so emblems pop cleanly on bright DL1 daytime skies."""
    # Simple numpy 3x3 max-alpha dilation for subtle dark contour behind emblem
    a = frame_rgba[:, :, 3].astype(np.float32) / 255.0
    dil = a.copy()
    for dy in (-2, -1, 0, 1, 2):
        for dx in (-2, -1, 0, 1, 2):
            if dx * dx + dy * dy > 5:
                continue
            shifted = np.roll(np.roll(a, dy, axis=0), dx, axis=1)
            if dy > 0:
                shifted[:dy, :] = 0.0
            elif dy < 0:
                shifted[dy:, :] = 0.0
            if dx > 0:
                shifted[:, :dx] = 0.0
            elif dx < 0:
                shifted[:, dx:] = 0.0
            dil = np.maximum(dil, shifted)

    # Dark outline halo under existing premultiplied frame pixels
    halo_a = np.clip((dil - a) * 0.72, 0.0, 1.0)
    out = frame_rgba.astype(np.float32) / 255.0
    # Under-composite dark ink (RGB=0.02,0.03,0.06)
    ink = np.array([0.02, 0.03, 0.06], dtype=np.float32)
    out_rgb = out[:, :, :3] + (1.0 - out[:, :, 3:4]) * (ink[None, None, :] * halo_a[:, :, None])
    out_a = out[:, :, 3] + (1.0 - out[:, :, 3]) * halo_a
    res = np.zeros_like(out)
    res[:, :, :3] = np.clip(out_rgb, 0.0, 1.0)
    res[:, :, 3] = np.clip(out_a, 0.0, 1.0)
    return np.clip(res * 255.0 + 0.5, 0.0, 255.0).astype(np.uint8)


def bake_style_atlases(repo_root: Path) -> Dict[str, Any]:
    tex_dir = repo_root / "build" / "dmc5_vfx" / "textures"
    mesh_dir = repo_root / "build" / "dmc5_vfx" / "raw_style" / "meshes"

    # 1. Derive Slot 26: ui_style_words.png (1024x1024 Premultiplied RGBA8)
    words_src = np.array(Image.open(tex_dir / "ui1014_iam.png").convert("RGBA"))
    assert words_src.shape == (1024, 1024, 4), f"Unexpected ui1014_iam shape: {words_src.shape}"
    words_premul, words_clamped = clamp_premul(words_src)
    Image.fromarray(words_premul, mode="RGBA").save(tex_dir / "ui_style_words.png")

    noise_tex = np.array(Image.open(tex_dir / "sr_gauge_noise_iam.png").convert("RGBA"), dtype=np.float32) / 255.0
    grad_tex = np.array(Image.open(tex_dir / "sr_gradation_bm.png").convert("RGBA"), dtype=np.float32) / 255.0
    gage_tex = np.array(Image.open(tex_dir / "sr_ui_gage_alb.png").convert("RGBA"), dtype=np.float32) / 255.0

    # Measure all 7 meshes first so they share ONE consistent baseline scale
    # (tall single-letter height ~ 0.72 of cell height; SS/SSS naturally wider!)
    data_map: Dict[str, Any] = {}
    max_h = 0.0
    max_w = 0.0
    for r in RANKS:
        npz = np.load(mesh_dir / f"SRT3_{r}.npz")
        all_pos = np.concatenate([npz["f_pos"], npz["i_pos"]], axis=0)
        mn = all_pos.min(axis=0)
        mx = all_pos.max(axis=0)
        max_h = max(max_h, float(mx[2] - mn[2]))
        max_w = max(max_w, float(mx[0] - mn[0]))
        data_map[r] = (npz, mn, mx)

    hi_res = CELL_PX * SSAA
    # Fit largest width/height inside [0.08..0.92] (0.84 span) with generous room for SSAA contour
    global_scale = (hi_res * 0.84) / max(max_w, max_h)

    atlas_frame = np.zeros((ATLAS_H, ATLAS_W, 4), dtype=np.uint8)
    atlas_fill = np.zeros((ATLAS_H, ATLAS_W, 4), dtype=np.uint8)
    meta_cells: Dict[str, Any] = {}

    for idx, r in enumerate(RANKS):
        npz, mn, mx = data_map[r]
        cx = 0.5 * float(mn[0] + mx[0])
        cz = 0.5 * float(mn[2] + mx[2])

        # NOTE: DMC5 SRT3 meshes have +Z pointing DOWN in screen space when viewed from +Y
        # (flip_z=True makes A, S, SS, SSS upright!). We also invert Y depth test? No, +Y faces viewer.
        r_frame = _rasterize_submesh(
            npz["f_pos"], npz["f_nrm"], npz["f_uv"], npz["f_tris"],
            cx, cz, global_scale, hi_res, flip_x=False, flip_z=True,
        )
        r_fill = _rasterize_submesh(
            npz["i_pos"], npz["i_nrm"], npz["i_uv"], npz["i_tris"],
            cx, cz, global_scale, hi_res, flip_x=False, flip_z=True,
        )

        pal = RANK_PALETTES[r]
        frame_hi = _shade_frame(r_frame, r_fill, pal, noise_tex, gage_tex)
        frame_hi = _pad_alpha_glow(frame_hi, pal)
        fill_hi, (fy0, fy1) = _shade_fill(r_fill, pal, noise_tex, grad_tex)

        # Downsample both with identical Lanczos filter for crisp 1:1 alignment
        frame_cell = np.array(Image.fromarray(frame_hi, "RGBA").resize((CELL_PX, CELL_PX), Image.LANCZOS))
        fill_cell = np.array(Image.fromarray(fill_hi, "RGBA").resize((CELL_PX, CELL_PX), Image.LANCZOS))
        frame_cell, fc = clamp_premul(frame_cell)
        fill_cell, lc = clamp_premul(fill_cell)

        col_i = idx % 4
        row_i = idx // 4
        ox, oy = col_i * CELL_PX, row_i * CELL_PX
        atlas_frame[oy : oy + CELL_PX, ox : ox + CELL_PX] = frame_cell
        atlas_fill[oy : oy + CELL_PX, ox : ox + CELL_PX] = fill_cell

        # Measure exact tight vertical bbox inside 256x256 fill cell
        f_ys, f_xs = np.where(fill_cell[:, :, 3] > 8)
        m_ys, m_xs = np.where(frame_cell[:, :, 3] > 8)
        meta_cells[r] = {
            "cell_index": idx,
            "cell_xy": [ox, oy],
            "fill_bbox_px": [int(f_xs.min()), int(f_ys.min()), int(f_xs.max()) + 1, int(f_ys.max()) + 1],
            "frame_bbox_px": [int(m_xs.min()), int(m_ys.min()), int(m_xs.max()) + 1, int(m_ys.max()) + 1],
            "fill_v_norm": [round(float(f_ys.min()) / CELL_PX, 4), round(float(f_ys.max() + 1) / CELL_PX, 4)],
            "premul_clamped": [fc, lc],
        }
        print(f"  [BAKE] {r:3s} cell={idx} fill_v={meta_cells[r]['fill_v_norm']} frame_bbox={meta_cells[r]['frame_bbox_px']} fill_bbox={meta_cells[r]['fill_bbox_px']}")

    Image.fromarray(atlas_frame, mode="RGBA").save(tex_dir / "ui_style_emblem_frame.png")
    Image.fromarray(atlas_fill, mode="RGBA").save(tex_dir / "ui_style_emblem_fill.png")

    meta = {
        "global_scale": round(global_scale, 4),
        "max_mesh_wh": [round(max_w, 4), round(max_h, 4)],
        "ui_style_words_clamped": words_clamped,
        "cells": meta_cells,
    }
    meta_path = repo_root / "build" / "dmc5_vfx" / "raw_style" / "style_emblems_meta.json"
    meta_path.write_text(json.dumps(meta, indent=2, ensure_ascii=False), encoding="utf-8")
    return meta


if __name__ == "__main__":
    repo = Path(__file__).resolve().parents[2]
    bake_style_atlases(repo)
    print("[OK] Baked ui_style_words.png, ui_style_emblem_frame.png, ui_style_emblem_fill.png")
