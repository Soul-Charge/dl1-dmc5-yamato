#!/usr/bin/env python3
"""Generate DL1 shop/inventory preview textures (256x256 BC3/DXT5, 9 mips)
and inject them into ``menu_shop_items_PC.rpack`` with zero-shift appending.

Format of 3-part shop preview textures in ``menu_shop_items_PC.rpack``
(verified against ``wn_short_sword_c#default``, logical[467]):

    part0 (type 0x20, 151 bytes):
        0x00 u16 width  = 256
        0x02 u16 height = 256
        0x04 u16 depth  = 1
        0x06 u16 faces  = 1
        0x08 u8  mips   = 9 (256 -> 1)
        0x0C u8  format = 0x13 (DXT5 / BC3 RGBA)
        0x16 u8  flags  = 0x05
        0x17 9x(u32 offset, u32 size):
             mip0 256x256: off=0x00000 size=65536
             mip1 128x128: off=0x10000 size=16384
             mip2  64x64 : off=0x14000 size= 4096
             mip3  32x32 : off=0x15000 size= 1024
             mip4  16x16 : off=0x15400 size=  256
             mip5   8x8  : off=0x15500 size=   64
             mip6   4x4  : off=0x15540 size=   16
             mip7   2x2  : off=0x15550 size=   16
             mip8   1x1  : off=0x15560 size=   16
        (remaining bytes up to 151 are zero; no embedded name string)

    part1 (type 0x21, 87,408 bytes):
        Full BC3 mip chain (mip 0 .. mip 8 concatenated).

    part2 (type 0x22, 5,488 bytes):
        Resident low-res BC3 mip tail (mip 2 .. mip 8 == part1[-5488:]).

Usage examples:
    # Build both HF Blade & HF Murasama previews and inject into a test rpack:
    python tools/ui/make_shop_preview.py \\
        --src-rpack "<DYING_LIGHT_DIR>/DW/Data/menu_shop_items_PC.rpack" \\
        --out-rpack "<WORK_DIR>/temp/20261124-shop-previews/menu_shop_items_PC.rpack.add-mgr" \\
        --out-dir   "<WORK_DIR>/temp/20261124-shop-previews" \\
        --item "mgr_hf_blade#default=<WORK_DIR>/renders/pl1012_preview_noshell.png" \\
        --item "mgr_hf_murasama#default=<WORK_DIR>/renders/pl3005_preview_noshell.png" \\
        --verify

    # Render standalone PNG previews only (no rpack write):
    python tools/ui/make_shop_preview.py \\
        --out-dir "<WORK_DIR>/temp/20261124-shop-previews" \\
        --item "mgr_hf_blade#default=<WORK_DIR>/renders/pl1012_preview_noshell.png"
"""

from __future__ import annotations

import argparse
import collections
import json
import os
import struct
import sys
from typing import Dict, List, Optional, Sequence, Tuple

import numpy as np
from PIL import Image, ImageEnhance

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
RP6_DIR = os.path.normpath(os.path.join(SCRIPT_DIR, "..", "rp6"))
if RP6_DIR not in sys.path:
    sys.path.insert(0, RP6_DIR)

import rpack  # noqa: E402

TEMPLATE_NAME = "wn_short_sword_c#default"
TEX_SIZE = 256
MIP_COUNT = 9
PART0_SIZE = 151
PART1_SIZE = 87408
PART2_SIZE = 5488
TEX_FORMAT_BC3 = 0x13


# ---------------------------------------------------------------------------
# Background fitting & flood-fill alpha matting
# ---------------------------------------------------------------------------

def _poly4_features(x: np.ndarray, y: np.ndarray) -> np.ndarray:
    x2 = x * x
    y2 = y * y
    x3 = x2 * x
    y3 = y2 * y
    return np.stack([
        np.ones_like(x),
        x, y,
        x2, x * y, y2,
        x3, x2 * y, x * y2, y3,
        x3 * x, x3 * y, x2 * y2, x * y3, y3 * y,
    ], axis=-1)


