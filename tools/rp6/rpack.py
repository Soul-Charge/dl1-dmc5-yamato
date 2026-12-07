"""RP6 ``.rpack`` container: reader, section decompressor and writer.

This module handles the *large* game resource packs (e.g. ``common_meshes_PC.rpack``),
as opposed to ``msh_obj.py`` which handles the small single-mesh ``.msh_obj`` files.
Both use the very same RP6L container layout; the difference is that every section
of a big rpack is **zlib compressed** (``ResourceTypeHeader.CompressedByteSize > 0``).

Layout (little endian, ``Pack=1`` structs, identical to the official ``RP6.dll``):

    offset  size              content
    0x0000  4                 magic "RP6L"
    0x0004  4                 u32 Version
    0x0008  4                 u32 Flags
    0x000c  4                 u32 PhysResCount
    0x0010  4                 u32 PhysResTypeCount
    0x0014  4                 u32 ResourceNamesCount
    0x0018  4                 u32 ResourceNamesBlockSize
    0x001c  4                 u32 LogResCount
    0x0020  4                 u32 SectorAlignment
    0x0024  20*PhysResTypeCount     ResourceTypeHeader[]
    ...     16*PhysResCount         ResourceEntryHeader[]
    ...     12*ResourceNamesCount   LogicalResourceEntryHeader[]
    ...     4*ResourceNamesCount    u32 namesIndices[]
    ...     ResourceNamesBlockSize  names block (NUL terminated ASCII)
    ...                           type sections, contiguous, in type header order

Compression facts (measured on the shipped ``common_meshes_PC.rpack``):

* every compressed section is a **plain zlib stream** (RFC1950): first bytes ``78 DA``
  (CMF=0x78, FLG=0xDA -> CM=deflate, FLEVEL=3, FDICT=0, header check %31==0);
* the compressed blob starts at ``ResourceTypeHeader.DataFileOffset`` and is exactly
  ``ResourceTypeHeader.CompressedByteSize`` bytes long;
* ``ResourceTypeHeader.DataByteSize`` is the **uncompressed** size of the section;
* the payload is reproducible **byte for byte** with ``zlib.compress(payload, 9)``
  (windowBits=15, memLevel=8, strategy=default) -- verified against all five
  compressed sections of ``common_meshes_PC.rpack``;
* the official reader picks zlib vs LZMA by sniffing the first two bytes;
  LZMA never occurs in this pack, so only zlib is implemented here.

Inside a section the physical parts are laid out one after another, each part
starting at an offset aligned to the section alignment (4, 8 or 16 bytes, derived
per section from the file itself).  The slack bytes between parts and the trailing
bytes at the end of a section are all zero.

This module is pure standard library.
"""

from __future__ import annotations

import hashlib
import os
import struct
import zlib
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Sequence, Tuple

MAGIC = b"RP6L"

MAIN_HEADER_SIZE = 36
TYPE_HEADER_SIZE = 20
ENTRY_HEADER_SIZE = 16
LOGICAL_HEADER_SIZE = 12

#: compression level that reproduces the shipped sections byte for byte.
ZLIB_LEVEL = 9

#: candidate section alignments, largest first (the writer picks the one that
#: is consistent with the layout found in the file itself).
ALIGN_CANDIDATES = (32, 16, 8, 4)

#: resource type ids (RP6.Format.ResourceDataPack.EResType.Type)
T_MESH = 0x10
T_MESH_FIXUPS = 0x11
T_SKIN = 0x12
T_VERTEX_DATA = 0xF0
T_INDEX_DATA = 0xF1
T_BUILDER_INFORMATION = 0xFF

TYPE_NAMES = {
    T_MESH: "_MESH_",
    T_MESH_FIXUPS: "_MESH_FIXUPS_",
    T_SKIN: "_SKIN_",
    T_VERTEX_DATA: "_VERTEX_DATA_",
    T_INDEX_DATA: "_INDEX_DATA_",
    T_BUILDER_INFORMATION: "_BUILDER_INFORMATION_",
}

