# -*- coding: utf-8 -*-
"""
msh_io.py -- Dying Light 1 (RP6) packed mesh: parser + serializer.

A mesh inside a DL1 *.rpack is NOT a single .msh file cut into byte ranges.
The RP6 container stores every mesh resource as FIVE independent, typed parts,
and the official RP6 tool (Dying-Light-ResourcePack-Tools, 12brendon34) dumps them
as <idx>_<name>_partNN.bin:

    part00  0x10 Mesh         Chrome "compact mesh" image: a flat object heap
                                 whose 64-bit fields hold pointers
                                 (encoded as object_offset + 1) into itself
    part01  ?                 variant / skin table (semantics still open)
    part02  0x11 MeshFixups   relocation table that belongs to part00
    part03  0xF0 VertexData   DlVertex32 vertex array
    part04  0xF1 IndexData    uint16 triangle index array

Everything here is pure stdlib and byte exact:
parse_part(i, data).to_bytes() == data for every part of every mesh.

Regions whose meaning is not (yet) understood are preserved verbatim as Blob
spans -- they are never reinterpreted, only carried through.
"""

from __future__ import absolute_import, print_function

import math
import struct

PART_MESH = 0
PART_VARIANT = 1
PART_FIXUPS = 2
PART_VERTEX = 3
PART_INDEX = 4

PART_TYPE_NAMES = {
    PART_MESH: "Mesh (0x10)",
    PART_VARIANT: "Variant table (type unknown)",
    PART_FIXUPS: "MeshFixups (0x11)",
    PART_VERTEX: "VertexData (0xF0)",
    PART_INDEX: "IndexData (0xF1)",
}

HEADER_SIZE = 128        # 12 * u64 pointer + 8 * u32
NAME_SIZE = 32           # NUL padded ASCII mesh name
NODE_SIZE = 208          # MeshEntityInFile
NODEFORMAT_SIZE = 64     # NodeFormat
MESHMATERIAL_SIZE = 16   # MeshMaterial
MATERIALSLOT_SIZE = 24   # MaterialSlot (DL1 flavour)
FIXUP_SIZE = 12          # CWObjectResolve
VERTEX_SIZE = 32         # DlVertex32


def ptr_target(raw):
    # DL1 image pointers are stored as (object offset + 1); 0 means null.
    if raw == 0:
        return None
    return raw - 1


class Blob(object):
    # Opaque bytes, carried through verbatim.
    __slots__ = ("data", "label")

    def __init__(self, data, label="opaque"):
        self.data = bytes(data)
        self.label = label

    def to_bytes(self):
        return self.data


class CStr(object):
    # NUL terminated string; raw bytes kept verbatim.
    __slots__ = ("raw",)

    def __init__(self, raw):
        self.raw = bytes(raw)

    @property
    def text(self):
        return self.raw.split(b"\x00", 1)[0].decode("latin-1")

    def to_bytes(self):
        return self.raw


class MeshHeader(object):
    # Image header at offset 0 (DL1 layout: 12 pointers + 8 scalars).
    SIZE = HEADER_SIZE
    PTR_FIELDS = ("m_UniqueName", "m_Nodes", "m_SurfaceParams", "m_MaterialsDatabase",
                  "m_MorphNames", "m_CollTree0", "m_CollTree1", "m_CollTree2",
                  "m_AnimScriptName", "m_MorphPresets", "m_MeshEntity", "m_Unknown_11")
    U32_FIELDS = ("m_Unknown_0", "m_NodesCount", "m_RootsCount", "m_SurfacesCount",
                  "m_EntityCount", "m_Unknown_5", "m_Unknown_6", "m_Unknown_7")
    __slots__ = ("ptr", "u32")

    def __init__(self, data):
        self.ptr = list(struct.unpack_from("<12Q", data, 0))
        self.u32 = list(struct.unpack_from("<8I", data, 96))

    def p(self, name):
        return self.ptr[self.PTR_FIELDS.index(name)]

    def c(self, name):
        return self.u32[self.U32_FIELDS.index(name)]

    def to_bytes(self):
        return struct.pack("<12Q8I", *(tuple(self.ptr) + tuple(self.u32)))


