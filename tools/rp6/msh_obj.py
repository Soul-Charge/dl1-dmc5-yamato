"""RP6L container reader/writer for Dying Light 1 *.msh_obj model files.

An .msh_obj file is a small "RP6L" resource-data-pack container (the same
container family as the game's *.rpack files, but restricted to one logical
resource plus the mandatory _BUILDER_INFORMATION_ sidecar).

Layout (all integers little endian, Pack=1 structs, exactly as the official
RP6.dll defines them):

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
    ...     ResourceNamesBlockSize  names block (ASCII, NUL terminated strings)
    ...                           type sections, contiguous, in type-header order

The number of logical resource headers is ResourceNamesCount (NOT
LogResCount); the official reader uses ResourceNamesCount for both the
logical header array and the name index array.  LogResCount is carried but
unused by the official reader.

The exact field semantics, the fixed type order and the fixed physical entry
order were reverse engineered from the 1684 .msh_obj files shipped with the
"Survivor City" workshop map and cross checked against the official RP6.dll
by reflection.  See FORMAT_MSH_OBJ.md.

This module is pure standard library.
"""

from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Sequence, Tuple

MAGIC = b"RP6L"

MAIN_HEADER_SIZE = 36
TYPE_HEADER_SIZE = 20
ENTRY_HEADER_SIZE = 16
LOGICAL_HEADER_SIZE = 12

# ---------------------------------------------------------------------------
# Resource type ids -- RP6.Format.ResourceDataPack.EResType.Type
# ---------------------------------------------------------------------------
T_INVALID = 0x00
T_MESH = 0x10
T_MESH_FIXUPS = 0x11
T_SKIN = 0x12
T_VERTEX_DATA = 0xF0
T_INDEX_DATA = 0xF1
T_BUILDER_INFORMATION = 0xFF

TYPE_NAMES = {
    T_INVALID: "_INVALID_",
    T_MESH: "_MESH_",
    T_MESH_FIXUPS: "_MESH_FIXUPS_",
    T_SKIN: "_SKIN_",
    T_VERTEX_DATA: "_VERTEX_DATA_",
    T_INDEX_DATA: "_INDEX_DATA_",
    T_BUILDER_INFORMATION: "_BUILDER_INFORMATION_",
}

# ResourceTypeHeader.Bitfields observed for every type id in all 1684 shipped
# .msh_obj samples.  The low byte is the type id.  The upper bits are
# per-type flags: 0x02000000 marks a compressed section (never set in an
# .msh_obj, always set in the big game .rpack files), 0x10000000 is specific
# to _SKIN_.
TYPE_BITFIELDS = {
    T_SKIN: 0x10020012,
    T_MESH: 0x00040010,
    T_MESH_FIXUPS: 0x00020011,
    T_VERTEX_DATA: 0x000200F0,
    T_INDEX_DATA: 0x000200F1,
    T_BUILDER_INFORMATION: 0x000400FF,
}

# version numbers as reported by the companion *.msh_obj_dep file in its
# ResVersion("<TYPE>", <version>, <size>) line.  They are identical in the
# game's *.rpack files.
TYPE_VERSIONS = {
    T_SKIN: 8,
    T_MESH: 15,
    T_MESH_FIXUPS: 15,
    T_VERTEX_DATA: 1,
    T_INDEX_DATA: 1,
    T_BUILDER_INFORMATION: 1,
}

# canonical order in which the shipped builder emits the type sections.
CANONICAL_TYPE_ORDER = [
    T_SKIN,
    T_MESH,
    T_MESH_FIXUPS,
    T_VERTEX_DATA,
    T_INDEX_DATA,
    T_BUILDER_INFORMATION,
]

# canonical order of the parts inside the _MESH_ logical resource.
MESH_PART_ORDER = [
    T_MESH,
    T_SKIN,
    T_MESH_FIXUPS,
    T_VERTEX_DATA,
    T_INDEX_DATA,
]

# upper 16 bits of ResourceEntryHeader.Bitfields for the builder sidecar
# entry (0) versus a real resource part (1).
PHYS_FLAG_BUILDER = 0x0000
PHYS_FLAG_PART = 0x0001

#: alignment of the _BUILDER_INFORMATION_ section payload.
BUILDER_SECTION_ALIGNMENT = 16


class Rp6lError(Exception):
    """Raised when a buffer is not a well formed RP6L container."""