@dataclass
class MainHeader:
    magic: bytes = MAGIC
    version: int = 1
    flags: int = 0
    phys_res_count: int = 0
    phys_res_type_count: int = 0
    resource_names_count: int = 0
    resource_names_block_size: int = 0
    log_res_count: int = 0
    sector_alignment: int = 1

    SIZE = MAIN_HEADER_SIZE

    def pack(self) -> bytes:
        return struct.pack("<4sIIIIIIII", self.magic, self.version, self.flags,
                           self.phys_res_count, self.phys_res_type_count,
                           self.resource_names_count, self.resource_names_block_size,
                           self.log_res_count, self.sector_alignment)


@dataclass
class ResourceTypeHeader:
    bitfields: int = 0
    data_file_offset: int = 0
    data_byte_size: int = 0
    compressed_byte_size: int = 0
    resource_count: int = 0

    SIZE = TYPE_HEADER_SIZE

    @property
    def type_id(self) -> int:
        return self.bitfields & 0xFF

    @property
    def flags(self) -> int:
        return self.bitfields >> 8

    @property
    def version(self) -> int:
        return (self.resource_count >> 16) & 0xFFFF

    @property
    def block_count(self) -> int:
        """Number of distinct data blocks stored in this section."""
        return self.resource_count & 0xFFFF

    @property
    def compressed(self) -> bool:
        return self.compressed_byte_size > 0

    def pack(self) -> bytes:
        return struct.pack("<IIIII", self.bitfields, self.data_file_offset,
                           self.data_byte_size, self.compressed_byte_size,
                           self.resource_count)


@dataclass
class ResourceEntryHeader:
    bitfields: int = 0
    data_offset: int = 0
    data_byte_size: int = 0
    compressed_byte_size: int = 0
    referenced_resource: int = 0

    SIZE = ENTRY_HEADER_SIZE

    @property
    def section_index(self) -> int:
        return self.bitfields & 0xFF

    @property
    def logical_index(self) -> int:
        """Upper 16 bits of Bitfields = index of the owning logical resource."""
        return (self.bitfields >> 16) & 0xFFFF

    def pack(self) -> bytes:
        return struct.pack("<IIIhh", self.bitfields, self.data_offset,
                           self.data_byte_size, self.compressed_byte_size,
                           self.referenced_resource)


@dataclass
class LogicalResourceEntryHeader:
    bitfields: int = 0
    first_name_index: int = 0
    first_resource: int = 0

    SIZE = LOGICAL_HEADER_SIZE

    @property
    def type_id(self) -> int:
        return (self.bitfields >> 16) & 0xFF

    @property
    def part_count(self) -> int:
        return self.bitfields & 0xFF

    def pack(self) -> bytes:
        return struct.pack("<III", self.bitfields, self.first_name_index,
                           self.first_resource)


@dataclass
class Block:
    """One contiguous data block inside a section (may be shared by entries)."""

    offset: Optional[int] = 0
    size: int = 0
    data: Optional[bytes] = None
    new_offset: int = 0
    replacement: Optional[bytes] = None

    @property
    def effective_size(self) -> int:
        if self.replacement is not None:
            return len(self.replacement)
        return self.size


@dataclass
class LogicalAddition:
    """Descriptor for a new logical resource to append to an rpack.

    Either ``template_name`` (recommended: inherits ``LogicalResourceEntryHeader.bitfields``
    and each part's ``section_index`` / middle byte from an existing logical resource)
    or explicit ``logical_bitfields`` + ``part_section_indices`` must be supplied.
    """

    name: str
    parts: Sequence[bytes]
    template_name: Optional[str] = None
    logical_bitfields: Optional[int] = None
    part_section_indices: Optional[Sequence[int]] = None
    part_entry_mid8: Optional[Sequence[int]] = None