class MeshNode(object):
    # MeshEntityInFile (208 bytes) -- one skeleton node / bone.
    SIZE = NODE_SIZE
    __slots__ = ("local", "bone_init", "bounds", "name_raw", "unknown1",
                 "node_format_raw", "unknown3", "unknown4", "unknown5",
                 "unknown6", "colltree_geom", "colltree_hull", "flags",
                 "node_idx", "parent", "node_type", "lods_count",
                 "children_count", "unknown7")

    def __init__(self, data):
        _v = struct.unpack_from("<12f12f6f", data, 0)
        self.local = list(_v[0:12])
        self.bone_init = list(_v[12:24])
        self.bounds = list(_v[24:30])
        (self.name_raw, self.unknown1, self.node_format_raw, self.unknown3,
         self.unknown4, self.unknown5, self.unknown6, self.colltree_geom,
         self.colltree_hull) = struct.unpack_from("<9Q", data, 120)
        self.flags, self.node_idx, self.parent = struct.unpack_from("<IHH", data, 192)
        self.node_type = data[200]
        self.lods_count = data[201]
        self.children_count, = struct.unpack_from("<H", data, 202)
        self.unknown7, = struct.unpack_from("<I", data, 204)

    def to_bytes(self):
        head = struct.pack("<12f12f6f", *(list(self.local) + list(self.bone_init) + list(self.bounds)))
        mid = struct.pack("<9Q", self.name_raw, self.unknown1, self.node_format_raw,
                      self.unknown3, self.unknown4, self.unknown5, self.unknown6,
                      self.colltree_geom, self.colltree_hull)
        tail = struct.pack("<IHH", self.flags, self.node_idx, self.parent)
        tail += struct.pack("<BBHI", self.node_type, self.lods_count, self.children_count, self.unknown7)
        return head + mid + tail


class NodeFormat(object):
    # NodeFormat (64 bytes) -- per-LOD vertex/index description.
    SIZE = NODEFORMAT_SIZE
    __slots__ = ("unknown_a", "surface_material_index", "object_count_a", "field_a",
                 "object_count_b", "vertex_layout_id", "mesh_index_count",
                 "unknown_d", "vertex_buffer", "vertex_count", "field_c",
                 "field_d", "field_e", "field_f", "field_g", "field_h")

    def __init__(self, data):
        self.unknown_a, self.surface_material_index = struct.unpack_from("<2Q", data, 0)
        (self.object_count_a, self.field_a, self.object_count_b,
         self.vertex_layout_id) = struct.unpack_from("<4H", data, 16)
        self.mesh_index_count, self.unknown_d = struct.unpack_from("<2Q", data, 24)
        self.vertex_buffer, self.vertex_count, self.field_c = struct.unpack_from("<3I", data, 40)
        (self.field_d, self.field_e, self.field_f, self.field_g) = struct.unpack_from("<4H", data, 52)
        self.field_h, = struct.unpack_from("<I", data, 60)

    def to_bytes(self):
        out = struct.pack("<2Q", self.unknown_a, self.surface_material_index)
        out += struct.pack("<4H", self.object_count_a, self.field_a, self.object_count_b, self.vertex_layout_id)
        out += struct.pack("<2Q", self.mesh_index_count, self.unknown_d)
        out += struct.pack("<3I", self.vertex_buffer, self.vertex_count, self.field_c)
        out += struct.pack("<4H", self.field_d, self.field_e, self.field_f, self.field_g)
        out += struct.pack("<I", self.field_h)
        return out


class NodeFormats(object):
    # Array of NodeFormat (one per LOD).
    __slots__ = ("items",)

    def __init__(self, data):
        n = len(data) // NODEFORMAT_SIZE
        self.items = [NodeFormat(data[i * NODEFORMAT_SIZE:(i + 1) * NODEFORMAT_SIZE]) for i in range(n)]

    def to_bytes(self):
        return b"".join(i.to_bytes() for i in self.items)