def make_builder_information(mesh_name: str):
    """Build the _BUILDER_INFORMATION_ payload.

    The shipped files store "+" + mesh name + "\n" + NUL, zero padded to a
    multiple of 16 bytes; the physical entry declares only the bytes up to
    and including the newline.

    Returns (section_bytes, declared_part_size).
    """
    text = ("+" + mesh_name + "\n").encode("ascii")
    size = (len(text) + 1 + BUILDER_SECTION_ALIGNMENT - 1) // BUILDER_SECTION_ALIGNMENT * BUILDER_SECTION_ALIGNMENT
    return text + b"\x00" * (size - len(text)), len(text)


# ---------------------------------------------------------------------------
# headers
# ---------------------------------------------------------------------------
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

    @classmethod
    def unpack(cls, data: bytes, off: int = 0) -> "MainHeader":
        if len(data) < off + cls.SIZE:
            raise Rp6lError("truncated MainHeader")
        magic, version, flags, phys, types, names, names_size, logicals, align = struct.unpack_from(
            "<4sIIIIIIII", data, off
        )
        return cls(magic, version, flags, phys, types, names, names_size, logicals, align)

    def pack(self) -> bytes:
        return struct.pack(
            "<4sIIIIIIII",
            self.magic,
            self.version,
            self.flags,
            self.phys_res_count,
            self.phys_res_type_count,
            self.resource_names_count,
            self.resource_names_block_size,
            self.log_res_count,
            self.sector_alignment,
        )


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
        """Resource version, stored in the upper 16 bits of resource_count."""
        return (self.resource_count >> 16) & 0xFFFF

    @property
    def entry_count(self) -> int:
        """Number of physical entries that belong to this type."""
        return self.resource_count & 0xFFFF

    @classmethod
    def unpack(cls, data: bytes, off: int = 0) -> "ResourceTypeHeader":
        if len(data) < off + cls.SIZE:
            raise Rp6lError("truncated ResourceTypeHeader")
        return cls(*struct.unpack_from("<IIIII", data, off))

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
    def flags(self) -> int:
        return self.bitfields >> 16

    @classmethod
    def unpack(cls, data: bytes, off: int = 0) -> "ResourceEntryHeader":
        if len(data) < off + cls.SIZE:
            raise Rp6lError("truncated ResourceEntryHeader")
        bf, off_, size, csize, ref = struct.unpack_from("<IIIhh", data, off)
        return cls(bf, off_, size, csize, ref)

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
    def entry_count(self) -> int:
        return self.bitfields & 0xFF

    @classmethod
    def unpack(cls, data: bytes, off: int = 0) -> "LogicalResourceEntryHeader":
        if len(data) < off + cls.SIZE:
            raise Rp6lError("truncated LogicalResourceEntryHeader")
        return cls(*struct.unpack_from("<III", data, off))

    def pack(self) -> bytes:
        return struct.pack("<III", self.bitfields, self.first_name_index,
                           self.first_resource)


# ---------------------------------------------------------------------------
# container
# ---------------------------------------------------------------------------
@dataclass
class LogicalResource:
    """One logical resource = a named group of physical parts.

    part_type_ids[i] is the resource type of parts[i].
    part_decl_sizes[i] is the size declared by the physical entry; it may be
    smaller than len(parts[i]) when the section carries trailing padding
    (this is what the _BUILDER_INFORMATION_ sidecar does).
    """

    type_id: int
    name: str
    parts: List[bytes] = field(default_factory=list)
    part_type_ids: List[int] = field(default_factory=list)
    part_decl_sizes: Optional[List[int]] = None

    def declared_sizes(self) -> List[int]:
        if self.part_decl_sizes is None:
            return [len(p) for p in self.parts]
        return list(self.part_decl_sizes)