def fit_smooth_background(rgb: np.ndarray) -> np.ndarray:
    """Fit a smooth 2D degree-4 polynomial surface to the gradient backdrop."""
    h, w = rgb.shape[:2]
    ys, xs = np.mgrid[0:h, 0:w]
    yn = (ys.astype(np.float32) / max(1, h - 1)) * 2.0 - 1.0
    xn = (xs.astype(np.float32) / max(1, w - 1)) * 2.0 - 1.0

    # Initial border ring (conservatively avoids weapon tips/hilts).
    bh = max(16, int(h * 0.12))
    bw = max(16, int(w * 0.03))
    mask = (ys < bh) | (ys >= h - bh) | (xs < bw) | (xs >= w - bw)

    # Subsample grid for fast least-squares fitting.
    step = max(1, min(h, w) // 180)
    sy = slice(0, h, step)
    sx = slice(0, w, step)
    xn_s = xn[sy, sx]
    yn_s = yn[sy, sx]
    rgb_s = rgb[sy, sx]
    mask_s = mask[sy, sx]

    feats_s = _poly4_features(xn_s, yn_s)
    coefs = np.zeros((3, feats_s.shape[-1]), dtype=np.float64)

    for thresh in (12.0, 5.0, 3.0):
        A = feats_s[mask_s].astype(np.float64)
        pred_s = np.empty_like(rgb_s, dtype=np.float32)
        for c in range(3):
            coef, _, _, _ = np.linalg.lstsq(A, rgb_s[mask_s, c].astype(np.float64), rcond=None)
            coefs[c] = coef
            pred_s[:, :, c] = (feats_s @ coef).astype(np.float32)
        err_s = np.linalg.norm(rgb_s - pred_s, axis=-1)
        mask_s = err_s < thresh

    # Evaluate full resolution background.
    bg = np.empty_like(rgb, dtype=np.float32)
    # Chunked by rows to keep peak memory small.
    for y0 in range(0, h, 128):
        y1 = min(h, y0 + 128)
        f = _poly4_features(xn[y0:y1], yn[y0:y1])
        for c in range(3):
            bg[y0:y1, :, c] = (f @ coefs[c]).astype(np.float32)
    return bg


def _flood_fill_border(passable: np.ndarray) -> np.ndarray:
    """4-connected flood-fill starting from all passable border pixels."""
    h, w = passable.shape
    visited = np.zeros((h, w), dtype=bool)
    q = collections.deque()

    for x in range(w):
        if passable[0, x] and not visited[0, x]:
            visited[0, x] = True
            q.append((0, x))
        if passable[h - 1, x] and not visited[h - 1, x]:
            visited[h - 1, x] = True
            q.append((h - 1, x))
    for y in range(h):
        if passable[y, 0] and not visited[y, 0]:
            visited[y, 0] = True
            q.append((y, 0))
        if passable[y, w - 1] and not visited[y, w - 1]:
            visited[y, w - 1] = True
            q.append((y, w - 1))

    while q:
        y, x = q.popleft()
        if y > 0 and passable[y - 1, x] and not visited[y - 1, x]:
            visited[y - 1, x] = True
            q.append((y - 1, x))
        if y + 1 < h and passable[y + 1, x] and not visited[y + 1, x]:
            visited[y + 1, x] = True
            q.append((y + 1, x))
        if x > 0 and passable[y, x - 1] and not visited[y, x - 1]:
            visited[y, x - 1] = True
            q.append((y, x - 1))
        if x + 1 < w and passable[y, x + 1] and not visited[y, x + 1]:
            visited[y, x + 1] = True
            q.append((y, x + 1))
    return visited


def _dilate_bool(mask: np.ndarray, radius: int) -> np.ndarray:
    out = mask.copy()
    for _ in range(radius):
        p = np.pad(out, 1, mode="constant", constant_values=False)
        out = (
            p[1:-1, 1:-1] | p[:-2, 1:-1] | p[2:, 1:-1] |
            p[1:-1, :-2] | p[1:-1, 2:] |
            p[:-2, :-2] | p[:-2, 2:] | p[2:, :-2] | p[2:, 2:]
        )
    return out


def _erode_bool(mask: np.ndarray, radius: int) -> np.ndarray:
    return ~_dilate_bool(~mask, radius)


def _keep_largest_component(mask: np.ndarray) -> np.ndarray:
    """Keep only the largest 4-connected True component to discard corner speckles."""
    h, w = mask.shape
    visited = np.zeros((h, w), dtype=bool)
    best_pixels: List[Tuple[int, int]] = []
    ys, xs = np.where(mask)
    for y0, x0 in zip(ys.tolist(), xs.tolist()):
        if visited[y0, x0]:
            continue
        comp: List[Tuple[int, int]] = []
        q = collections.deque([(y0, x0)])
        visited[y0, x0] = True
        while q:
            y, x = q.popleft()
            comp.append((y, x))
            if y > 0 and mask[y - 1, x] and not visited[y - 1, x]:
                visited[y - 1, x] = True
                q.append((y - 1, x))
            if y + 1 < h and mask[y + 1, x] and not visited[y + 1, x]:
                visited[y + 1, x] = True
                q.append((y + 1, x))
            if x > 0 and mask[y, x - 1] and not visited[y, x - 1]:
                visited[y, x - 1] = True
                q.append((y, x - 1))
            if x + 1 < w and mask[y, x + 1] and not visited[y, x + 1]:
                visited[y, x + 1] = True
                q.append((y, x + 1))
        if len(comp) > len(best_pixels):
            best_pixels = comp
    out = np.zeros((h, w), dtype=bool)
    if best_pixels:
        by, bx = zip(*best_pixels)
        out[np.array(by), np.array(bx)] = True
    return out


def matte_render(
    img: Image.Image,
    bg_thresh: float = 5.5,
    fg_thresh: float = 16.0,
) -> Image.Image:
    """Extract clean RGBA foreground from a gradient-background Blender render.

    If the input already carries meaningful transparency, returns it as RGBA.
    """
    rgba = img.convert("RGBA")
    arr = np.array(rgba, dtype=np.float32)
    if arr[:, :, 3].min() < 250.0:
        return rgba

    rgb = arr[:, :, :3]
    bg = fit_smooth_background(rgb)
    dist = np.linalg.norm(rgb - bg, axis=-1)

    # Flood-fill exterior background so interior specular highlights matching
    # the backdrop color can never create holes inside the blade.
    bg_region = _flood_fill_border(dist < bg_thresh)
    fg_solid = _keep_largest_component(~bg_region)

    # Identify narrow 2px anti-aliasing band around the silhouette.
    fg_inner = _erode_bool(fg_solid, 2)
    fg_outer = _dilate_bool(fg_solid, 1)
    edge_band = fg_outer & (~fg_inner)

    alpha = np.where(fg_inner, 1.0, 0.0).astype(np.float32)
    edge_alpha = np.clip((dist - (bg_thresh * 0.65)) / max(1.0, fg_thresh - bg_thresh * 0.65), 0.0, 1.0)
    alpha = np.where(edge_band, edge_alpha, alpha)
    # Remove any isolated 1px noise speckles outside the main silhouette.
    alpha = np.where(fg_outer, alpha, 0.0)

    # Decontaminate semi-transparent edge pixels against the fitted backdrop.
    out_rgb = rgb.copy()
    semi = (alpha > 0.02) & (alpha < 0.99)
    a3 = alpha[semi, None]
    decontam = (rgb[semi] - (1.0 - a3) * bg[semi]) / np.maximum(a3, 0.15)
    out_rgb[semi] = np.clip(decontam, 0.0, 255.0)
    out_rgb[alpha <= 0.02] = 0.0

    out = np.zeros_like(arr, dtype=np.uint8)
    out[:, :, :3] = np.clip(np.round(out_rgb), 0, 255).astype(np.uint8)
    out[:, :, 3] = np.clip(np.round(alpha * 255.0), 0, 255).astype(np.uint8)
    return Image.fromarray(out, "RGBA")


# ---------------------------------------------------------------------------
# Composition & edge color bleeding
# ---------------------------------------------------------------------------

def edge_color_bleed(rgba: np.ndarray, iterations: int = 6) -> np.ndarray:
    """Propagate opaque edge RGB into neighboring transparent pixels.

    Prevents dark/gray fringes under bilinear filtering and mipmap downsampling.
    """
    out = rgba.copy()
    rgb = out[:, :, :3].astype(np.float32)
    valid = out[:, :, 3] > 16

    for _ in range(iterations):
        if valid.all():
            break
        acc = np.zeros_like(rgb)
        cnt = np.zeros(valid.shape, dtype=np.float32)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dy == 0 and dx == 0:
                    continue
                v_pad = np.pad(valid, 1, mode="constant", constant_values=False)
                r_pad = np.pad(rgb, ((1, 1), (1, 1), (0, 0)), mode="constant", constant_values=0.0)
                v_shift = v_pad[1 + dy:1 + dy + valid.shape[0], 1 + dx:1 + dx + valid.shape[1]]
                r_shift = r_pad[1 + dy:1 + dy + valid.shape[0], 1 + dx:1 + dx + valid.shape[1]]
                acc += r_shift * v_shift[:, :, None]
                cnt += v_shift.astype(np.float32)
        fill = (~valid) & (cnt > 0)
        if not fill.any():
            break
        rgb[fill] = acc[fill] / cnt[fill, None]
        valid[fill] = True

    out[:, :, :3] = np.clip(np.round(rgb), 0, 255).astype(np.uint8)
    return out


def compose_preview(
    matted: Image.Image,
    rotate_deg: float = -61.0,
    target_span: int = 216,
    canvas_size: int = TEX_SIZE,
    brightness: float = 1.0,
    contrast: float = 1.0,
    saturation: float = 1.0,
) -> Image.Image:
    """Rotate, tightly crop, scale and center a matted weapon onto 256x256 RGBA.

    Default ``rotate_deg=-61.0`` (clockwise 61 deg) aligns horizontal-ish
    renders (tip bottom-left, hilt top-right, edge down) to the vanilla DL1
    shop preview diagonal (tip top-left, hilt bottom-right, edge bottom-left).
    """
    arr = np.array(matted)
    ys, xs = np.where(arr[:, :, 3] > 8)
    if len(xs) == 0:
        raise ValueError("Matted image has no foreground pixels")
    pad = 8
    x0 = max(0, int(xs.min()) - pad)
    y0 = max(0, int(ys.min()) - pad)
    x1 = min(arr.shape[1], int(xs.max()) + pad + 1)
    y1 = min(arr.shape[0], int(ys.max()) + pad + 1)
    cropped = matted.crop((x0, y0, x1, y1))

    # Optional tone adjustment on RGB only (preserve alpha untouched).
    if brightness != 1.0 or contrast != 1.0 or saturation != 1.0:
        rgb_im = cropped.convert("RGB")
        a_ch = cropped.split()[3]
        if brightness != 1.0:
            rgb_im = ImageEnhance.Brightness(rgb_im).enhance(brightness)
        if contrast != 1.0:
            rgb_im = ImageEnhance.Contrast(rgb_im).enhance(contrast)
        if saturation != 1.0:
            rgb_im = ImageEnhance.Color(rgb_im).enhance(saturation)
        cropped = Image.merge("RGBA", (*rgb_im.split(), a_ch))

    # Bleed edge RGB before rotation/resampling so bicubic/Lanczos filter taps
    # never pull black from transparent neighbors.
    bled = Image.fromarray(edge_color_bleed(np.array(cropped), iterations=8), "RGBA")
    # Rotate RGB and Alpha separately with Lanczos/Bicubic.
    rot_rgb = bled.convert("RGB").rotate(rotate_deg, resample=Image.BICUBIC, expand=True)
    rot_a = bled.split()[3].rotate(rotate_deg, resample=Image.BICUBIC, expand=True)
    rotated = Image.merge("RGBA", (*rot_rgb.split(), rot_a))

    rarr = np.array(rotated)
    ys, xs = np.where(rarr[:, :, 3] > 12)
    x0, x1 = int(xs.min()), int(xs.max()) + 1
    y0, y1 = int(ys.min()), int(ys.max()) + 1
    tight = rotated.crop((x0, y0, x1, y1))

    tw, th = tight.size
    scale = float(target_span) / float(max(tw, th))
    nw = max(1, int(round(tw * scale)))
    nh = max(1, int(round(th * scale)))

    # Premultiplied-alpha downsampling to prevent edge haloing.
    t_arr = np.array(tight, dtype=np.float32)
    a_f = t_arr[:, :, 3:4] / 255.0
    premul = t_arr[:, :, :3] * a_f
    pm_im = Image.fromarray(np.clip(np.round(premul), 0, 255).astype(np.uint8), "RGB").resize(
        (nw, nh), resample=Image.LANCZOS
    )
    a_im = tight.split()[3].resize((nw, nh), resample=Image.LANCZOS)
    pm_r = np.array(pm_im, dtype=np.float32)
    a_r = np.array(a_im, dtype=np.float32)
    a_rf = a_r / 255.0
    unpremul = np.where(a_rf[:, :, None] > 1e-3, pm_r / np.maximum(a_rf[:, :, None], 1e-3), 0.0)
    resized = np.zeros((nh, nw, 4), dtype=np.uint8)
    resized[:, :, :3] = np.clip(np.round(unpremul), 0, 255).astype(np.uint8)
    resized[:, :, 3] = np.clip(np.round(a_r), 0, 255).astype(np.uint8)

    canvas = np.zeros((canvas_size, canvas_size, 4), dtype=np.uint8)
    ox = (canvas_size - nw) // 2
    oy = (canvas_size - nh) // 2
    canvas[oy:oy + nh, ox:ox + nw] = resized
    return Image.fromarray(canvas, "RGBA")


# ---------------------------------------------------------------------------
# BC3 (DXT5) encoder & decoder (pure numpy, vectorized)
# ---------------------------------------------------------------------------

def _rgb888_to_rgb565(rgb: np.ndarray) -> np.ndarray:
    r = np.clip(np.round(rgb[..., 0] * (31.0 / 255.0)), 0, 31).astype(np.uint16)
    g = np.clip(np.round(rgb[..., 1] * (63.0 / 255.0)), 0, 63).astype(np.uint16)
    b = np.clip(np.round(rgb[..., 2] * (31.0 / 255.0)), 0, 31).astype(np.uint16)
    return (r << 11) | (g << 5) | b


def _rgb565_to_rgb888(c: np.ndarray) -> np.ndarray:
    r = ((c >> 11) & 0x1F).astype(np.int32)
    g = ((c >> 5) & 0x3F).astype(np.int32)
    b = (c & 0x1F).astype(np.int32)
    r8 = (r << 3) | (r >> 2)
    g8 = (g << 2) | (g >> 4)
    b8 = (b << 3) | (b >> 2)
    return np.stack([r8, g8, b8], axis=-1).astype(np.float32)


def _encode_bc3_alpha_blocks(alpha_blocks: np.ndarray) -> np.ndarray:
    """Encode (N, 16) uint8 alpha blocks into (N, 8) uint8 BC3 alpha blocks.

    Evaluates both 8-level (a0 > a1) and 6-level (a0 <= a1, exact 0/255) modes
    per block and picks the lower-MSE encoding.
    """
    n = alpha_blocks.shape[0]
    a_f = alpha_blocks.astype(np.float32)  # (N, 16)

    # Mode 8: a0 = max, a1 = min
    a0_8 = alpha_blocks.max(axis=1).astype(np.int32)
    a1_8 = alpha_blocks.min(axis=1).astype(np.int32)
    # Ensure a0_8 > a1_8 unless constant (for constant, idx=0 gives exact a0_8).
    pal8 = np.zeros((n, 8), dtype=np.float32)
    pal8[:, 0] = a0_8
    pal8[:, 1] = a1_8
    for k in range(1, 7):
        pal8[:, k + 1] = ((7 - k) * a0_8 + k * a1_8) // 7
    diff8 = np.abs(a_f[:, :, None] - pal8[:, None, :])  # (N, 16, 8)
    idx8 = np.argmin(diff8, axis=2)  # (N, 16)
    err8 = np.sum((a_f - np.take_along_axis(pal8, idx8, axis=1)) ** 2, axis=1)

    # Mode 6: exclude exact 0 and 255 when computing endpoints, a0 <= a1.
    mid_mask = (alpha_blocks > 0) & (alpha_blocks < 255)
    has_mid = mid_mask.any(axis=1)
    a_for_min = np.where(mid_mask, alpha_blocks, 255)
    a_for_max = np.where(mid_mask, alpha_blocks, 0)
    a0_6 = np.where(has_mid, a_for_min.min(axis=1), 0).astype(np.int32)
    a1_6 = np.where(has_mid, a_for_max.max(axis=1), 255).astype(np.int32)
    pal6 = np.zeros((n, 8), dtype=np.float32)
    pal6[:, 0] = a0_6
    pal6[:, 1] = a1_6
    for k in range(1, 5):
        pal6[:, k + 1] = ((5 - k) * a0_6 + k * a1_6) // 5
    pal6[:, 6] = 0.0
    pal6[:, 7] = 255.0
    diff6 = np.abs(a_f[:, :, None] - pal6[:, None, :])
    idx6 = np.argmin(diff6, axis=2)
    err6 = np.sum((a_f - np.take_along_axis(pal6, idx6, axis=1)) ** 2, axis=1)

    use6 = (err6 < err8) & (a0_6 <= a1_6)
    a0 = np.where(use6, a0_6, a0_8).astype(np.uint8)
    a1 = np.where(use6, a1_6, a1_8).astype(np.uint8)
    idx = np.where(use6[:, None], idx6, idx8).astype(np.uint64)

    bits = np.zeros(n, dtype=np.uint64)
    for i in range(16):
        bits |= (idx[:, i] & np.uint64(7)) << np.uint64(i * 3)

    out = np.zeros((n, 8), dtype=np.uint8)
    out[:, 0] = a0
    out[:, 1] = a1
    for b in range(6):
        out[:, 2 + b] = ((bits >> np.uint64(b * 8)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def _encode_bc3_color_blocks(rgb_blocks: np.ndarray, alpha_blocks: np.ndarray) -> np.ndarray:
    """Encode (N, 16, 3) uint8 RGB blocks into (N, 8) uint8 BC3 color blocks.

    Uses alpha-weighted principal axis endpoints followed by 2 rounds of
    least-squares endpoint refinement in 4-color BC3 mode.
    """
    n = rgb_blocks.shape[0]
    rgb = rgb_blocks.astype(np.float32)  # (N, 16, 3)
    w = alpha_blocks.astype(np.float32) / 255.0  # (N, 16)
    w_sum = w.sum(axis=1, keepdims=True)
    # Fallback to uniform weights for fully transparent blocks.
    w = np.where(w_sum > 1e-4, w, 1.0)
    w = w / w.sum(axis=1, keepdims=True)  # (N, 16)

    mean = np.sum(rgb * w[:, :, None], axis=1, keepdims=True)  # (N, 1, 3)
    centered = rgb - mean  # (N, 16, 3)

    # Power iteration on 3x3 weighted covariance to find principal axis.
    cov = np.einsum("ni,nic,nid->ncd", w, centered, centered)  # (N, 3, 3)
    axis = np.broadcast_to(np.array([0.57735, 0.57735, 0.57735], dtype=np.float32), (n, 3)).copy()
    for _ in range(4):
        nxt = np.einsum("ncd,nd->nc", cov, axis)
        norm = np.linalg.norm(nxt, axis=1, keepdims=True)
        axis = np.where(norm > 1e-6, nxt / np.maximum(norm, 1e-6), axis)

    proj = np.einsum("nic,nc->ni", centered, axis)  # (N, 16)
    # Ignore fully transparent pixels when taking min/max projection if opaque pixels exist.
    opaque_mask = alpha_blocks > 8
    has_opaque = opaque_mask.any(axis=1, keepdims=True)
    proj_for_min = np.where(has_opaque & (~opaque_mask), 1e9, proj)
    proj_for_max = np.where(has_opaque & (~opaque_mask), -1e9, proj)
    i_min = np.argmin(proj_for_min, axis=1)
    i_max = np.argmax(proj_for_max, axis=1)
    ar = np.arange(n)
    e0 = rgb[ar, i_max].copy()  # (N, 3)
    e1 = rgb[ar, i_min].copy()  # (N, 3)

    # 2 iterations of weighted least-squares endpoint refinement.
    # Palette weights for 4-color mode: t = [0, 1, 1/3, 2/3] -> c = (1-t)*e0 + t*e1
    t_vals = np.array([0.0, 1.0, 1.0 / 3.0, 2.0 / 3.0], dtype=np.float32)
    for _ in range(2):
        c0_565 = _rgb888_to_rgb565(e0)
        c1_565 = _rgb888_to_rgb565(e1)
        p0 = _rgb565_to_rgb888(c0_565)
        p1 = _rgb565_to_rgb888(c1_565)
        pal = np.stack([p0, p1, (2.0 * p0 + p1) / 3.0, (p0 + 2.0 * p1) / 3.0], axis=1)  # (N, 4, 3)
        diff = rgb[:, :, None, :] - pal[:, None, :, :]
        dist2 = np.sum(diff * diff, axis=-1)  # (N, 16, 4)
        idx = np.argmin(dist2, axis=2)  # (N, 16)

        t = t_vals[idx]  # (N, 16)
        u = 1.0 - t
        a11 = np.sum(w * u * u, axis=1)
        a12 = np.sum(w * u * t, axis=1)
        a22 = np.sum(w * t * t, axis=1)
        det = a11 * a22 - a12 * a12
        rhs0 = np.sum((w * u)[:, :, None] * rgb, axis=1)  # (N, 3)
        rhs1 = np.sum((w * t)[:, :, None] * rgb, axis=1)  # (N, 3)

        good = np.abs(det) > 1e-5
        inv_det = np.where(good, 1.0 / np.where(good, det, 1.0), 0.0)[:, None]
        ne0 = np.clip((a22[:, None] * rhs0 - a12[:, None] * rhs1) * inv_det, 0.0, 255.0)
        ne1 = np.clip((-a12[:, None] * rhs0 + a11[:, None] * rhs1) * inv_det, 0.0, 255.0)
        e0 = np.where(good[:, None], ne0, e0)
        e1 = np.where(good[:, None], ne1, e1)

    c0 = _rgb888_to_rgb565(e0)
    c1 = _rgb888_to_rgb565(e1)
    # Canonical ordering c0 >= c1 for standard 4-color BC3 blocks.
    swap = c0 < c1
    c0_f = np.where(swap, c1, c0)
    c1_f = np.where(swap, c0, c1)

    p0 = _rgb565_to_rgb888(c0_f)
    p1 = _rgb565_to_rgb888(c1_f)
    pal = np.stack([
        p0,
        p1,
        np.floor((2.0 * p0 + p1) / 3.0),
        np.floor((p0 + 2.0 * p1) / 3.0),
    ], axis=1)
    diff = rgb[:, :, None, :] - pal[:, None, :, :]
    dist2 = np.sum(diff * diff, axis=-1)
    idx = np.argmin(dist2, axis=2).astype(np.uint32)

    bits = np.zeros(n, dtype=np.uint32)
    for i in range(16):
        bits |= (idx[:, i] & np.uint32(3)) << np.uint32(i * 2)

    out = np.zeros((n, 8), dtype=np.uint8)
    out[:, 0] = (c0_f & 0xFF).astype(np.uint8)
    out[:, 1] = ((c0_f >> 8) & 0xFF).astype(np.uint8)
    out[:, 2] = (c1_f & 0xFF).astype(np.uint8)
    out[:, 3] = ((c1_f >> 8) & 0xFF).astype(np.uint8)
    out[:, 4] = (bits & 0xFF).astype(np.uint8)
    out[:, 5] = ((bits >> 8) & 0xFF).astype(np.uint8)
    out[:, 6] = ((bits >> 16) & 0xFF).astype(np.uint8)
    out[:, 7] = ((bits >> 24) & 0xFF).astype(np.uint8)
    return out


def encode_bc3(rgba: np.ndarray) -> bytes:
    """Encode an (H, W, 4) uint8 RGBA image to BC3/DXT5 bytes."""
    h, w = rgba.shape[:2]
    # Pad dimensions smaller than 4 (e.g. 2x2 and 1x1 mips) by edge replication.
    ph = ((h + 3) // 4) * 4
    pw = ((w + 3) // 4) * 4
    if ph != h or pw != w:
        rgba = np.pad(rgba, ((0, ph - h), (0, pw - w), (0, 0)), mode="edge")
    bh, bw = ph // 4, pw // 4
    blocks = rgba.reshape(bh, 4, bw, 4, 4).transpose(0, 2, 1, 3, 4).reshape(bh * bw, 16, 4)
    a_enc = _encode_bc3_alpha_blocks(blocks[:, :, 3])
    c_enc = _encode_bc3_color_blocks(blocks[:, :, :3], blocks[:, :, 3])
    packed = np.concatenate([a_enc, c_enc], axis=1)
    return packed.tobytes()


def decode_bc3(data: bytes, w: int, h: int) -> np.ndarray:
    """Decode BC3/DXT5 bytes into an (H, W, 4) uint8 RGBA array."""
    bw = max(1, (w + 3) // 4)
    bh = max(1, (h + 3) // 4)
    arr = np.frombuffer(data[:bw * bh * 16], dtype=np.uint8).reshape(bh, bw, 16)

    a0 = arr[:, :, 0].astype(np.int32)
    a1 = arr[:, :, 1].astype(np.int32)
    abits = np.zeros((bh, bw), dtype=np.uint64)
    for b in range(6):
        abits |= arr[:, :, 2 + b].astype(np.uint64) << np.uint64(b * 8)

    pal_a = np.zeros((bh, bw, 8), dtype=np.int32)
    pal_a[:, :, 0] = a0
    pal_a[:, :, 1] = a1
    gt = a0 > a1
    pal_a[:, :, 2] = np.where(gt, (6 * a0 + 1 * a1) // 7, (4 * a0 + 1 * a1) // 5)
    pal_a[:, :, 3] = np.where(gt, (5 * a0 + 2 * a1) // 7, (3 * a0 + 2 * a1) // 5)
    pal_a[:, :, 4] = np.where(gt, (4 * a0 + 3 * a1) // 7, (2 * a0 + 3 * a1) // 5)
    pal_a[:, :, 5] = np.where(gt, (3 * a0 + 4 * a1) // 7, (1 * a0 + 4 * a1) // 5)
    pal_a[:, :, 6] = np.where(gt, (2 * a0 + 5 * a1) // 7, 0)
    pal_a[:, :, 7] = np.where(gt, (1 * a0 + 6 * a1) // 7, 255)

    c0 = arr[:, :, 8].astype(np.uint16) | (arr[:, :, 9].astype(np.uint16) << 8)
    c1 = arr[:, :, 10].astype(np.uint16) | (arr[:, :, 11].astype(np.uint16) << 8)
    cbits = (
        arr[:, :, 12].astype(np.uint32)
        | (arr[:, :, 13].astype(np.uint32) << 8)
        | (arr[:, :, 14].astype(np.uint32) << 16)
        | (arr[:, :, 15].astype(np.uint32) << 24)
    )
    p0 = _rgb565_to_rgb888(c0).astype(np.int32)
    p1 = _rgb565_to_rgb888(c1).astype(np.int32)
    pal_rgb = np.zeros((bh, bw, 4, 3), dtype=np.int32)
    pal_rgb[:, :, 0, :] = p0
    pal_rgb[:, :, 1, :] = p1
    pal_rgb[:, :, 2, :] = (2 * p0 + p1) // 3
    pal_rgb[:, :, 3, :] = (p0 + 2 * p1) // 3

    out = np.zeros((bh, bw, 4, 4, 4), dtype=np.uint8)
    gy, gx = np.ogrid[:bh, :bw]
    for py in range(4):
        for px in range(4):
            i = py * 4 + px
            ai = ((abits >> np.uint64(i * 3)) & np.uint64(7)).astype(np.intp)
            ci = ((cbits >> np.uint32(i * 2)) & np.uint32(3)).astype(np.intp)
            out[:, :, py, px, :3] = pal_rgb[gy, gx, ci, :]
            out[:, :, py, px, 3] = pal_a[gy, gx, ai]
    return out.transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 4)[:h, :w]


# ---------------------------------------------------------------------------
# 3-part RP6 texture builder
# ---------------------------------------------------------------------------

def build_part0_header(width: int = TEX_SIZE, height: int = TEX_SIZE, mips: int = MIP_COUNT) -> bytes:
    """Build the 151-byte 0x20 texture header matching vanilla DL1 shop previews."""
    buf = bytearray(PART0_SIZE)
    struct.pack_into("<HHHHB", buf, 0x00, width, height, 1, 1, mips)
    buf[0x0C] = TEX_FORMAT_BC3
    buf[0x16] = 0x05
    off = 0
    for m in range(mips):
        mw = max(1, width >> m)
        mh = max(1, height >> m)
        msize = max(1, (mw + 3) // 4) * max(1, (mh + 3) // 4) * 16
        struct.pack_into("<II", buf, 0x17 + m * 8, off, msize)
        off += msize
    return bytes(buf)


def _downsample_premul(rgba: np.ndarray, nw: int, nh: int) -> np.ndarray:
    a_f = rgba[:, :, 3:4].astype(np.float32) / 255.0
    pm = rgba[:, :, :3].astype(np.float32) * a_f
    pm_im = Image.fromarray(np.clip(np.round(pm), 0, 255).astype(np.uint8), "RGB").resize(
        (nw, nh), resample=Image.LANCZOS
    )
    a_im = Image.fromarray(rgba[:, :, 3], "L").resize((nw, nh), resample=Image.LANCZOS)
    pm_r = np.array(pm_im, dtype=np.float32)
    a_r = np.array(a_im, dtype=np.float32)
    a_rf = a_r / 255.0
    rgb_r = np.where(a_rf[:, :, None] > 1e-3, pm_r / np.maximum(a_rf[:, :, None], 1e-3), 0.0)
    out = np.zeros((nh, nw, 4), dtype=np.uint8)
    out[:, :, :3] = np.clip(np.round(rgb_r), 0, 255).astype(np.uint8)
    out[:, :, 3] = np.clip(np.round(a_r), 0, 255).astype(np.uint8)
    return out


def build_texture_parts(preview_rgba: Image.Image) -> Tuple[bytes, bytes, bytes]:
    """Encode a 256x256 RGBA image into (part0, part1, part2) for menu_shop_items_PC.rpack."""
    im = preview_rgba.convert("RGBA")
    if im.size != (TEX_SIZE, TEX_SIZE):
        raise ValueError("Expected %dx%d RGBA image, got %r" % (TEX_SIZE, TEX_SIZE, im.size))

    base = np.array(im, dtype=np.uint8)
    mips_bytes: List[bytes] = []
    for m in range(MIP_COUNT):
        mw = max(1, TEX_SIZE >> m)
        mh = max(1, TEX_SIZE >> m)
        if m == 0:
            lvl = base
        else:
            lvl = _downsample_premul(base, mw, mh)
        lvl_bled = edge_color_bleed(lvl, iterations=4 if mw >= 16 else 2)
        mips_bytes.append(encode_bc3(lvl_bled))

    part0 = build_part0_header(TEX_SIZE, TEX_SIZE, MIP_COUNT)
    part1 = b"".join(mips_bytes)
    part2 = b"".join(mips_bytes[2:])
    if len(part0) != PART0_SIZE or len(part1) != PART1_SIZE or len(part2) != PART2_SIZE:
        raise RuntimeError(
            "Unexpected part sizes: %d / %d / %d" % (len(part0), len(part1), len(part2))
        )
    return part0, part1, part2


# ---------------------------------------------------------------------------
# Offline verification
# ---------------------------------------------------------------------------

def verify_rpack(
    src_path: str,
    out_path: str,
    added_names: Sequence[str],
    decode_out_dir: str,
) -> Dict[str, object]:
    """Verify zero-shift preservation of all existing entries and decode added previews."""
    src_rp = rpack.Rpack(src_path)
    out_rp = rpack.Rpack(out_path)
    try:
        orig_log_count = len(src_rp.logicals)
        orig_ent_count = len(src_rp.entries)

        if len(out_rp.logicals) != orig_log_count + len(added_names):
            raise AssertionError(
                "logical count mismatch: %d != %d"
                % (len(out_rp.logicals), orig_log_count + len(added_names))
            )
        if len(out_rp.entries) != orig_ent_count + 3 * len(added_names):
            raise AssertionError(
                "entry count mismatch: %d != %d"
                % (len(out_rp.entries), orig_ent_count + 3 * len(added_names))
            )

        # Verify every existing logical header & name is identical.
        for li in range(orig_log_count):
            if src_rp.logicals[li] != out_rp.logicals[li]:
                raise AssertionError("logical[%d] header changed" % li)
            if src_rp.logical_name(li) != out_rp.logical_name(li):
                raise AssertionError("logical[%d] name changed" % li)

        # Verify every existing entry has identical offset, size, bitfields and bytes.
        for ei in range(orig_ent_count):
            se = src_rp.entries[ei]
            oe = out_rp.entries[ei]
            if se != oe:
                raise AssertionError("entry[%d] header shifted/changed: %r vs %r" % (ei, se, oe))

        # Section-level byte equality on the entire original prefix of every section.
        for si in range(len(src_rp.types)):
            s_pay = src_rp.section_payload(si)
            o_pay = out_rp.section_payload(si)
            if o_pay[:len(s_pay)] != s_pay:
                # Note: trailing alignment padding on the last block may differ only after max end;
                # check every original block slice directly.
                for ei in src_rp.section_entry_indices(si):
                    e = src_rp.entries[ei]
                    if o_pay[e.data_offset:e.data_offset + e.data_byte_size] != s_pay[e.data_offset:e.data_offset + e.data_byte_size]:
                        raise AssertionError("section %d entry %d payload mismatch" % (si, ei))

        # Re-extract & decode each added preview back to PNG.
        template_p0 = src_rp.read_part(src_rp.logicals[src_rp.find_logical(TEMPLATE_NAME)].first_resource)
        decoded_files: List[Dict[str, object]] = []
        for name in added_names:
            li = out_rp.find_logical(name)
            if li is None:
                raise AssertionError("added logical %r not found in output" % name)
            p0, p1, p2 = out_rp.logical_parts(li)
            if p0 != template_p0:
                raise AssertionError("%r part0 does not match vanilla template 151B header" % name)
            if len(p1) != PART1_SIZE or len(p2) != PART2_SIZE:
                raise AssertionError("%r part1/part2 size mismatch" % name)
            if p1[-PART2_SIZE:] != p2:
                raise AssertionError("%r part2 != part1 tail" % name)
            rgba = decode_bc3(p1, TEX_SIZE, TEX_SIZE)
            stem = name.replace("#default", "")
            dec_png = os.path.join(decode_out_dir, f"{stem}_decoded_from_rpack.png")
            Image.fromarray(rgba, "RGBA").save(dec_png)
            # Also decode mip2 (64x64) from part2 to verify low-res tail.
            mip2_rgba = decode_bc3(p2, 64, 64)
            mip2_png = os.path.join(decode_out_dir, f"{stem}_mip2_64x64.png")
            Image.fromarray(mip2_rgba, "RGBA").save(mip2_png)
            decoded_files.append({
                "name": name,
                "logical_index": li,
                "part0_matches_template": True,
                "part1_size": len(p1),
                "part2_size": len(p2),
                "part2_matches_part1_tail": True,
                "decoded_png": dec_png,
                "mip2_png": mip2_png,
            })

        return {
            "orig_logicals": orig_log_count,
            "orig_entries": orig_ent_count,
            "new_logicals": len(out_rp.logicals),
            "new_entries": len(out_rp.entries),
            "zero_shift_verified": True,
            "decoded": decoded_files,
        }
    finally:
        src_rp.close()
        out_rp.close()


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def _parse_item_spec(spec: str) -> Tuple[str, str, Dict[str, float]]:
    """Parse ``logical_name=image_path[:key=val,...]``."""
    if "=" not in spec:
        raise argparse.ArgumentTypeError("Item must be NAME=PATH[:opts], got %r" % (spec,))
    name, rest = spec.split("=", 1)
    # Split optional tuning suffix using ';' so Windows drive letters (F:\...) are safe.
    parts = rest.split(";")
    img_path = parts[0]
    opts: Dict[str, float] = {}
    for kv in parts[1:]:
        if not kv:
            continue
        k, v = kv.split("=", 1)
        opts[k.strip()] = float(v.strip())
    return name.strip(), img_path.strip(), opts


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="Build DL1 shop preview textures and inject them into menu_shop_items_PC.rpack."
    )
    ap.add_argument(
        "--item",
        action="append",
        required=True,
        help="Logical resource and source image: NAME=PATH[;rotate=-61;span=216;brightness=1.15;contrast=1.1;saturation=1.0]",
    )
    ap.add_argument("--out-dir", required=True, help="Directory for preview PNGs and verification outputs.")
    ap.add_argument("--src-rpack", default=None, help="Source menu_shop_items_PC.rpack (read-only).")
    ap.add_argument("--out-rpack", default=None, help="Output rpack path to write.")
    ap.add_argument("--template", default=TEMPLATE_NAME, help="Template logical resource name.")
    ap.add_argument("--rotate", type=float, default=-57.0, help="Default rotation degrees (PIL CCW; negative = CW).")
    ap.add_argument("--span", type=int, default=218, help="Default max bounding span in pixels inside 256x256.")
    ap.add_argument("--bg-thresh", type=float, default=5.5, help="Flood-fill background distance threshold.")
    ap.add_argument("--fg-thresh", type=float, default=16.0, help="Anti-alias foreground distance threshold.")
    ap.add_argument("--verify", action="store_true", help="Run zero-shift and round-trip decode verification.")
    args = ap.parse_args(argv)

    os.makedirs(args.out_dir, exist_ok=True)
    additions: List[rpack.LogicalAddition] = []
    added_names: List[str] = []

    for spec in args.item:
        name, img_path, opts = _parse_item_spec(spec)
        stem = name.replace("#default", "")
        print(f"[preview] {name} <- {img_path} (opts={opts})")
        src_img = Image.open(img_path)
        matted = matte_render(
            src_img,
            bg_thresh=opts.get("bg_thresh", args.bg_thresh),
            fg_thresh=opts.get("fg_thresh", args.fg_thresh),
        )
        preview = compose_preview(
            matted,
            rotate_deg=opts.get("rotate", args.rotate),
            target_span=int(opts.get("span", args.span)),
            brightness=opts.get("brightness", 1.0),
            contrast=opts.get("contrast", 1.0),
            saturation=opts.get("saturation", 1.0),
        )
        png_path = os.path.join(args.out_dir, f"{stem}_preview_256.png")
        preview.save(png_path)
        arr = np.array(preview)
        ys, xs = np.where(arr[:, :, 3] > 16)
        print(
            f"  saved {png_path}: bbox x=[{xs.min()}..{xs.max()}] ({xs.max()-xs.min()+1}px), "
            f"y=[{ys.min()}..{ys.max()}] ({ys.max()-ys.min()+1}px)"
        )

        if args.src_rpack and args.out_rpack:
            p0, p1, p2 = build_texture_parts(preview)
            additions.append(rpack.LogicalAddition(
                name=name,
                parts=[p0, p1, p2],
                template_name=args.template,
            ))
            added_names.append(name)

    if args.src_rpack and args.out_rpack:
        stage_dir = os.path.join(args.out_dir, "stage")
        print(f"[rpack] writing {args.out_rpack} ...")
        report = rpack.write_rpack(
            src_path=args.src_rpack,
            out_path=args.out_rpack,
            additions=additions,
            stage_dir=stage_dir,
            append_replaced=True,
            stream_untouched=True,
        )
        print(f"  size={report['size']} sha256={report['sha256']}")

        if args.verify:
            print("[verify] checking zero-shift & round-trip BC3 decode ...")
            vrep = verify_rpack(args.src_rpack, args.out_rpack, added_names, args.out_dir)
            report["verify"] = vrep
            print(
                f"  OK: orig {vrep['orig_logicals']} logicals / {vrep['orig_entries']} entries "
                f"-> new {vrep['new_logicals']} logicals / {vrep['new_entries']} entries (zero shift verified)"
            )

        rep_path = os.path.join(args.out_dir, "build_report.json")
        with open(rep_path, "w", encoding="utf-8") as fh:
            json.dump(report, fh, indent=2)
        print(f"  report saved: {rep_path}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
