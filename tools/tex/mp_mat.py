"""DL1 ``optimized_dx11.mp`` (ABDM) compiled material database reader and patcher.

Retail Dying Light loads all 25,900 compiled materials from ``DW/Data/optimized_dx11.mp``
(magic ``ABDM``). Loose ``.mat`` / ``.dmt`` text scripts are only compiled by DevTools
when shaders (``.met``) are present; the retail client looks up materials by 32-bit
string hash via binary search in the ``materials`` index table of ``optimized_dx11.mp``.

Hash algorithm (verified 42,295 / 42,295 = 100% against ``optimized_dx11.mp``):
    ``abdm_hash(s) = zlib.crc32(s.encode("ascii"), 0x811C9DC5) & 0xFFFFFFFF``

Zero-shift append patching strategy:
    Every existing section's data pool and index table stays at its exact original file
    offset. New NUL-terminated strings, new material records, and the updated sorted
    ``strings`` and ``materials`` index tables are appended to the end of the file, and
    only the two 48-byte section header entries for ``strings`` and ``materials`` are
    updated in the header directory. All other 14 sections remain untouched byte-for-byte.
"""

from __future__ import annotations

import bisect
import struct
import zlib
from dataclasses import dataclass
from typing import Dict, List, Optional, Sequence, Tuple

ABDM_MAGIC = b"ABDM"
ABDM_SEED = 0x811C9DC5
SEC_ENTRY_SIZE = 48
IDX_ENTRY_SIZE = 16


def abdm_hash(text: str) -> int:
    """Compute the exact 32-bit ABDM string hash used by Dying Light."""
    return zlib.crc32(text.encode("ascii"), ABDM_SEED) & 0xFFFFFFFF


@dataclass
class SectionDesc:
    index: int
    name: str
    count1: int
    count2: int
    data_off: int
    reserved: int


@dataclass
class MaterialSpec:
    """Declarative request to clone a vanilla material with custom texture bindings."""

    new_name: str
    template_name: str
    # Mapping of old_dds_name -> new_dds_name (both including ".dds")
    tex_map: Dict[str, str]