def patch_part00_unique_name(part00: bytes, new_name: str) -> bytes:
    """Patch ``m_UniqueName`` at offset 0x80 in-place without shifting any later objects.

    In DL1 compact meshes, ``part00`` offset 0x00 stores ``u64 (name_off + 1)`` (0x80)
    and offset 0x08 stores ``u64 (nodes_off + 1)`` (e.g. 0xA0 for ``wn_short_sword_c``).
    As long as ``<new_name>.msh\\0`` fits within ``[name_off, next_off)``, overwriting
    the slot and zero-padding the remainder preserves all object offsets and requires
    zero changes to ``part02`` fixups.
    """
    if len(part00) < 0xA0:
        raise RpackError("part00 too short (%d bytes)" % len(part00))
    name_ptr, nodes_ptr = struct.unpack_from("<QQ", part00, 0)
    if name_ptr <= 1 or nodes_ptr <= name_ptr:
        raise RpackError("unexpected part00 header pointers: name=%d nodes=%d"
                         % (name_ptr, nodes_ptr))
    name_off = name_ptr - 1
    next_off = nodes_ptr - 1
    if next_off > len(part00):
        raise RpackError("part00 nodes pointer 0x%x out of bounds (%d)"
                         % (next_off, len(part00)))
    slot_size = next_off - name_off
    msh_name = new_name if new_name.endswith(".msh") else (new_name + ".msh")
    try:
        encoded = msh_name.encode("ascii") + b"\x00"
    except UnicodeEncodeError as exc:
        raise RpackError("new_name must be ASCII: %r" % new_name) from exc
    if len(encoded) > slot_size:
        raise RpackError(
            "m_UniqueName %r (%d B incl. NUL) exceeds in-place slot [0x%x..0x%x) (%d B); "
            "would shift later objects and invalidate part02 fixups"
            % (msh_name, len(encoded), name_off, next_off, slot_size)
        )
    buf = bytearray(part00)
    buf[name_off:next_off] = encoded.ljust(slot_size, b"\x00")
    return bytes(buf)


def _infer_blocks_align(blocks: Sequence[Block]) -> int:
    """Infer section alignment from an ordered list of original blocks."""
    for cand in ALIGN_CANDIDATES:
        cur = 0
        ok = True
        for blk in blocks:
            if blk.offset != align_up(cur, cand):
                ok = False
                break
            cur = blk.offset + blk.size
        if ok:
            return cand
    return 4


