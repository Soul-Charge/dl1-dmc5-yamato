"""DL1 RP6 3-part texture (0x20 / 0x21 / 0x22) parser, encoder, and verifier.

Verified against all 2,053 texture resources in Dying Light ``weapons_PC.rpack``.

Binary layout of part 0x20 (fixed 151 bytes, little-endian):
    0x00  u16   width
    0x02  u16   height
    0x04  u16   depth       (1 for 2D textures)
    0x06  u16   array_size  (1 for 2D textures)
    0x08  u8    mip_count   (full chain down to 1x1, e.g. 512x512 -> 10, 1024x1024 -> 11)
    0x09  3*u8  reserved    (0, 0, 0)
    0x0C  u32   format      (0x11 = DXT1/BC1, 0x13 = DXT5/BC3, 0x02 = RGBA8, 0x0F = A8/L8)
    0x10  u32   flags       (0)
    0x14  u16   reserved2   (0)
    0x16  u8    mip_tail_bf ((tail_start << 1) | 1 when mip_count > 1, else 0)
                            where tail_start is the first mip index with max(w>>i, h>>i) <= 64
    0x17  16*(u32 offset, u32 size)  mip byte offset & size table in part 0x21 (128 bytes)

Total size = 23 + 128 = 151 bytes.

Part 0x21 (section type 0x21, uncompressed in weapons_PC.rpack):
    Concatenated raw BC1/BC3 blocks for mip levels 0 .. mip_count-1.
    Identical byte-for-byte to a standard DDS file body after the 128-byte header.

Part 0x22 (section type 0x22, zlib-compressed in weapons_PC.rpack):
    Resident low-res mip tail starting at ``tail_start`` through ``mip_count-1``.
    Always equals ``part21[mip_table[tail_start].offset:]`` (i.e. ``part21.endswith(part22)``).

DL1 channel conventions (verified on wn_short_sword_c & wn_sword_scifi):
    - Diffuse (DXT5):  RGB = albedo, A = specular/gloss (for 2-tex weapon shaders)
    - Diffuse (DXT1):  RGB = albedo (for 4-tex weapon shaders with separate _spc)
    - Normal  (DXT5):  DXT5nm swizzle -> R=0, G=normal.y, B=0, A=normal.x
    - Specular(DXT5):  RGB = specular color/intensity, A = gloss/smoothness
    - Emissive(DXT1/5):RGB = self-illumination color (black = no glow)
"""

from __future__ import annotations

import io
import math
import struct
from dataclasses import dataclass
from typing import List, Optional, Sequence, Tuple

import numpy as np
from PIL import Image

FMT_RGBA8 = 0x02
FMT_DXT1 = 0x11
FMT_DXT5 = 0x13

FMT_NAMES = {
    FMT_RGBA8: "RGBA8",
    FMT_DXT1: "DXT1",
    FMT_DXT5: "DXT5",
}

FMT_FOURCC = {
    FMT_DXT1: b"DXT1",
    FMT_DXT5: b"DXT5",
}

FMT_BLOCK_BYTES = {
    FMT_DXT1: 8,
    FMT_DXT5: 16,
}

HEADER_0X20_SIZE = 151
MAX_MIP_ENTRIES = 16
RESIDENT_TAIL_MAX_DIM = 64


@dataclass
class TexHeader:
    width: int
    height: int
    depth: int
    array_size: int
    mip_count: int
    fmt: int
    flags: int
    mip_tail_bf: int
    mips: List[Tuple[int, int]]  # (offset, size) for each mip

    @property
    def tail_start(self) -> int:
        return self.mip_tail_bf >> 1

    @property
    def has_tail(self) -> bool:
        return bool(self.mip_tail_bf & 1)

    @property
    def total_size(self) -> int:
        if not self.mips:
            return 0
        off, sz = self.mips[-1]
        return off + sz

    @property
    def tail_size(self) -> int:
        if not self.mips:
            return 0
        ts = min(self.tail_start, len(self.mips) - 1)
        return self.total_size - self.mips[ts][0]


def calc_mip_count(width: int, height: int) -> int:
    return int(math.floor(math.log2(max(width, height)))) + 1