class AbdmFile:
    """Reader and zero-shift append patcher for ``optimized_dx11.mp``."""

    def __init__(self, path: str):
        self.path = path
        with open(path, "rb") as f:
            self.raw = f.read()
        if len(self.raw) < 16 or self.raw[:4] != ABDM_MAGIC:
            raise ValueError(f"Not an ABDM material pack: {path}")
        _, self.sec_count, self.hdr_off, self.pad = struct.unpack_from("<4sIII", self.raw, 0)
        self.sections: List[SectionDesc] = []
        self.sec_by_name: Dict[str, SectionDesc] = {}
        for i in range(self.sec_count):
            off = self.hdr_off + i * SEC_ENTRY_SIZE
            name = self.raw[off : off + 32].split(b"\x00", 1)[0].decode("ascii")
            c1, c2, data_off, res = struct.unpack_from("<IIII", self.raw, off + 32)
            sd = SectionDesc(i, name, c1, c2, data_off, res)
            self.sections.append(sd)
            self.sec_by_name[name] = sd

        self._load_strings()
        self._load_materials()

    def _load_strings(self) -> None:
        sd = self.sec_by_name["strings"]
        self.string_entries: List[Tuple[int, int, int, int]] = []
        self.strings_by_hash: Dict[int, str] = {}
        for i in range(sd.count1):
            h, off, l1, l2 = struct.unpack_from("<IIII", self.raw, sd.data_off + i * IDX_ENTRY_SIZE)
            self.string_entries.append((h, off, l1, l2))
            text = self.raw[off : off + l1].rstrip(b"\x00").decode("ascii", "replace")
            self.strings_by_hash[h] = text

    def _load_materials(self) -> None:
        sd = self.sec_by_name["materials"]
        self.material_entries: List[Tuple[int, int, int, int]] = []
        self.mat_by_hash: Dict[int, Tuple[int, int, int]] = {}
        for i in range(sd.count1):
            h, off, l1, l2 = struct.unpack_from("<IIII", self.raw, sd.data_off + i * IDX_ENTRY_SIZE)
            self.material_entries.append((h, off, l1, l2))
            self.mat_by_hash[h] = (off, l1, l2)

    def lookup_material_binary(self, mat_name: str) -> Optional[bytes]:
        """Binary-search the materials table exactly as the engine does."""
        h = abdm_hash(mat_name)
        hashes = [e[0] for e in self.material_entries]
        pos = bisect.bisect_left(hashes, h)
        if pos < len(hashes) and hashes[pos] == h:
            _, off, l1, _ = self.material_entries[pos]
            return self.raw[off : off + l1]
        return None

    def inspect_material(self, mat_name: str) -> Dict[str, object]:
        blob = self.lookup_material_binary(mat_name)
        if blob is None:
            raise KeyError(f"Material not found: {mat_name}")
        u32s = struct.unpack_from("<" + "I" * (len(blob) // 4), blob, 0)
        const_count = u32s[4] & 0xFFFF
        tex_count = (u32s[4] >> 16) & 0xFFFF
        tex_start = 6 + const_count * 2
        textures = []
        for t in range(tex_count):
            base = tex_start + t * 3
            slot_flags = u32s[base]
            tex_hash = u32s[base + 1]
            tex_flag = u32s[base + 2]
            textures.append(
                {
                    "slot_flags": f"0x{slot_flags:08x}",
                    "tex_hash": f"0x{tex_hash:08x}",
                    "tex_name": self.strings_by_hash.get(tex_hash, "<unknown>"),
                    "tex_flag": tex_flag,
                }
            )
        return {
            "name": mat_name,
            "hash": f"0x{u32s[0]:08x}",
            "template_hash": f"0x{u32s[2]:08x}",
            "byte_len": len(blob),
            "const_count": const_count,
            "tex_count": tex_count,
            "textures": textures,
        }

    def clone_material_blob(self, spec: MaterialSpec) -> Tuple[int, bytes, List[str]]:
        """Clone a vanilla material blob, swapping its name hash and texture hashes."""
        tpl_blob = self.lookup_material_binary(spec.template_name)
        if tpl_blob is None:
            raise KeyError(f"Template material not found: {spec.template_name}")
        buf = bytearray(tpl_blob)
        new_h = abdm_hash(spec.new_name)
        struct.pack_into("<I", buf, 0, new_h)

        u32s = struct.unpack_from("<" + "I" * (len(buf) // 4), buf, 0)
        const_count = u32s[4] & 0xFFFF
        tex_count = (u32s[4] >> 16) & 0xFFFF
        tex_start = 6 + const_count * 2

        hash_map = {abdm_hash(old): (abdm_hash(new), new) for old, new in spec.tex_map.items()}
        new_strings: List[str] = [spec.new_name]
        replaced = 0
        for t in range(tex_count):
            idx = tex_start + t * 3 + 1
            cur_h = u32s[idx]
            if cur_h in hash_map:
                nh, nname = hash_map[cur_h]
                struct.pack_into("<I", buf, idx * 4, nh)
                new_strings.append(nname)
                replaced += 1
        if spec.tex_map and replaced == 0:
            raise ValueError(
                f"None of {list(spec.tex_map.keys())} matched template {spec.template_name}"
            )
        return new_h, bytes(buf), new_strings

    def write_patched(self, out_path: str, specs: Sequence[MaterialSpec]) -> Dict[str, object]:
        """Append cloned materials & new strings to a copy of ``optimized_dx11.mp``."""
        out = bytearray(self.raw)

        str_entries = list(self.string_entries)
        mat_entries = list(self.material_entries)
        existing_str_hashes = {e[0] for e in str_entries}
        existing_mat_hashes = {e[0] for e in mat_entries}

        added_strings: List[str] = []
        added_mats: List[str] = []

        def _append_string(s: str) -> None:
            h = abdm_hash(s)
            if h in existing_str_hashes:
                return
            raw_s = s.encode("ascii") + b"\x00"
            off = len(out)
            out.extend(raw_s)
            str_entries.append((h, off, len(raw_s), len(raw_s)))
            existing_str_hashes.add(h)
            added_strings.append(s)

        for spec in specs:
            mh, blob, needed_strs = self.clone_material_blob(spec)
            if mh in existing_mat_hashes:
                raise ValueError(f"Material {spec.new_name!r} (0x{mh:08x}) already exists in pack")
            for s in needed_strs:
                _append_string(s)
            # Align material blob to 4 bytes for cleanliness
            while len(out) % 4 != 0:
                out.append(0)
            moff = len(out)
            out.extend(blob)
            mat_entries.append((mh, moff, len(blob), len(blob)))
            existing_mat_hashes.add(mh)
            added_mats.append(spec.new_name)

        # Sort both index tables strictly by hash ascending (engine uses binary search)
        str_entries.sort(key=lambda e: e[0])
        mat_entries.sort(key=lambda e: e[0])

        while len(out) % 4 != 0:
            out.append(0)
        new_str_table_off = len(out)
        for h, off, l1, l2 in str_entries:
            out.extend(struct.pack("<IIII", h, off, l1, l2))

        new_mat_table_off = len(out)
        for h, off, l1, l2 in mat_entries:
            out.extend(struct.pack("<IIII", h, off, l1, l2))

        # Patch only the 'strings' and 'materials' section headers
        str_sd = self.sec_by_name["strings"]
        struct.pack_into(
            "<III",
            out,
            self.hdr_off + str_sd.index * SEC_ENTRY_SIZE + 32,
            len(str_entries),
            len(str_entries),
            new_str_table_off,
        )
        mat_sd = self.sec_by_name["materials"]
        struct.pack_into(
            "<III",
            out,
            self.hdr_off + mat_sd.index * SEC_ENTRY_SIZE + 32,
            len(mat_entries),
            len(mat_entries),
            new_mat_table_off,
        )

        with open(out_path, "wb") as f:
            f.write(out)

        return {
            "out_path": out_path,
            "orig_size": len(self.raw),
            "new_size": len(out),
            "added_strings": added_strings,
            "added_materials": added_mats,
            "total_strings": len(str_entries),
            "total_materials": len(mat_entries),
        }


def format_reference_mat_script(
    mat_name: str,
    template_hint: str,
    textures: Dict[str, str],
) -> str:
    """Emit a human-readable reference ``.mat`` / ``.dmt`` descriptor for documentation/DevTools."""
    lines = [
        f"// Reference material descriptor for {mat_name}",
        f"// Retail Dying Light loads compiled materials from DW/Data/optimized_dx11.mp (ABDM).",
        f"// Cloned ABDM template: {template_hint}",
        f'Material("{mat_name}")',
        "{",
        f'    Template("{template_hint}");',
    ]
    for slot, dds in textures.items():
        lines.append(f'    Texture("{slot}", "{dds}");')
    lines.append("}")
    return "\n".join(lines) + "\n"