class Rpack:
    """Reader for a big ``.rpack`` file."""

    def __init__(self, path: str):
        self.path = path
        self._fh = open(path, "rb")
        self.main = MainHeader()
        self.types: List[ResourceTypeHeader] = []
        self.entries: List[ResourceEntryHeader] = []
        self.logicals: List[LogicalResourceEntryHeader] = []
        self.names_indices: List[int] = []
        self.names_block: bytes = b""
        self._parse_headers()

    # -- context manager --------------------------------------------------
    def __enter__(self) -> "Rpack":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def close(self) -> None:
        if self._fh is not None and not self._fh.closed:
            self._fh.close()

    # -- headers ----------------------------------------------------------
    def _parse_headers(self) -> None:
        f = self._fh
        f.seek(0)
        raw = f.read(MAIN_HEADER_SIZE)
        if len(raw) < MAIN_HEADER_SIZE:
            raise RpackError("file shorter than MainHeader")
        (magic, version, flags, phys, types, names, names_size,
         log_count, sector_align) = struct.unpack("<4sIIIIIIII", raw)
        if magic != MAGIC:
            raise RpackError("bad magic %r (expected %r)" % (magic, MAGIC))
        self.main = MainHeader(magic, version, flags, phys, types, names,
                               names_size, log_count, sector_align)
        f.seek(MAIN_HEADER_SIZE)
        self.types = [ResourceTypeHeader(*struct.unpack("<IIIII", f.read(TYPE_HEADER_SIZE)))
                      for _ in range(types)]
        self.entries = [ResourceEntryHeader(*struct.unpack("<IIIhh", f.read(ENTRY_HEADER_SIZE)))
                        for _ in range(phys)]
        self.logicals = [LogicalResourceEntryHeader(*struct.unpack("<III", f.read(LOGICAL_HEADER_SIZE)))
                         for _ in range(names)]
        self.names_indices = [struct.unpack("<I", f.read(4))[0] for _ in range(names)]
        self.names_block = f.read(names_size)
        if len(self.names_block) != names_size:
            raise RpackError("truncated names block")

    def header_size(self) -> int:
        """Byte size of the whole header area (== first section offset)."""
        return (MAIN_HEADER_SIZE
                + self.main.phys_res_type_count * TYPE_HEADER_SIZE
                + self.main.phys_res_count * ENTRY_HEADER_SIZE
                + self.main.resource_names_count * LOGICAL_HEADER_SIZE
                + self.main.resource_names_count * 4
                + self.main.resource_names_block_size)

    # -- names ------------------------------------------------------------
    def name_at(self, index: int) -> str:
        end = self.names_block.find(b"\x00", index)
        if end < 0:
            end = len(self.names_block)
        return self.names_block[index:end].decode("ascii", "replace")

    def logical_name(self, logical_index: int) -> str:
        return self.name_at(self.names_indices[logical_index])

    def find_logical(self, name: str) -> Optional[int]:
        for i in range(len(self.logicals)):
            if self.logical_name(i) == name:
                return i
        return None

    # -- sections ---------------------------------------------------------
    def section_entry_indices(self, section_index: int) -> List[int]:
        return [i for i, e in enumerate(self.entries) if e.section_index == section_index]

    def section_blob(self, section_index: int) -> bytes:
        """Raw bytes as stored in the file (still compressed)."""
        th = self.types[section_index]
        size = th.compressed_byte_size if th.compressed else th.data_byte_size
        self._fh.seek(th.data_file_offset)
        blob = self._fh.read(size)
        if len(blob) != size:
            raise RpackError("short read for section %d" % section_index)
        return blob

    def section_payload(self, section_index: int) -> bytes:
        """Uncompressed section content."""
        th = self.types[section_index]
        blob = self.section_blob(section_index)
        if not th.compressed:
            return blob
        if not is_zlib(blob):
            raise RpackError("section %d is not a zlib stream" % section_index)
        return zlib_decompress(blob, th.data_byte_size)

    def section_blocks(self, section_index: int) -> List[Block]:
        """Distinct data blocks of a section, ordered by offset."""
        seen: Dict[int, Block] = {}
        for ei in self.section_entry_indices(section_index):
            e = self.entries[ei]
            blk = seen.get(e.data_offset)
            if blk is None:
                seen[e.data_offset] = Block(offset=e.data_offset, size=e.data_byte_size)
            elif blk.size != e.data_byte_size:
                raise RpackError("section %d: entries at offset %d disagree on size"
                                 % (section_index, e.data_offset))
        return [seen[k] for k in sorted(seen)]

    def section_align(self, section_index: int) -> int:
        """Alignment used by the parts of a section (derived from the file)."""
        if self.types[section_index].type_id == T_VERTEX_DATA:
            return 160
        return _infer_blocks_align(self.section_blocks(section_index))

    def read_part(self, entry_index: int) -> bytes:
        """Content of one physical part (already decompressed)."""
        e = self.entries[entry_index]
        payload = self.section_payload(e.section_index)
        data = payload[e.data_offset:e.data_offset + e.data_byte_size]
        if len(data) != e.data_byte_size:
            raise RpackError("part %d truncated" % entry_index)
        return data

    def logical_part_indices(self, logical_index: int) -> List[int]:
        lh = self.logicals[logical_index]
        return [lh.first_resource + p for p in range(lh.part_count)]

    def logical_parts(self, logical_index: int) -> List[bytes]:
        return [self.read_part(ei) for ei in self.logical_part_indices(logical_index)]

    # -- reporting --------------------------------------------------------
    def describe(self) -> str:
        out: List[str] = []
        out.append("file: %s (%d bytes)" % (self.path, os.path.getsize(self.path)))
        out.append("main: magic=%r version=%d flags=0x%08x phys=%d types=%d names=%d "
                   "namesBlock=%d log=%d align=%d" % (
                       self.main.magic, self.main.version, self.main.flags,
                       self.main.phys_res_count, self.main.phys_res_type_count,
                       self.main.resource_names_count, self.main.resource_names_block_size,
                       self.main.log_res_count, self.main.sector_alignment))
        for si, th in enumerate(self.types):
            out.append("section %d type=0x%02x (%s) flags=0x%08x off=%d data=%d comp=%d "
                       "blocks=%d ver=%d" % (
                           si, th.type_id, TYPE_NAMES.get(th.type_id, "?"), th.flags,
                           th.data_file_offset, th.data_byte_size, th.compressed_byte_size,
                           th.block_count, th.version))
        return "\n".join(out)