@dataclass
class Rp6lFile:
    main: MainHeader
    types: List[ResourceTypeHeader]
    entries: List[ResourceEntryHeader]
    logicals: List[LogicalResourceEntryHeader]
    names_indices: List[int]
    names_block: bytes
    raw: bytes = b""

    # -- reading ----------------------------------------------------------
    @classmethod
    def parse(cls, data: bytes) -> "Rp6lFile":
        if len(data) < MAIN_HEADER_SIZE:
            raise Rp6lError("file shorter than MainHeader")
        main = MainHeader.unpack(data, 0)
        if main.magic != MAGIC:
            raise Rp6lError("bad magic %r (expected %r)" % (main.magic, MAGIC))

        off = MAIN_HEADER_SIZE
        types = []
        for _ in range(main.phys_res_type_count):
            types.append(ResourceTypeHeader.unpack(data, off))
            off += TYPE_HEADER_SIZE
        entries = []
        for _ in range(main.phys_res_count):
            entries.append(ResourceEntryHeader.unpack(data, off))
            off += ENTRY_HEADER_SIZE
        logicals = []
        for _ in range(main.resource_names_count):
            logicals.append(LogicalResourceEntryHeader.unpack(data, off))
            off += LOGICAL_HEADER_SIZE
        names_indices = []
        for _ in range(main.resource_names_count):
            (idx,) = struct.unpack_from("<I", data, off)
            names_indices.append(idx)
            off += 4
        names_block = data[off:off + main.resource_names_block_size]
        if len(names_block) != main.resource_names_block_size:
            raise Rp6lError("truncated names block")

        return cls(main, types, entries, logicals, names_indices, names_block, data)

    # -- helpers ----------------------------------------------------------
    def name_at(self, index: int) -> str:
        end = self.names_block.find(b"\x00", index)
        if end < 0:
            end = len(self.names_block)
        return self.names_block[index:end].decode("ascii", "replace")

    def section_blob(self, type_index: int) -> bytes:
        """Raw (still compressed) bytes of one type section."""
        th = self.types[type_index]
        start = th.data_file_offset
        size = th.compressed_byte_size if th.compressed_byte_size else th.data_byte_size
        return self.raw[start:start + size]

    def _section_payload(self, type_index: int) -> bytes:
        th = self.types[type_index]
        if not th.compressed_byte_size:
            return self.section_blob(type_index)
        blob = self.section_blob(type_index)
        if blob and (blob[0] & 0x0F) == 8 and ((blob[0] << 8) + blob[1]) % 31 == 0:
            return zlib.decompress(blob)
        try:
            import lzma
            return lzma.decompress(blob, format=lzma.FORMAT_ALONE)
        except Exception as exc:
            raise Rp6lError("cannot decompress section %d: %s" % (type_index, exc))

    def logical_resources(self) -> List[LogicalResource]:
        out: List[LogicalResource] = []
        for i, lh in enumerate(self.logicals):
            name = self.name_at(self.names_indices[i])
            parts: List[bytes] = []
            part_types: List[int] = []
            decl: List[int] = []
            for p in range(lh.entry_count):
                phys_index = lh.first_resource + p
                if phys_index >= len(self.entries):
                    raise Rp6lError("logical %d references phys %d out of range" % (i, phys_index))
                phys = self.entries[phys_index]
                th = self.types[phys.section_index]
                if th.compressed_byte_size:
                    payload = self._section_payload(phys.section_index)
                    off = phys.data_offset
                else:
                    payload = self.raw
                    off = th.data_file_offset + phys.data_offset
                parts.append(payload[off:off + phys.data_byte_size])
                part_types.append(th.type_id)
                decl.append(phys.data_byte_size)
            out.append(LogicalResource(lh.type_id, name, parts, part_types, decl))
        return out

    def section_sizes(self) -> Dict[int, int]:
        """type id -> total number of bytes stored for that type."""
        sizes: Dict[int, int] = {}
        for th in self.types:
            sizes[th.type_id] = sizes.get(th.type_id, 0) + th.data_byte_size
        return sizes