def calc_mip_size(width: int, height: int, fmt: int) -> int:
    if fmt in FMT_BLOCK_BYTES:
        bw = max(1, (width + 3) // 4)
        bh = max(1, (height + 3) // 4)
        return bw * bh * FMT_BLOCK_BYTES[fmt]
    if fmt == FMT_RGBA8:
        return width * height * 4
    raise ValueError(f"Unsupported format id: 0x{fmt:x}")


def calc_tail_start(width: int, height: int, mip_count: int) -> int:
    for i in range(mip_count):
        mw = max(1, width >> i)
        mh = max(1, height >> i)
        if max(mw, mh) <= RESIDENT_TAIL_MAX_DIM:
            return i
    return max(0, mip_count - 1)


def parse_header_0x20(data: bytes) -> TexHeader:
    if len(data) != HEADER_0X20_SIZE:
        raise ValueError(f"0x20 header must be {HEADER_0X20_SIZE} bytes, got {len(data)}")
    w, h, d, arr, mips, b9, b10, b11, fmt, flags, r2, tail_bf = struct.unpack_from(
        "<HHHHBBBBIIHB", data, 0
    )
    mip_list: List[Tuple[int, int]] = []
    for i in range(mips):
        off, sz = struct.unpack_from("<II", data, 23 + i * 8)
        mip_list.append((off, sz))
    return TexHeader(
        width=w,
        height=h,
        depth=d,
        array_size=arr,
        mip_count=mips,
        fmt=fmt,
        flags=flags,
        mip_tail_bf=tail_bf,
        mips=mip_list,
    )


def build_header_0x20(
    width: int,
    height: int,
    fmt: int,
    mip_count: Optional[int] = None,
    tail_start: Optional[int] = None,
) -> bytes:
    if mip_count is None:
        mip_count = calc_mip_count(width, height)
    if mip_count < 1 or mip_count > MAX_MIP_ENTRIES:
        raise ValueError(f"Invalid mip_count {mip_count}")
    if tail_start is None:
        tail_start = calc_tail_start(width, height, mip_count)
    tail_bf = ((tail_start << 1) | 1) if mip_count > 1 else 0

    buf = bytearray(HEADER_0X20_SIZE)
    struct.pack_into(
        "<HHHHBBBBIIHB",
        buf,
        0,
        width,
        height,
        1,
        1,
        mip_count,
        0,
        0,
        0,
        fmt,
        0,
        0,
        tail_bf,
    )
    cur = 0
    for i in range(mip_count):
        mw = max(1, width >> i)
        mh = max(1, height >> i)
        sz = calc_mip_size(mw, mh, fmt)
        struct.pack_into("<II", buf, 23 + i * 8, cur, sz)
        cur += sz
    return bytes(buf)


def make_dds_header(width: int, height: int, mip_count: int, fmt: int) -> bytes:
    if fmt not in FMT_FOURCC:
        raise ValueError(f"No DDS FourCC for fmt 0x{fmt:x}")
    hdr = bytearray(128)
    hdr[0:4] = b"DDS "
    struct.pack_into("<I", hdr, 4, 124)
    # DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT
    struct.pack_into("<I", hdr, 8, 0x00021007)
    struct.pack_into("<II", hdr, 12, height, width)
    struct.pack_into("<I", hdr, 28, mip_count)
    struct.pack_into("<II", hdr, 76, 32, 0x4)  # DDPF_FOURCC
    hdr[84:88] = FMT_FOURCC[fmt]
    # DDSCAPS_COMPLEX | DDSCAPS_TEXTURE | DDSCAPS_MIPMAP
    struct.pack_into("<I", hdr, 108, 0x00401008)
    return bytes(hdr)


def _pad_to_4x4(arr: np.ndarray) -> np.ndarray:
    h, w, c = arr.shape
    ph = (4 - (h % 4)) % 4
    pw = (4 - (w % 4)) % 4
    if ph == 0 and pw == 0:
        return arr
    return np.pad(arr, ((0, ph), (0, pw), (0, 0)), mode="edge")


def _rgb888_to_rgb565(rgb: np.ndarray) -> np.ndarray:
    """rgb: (..., 3) float/uint8 -> uint16 RGB565."""
    r = np.clip(np.round(rgb[..., 0] * (31.0 / 255.0)), 0, 31).astype(np.uint16)
    g = np.clip(np.round(rgb[..., 1] * (63.0 / 255.0)), 0, 63).astype(np.uint16)
    b = np.clip(np.round(rgb[..., 2] * (31.0 / 255.0)), 0, 31).astype(np.uint16)
    return (r << 11) | (g << 5) | b


def _rgb565_to_rgb888(c565: np.ndarray) -> np.ndarray:
    """c565: (...) uint16 -> (..., 3) float32 in [0, 255]."""
    r = ((c565 >> 11) & 31).astype(np.float32)
    g = ((c565 >> 5) & 63).astype(np.float32)
    b = (c565 & 31).astype(np.float32)
    r = (r * 255.0) / 31.0
    g = (g * 255.0) / 63.0
    b = (b * 255.0) / 31.0
    return np.stack([r, g, b], axis=-1)


def _encode_dxt1_blocks(rgb: np.ndarray) -> np.ndarray:
    """Vectorized BC1/DXT1 4-color block encoder (no 1-bit alpha).

    Input ``rgb``: uint8 array of shape (H, W, 3).
    Returns uint8 array of shape (N_blocks, 8).
    """
    padded = _pad_to_4x4(rgb)
    h, w, _ = padded.shape
    bh, bw = h // 4, w // 4
    # Reshape into (N, 16, 3) float32
    blocks = padded.reshape(bh, 4, bw, 4, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 3).astype(np.float32)
    n = blocks.shape[0]

    # Bounding-box + inset endpoint selection (fast, high quality, zero degenerate PCA issues)
    cmin = blocks.min(axis=1)  # (N, 3)
    cmax = blocks.max(axis=1)  # (N, 3)
    inset = (cmax - cmin) * (1.0 / 16.0)
    e0 = np.clip(cmax - inset, 0.0, 255.0)
    e1 = np.clip(cmin + inset, 0.0, 255.0)

    # Refine endpoints along principal diagonal direction using covariance projection
    mean = blocks.mean(axis=1, keepdims=True)
    centered = blocks - mean
    axis = cmax - cmin  # (N, 3)
    norm = np.linalg.norm(axis, axis=1, keepdims=True)
    valid = norm[:, 0] > 1e-3
    if np.any(valid):
        # 2 power-iteration steps for dominant eigenvector of 3x3 covariance
        v = np.where(norm > 1e-3, axis / np.maximum(norm, 1e-6), np.array([1.0, 1.0, 1.0], dtype=np.float32))
        cov = np.einsum("npi,npj->nij", centered, centered)  # (N, 3, 3)
        for _ in range(2):
            v2 = np.einsum("nij,nj->ni", cov, v)
            vn = np.linalg.norm(v2, axis=1, keepdims=True)
            v = np.where(vn > 1e-6, v2 / np.maximum(vn, 1e-6), v)
        proj = np.einsum("npi,ni->np", centered, v)  # (N, 16)
        idx_min = np.argmin(proj, axis=1)
        idx_max = np.argmax(proj, axis=1)
        ar = np.arange(n)
        pmin = blocks[ar, idx_min]
        pmax = blocks[ar, idx_max]
        e0 = np.where(valid[:, None], pmax, e0)
        e1 = np.where(valid[:, None], pmin, e1)

    c0 = _rgb888_to_rgb565(e0)
    c1 = _rgb888_to_rgb565(e1)

    # Ensure c0 > c1 for 4-color opaque mode
    swap = c0 < c1
    c0_f = np.where(swap, c1, c0)
    c1_f = np.where(swap, c0, c1)

    # Handle constant-color blocks (c0 == c1) cleanly
    eq = c0_f == c1_f

    p0 = _rgb565_to_rgb888(c0_f)  # (N, 3)
    p1 = _rgb565_to_rgb888(c1_f)  # (N, 3)
    p2 = (2.0 * p0 + p1) / 3.0
    p3 = (p0 + 2.0 * p1) / 3.0
    palette = np.stack([p0, p1, p2, p3], axis=1)  # (N, 4, 3)

    # Perceptual weights (R, G, B) = (0.3, 0.59, 0.11) for better visual fidelity
    diff = blocks[:, :, None, :] - palette[:, None, :, :]  # (N, 16, 4, 3)
    dist = diff[..., 0] ** 2 * 0.30 + diff[..., 1] ** 2 * 0.59 + diff[..., 2] ** 2 * 0.11
    indices = np.argmin(dist, axis=2).astype(np.uint32)  # (N, 16)
    indices = np.where(eq[:, None], np.uint32(0), indices)

    # Pack 16 2-bit indices into one uint32 per block
    shifts = (np.arange(16, dtype=np.uint32) * 2)[None, :]
    bits = np.bitwise_or.reduce(indices << shifts, axis=1)

    out = np.empty((n, 8), dtype=np.uint8)
    out[:, 0] = (c0_f & 0xFF).astype(np.uint8)
    out[:, 1] = ((c0_f >> 8) & 0xFF).astype(np.uint8)
    out[:, 2] = (c1_f & 0xFF).astype(np.uint8)
    out[:, 3] = ((c1_f >> 8) & 0xFF).astype(np.uint8)
    out[:, 4] = (bits & 0xFF).astype(np.uint8)
    out[:, 5] = ((bits >> 8) & 0xFF).astype(np.uint8)
    out[:, 6] = ((bits >> 16) & 0xFF).astype(np.uint8)
    out[:, 7] = ((bits >> 24) & 0xFF).astype(np.uint8)
    return out


def _encode_dxt5_alpha_blocks(alpha: np.ndarray) -> np.ndarray:
    """Vectorized BC3/DXT5 8-level alpha block encoder.

    Input ``alpha``: uint8 array of shape (H, W).
    Returns uint8 array of shape (N_blocks, 8).
    """
    padded = _pad_to_4x4(alpha[:, :, None])[:, :, 0]
    h, w = padded.shape
    bh, bw = h // 4, w // 4
    blocks = padded.reshape(bh, 4, bw, 4).transpose(0, 2, 1, 3).reshape(-1, 16)
    n = blocks.shape[0]

    a0 = blocks.max(axis=1).astype(np.uint16)
    a1 = blocks.min(axis=1).astype(np.uint16)

    # Build 8-value palette (a0 > a1 mode; if a0 == a1, index 0 gives exact value)
    a0f = a0.astype(np.float32)
    a1f = a1.astype(np.float32)
    pal = np.stack(
        [
            a0f,
            a1f,
            (6.0 * a0f + 1.0 * a1f) / 7.0,
            (5.0 * a0f + 2.0 * a1f) / 7.0,
            (4.0 * a0f + 3.0 * a1f) / 7.0,
            (3.0 * a0f + 4.0 * a1f) / 7.0,
            (2.0 * a0f + 5.0 * a1f) / 7.0,
            (1.0 * a0f + 6.0 * a1f) / 7.0,
        ],
        axis=1,
    )  # (N, 8)

    bf = blocks.astype(np.float32)
    dist = np.abs(bf[:, :, None] - pal[:, None, :])  # (N, 16, 8)
    idx = np.argmin(dist, axis=2).astype(np.uint64)  # (N, 16)
    idx = np.where((a0 == a1)[:, None], np.uint64(0), idx)

    shifts = (np.arange(16, dtype=np.uint64) * 3)[None, :]
    bits = np.bitwise_or.reduce(idx << shifts, axis=1)  # 48-bit packed

    out = np.empty((n, 8), dtype=np.uint8)
    out[:, 0] = a0.astype(np.uint8)
    out[:, 1] = a1.astype(np.uint8)
    for k in range(6):
        out[:, 2 + k] = ((bits >> np.uint64(k * 8)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def encode_dxt1_numpy(rgba: np.ndarray) -> bytes:
    """Encode an (H, W, 3) or (H, W, 4) uint8 array to raw BC1/DXT1 bytes."""
    return _encode_dxt1_blocks(rgba[:, :, :3]).tobytes()


def encode_dxt5_numpy(rgba: np.ndarray) -> bytes:
    """Encode an (H, W, 4) uint8 array to raw BC3/DXT5 bytes."""
    a_blk = _encode_dxt5_alpha_blocks(rgba[:, :, 3])
    c_blk = _encode_dxt1_blocks(rgba[:, :, :3])
    return np.concatenate([a_blk, c_blk], axis=1).tobytes()


def swizzle_normal_to_dxt5nm(rgba: np.ndarray) -> np.ndarray:
    """Convert tangent-space RGB normal map to DL1 DXT5nm (R=0, G=Y, B=0, A=X).

    Re-normalizes (X, Y, Z) per pixel so downsampled mip levels stay unit-length.
    """
    nx = (rgba[:, :, 0].astype(np.float32) / 255.0) * 2.0 - 1.0
    ny = (rgba[:, :, 1].astype(np.float32) / 255.0) * 2.0 - 1.0
    nz = (rgba[:, :, 2].astype(np.float32) / 255.0) * 2.0 - 1.0
    length = np.sqrt(nx * nx + ny * ny + nz * nz)
    safe = np.maximum(length, 1e-6)
    nx = np.where(length > 1e-3, nx / safe, 0.0)
    ny = np.where(length > 1e-3, ny / safe, 0.0)

    out = np.zeros_like(rgba, dtype=np.uint8)
    out[:, :, 1] = np.clip(np.round((ny * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8)
    out[:, :, 3] = np.clip(np.round((nx * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8)
    return out


def encode_image_to_3part(
    img: Image.Image,
    fmt: int = FMT_DXT5,
    dxt5nm: bool = False,
) -> Tuple[bytes, bytes, bytes]:
    """Encode a PIL Image into DL1 RP6 3-part texture bytes ``(part20, part21, part22)``."""
    rgba_img = img.convert("RGBA")
    w, h = rgba_img.size
    if w % 8 != 0 or h % 8 != 0:
        raise ValueError(f"DL1 textures require width & height divisible by 8, got {w}x{h}")
    if dxt5nm and fmt != FMT_DXT5:
        raise ValueError("DXT5nm requires FMT_DXT5 (0x13)")

    mip_count = calc_mip_count(w, h)
    p20 = build_header_0x20(w, h, fmt, mip_count=mip_count)
    hdr = parse_header_0x20(p20)

    chunks: List[bytes] = []
    for i in range(mip_count):
        mw = max(1, w >> i)
        mh = max(1, h >> i)
        if i == 0:
            mip_img = rgba_img
        else:
            mip_img = rgba_img.resize((mw, mh), Image.LANCZOS)
        arr = np.array(mip_img, dtype=np.uint8)
        if dxt5nm:
            arr = swizzle_normal_to_dxt5nm(arr)
        if fmt == FMT_DXT1:
            blk = encode_dxt1_numpy(arr)
        elif fmt == FMT_DXT5:
            blk = encode_dxt5_numpy(arr)
        else:
            raise ValueError(f"Unsupported encode format: 0x{fmt:x}")
        expected_sz = hdr.mips[i][1]
        if len(blk) != expected_sz:
            raise RuntimeError(f"Mip {i} ({mw}x{mh}) size mismatch: {len(blk)} != {expected_sz}")
        chunks.append(blk)

    p21 = b"".join(chunks)
    if len(p21) != hdr.total_size:
        raise RuntimeError(f"part21 total size mismatch: {len(p21)} != {hdr.total_size}")
    tail_off = hdr.mips[hdr.tail_start][0]
    p22 = p21[tail_off:]
    return p20, p21, p22


def encode_dds_to_3part(dds_bytes: bytes) -> Tuple[bytes, bytes, bytes]:
    """Losslessly wrap a standard DXT1/DXT5 DDS (with full mip chain) into DL1 3-part."""
    if len(dds_bytes) < 128 or dds_bytes[:4] != b"DDS ":
        raise ValueError("Not a valid standard DDS file")
    h, w = struct.unpack_from("<II", dds_bytes, 12)
    mips = struct.unpack_from("<I", dds_bytes, 28)[0]
    fourcc = dds_bytes[84:88]
    if fourcc == b"DXT1":
        fmt = FMT_DXT1
    elif fourcc == b"DXT5":
        fmt = FMT_DXT5
    else:
        raise ValueError(f"Unsupported DDS FourCC: {fourcc!r}")
    full_mips = calc_mip_count(w, h)
    if mips != full_mips:
        raise ValueError(f"DDS mip count {mips} != full chain {full_mips}")
    p20 = build_header_0x20(w, h, fmt, mip_count=mips)
    hdr = parse_header_0x20(p20)
    p21 = dds_bytes[128:]
    if len(p21) != hdr.total_size:
        raise ValueError(f"DDS body length {len(p21)} != expected {hdr.total_size}")
    p22 = p21[hdr.mips[hdr.tail_start][0] :]
    return p20, p21, p22


def decode_3part_to_image(
    p20: bytes,
    p21: bytes,
    p22: Optional[bytes] = None,
) -> Tuple[Image.Image, TexHeader]:
    """Verify 3-part consistency and decode mip 0 to a PIL RGBA Image."""
    hdr = parse_header_0x20(p20)
    if len(p21) != hdr.total_size:
        raise ValueError(f"part21 length {len(p21)} != header total_size {hdr.total_size}")
    if p22 is not None:
        expected_tail = p21[hdr.mips[hdr.tail_start][0] :]
        if p22 != expected_tail:
            raise ValueError(
                f"part22 mismatch: len={len(p22)} vs expected_tail={len(expected_tail)}"
            )
    dds = make_dds_header(hdr.width, hdr.height, hdr.mip_count, hdr.fmt) + p21
    im = Image.open(io.BytesIO(dds)).convert("RGBA")
    return im, hdr