class MeshMaterial(object):
    # MeshMaterial (16 bytes) -- materials database header.
    SIZE = MESHMATERIAL_SIZE
    __slots__ = ("material_slot_raw", "surface_count", "material_count", "unknown")

    def __init__(self, data):
        self.material_slot_raw, = struct.unpack_from("<Q", data, 0)
        self.surface_count, self.material_count = struct.unpack_from("<2H", data, 8)
        self.unknown, = struct.unpack_from("<I", data, 12)

    def to_bytes(self):
        return struct.pack("<Q2HI", self.material_slot_raw, self.surface_count, self.material_count, self.unknown)


class MaterialSlot(object):
    # MaterialSlot (24 bytes, DL1 flavour) -- points at a material name.
    SIZE = MATERIALSLOT_SIZE
    __slots__ = ("name_raw", "a", "b", "c", "d")

    def __init__(self, data):
        self.name_raw, = struct.unpack_from("<Q", data, 0)
        self.a, self.b, self.c, self.d = struct.unpack_from("<4I", data, 8)

    def to_bytes(self):
        return struct.pack("<Q4I", self.name_raw, self.a, self.b, self.c, self.d)


class MaterialSlots(object):
    __slots__ = ("items",)

    def __init__(self, data):
        n = len(data) // MATERIALSLOT_SIZE
        self.items = [MaterialSlot(data[i * MATERIALSLOT_SIZE:(i + 1) * MATERIALSLOT_SIZE]) for i in range(n)]

    def to_bytes(self):
        return b"".join(i.to_bytes() for i in self.items)


class SurfaceIds(object):
    # Array of uint32 SurfaceId values.
    __slots__ = ("items",)

    def __init__(self, data):
        n = len(data) // 4
        self.items = list(struct.unpack_from("<%dI" % n, data, 0)) if n else []

    def to_bytes(self):
        if not self.items:
            return b""
        return struct.pack("<%dI" % len(self.items), *self.items)


class ObjectResolve(object):
    # CWObjectResolve (12 bytes) -- one object inside the image.
    SIZE = FIXUP_SIZE
    __slots__ = ("offset", "class_id", "num_elements")

    def __init__(self, offset, class_id, num_elements):
        self.offset = offset
        self.class_id = class_id
        self.num_elements = num_elements

    def to_bytes(self):
        return struct.pack("<iII", self.offset, self.class_id, self.num_elements)


class MeshFixups(object):
    # MeshFixups -- the relocation table that belongs to the image part.
    # Layout: u32 memory_size, u32 num_resolves, u32 num_visible_resolves,
    #         CWObjectResolve[num_resolves] (12 bytes each),
    #         u32 num_pointer_resolves, u32 pointer_resolve_offsets[].
    # Some meshes ship a truncated (8 byte) fixups blob; it is kept verbatim.
    __slots__ = ("memory_size", "num_resolves", "num_visible_resolves", "resolves",
                 "num_pointer_resolves", "pointer_resolve_offsets", "tail")

    def __init__(self, data):
        self.tail = b""
        if len(data) < 12:
            self.memory_size = 0
            self.num_resolves = 0
            self.num_visible_resolves = 0
            self.resolves = []
            self.num_pointer_resolves = 0
            self.pointer_resolve_offsets = []
            self.tail = bytes(data)
            return
        self.memory_size, self.num_resolves, self.num_visible_resolves = struct.unpack_from("<3I", data, 0)
        off = 12
        self.resolves = []
        for _ in range(self.num_resolves):
            if off + FIXUP_SIZE > len(data):
                break
            o, c, n = struct.unpack_from("<iII", data, off)
            self.resolves.append(ObjectResolve(o, c, n))
            off += FIXUP_SIZE
        if off + 4 > len(data):
            self.num_pointer_resolves = 0
            self.pointer_resolve_offsets = []
            self.tail = bytes(data[off:])
            return
        self.num_pointer_resolves, = struct.unpack_from("<I", data, off)
        off += 4
        self.pointer_resolve_offsets = []
        for _ in range(self.num_pointer_resolves):
            if off + 4 > len(data):
                break
            v, = struct.unpack_from("<I", data, off)
            self.pointer_resolve_offsets.append(v)
            off += 4
        self.tail = bytes(data[off:])

    def to_bytes(self):
        if not self.resolves and not self.num_pointer_resolves and self.memory_size == 0:
            return self.tail
        out = [struct.pack("<3I", self.memory_size, self.num_resolves, self.num_visible_resolves)]
        for r in self.resolves:
            out.append(r.to_bytes())
        out.append(struct.pack("<I", self.num_pointer_resolves))
        for v in self.pointer_resolve_offsets:
            out.append(struct.pack("<I", v))
        return b"".join(out) + self.tail