# ---------------------------------------------------------------------------
# writing
# ---------------------------------------------------------------------------
def build(
    logical_resources: Sequence[LogicalResource],
    builder_information: bytes = b"",
    builder_declared_size: Optional[int] = None,
    builder_name: str = "_MESH_",
    flags: int = 0,
    version: int = 1,
    sector_alignment: int = 1,
    type_order: Optional[Sequence[int]] = None,
    type_versions: Optional[Dict[int, int]] = None,
    type_bitfields: Optional[Dict[int, int]] = None,
) -> bytes:
    """Serialise logical resources into an RP6L container.

    logical_resources are written in the order given; the builder sidecar is
    prepended as logical resource 0, matching the layout of every shipped
    .msh_obj.
    """
    type_versions = dict(TYPE_VERSIONS if type_versions is None else type_versions)
    type_bitfields = dict(TYPE_BITFIELDS if type_bitfields is None else type_bitfields)

    all_resources: List[LogicalResource] = []
    builder = LogicalResource(
        T_BUILDER_INFORMATION,
        builder_name,
        [builder_information],
        [T_BUILDER_INFORMATION],
        None if builder_declared_size is None else [builder_declared_size],
    )
    all_resources.append(builder)
    for lr in logical_resources:
        if not lr.part_type_ids:
            lr = LogicalResource(lr.type_id, lr.name, list(lr.parts),
                                 [lr.type_id] * len(lr.parts), lr.part_decl_sizes)
        all_resources.append(lr)

    # --- collect the physical parts, remembering their type ---------------
    phys_parts: List[Tuple[int, bytes, int]] = []       # (type, data, declared size)
    logical_first_phys: List[int] = []
    for lr in all_resources:
        logical_first_phys.append(len(phys_parts))
        decl = lr.declared_sizes()
        for i, (tid, payload) in enumerate(zip(lr.part_type_ids, lr.parts)):
            phys_parts.append((tid, payload, decl[i]))

    # --- one type section per distinct type id ----------------------------
    used_types: List[int] = []
    for tid, _, _ in phys_parts:
        if tid not in used_types:
            used_types.append(tid)
    if type_order:
        ordered = [t for t in type_order if t in used_types]
        ordered += [t for t in used_types if t not in ordered]
        used_types = ordered
    else:
        canonical = [t for t in CANONICAL_TYPE_ORDER if t in used_types]
        canonical += [t for t in used_types if t not in CANONICAL_TYPE_ORDER]
        used_types = canonical

    type_index_of = {tid: i for i, tid in enumerate(used_types)}

    section_payload: Dict[int, bytearray] = {tid: bytearray() for tid in used_types}
    section_offsets: List[Tuple[int, int, int]] = []      # (type, offset, declared size)
    for tid, payload, decl in phys_parts:
        sec = section_payload[tid]
        section_offsets.append((tid, len(sec), decl))
        sec += payload

    # --- names block ------------------------------------------------------
    # The shipped files store the logical names in reverse order of the
    # logical resource array; the name index array points at them.
    names = [lr.name for lr in all_resources]
    names_block = bytearray()
    name_offsets: Dict[str, int] = {}
    for nm in reversed(names):
        name_offsets[nm] = len(names_block)
        names_block += nm.encode("ascii") + b"\x00"

    # --- headers ----------------------------------------------------------
    n_types = len(used_types)
    n_phys = len(phys_parts)
    n_log = len(all_resources)

    main = MainHeader(
        magic=MAGIC,
        version=version,
        flags=flags,
        phys_res_count=n_phys,
        phys_res_type_count=n_types,
        resource_names_count=n_log,
        resource_names_block_size=len(names_block),
        log_res_count=n_log,
        sector_alignment=sector_alignment,
    )

    header_size = (
        MAIN_HEADER_SIZE
        + n_types * TYPE_HEADER_SIZE
        + n_phys * ENTRY_HEADER_SIZE
        + n_log * LOGICAL_HEADER_SIZE
        + n_log * 4
        + len(names_block)
    )

    types: List[ResourceTypeHeader] = []
    cursor = header_size
    for tid in used_types:
        sec = section_payload[tid]
        count = sum(1 for t, _, _ in section_offsets if t == tid)
        ver = type_versions.get(tid, 1)
        types.append(ResourceTypeHeader(
            bitfields=type_bitfields.get(tid, tid),
            data_file_offset=cursor,
            data_byte_size=len(sec),
            compressed_byte_size=0,
            resource_count=((ver & 0xFFFF) << 16) | (count & 0xFFFF),
        ))
        cursor += len(sec)

    entries: List[ResourceEntryHeader] = []
    for idx, (tid, off, decl) in enumerate(section_offsets):
        is_builder = idx == 0 and tid == T_BUILDER_INFORMATION
        flag = PHYS_FLAG_BUILDER if is_builder else PHYS_FLAG_PART
        entries.append(ResourceEntryHeader(
            bitfields=(flag << 16) | type_index_of[tid],
            data_offset=off,
            data_byte_size=decl,
            compressed_byte_size=0,
            referenced_resource=0,
        ))

    logicals: List[LogicalResourceEntryHeader] = []
    for i, lr in enumerate(all_resources):
        count = len(lr.parts)
        logicals.append(LogicalResourceEntryHeader(
            bitfields=((lr.type_id & 0xFF) << 16) | (count & 0xFF),
            first_name_index=name_offsets[lr.name],
            first_resource=logical_first_phys[i],
        ))

    out = bytearray()
    out += main.pack()
    for t in types:
        out += t.pack()
    for e in entries:
        out += e.pack()
    for lg in logicals:
        out += lg.pack()
    for i in range(n_log):
        out += struct.pack("<I", name_offsets[all_resources[i].name])
    out += names_block
    for tid in used_types:
        out += section_payload[tid]
    if len(out) != cursor:
        raise Rp6lError("internal size mismatch %d != %d" % (len(out), cursor))
    return bytes(out)


def build_mesh(
    mesh_name: str,
    parts: Sequence[Tuple[int, bytes]],
    builder_information: bytes = b"",
    builder_declared_size: Optional[int] = None,
    **kwargs,
) -> bytes:
    """Convenience wrapper: one _MESH_ logical resource plus the builder."""
    lr = LogicalResource(T_MESH, mesh_name, [p for _, p in parts],
                         [t for t, _ in parts])
    return build([lr], builder_information=builder_information,
                 builder_declared_size=builder_declared_size, **kwargs)