def write_rpack(src_path: str, out_path: str,
                replacements: Optional[Dict[int, bytes]] = None,
                additions: Optional[Sequence[LogicalAddition]] = None,
                stage_dir: Optional[str] = None,
                log=None,
                append_replaced: bool = True,
                stream_untouched: bool = True) -> Dict[str, object]:
    """Write a new rpack, optionally replacing physical parts and/or adding new logical resources.

    ``replacements`` maps a **physical entry index** to the new part content.
    Parts that are shared between several logical resources are copied on write:
    the original block stays untouched for the other users, the replaced entry
    gets a private block at the end of its section.

    ``additions`` is a sequence of :class:`LogicalAddition` descriptors.  Each
    new logical resource is appended to the logical/entry/name tables and its
    parts are appended to the ends of their respective sections with section
    alignment preserved, leaving every existing entry's ``data_offset``,
    ``data_byte_size`` and bytes 100% untouched (zero shift).

    When ``append_replaced`` is True (the default), any replacement whose new
    size exceeds its original block size is also appended to the end of its
    section while leaving the original slot in place, so every untouched
    resource keeps its exact original ``data_offset``.

    Every section is decompressed and recompressed from scratch (zlib level 9),
    so the output is a genuine re-encoding, not a byte copy of the input.

    Returns a report dict with the new file size, its sha256 and per section data.
    """
    if log is None:
        def log(msg: str) -> None:
            print(msg)

    replacements = dict(replacements or {})
    additions_list = list(additions or ())
    rp = Rpack(src_path)
    try:
        orig_entry_count = len(rp.entries)
        known = set(range(orig_entry_count))
        for ei in replacements:
            if ei not in known:
                raise RpackError("entry index %d out of range" % ei)

        # -- register new logical resources (headers + name pool) ----------
        added_entries: Dict[int, bytes] = {}
        added_meta: List[Tuple[int, str, int, List[int]]] = []
        existing_names = {rp.logical_name(i) for i in range(len(rp.logicals))}
        for add in additions_list:
            if not add.name:
                raise RpackError("addition name must be non-empty")
            if add.name in existing_names:
                raise RpackError("logical resource %r already exists in pack" % add.name)
            try:
                name_bytes = add.name.encode("ascii") + b"\x00"
            except UnicodeEncodeError as exc:
                raise RpackError("addition name must be ASCII: %r" % add.name) from exc

            if add.template_name is not None:
                t_li = rp.find_logical(add.template_name)
                if t_li is None:
                    raise RpackError("template logical resource %r not found" % add.template_name)
                t_lh = rp.logicals[t_li]
                t_parts = rp.logical_part_indices(t_li)
                if len(add.parts) != len(t_parts):
                    raise RpackError("addition %r gave %d parts but template %r has %d"
                                     % (add.name, len(add.parts), add.template_name, len(t_parts)))
                lg_bitfields = t_lh.bitfields
                sec_indices = [rp.entries[ei].section_index for ei in t_parts]
                entry_mid8 = [(rp.entries[ei].bitfields >> 8) & 0xFF for ei in t_parts]
            else:
                if add.logical_bitfields is None or add.part_section_indices is None:
                    raise RpackError("addition %r requires template_name or logical_bitfields + part_section_indices"
                                     % add.name)
                if len(add.parts) != len(add.part_section_indices):
                    raise RpackError("addition %r: parts count != part_section_indices count" % add.name)
                lg_bitfields = add.logical_bitfields
                sec_indices = list(add.part_section_indices)
                if add.part_entry_mid8 is not None:
                    if len(add.part_entry_mid8) != len(add.parts):
                        raise RpackError("addition %r: part_entry_mid8 length mismatch" % add.name)
                    entry_mid8 = list(add.part_entry_mid8)
                else:
                    entry_mid8 = [0] * len(add.parts)

            for sec in sec_indices:
                if sec < 0 or sec >= len(rp.types):
                    raise RpackError("addition %r: section_index %d out of range" % (add.name, sec))

            new_li = len(rp.logicals)
            if new_li > 0xFFFF:
                raise RpackError("logical resource index %d exceeds u16 limit" % new_li)

            name_off = len(rp.names_block)
            rp.names_block += name_bytes
            rp.names_indices.append(name_off)
            existing_names.add(add.name)

            first_res = len(rp.entries)
            rp.logicals.append(LogicalResourceEntryHeader(
                bitfields=lg_bitfields,
                first_name_index=new_li,
                first_resource=first_res,
            ))

            part_eis: List[int] = []
            for sec, mid8, data in zip(sec_indices, entry_mid8, add.parts):
                ei = len(rp.entries)
                bf = ((new_li & 0xFFFF) << 16) | ((mid8 & 0xFF) << 8) | (sec & 0xFF)
                rp.entries.append(ResourceEntryHeader(
                    bitfields=bf,
                    data_offset=0,
                    data_byte_size=len(data),
                    compressed_byte_size=0,
                    referenced_resource=0,
                ))
                added_entries[ei] = data
                part_eis.append(ei)

            rp.main.phys_res_count += len(add.parts)
            rp.main.resource_names_count += 1
            rp.main.resource_names_block_size += len(name_bytes)
            rp.main.log_res_count += 1
            added_meta.append((new_li, add.name, first_res, part_eis))

        if stage_dir is None:
            stage_dir = os.path.join(os.path.dirname(os.path.abspath(out_path)),
                                  "20261123-stage")
        if not os.path.isdir(stage_dir):
            os.makedirs(stage_dir)

        new_types: List[ResourceTypeHeader] = []
        staged: List[Tuple[str, object]] = []
        report_sections: List[Dict[str, object]] = []

        for si, th in enumerate(rp.types):
            entry_ids = rp.section_entry_indices(si)
            orig_entry_ids = [ei for ei in entry_ids if ei not in added_entries]
            new_entry_ids = [ei for ei in entry_ids if ei in added_entries]

            has_replace = any(ei in replacements for ei in orig_entry_ids)
            if (not has_replace) and (not new_entry_ids) and stream_untouched:
                raw_size = th.compressed_byte_size if th.compressed else th.data_byte_size
                staged.append(("copy", (th.data_file_offset, raw_size)))
                nth = ResourceTypeHeader(bitfields=th.bitfields,
                                          data_file_offset=0,
                                          data_byte_size=th.data_byte_size,
                                          compressed_byte_size=th.compressed_byte_size,
                                          resource_count=th.resource_count)
                new_types.append(nth)
                report_sections.append({
                    "index": si,
                    "type": "0x%02x" % th.type_id,
                    "align": 0,
                    "blocks": th.block_count,
                    "orig_data_size": th.data_byte_size,
                    "new_data_size": th.data_byte_size,
                    "orig_comp_size": th.compressed_byte_size,
                    "new_comp_size": th.compressed_byte_size,
                    "recompressed_identical": True,
                    "touched": False,
                    "streamed": True,
                })
                continue

            blocks: List[Block] = []
            block_of_offset: Dict[int, Block] = {}
            entry_block: Dict[int, Block] = {}
            for ei in orig_entry_ids:
                e = rp.entries[ei]
                blk = block_of_offset.get(e.data_offset)
                if blk is None:
                    blk = Block(offset=e.data_offset, size=e.data_byte_size)
                    block_of_offset[e.data_offset] = blk
                    blocks.append(blk)
                elif blk.size != e.data_byte_size:
                    raise RpackError("section %d: entries at offset %d disagree on size"
                                     % (si, e.data_offset))
                entry_block[ei] = blk

            align = (
                160
                if th.type_id == T_VERTEX_DATA
                else _infer_blocks_align(sorted(blocks, key=lambda b: b.offset))
            )

            # -- apply replacements ------------------------------------
            touched = False
            for ei in orig_entry_ids:
                if ei not in replacements:
                    continue
                touched = True
                blk = entry_block[ei]
                new_data = replacements[ei]
                users = [x for x in orig_entry_ids if entry_block[x] is blk]
                can_in_place = (len(users) == 1) and (
                    (not append_replaced) or (len(new_data) == blk.size)
                )
                if can_in_place:
                    blk.replacement = new_data
                else:
                    nb = Block(offset=None, size=blk.size,
                               replacement=new_data)
                    blocks.append(nb)
                    entry_block[ei] = nb

            # -- append newly added entries at the end of this section --
            for ei in new_entry_ids:
                touched = True
                nb = Block(offset=None, size=0, replacement=added_entries[ei])
                blocks.append(nb)
                entry_block[ei] = nb

            ordered = sorted(blocks, key=lambda b: (b.offset is None,
                                                     b.offset if b.offset is not None else 0))
            cur = 0
            for blk in ordered:
                if append_replaced and blk.offset is not None:
                    if blk.offset < cur:
                        raise RpackError("section %d: block overlap at %d < %d"
                                         % (si, blk.offset, cur))
                    blk.new_offset = blk.offset
                else:
                    blk.new_offset = align_up(cur, align)
                cur = blk.new_offset + blk.effective_size
            payload_len = align_up(cur, align)

            # -- rebuild the payload ------------------------------------
            stream_append_uncomp = (
                stream_untouched
                and (not th.compressed)
                and (not has_replace)
                and bool(new_entry_ids)
                and append_replaced
            )
            if stream_append_uncomp:
                # Preserve the entire original uncompressed section verbatim
                # on disk (zero RAM copy) and stage only the appended tail.
                base_len = th.data_byte_size
                cur = base_len
                tail = bytearray()
                for blk in ordered:
                    if blk.offset is not None:
                        blk.new_offset = blk.offset
                    else:
                        blk.new_offset = align_up(cur, align)
                        pad = blk.new_offset - (base_len + len(tail))
                        if pad < 0:
                            raise RpackError("layout error in stream-append section %d" % si)
                        tail += b"\x00" * pad
                        tail += blk.replacement
                        cur = blk.new_offset + blk.effective_size
                payload_len = align_up(cur, align)
                tail += b"\x00" * (payload_len - (base_len + len(tail)))
                for ei in entry_ids:
                    blk = entry_block[ei]
                    rp.entries[ei].data_offset = blk.new_offset
                    rp.entries[ei].data_byte_size = blk.effective_size
                stage_path = os.path.join(stage_dir, "20261123-section%02d-tail.bin" % si)
                with open(stage_path, "wb") as fh:
                    fh.write(tail)
                staged.append(("copy_plus_file", (th.data_file_offset, base_len, stage_path)))
                used_block_count = len({id(entry_block[ei]) for ei in entry_ids})
                nth = ResourceTypeHeader(bitfields=th.bitfields,
                                          data_file_offset=0,
                                          data_byte_size=payload_len,
                                          compressed_byte_size=0,
                                          resource_count=((th.version & 0xFFFF) << 16) |
                                                        (used_block_count & 0xFFFF))
                new_types.append(nth)
                report_sections.append({
                    "index": si,
                    "type": "0x%02x" % th.type_id,
                    "align": align,
                    "blocks": used_block_count,
                    "orig_data_size": th.data_byte_size,
                    "new_data_size": payload_len,
                    "orig_comp_size": 0,
                    "new_comp_size": 0,
                    "recompressed_identical": False,
                    "touched": True,
                    "streamed_append": True,
                })
                continue

            orig_payload = None
            if touched:
                orig_payload = rp.section_payload(si)
                new_payload = bytearray()
                for blk in ordered:
                    pad = blk.new_offset - len(new_payload)
                    if pad < 0:
                        raise RpackError("layout error in section %d" % si)
                    new_payload += b"\x00" * pad
                    if blk.replacement is not None:
                        new_payload += blk.replacement
                    else:
                        new_payload += orig_payload[blk.offset:blk.offset + blk.size]
                del orig_payload
                orig_payload = None
                pad = payload_len - len(new_payload)
                new_payload += b"\x00" * pad
                payload = bytes(new_payload)
                del new_payload
            else:
                payload = rp.section_payload(si)
                if len(payload) != th.data_byte_size:
                    raise RpackError("section %d size mismatch" % si)

            # -- compress ----------------------------------------------
            if th.compressed:
                blob = zlib_compress(payload)
            else:
                blob = payload
            orig_blob = rp.section_blob(si)
            identical = (blob == orig_blob)

            # -- entry headers ------------------------------------------
            for ei in entry_ids:
                blk = entry_block[ei]
                rp.entries[ei].data_offset = blk.new_offset
                rp.entries[ei].data_byte_size = blk.effective_size

            stage_path = os.path.join(stage_dir, "20261123-section%02d.bin" % si)
            with open(stage_path, "wb") as fh:
                fh.write(blob)
            staged.append(("file", stage_path))

            used_block_count = len({id(entry_block[ei]) for ei in entry_ids})
            nth = ResourceTypeHeader(bitfields=th.bitfields,
                                      data_file_offset=0,
                                      data_byte_size=len(payload),
                                      compressed_byte_size=(len(blob) if th.compressed else 0),
                                      resource_count=((th.version & 0xFFFF) << 16) |
                                                    (used_block_count & 0xFFFF))
            new_types.append(nth)
            report_sections.append({
                "index": si,
                "type": "0x%02x" % th.type_id,
                "align": align,
                "blocks": used_block_count,
                "orig_data_size": th.data_byte_size,
                "new_data_size": len(payload),
                "orig_comp_size": th.compressed_byte_size,
                "new_comp_size": len(blob),
                "recompressed_identical": identical,
                "touched": touched,
            })
            del payload, blob

        # -- header + file offsets --------------------------------------
        header_size = rp.header_size()
        cursor = header_size
        for nth in new_types:
            nth.data_file_offset = cursor
            cursor += nth.compressed_byte_size if nth.compressed else nth.data_byte_size

        head = bytearray()
        head += rp.main.pack()
        for nth in new_types:
            head += nth.pack()
        for e in rp.entries:
            head += e.pack()
        for lg in rp.logicals:
            head += lg.pack()
        for idx in rp.names_indices:
            head += struct.pack("<I", idx)
        head += rp.names_block
        if len(head) != header_size:
            raise RpackError("header size mismatch %d != %d" % (len(head), header_size))

        with open(out_path, "wb") as out:
            out.write(head)
            for kind, ref in staged:
                if kind == "file":
                    with open(ref, "rb") as fh:
                        while True:
                            buf = fh.read(4 << 20)
                            if not buf:
                                break
                            out.write(buf)
                elif kind == "copy":
                    src_off, remaining = ref
                    rp._fh.seek(src_off)
                    while remaining > 0:
                        chunk = rp._fh.read(min(4 << 20, remaining))
                        if not chunk:
                            raise RpackError("short read while streaming untouched section")
                        out.write(chunk)
                        remaining -= len(chunk)
                elif kind == "copy_plus_file":
                    src_off, remaining, tail_path = ref
                    rp._fh.seek(src_off)
                    while remaining > 0:
                        chunk = rp._fh.read(min(4 << 20, remaining))
                        if not chunk:
                            raise RpackError("short read while streaming base of appended section")
                        out.write(chunk)
                        remaining -= len(chunk)
                    with open(tail_path, "rb") as fh:
                        while True:
                            buf = fh.read(4 << 20)
                            if not buf:
                                break
                            out.write(buf)
                else:
                    raise RpackError("internal: unknown staged kind %r" % (kind,))

        report_additions: List[Dict[str, object]] = []
        for new_li, add_name, first_res, part_eis in added_meta:
            parts_info = []
            for p_idx, ei in enumerate(part_eis):
                e = rp.entries[ei]
                parts_info.append({
                    "part": p_idx,
                    "entry_index": ei,
                    "section_index": e.section_index,
                    "offset": e.data_offset,
                    "size": e.data_byte_size,
                })
            report_additions.append({
                "logical_index": new_li,
                "name": add_name,
                "first_resource": first_res,
                "parts": parts_info,
            })

        report = {
            "source": src_path,
            "output": out_path,
            "size": os.path.getsize(out_path),
            "sha256": sha256_file(out_path),
            "header_size": header_size,
            "sections": report_sections,
            "additions": report_additions,
        }
        return report
    finally:
        rp.close()

class RpackError(Exception):
    """Raised when a buffer is not a well formed RP6L container."""


def is_zlib(blob: bytes) -> bool:
    """Same sniff test the official ``Rp6Processor`` uses."""
    if len(blob) < 2:
        return False
    cmf, flg = blob[0], blob[1]
    if (cmf & 0x0F) != 8:
        return False
    return ((cmf << 8) + flg) % 31 == 0


def zlib_compress(payload: bytes) -> bytes:
    """Compress exactly the way the shipped rpack does (zlib level 9)."""
    return zlib.compress(payload, ZLIB_LEVEL)


def zlib_decompress(blob: bytes, expected_size: Optional[int] = None) -> bytes:
    out = zlib.decompress(blob)
    if expected_size is not None and len(out) != expected_size:
        raise RpackError("decompressed %d bytes, header declares %d" % (len(out), expected_size))
    return out


def align_up(value: int, align: int) -> int:
    return (value + align - 1) // align * align


def sha256_file(path: str, chunk: int = 1 << 20) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        while True:
            buf = fh.read(chunk)
            if not buf:
                break
            h.update(buf)
    return h.hexdigest()