VERTEX_STRIDE_CANDIDATES = (64, 48, 40, 36, 32, 28, 24, 20, 16, 12, 8)


def _positions_sane(v, stride, sample=200):
    # A vertex stream has to start with plausible coordinates.  Two encodings
    # are used by DL1: 3 x float32 (32 byte layout) and 3 x float16 (20 byte
    # layout).  Reading float32 data as float16 yields denormals, so the
    # float16 branch additionally requires a few non denormal coordinates.
    n = len(v) // stride
    if n == 0:
        return False
    step = max(1, n // sample)
    ok32 = 0
    ok16 = 0
    big16 = 0
    tot = 0
    for i in range(0, n, step):
        raw = v[i * stride:(i + 1) * stride]
        if len(raw) < 12:
            break
        tot += 1
        p32 = struct.unpack_from("<3f", raw, 0)
        if all(math.isfinite(x) and abs(x) < 1e4 for x in p32):
            ok32 += 1
        p16 = struct.unpack_from("<3e", raw, 0)
        if all(math.isfinite(x) and abs(x) < 1e4 for x in p16):
            ok16 += 1
            if max(abs(x) for x in p16) > 1e-4:
                big16 += 1
    if not tot:
        return False
    if ok32 >= tot * 0.95:
        return True
    return ok16 >= tot * 0.95 and big16 >= tot * 0.5


def infer_vertex_stride(vertex_bytes, index_bytes=None):
    # The DL1 vertex layout is per mesh.  The stride is inferred from the
    # index buffer (every index has to address an existing vertex) and from the
    # coordinate sanity of the resulting vertices.
    if not vertex_bytes:
        return 0
    max_index = -1
    if index_bytes:
        n = len(index_bytes) // 2
        if n:
            max_index = max(struct.unpack_from("<%dH" % n, index_bytes, 0))
    cands = [s for s in VERTEX_STRIDE_CANDIDATES if len(vertex_bytes) % s == 0 and len(vertex_bytes) // s]
    valid = [s for s in cands if max_index < len(vertex_bytes) // s]
    for s in valid:
        if _positions_sane(vertex_bytes, s):
            return s
    if valid:
        return valid[0]
    if cands:
        return cands[0]
    return len(vertex_bytes)

class VertexData(object):
    # Vertex stream.  Each vertex is kept as a raw byte slice so that every
    # payload (float32 NaN payloads, half float bit patterns, ...) survives a
    # round trip untouched.  decode() exposes the DlVertex32 fields for the
    # 32 byte layout.
    __slots__ = ("stride", "vertices", "tail")

    def __init__(self, data, stride=32):
        self.stride = stride or 32
        n = len(data) // self.stride
        self.vertices = [bytes(data[i * self.stride:(i + 1) * self.stride]) for i in range(n)]
        self.tail = bytes(data[n * self.stride:])

    @property
    def count(self):
        return len(self.vertices)

    def decode(self, i):
        # DlVertex32: pos(3 x f32) quat(4 x i16) uv0(2 x f16) uv1(2 x f16) weights(4 x u8)
        raw = self.vertices[i]
        if self.stride != 32:
            return None
        px, py, pz = struct.unpack_from("<3f", raw, 0)
        q = struct.unpack_from("<4h", raw, 12)
        uv = struct.unpack_from("<4e", raw, 20)
        w = struct.unpack_from("<4B", raw, 28)
        return (px, py, pz, q, uv, w)

    def to_bytes(self):
        return b"".join(self.vertices) + self.tail

class IndexData(object):
    # uint16 triangle index array.
    __slots__ = ("indices",)

    def __init__(self, data):
        n = len(data) // 2
        self.indices = list(struct.unpack_from("<%dH" % n, data, 0)) if n else []

    @property
    def count(self):
        return len(self.indices)

    @property
    def triangle_count(self):
        return len(self.indices) // 3

    def to_bytes(self):
        if not self.indices:
            return b""
        return struct.pack("<%dH" % len(self.indices), *self.indices)

def find_string_pool(data, start):
    # Longest run of consecutive NUL terminated ASCII strings at/after start.
    # Returns (offset, length) of the pool, or None.
    i = start
    best = None
    while i < len(data):
        j = i
        count = 0
        ok = True
        while j < len(data):
            end = data.find(b"\x00", j)
            if end < 0:
                ok = False
                break
            s = data[j:end]
            if len(s) == 0 or not all(32 <= b < 127 for b in s):
                ok = False
                break
            count += 1
            j = end + 1
        if ok and count >= 3:
            if best is None or (j - i) > (best[1] - best[0]):
                best = (i, j)
        i += 1
    return best


class VariantPart(object):
    # part01: a table of 68-ish byte records followed by a pool of material
    # variant names (craft_*, Default, golden, Nighthunter, ...).
    # The exact record layout is still open; the table is kept verbatim.
    __slots__ = ("head", "table", "pool", "tail", "strings")

    def __init__(self, data):
        self.head = data[:8]
        self.strings = []
        pool = find_string_pool(data, 8)
        if pool is None:
            self.table = data[8:]
            self.pool = b""
            self.tail = b""
            return
        p0, p1 = pool
        self.table = data[8:p0]
        self.pool = data[p0:p1]
        self.tail = data[p1:]
        i = p0
        while i < p1:
            end = data.find(b"\x00", i)
            if end < 0 or end >= p1:
                break
            self.strings.append((i, data[i:end].decode("latin-1")))
            i = end + 1

    def to_bytes(self):
        return self.head + self.table + self.pool + self.tail


class MeshImage(object):
    # part00: the Chrome "compact mesh" image.
    __slots__ = ("header", "name", "nodes", "surfaces", "material_db",
                 "material_slots", "node_formats", "strings", "material_names",
                 "chunks", "raw")

    def __init__(self):
        self.raw = b""
        self.header = None
        self.name = b""
        self.nodes = []
        self.surfaces = None
        self.material_db = None
        self.material_slots = None
        self.node_formats = []
        self.strings = []
        self.material_names = []
        self.chunks = []

    @classmethod
    def parse(cls, data):
        img = cls()
        img.raw = bytes(data)
        claims = []

        def claim(start, length, obj):
            end = start + length
            for (s, e, _o) in claims:
                if start < e and s < end:
                    return False
            claims.append((start, end, obj))
            return True

        def cstr_at(off):
            end = data.find(b"\x00", off)
            if end < 0:
                return None
            return CStr(data[off:end + 1]), end - off + 1

        img.header = MeshHeader(data[:HEADER_SIZE])
        claim(0, HEADER_SIZE, img.header)

        # the mesh name object (target of m_UniqueName)
        t = ptr_target(img.header.p("m_UniqueName"))
        if t is not None and t < len(data):
            got = cstr_at(t)
            if got is not None:
                cs, ln = got
                if claim(t, ln, cs):
                    img.name = cs.raw

        # the node (bone) array
        node_off = ptr_target(img.header.p("m_Nodes"))
        if node_off is None:
            node_off = HEADER_SIZE + NAME_SIZE
        n_nodes = img.header.c("m_NodesCount")
        if n_nodes < 0 or n_nodes > 4096:
            n_nodes = 0
        off = node_off
        for _ in range(n_nodes):
            if off + NODE_SIZE > len(data):
                break
            node = MeshNode(data[off:off + NODE_SIZE])
            img.nodes.append(node)
            claim(off, NODE_SIZE, node)
            off += NODE_SIZE

        for node in img.nodes:
            t = ptr_target(node.name_raw)
            if t is None or t >= len(data):
                continue
            got = cstr_at(t)
            if got is None:
                continue
            cs, ln = got
            if claim(t, ln, cs):
                img.strings.append((t, cs.text))

        t = ptr_target(img.header.p("m_SurfaceParams"))
        n_surf = img.header.c("m_SurfacesCount")
        if t is not None and 0 < n_surf < 1024 and t + 4 * n_surf <= len(data):
            img.surfaces = SurfaceIds(data[t:t + 4 * n_surf])
            claim(t, 4 * n_surf, img.surfaces)

        t = ptr_target(img.header.p("m_MaterialsDatabase"))
        if t is not None and t + MESHMATERIAL_SIZE <= len(data):
            img.material_db = MeshMaterial(data[t:t + MESHMATERIAL_SIZE])
            claim(t, MESHMATERIAL_SIZE, img.material_db)
            ts = ptr_target(img.material_db.material_slot_raw)
            n_mat = img.material_db.material_count
            if ts is not None and 0 < n_mat < 4096 and ts + MATERIALSLOT_SIZE * n_mat <= len(data):
                img.material_slots = MaterialSlots(data[ts:ts + MATERIALSLOT_SIZE * n_mat])
                claim(ts, MATERIALSLOT_SIZE * n_mat, img.material_slots)
                for slot in img.material_slots.items:
                    t2 = ptr_target(slot.name_raw)
                    if t2 is None or t2 >= len(data):
                        continue
                    got = cstr_at(t2)
                    if got is None:
                        continue
                    cs, ln = got
                    if claim(t2, ln, cs):
                        img.material_names.append((t2, cs.text))

        for node in img.nodes:
            t = ptr_target(node.node_format_raw)
            if t is None or node.lods_count == 0:
                continue
            if t + NODEFORMAT_SIZE * node.lods_count > len(data):
                continue
            fmts = NodeFormats(data[t:t + NODEFORMAT_SIZE * node.lods_count])
            claim(t, NODEFORMAT_SIZE * node.lods_count, fmts)
            img.node_formats.append(fmts)

        claims.sort(key=lambda c: c[0])
        pos = 0
        chunks = []
        for (s, e, o) in claims:
            if s > pos:
                chunks.append((pos, Blob(data[pos:s], "opaque")))
            chunks.append((s, o))
            pos = e
        if pos < len(data):
            chunks.append((pos, Blob(data[pos:], "opaque")))
        img.chunks = chunks
        return img
    def to_bytes(self):
        out = []
        for _off, obj in self.chunks:
            out.append(obj.to_bytes())
        return b"".join(out)

    def bone_names(self):
        # Bone / node name table: one name per node (some nodes are unnamed).
        names = []
        for node in self.nodes:
            t = ptr_target(node.name_raw)
            if t is None:
                names.append(None)
                continue
            end = self.raw.find(b"\x00", t)
            names.append(self.raw[t:end].decode("latin-1") if end > 0 else None)
        return names

    def summary(self):
        info = {}
        info["nodes"] = len(self.nodes)
        info["materials"] = self.material_db.material_count if self.material_db else 0
        info["surface_types"] = self.material_db.surface_count if self.material_db else 0
        info["surfaces"] = list(self.surfaces.items) if self.surfaces else []
        info["material_names"] = [n for (_o, n) in self.material_names]
        info["bone_names"] = self.bone_names()
        info["node_formats"] = []
        for fmts in self.node_formats:
            for f in fmts.items:
                info["node_formats"].append({
                    "object_count_a": f.object_count_a,
                    "object_count_b": f.object_count_b,
                    "vertex_layout_id": f.vertex_layout_id,
                    "vertex_count": f.vertex_count,
                    "vertex_buffer": f.vertex_buffer,
                    "mesh_index_count": f.mesh_index_count,
                    "index_count_raw": f.mesh_index_count,
                })
        return info


def parse_part(index, data, stride=32):
    # Parse one part of a mesh resource into an object with to_bytes().
    if index == PART_MESH:
        return MeshImage.parse(data)
    if index == PART_VARIANT:
        return VariantPart(data)
    if index == PART_FIXUPS:
        return MeshFixups(data)
    if index == PART_VERTEX:
        return VertexData(data, stride)
    if index == PART_INDEX:
        return IndexData(data)
    raise ValueError("unknown part index %r" % (index,))
