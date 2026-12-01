#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
DMC5 RE Engine KPKA v4 (.pak) Reader & MurmurHash3 Path Resolver.
Supports patch priority order (patch_008 -> ... -> patch_005 -> ... -> re_chunk_000.pak)
and dual zstd decompression (native `zstandard` module or ctypes `libzstd.dll`).
"""

import ctypes
import os
import struct
import zlib
from typing import Dict, Iterator, List, Optional, Tuple

DEFAULT_DMC5_DIR = r"G:\SteamLibrary\steamapps\common\Devil May Cry 5"
DEFAULT_LIBZSTD_DLL = r"D:\Git\mingw64\bin\libzstd.dll"

PAK_PRIORITY_ORDER = [
    "re_chunk_000.pak.patch_008.pak",
    "re_chunk_000.pak.patch_007.pak",
    "re_chunk_000.pak.patch_006.pak",
    "re_chunk_000.pak.patch_005.pak",
    "re_chunk_000.pak.patch_004.pak",
    "re_chunk_000.pak.patch_003.pak",
    "re_chunk_000.pak.patch_002.pak",
    "re_chunk_000.pak.patch_001.pak",
    "re_chunk_000.pak",
]


def _build_zstd_decompressor(dll_path: str = DEFAULT_LIBZSTD_DLL):
    try:
        import zstandard  # type: ignore

        dctx = zstandard.ZstdDecompressor()

        def _decomp_mod(raw: bytes, usize: int) -> bytes:
            return dctx.decompress(raw, max_output_size=max(usize, len(raw) * 10, 65536))

        return _decomp_mod
    except ImportError:
        pass

    if not os.path.exists(dll_path):
        raise RuntimeError(f"Neither zstandard module nor {dll_path} found.")

    zdll = ctypes.CDLL(dll_path)
    zdll.ZSTD_decompress.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    zdll.ZSTD_decompress.restype = ctypes.c_size_t
    zdll.ZSTD_isError.argtypes = [ctypes.c_size_t]
    zdll.ZSTD_isError.restype = ctypes.c_uint

    def _decomp_dll(raw: bytes, usize: int) -> bytes:
        cap = max(usize, len(raw) * 8, 65536)
        buf = ctypes.create_string_buffer(cap)
        res = zdll.ZSTD_decompress(buf, cap, raw, len(raw))
        if zdll.ZSTD_isError(res):
            # Retry once with larger buffer if uncompressed size metadata was underestimated
            cap2 = cap * 4
            buf2 = ctypes.create_string_buffer(cap2)
            res = zdll.ZSTD_decompress(buf2, cap2, raw, len(raw))
            if zdll.ZSTD_isError(res):
                raise RuntimeError(f"ZSTD_decompress failed with code {res}")
            return buf2.raw[:res]
        return buf.raw[:res]

    return _decomp_dll


_ZSTD_DECOMP = _build_zstd_decompressor()


def mmh3_32(key_bytes: bytes, seed: int = 0xFFFFFFFF) -> int:
    """MurmurHash3 x86_32 used by RE Engine KPKA v4."""
    length = len(key_bytes)
    nblocks = length // 4
    h1 = seed & 0xFFFFFFFF
    c1 = 0xCC9E2D51
    c2 = 0x1B873593
    for bs in range(0, nblocks * 4, 4):
        k1 = struct.unpack_from("<I", key_bytes, bs)[0]
        k1 = (k1 * c1) & 0xFFFFFFFF
        k1 = ((k1 << 15) | (k1 >> 17)) & 0xFFFFFFFF
        k1 = (k1 * c2) & 0xFFFFFFFF
        h1 ^= k1
        h1 = ((h1 << 13) | (h1 >> 19)) & 0xFFFFFFFF
        h1 = (h1 * 5 + 0xE6546B64) & 0xFFFFFFFF
    ti = nblocks * 4
    k1 = 0
    rem = length & 3
    if rem >= 3:
        k1 ^= key_bytes[ti + 2] << 16
    if rem >= 2:
        k1 ^= key_bytes[ti + 1] << 8
    if rem >= 1:
        k1 ^= key_bytes[ti]
        k1 = (k1 * c1) & 0xFFFFFFFF
        k1 = ((k1 << 15) | (k1 >> 17)) & 0xFFFFFFFF
        k1 = (k1 * c2) & 0xFFFFFFFF
        h1 ^= k1
    h1 ^= length
    h1 ^= h1 >> 16
    h1 = (h1 * 0x85EBCA6B) & 0xFFFFFFFF
    h1 ^= h1 >> 13
    h1 = (h1 * 0xC2B2AE35) & 0xFFFFFFFF
    h1 ^= h1 >> 16
    return h1


def pak_hashes(path_str: str) -> Tuple[int, int]:
    """Return (hash_lower_utf16le, hash_upper_utf16le) for a KPKA path."""
    norm = path_str.replace("\\", "/")
    return (
        mmh3_32(norm.lower().encode("utf-16-le")),
        mmh3_32(norm.upper().encode("utf-16-le")),
    )


def decompress_entry(f, off: int, csize: int, usize: int, flags: int) -> bytes:
    f.seek(off)
    raw = f.read(csize)
    comp = flags & 0xF
    if comp == 0 or csize == usize:
        return raw
    if comp == 1:
        return zlib.decompress(raw, -15)
    if comp == 2:
        return _ZSTD_DECOMP(raw, usize)
    return raw


class PakArchiveSet:
    """Manages DMC5 .pak archives in patch priority order."""

    def __init__(self, dmc5_dir: str = DEFAULT_DMC5_DIR, pak_names: Optional[List[str]] = None):
        self.dmc5_dir = dmc5_dir
        names = pak_names if pak_names is not None else PAK_PRIORITY_ORDER
        # List of (pak_name, full_path, hash_map, ordered_entries)
        self.paks: List[
            Tuple[
                str,
                str,
                Dict[Tuple[int, int], Tuple[int, int, int, int, int]],
                List[Tuple[int, int, int, int, int, int, int]],
            ]
        ] = []
        for pn in names:
            fp = os.path.join(dmc5_dir, pn)
            if not os.path.exists(fp):
                continue
            with open(fp, "rb") as f:
                hdr = f.read(16)
                magic, maj, minv, feat, count, _sig = struct.unpack("<4sBBHII", hdr)
                if magic != b"KPKA" or maj != 4:
                    raise ValueError(f"Unsupported pak header in {fp}: {magic} v{maj}.{minv}")
                tbl = f.read(count * 48)
            hmap: Dict[Tuple[int, int], Tuple[int, int, int, int, int]] = {}
            ordered: List[Tuple[int, int, int, int, int, int, int]] = []
            for i in range(count):
                hl, hu, off, csize, usize, flags, _csum = struct.unpack_from("<IIQQQQQ", tbl, i * 48)
                hmap[(hl, hu)] = (i, off, csize, usize, flags)
                ordered.append((i, hl, hu, off, csize, usize, flags))
            self.paks.append((pn, fp, hmap, ordered))

    def lookup_exact(self, full_pak_path: str) -> Optional[Tuple[str, int, bytes]]:
        """Look up an exact KPKA path (e.g. 'natives/x64/.../foo.tex.11') in priority order."""
        h = pak_hashes(full_pak_path)
        for pn, fp, hmap, _ordered in self.paks:
            if h in hmap:
                idx, off, csize, usize, flags = hmap[h]
                with open(fp, "rb") as f:
                    data = decompress_entry(f, off, csize, usize, flags)
                return pn, idx, data
        return None

    def resolve_asset(
        self,
        rel_path_with_ver: str,
        streaming_first: bool = True,
    ) -> Optional[Tuple[str, int, str, bytes]]:
        """
        Resolve 'Character/Weapon/wp03_000/wp03_000_ALBM.tex.11' checking
        natives/x64/streaming/ first (if streaming_first) then natives/x64/.
        """
        rel = rel_path_with_ver.replace("\\", "/").lstrip("/")
        if rel.startswith("natives/"):
            res = self.lookup_exact(rel)
            if res:
                return res[0], res[1], rel, res[2]
            return None
        prefixes = (
            ["natives/x64/streaming/", "natives/x64/"]
            if streaming_first
            else ["natives/x64/", "natives/x64/streaming/"]
        )
        for pref in prefixes:
            cand = pref + rel
            res = self.lookup_exact(cand)
            if res:
                return res[0], res[1], cand, res[2]
        return None

    def read_by_index(self, pak_name: str, entry_index: int) -> bytes:
        for pn, fp, _hmap, ordered in self.paks:
            if pn == pak_name:
                _i, _hl, _hu, off, csize, usize, flags = ordered[entry_index]
                with open(fp, "rb") as f:
                    return decompress_entry(f, off, csize, usize, flags)
        raise KeyError(f"PAK not loaded: {pak_name}")

    def iter_pak_entries(
        self, pak_name: str
    ) -> Iterator[Tuple[int, int, int, int, int, int, int, str]]:
        for pn, fp, _hmap, ordered in self.paks:
            if pn == pak_name:
                for item in ordered:
                    yield (*item, fp)
                return
        raise KeyError(f"PAK not loaded: {pak_name}")
