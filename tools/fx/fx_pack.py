#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""fx_pack.py -- Lossless parser, validator, and RP6 zero-shift injector for DL1 FX (0x50).

Binary layout of the logical resource ``FX`` (type ``0x50``) inside Dying Light map
``.rpack`` archives (verified byte-for-byte on all 6,814 records of ``slums_PC.rpack``):

    <name_ascii>\\x00<1-byte tag><plain_text_body_lf>\\x00 ... \\x00

No header, no checksum, no sort order requirement.  Each record name omits the ``.fx``
suffix (e.g. ``fire_polearm_trail_sequence``), whereas references inside scripts and
``SequenceDef`` bodies append ``.fx``.

Tag-to-Def mapping (1-to-1 across all 6,814 vanilla records):
    0x00 -> EmiterDef
    0x01 -> StandardDef
    0x02 -> ParticleDef
    0x03 -> TraceDef
    0x06 -> SequenceDef
    0x08 -> SoundDef
    0x09 -> LightDef
    0x0A -> BlurTrailDef
    0x0B -> CameraShakeDef
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from dataclasses import dataclass
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

_TOOLS_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_RP6_DIR = os.path.join(_TOOLS_ROOT, "rp6")
if _RP6_DIR not in sys.path:
    sys.path.insert(0, _RP6_DIR)

import rpack  # noqa: E402

T_FX = 0x50

TAG_TO_DEF: Dict[int, str] = {
    0x00: "EmiterDef",
    0x01: "StandardDef",
    0x02: "ParticleDef",
    0x03: "TraceDef",
    0x06: "SequenceDef",
    0x08: "SoundDef",
    0x09: "LightDef",
    0x0A: "BlurTrailDef",
    0x0B: "CameraShakeDef",
}

DEF_TO_TAG: Dict[str, int] = {v: k for k, v in TAG_TO_DEF.items()}

_DEF_RE = re.compile(r"^\s*([A-Za-z0-9_]+Def)\s*\(\s*\)", re.MULTILINE)
_MAT_RE = re.compile(r'Material\s*\(\s*"([^"]+)"(?:\s*,\s*"([^"]+)")?\s*\)')
_PE_RE = re.compile(r'ParticleEmiter\s*\(\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\)')
_SINGLE_REF_RE = re.compile(
    r'\b(?:Sequence|Light|Sound|BlurTrail|Trace|Standard|CameraShake)\s*\(\s*"([^"]+)"\s*\)'
)


class FxPackError(Exception):
    """Raised when FX (0x50) parsing, validation, or repacking fails."""


@dataclass
class FxRecord:
    """One FX definition record stored inside an ``FX (0x50)`` payload."""

    name: str
    tag: int
    body: str


@dataclass
class FxBlob:
    """Complete parsed representation of an ``FX (0x50)`` payload."""

    records: List[FxRecord]
    trailer: bytes = b"\x00"


def parse_fx_blob(data: bytes) -> FxBlob:
    """Parse raw ``FX (0x50)`` payload bytes into an :class:`FxBlob`."""
    records: List[FxRecord] = []
    pos = 0
    n = len(data)
    while pos < n:
        if data[pos] == 0:
            break
        nul1 = data.find(b"\x00", pos)
        if nul1 < 0:
            raise FxPackError("missing NUL terminator after record name at byte %d" % pos)
        try:
            name = data[pos:nul1].decode("ascii")
        except UnicodeDecodeError as exc:
            raise FxPackError("non-ASCII record name at byte %d" % pos) from exc
        tag_pos = nul1 + 1
        if tag_pos >= n:
            raise FxPackError("truncated record %r before tag byte" % name)
        tag = data[tag_pos]
        body_start = tag_pos + 1
        nul2 = data.find(b"\x00", body_start)
        if nul2 < 0:
            raise FxPackError("missing NUL terminator after body of %r" % name)
        body = data[body_start:nul2].decode("latin1")
        records.append(FxRecord(name=name, tag=tag, body=body))
        pos = nul2 + 1
    trailer = data[pos:]
    return FxBlob(records=records, trailer=trailer)


def serialize_fx_blob(blob: FxBlob) -> bytes:
    """Serialize an :class:`FxBlob` back to exact binary ``FX (0x50)`` bytes."""
    out = bytearray()
    for rec in blob.records:
        out += rec.name.encode("ascii")
        out.append(0)
        out.append(rec.tag)
        out += rec.body.encode("latin1")
        out.append(0)
    out += blob.trailer
    return bytes(out)


def verify_roundtrip(data: bytes) -> bool:
    """Return True iff ``serialize_fx_blob(parse_fx_blob(data)) == data``."""
    return serialize_fx_blob(parse_fx_blob(data)) == data


def infer_def_kind(body: str) -> Optional[str]:
    """Return the top-level ``*Def`` declaration name inside an FX body."""
    m = _DEF_RE.search(body)
    return m.group(1) if m else None


def normalize_body(body: str) -> str:
    """Normalize line endings to vanilla LF (``\\n``) with a trailing newline."""
    text = body.replace("\r\n", "\n").replace("\r", "\n")
    if not text.endswith("\n"):
        text += "\n"
    return text


def make_record(name: str, body: str, tag: Optional[int] = None) -> FxRecord:
    """Build and validate an :class:`FxRecord`, inferring ``tag`` from ``*Def()`` if omitted."""
    norm_body = normalize_body(body)
    def_kind = infer_def_kind(norm_body)
    if def_kind is None:
        raise FxPackError("FX record %r body lacks a top-level *Def() header" % name)
    if def_kind not in DEF_TO_TAG:
        raise FxPackError("FX record %r has unknown def kind %r" % (name, def_kind))
    inferred_tag = DEF_TO_TAG[def_kind]
    if tag is not None and tag != inferred_tag:
        raise FxPackError(
            "FX record %r tag 0x%02x disagrees with body %s (expected 0x%02x)"
            % (name, tag, def_kind, inferred_tag)
        )
    rec = FxRecord(name=name, tag=inferred_tag, body=norm_body)
    validate_record(rec)
    return rec


def validate_record(rec: FxRecord) -> None:
    """Validate name, tag/def agreement, encoding, and brace balance of an FX record."""
    if not rec.name:
        raise FxPackError("FX record name must be non-empty")
    if "\x00" in rec.name:
        raise FxPackError("FX record name %r contains NUL" % rec.name)
    try:
        rec.name.encode("ascii")
    except UnicodeEncodeError as exc:
        raise FxPackError("FX record name %r must be pure ASCII" % rec.name) from exc
    if rec.name.lower().endswith(".fx"):
        raise FxPackError(
            "FX record name %r must omit the '.fx' suffix (RPack keys never include '.fx')"
            % rec.name
        )
    if rec.tag not in TAG_TO_DEF:
        raise FxPackError("FX record %r has unsupported tag 0x%02x" % (rec.name, rec.tag))
    if "\x00" in rec.body:
        raise FxPackError("FX record %r body contains NUL byte" % rec.name)
    if "\r" in rec.body:
        raise FxPackError("FX record %r body must use LF (\\n) line endings" % rec.name)
    def_kind = infer_def_kind(rec.body)
    expected_def = TAG_TO_DEF[rec.tag]
    if def_kind != expected_def:
        raise FxPackError(
            "FX record %r tag 0x%02x expects %s, found %r"
            % (rec.name, rec.tag, expected_def, def_kind)
        )
    depth = 0
    for ch in rec.body:
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth < 0:
                raise FxPackError("FX record %r has unmatched closing '}'" % rec.name)
    if depth != 0:
        raise FxPackError("FX record %r has unbalanced braces (depth=%d)" % (rec.name, depth))


def extract_materials(records: Sequence[FxRecord]) -> List[str]:
    """Return sorted distinct ``.mat`` names referenced by ``records``."""
    mats: Set[str] = set()
    for rec in records:
        for m1, m2 in _MAT_RE.findall(rec.body):
            if m1:
                mats.add(m1)
            if m2:
                mats.add(m2)
    return sorted(mats)


def extract_fx_refs(rec: FxRecord) -> List[Tuple[str, str]]:
    """Return ``(expected_def_kind, target_record_name)`` pairs referenced by ``rec``."""
    refs: List[Tuple[str, str]] = []
    for em, pt in _PE_RE.findall(rec.body):
        refs.append(("EmiterDef", _strip_fx(em)))
        refs.append(("ParticleDef", _strip_fx(pt)))
    for m in _SINGLE_REF_RE.finditer(rec.body):
        raw_ref = m.group(1)
        stmt = m.group(0).split("(")[0].strip()
        kind_map = {
            "Sequence": "SequenceDef",
            "Light": "LightDef",
            "Sound": "SoundDef",
            "BlurTrail": "BlurTrailDef",
            "Trace": "TraceDef",
            "Standard": "StandardDef",
            "CameraShake": "CameraShakeDef",
        }
        refs.append((kind_map[stmt], _strip_fx(raw_ref)))
    return refs


def _strip_fx(name: str) -> str:
    return name[:-3] if name.lower().endswith(".fx") else name


def verify_materials_in_mp(
    materials: Iterable[str], mp_path: str
) -> Tuple[List[str], List[str]]:
    """Check whether each material name appears in ``optimized_dx11.mp`` (case-insensitive)."""
    if not os.path.isfile(mp_path):
        raise FxPackError("material pack not found: %s" % mp_path)
    with open(mp_path, "rb") as fh:
        mp_lower = fh.read().lower()
    present: List[str] = []
    missing: List[str] = []
    for mat in sorted(set(materials)):
        needle = mat.encode("ascii").lower()
        if needle in mp_lower:
            present.append(mat)
        else:
            missing.append(mat)
    return present, missing


def merge_fx_records(
    blob: FxBlob,
    new_records: Sequence[FxRecord],
    allow_overwrite: bool = False,
) -> Tuple[FxBlob, Dict[str, object]]:
    """Append (or selectively overwrite) ``new_records`` onto ``blob`` with full validation."""
    seen_new: Set[str] = set()
    for rec in new_records:
        validate_record(rec)
        if rec.name in seen_new:
            raise FxPackError("duplicate record name %r in new_records" % rec.name)
        seen_new.add(rec.name)

    merged_list = list(blob.records)
    name_to_idx: Dict[str, int] = {r.name: i for i, r in enumerate(merged_list)}

    added: List[str] = []
    overwritten: List[str] = []
    for rec in new_records:
        if rec.name in name_to_idx:
            if not allow_overwrite:
                raise FxPackError(
                    "FX record %r already exists in vanilla FX table (pass allow_overwrite=True to replace)"
                    % rec.name
                )
            idx = name_to_idx[rec.name]
            merged_list[idx] = rec
            overwritten.append(rec.name)
        else:
            name_to_idx[rec.name] = len(merged_list)
            merged_list.append(rec)
            added.append(rec.name)

    # Verify all cross-references from new_records resolve to existing records of the right Def kind.
    by_name_tag: Dict[str, int] = {r.name: r.tag for r in merged_list}
    for rec in new_records:
        for expected_def, target_name in extract_fx_refs(rec):
            if target_name not in by_name_tag:
                raise FxPackError(
                    "FX record %r references missing target %r (%s)"
                    % (rec.name, target_name, expected_def)
                )
            actual_def = TAG_TO_DEF.get(by_name_tag[target_name])
            if actual_def != expected_def:
                raise FxPackError(
                    "FX record %r references %r expecting %s, but target is %s"
                    % (rec.name, target_name, expected_def, actual_def)
                )

    merged_blob = FxBlob(records=merged_list, trailer=blob.trailer)
    info = {
        "orig_count": len(blob.records),
        "new_count": len(merged_list),
        "added": added,
        "overwritten": overwritten,
        "materials": extract_materials(new_records),
    }
    return merged_blob, info


def find_fx_entry(rp: rpack.Rpack) -> Tuple[int, int]:
    """Locate the ``FX (0x50)`` logical resource and its physical entry index."""
    fx_li = rp.find_logical("FX")
    if fx_li is None:
        for i, lg in enumerate(rp.logicals):
            if lg.type_id == T_FX:
                fx_li = i
                break
    if fx_li is None:
        raise FxPackError("no FX (0x50) logical resource found in %s" % rp.path)
    lh = rp.logicals[fx_li]
    if lh.type_id != T_FX:
        raise FxPackError(
            "logical resource 'FX' has type 0x%02x, expected 0x%02x" % (lh.type_id, T_FX)
        )
    parts = rp.logical_part_indices(fx_li)
    if len(parts) != 1:
        raise FxPackError("expected 1 physical part for FX, found %d" % len(parts))
    return fx_li, parts[0]


def verify_rpack_zero_shift(
    src_rpack: str,
    out_rpack: str,
    fx_entry_idx: int,
    expected_fx_bytes: bytes,
    additions: Optional[Sequence[rpack.LogicalAddition]] = None,
) -> Dict[str, object]:
    """Verify every original non-FX entry is unshifted, untouched sections are identical,
    FX matches ``expected_fx_bytes``, and any ``additions`` read back byte-identical."""
    add_list = list(additions) if additions else []
    with rpack.Rpack(src_rpack) as orig, rpack.Rpack(out_rpack) as mod:
        expected_added_parts = sum(len(a.parts) for a in add_list)
        if len(mod.entries) != len(orig.entries) + expected_added_parts:
            raise FxPackError(
                "entry count mismatch: expected %d, got %d"
                % (len(orig.entries) + expected_added_parts, len(mod.entries))
            )
        if len(orig.types) != len(mod.types):
            raise FxPackError("section count changed: %d vs %d" % (len(orig.types), len(mod.types)))

        fx_sec_idx = orig.entries[fx_entry_idx].section_index
        touched_secs = {fx_sec_idx}
        for a in add_list:
            t_li = orig.find_logical(a.template_name)
            if t_li is not None:
                for pei in orig.logical_part_indices(t_li):
                    touched_secs.add(orig.entries[pei].section_index)

        shifted_entries = 0
        for ei in range(len(orig.entries)):
            if ei == fx_entry_idx:
                continue
            oe = orig.entries[ei]
            me = mod.entries[ei]
            if (
                oe.bitfields != me.bitfields
                or oe.data_offset != me.data_offset
                or oe.data_byte_size != me.data_byte_size
                or oe.compressed_byte_size != me.compressed_byte_size
                or oe.referenced_resource != me.referenced_resource
            ):
                shifted_entries += 1

        def _sections_equal_streaming(r1: rpack.Rpack, r2: rpack.Rpack, sec_i: int) -> bool:
            t1, t2 = r1.types[sec_i], r2.types[sec_i]
            sz1 = t1.compressed_byte_size if t1.compressed else t1.data_byte_size
            sz2 = t2.compressed_byte_size if t2.compressed else t2.data_byte_size
            if sz1 != sz2:
                return False
            r1._fh.seek(t1.data_file_offset)
            r2._fh.seek(t2.data_file_offset)
            rem = sz1
            chunk_sz = 4 * 1024 * 1024
            while rem > 0:
                n = min(chunk_sz, rem)
                if r1._fh.read(n) != r2._fh.read(n):
                    return False
                rem -= n
            return True

        def _read_entry_safe(rp_obj: rpack.Rpack, entry_i: int) -> bytes:
            e = rp_obj.entries[entry_i]
            th = rp_obj.types[e.section_index]
            if not th.compressed:
                rp_obj._fh.seek(th.data_file_offset + e.data_offset)
                return rp_obj._fh.read(e.data_byte_size)
            return rp_obj.read_part(entry_i)

        untouched_section_diffs = 0
        untouched_checked = 0
        for si in range(len(orig.types)):
            if si in touched_secs:
                continue
            untouched_checked += 1
            if not _sections_equal_streaming(orig, mod, si):
                untouched_section_diffs += 1

        added_verified = 0
        for a in add_list:
            li = mod.find_logical(a.name)
            if li is None:
                raise FxPackError("missing added logical resource %r" % a.name)
            pids = mod.logical_part_indices(li)
            if len(pids) != len(a.parts):
                raise FxPackError("added logical %r part count mismatch" % a.name)
            for p_i, (pei, exp_part) in enumerate(zip(pids, a.parts)):
                if _read_entry_safe(mod, pei) != exp_part:
                    raise FxPackError("added logical %r part %d bytes mismatch" % (a.name, p_i))
            added_verified += 1

        actual_fx_bytes = mod.read_part(fx_entry_idx)
        fx_exact = actual_fx_bytes == expected_fx_bytes
        parsed_mod = parse_fx_blob(actual_fx_bytes)
        mod_roundtrip = serialize_fx_blob(parsed_mod) == actual_fx_bytes

        if shifted_entries != 0:
            raise FxPackError("%d non-FX entries shifted!" % shifted_entries)
        if untouched_section_diffs != 0:
            raise FxPackError("%d untouched sections differ!" % untouched_section_diffs)
        if not fx_exact:
            raise FxPackError("FX bytes read back from output rpack do not match expected bytes")
        if not mod_roundtrip:
            raise FxPackError("FX bytes in output rpack failed lossless roundtrip")

        return {
            "fx_entry_idx": fx_entry_idx,
            "fx_section_idx": fx_sec_idx,
            "fx_new_offset": mod.entries[fx_entry_idx].data_offset,
            "fx_new_size": mod.entries[fx_entry_idx].data_byte_size,
            "non_fx_entries_checked": len(orig.entries) - 1,
            "shifted_entries": shifted_entries,
            "untouched_sections_checked": untouched_checked,
            "untouched_section_diffs": untouched_section_diffs,
            "added_logicals_verified": added_verified,
            "fx_readback_exact": fx_exact,
            "fx_mod_roundtrip": mod_roundtrip,
            "fx_mod_record_count": len(parsed_mod.records),
        }


def patch_rpack_fx(
    src_rpack: str,
    out_rpack: str,
    new_records: Sequence[FxRecord],
    *,
    allow_overwrite: bool = False,
    mp_path: Optional[str] = None,
    stage_dir: Optional[str] = None,
    append_replaced: bool = True,
    stream_untouched: bool = True,
    additions: Optional[Sequence[rpack.LogicalAddition]] = None,
    log=None,
) -> Dict[str, object]:
    """Inject ``new_records`` into ``FX (0x50)`` (and optional ``additions``) of ``src_rpack``."""
    if os.path.abspath(src_rpack) == os.path.abspath(out_rpack):
        raise FxPackError("refusing to overwrite source rpack in-place: %s" % src_rpack)

    with rpack.Rpack(src_rpack) as rp:
        fx_li, fx_entry_idx = find_fx_entry(rp)
        orig_fx_bytes = rp.read_part(fx_entry_idx)

    orig_blob = parse_fx_blob(orig_fx_bytes)
    orig_roundtrip = serialize_fx_blob(orig_blob) == orig_fx_bytes
    if not orig_roundtrip:
        raise FxPackError("original FX (0x50) failed lossless roundtrip check!")

    merged_blob, merge_info = merge_fx_records(
        orig_blob, new_records, allow_overwrite=allow_overwrite
    )
    new_fx_bytes = serialize_fx_blob(merged_blob)

    mat_report: Optional[Dict[str, object]] = None
    if mp_path is not None:
        present, missing = verify_materials_in_mp(merge_info["materials"], mp_path)
        mat_report = {"mp_path": mp_path, "present": present, "missing": missing}
        if missing:
            raise FxPackError("materials missing from %s: %s" % (mp_path, ", ".join(missing)))

    out_dir = os.path.dirname(os.path.abspath(out_rpack))
    if out_dir and not os.path.isdir(out_dir):
        os.makedirs(out_dir, exist_ok=True)

    write_report = rpack.write_rpack(
        src_rpack,
        out_rpack,
        replacements={fx_entry_idx: new_fx_bytes},
        additions=list(additions) if additions else None,
        stage_dir=stage_dir,
        log=log,
        append_replaced=append_replaced,
        stream_untouched=stream_untouched,
    )

    verify_report = verify_rpack_zero_shift(
        src_rpack, out_rpack, fx_entry_idx, new_fx_bytes, additions=additions
    )

    return {
        "source": os.path.abspath(src_rpack),
        "output": os.path.abspath(out_rpack),
        "fx_logical_idx": fx_li,
        "fx_entry_idx": fx_entry_idx,
        "orig_fx_bytes": len(orig_fx_bytes),
        "new_fx_bytes": len(new_fx_bytes),
        "orig_roundtrip": orig_roundtrip,
        "merge": merge_info,
        "materials_check": mat_report,
        "write": write_report,
        "verify": verify_report,
    }


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Inspect and verify DL1 FX (0x50) inside an .rpack.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_ins = sub.add_parser("inspect", help="inspect FX (0x50) summary and verify lossless roundtrip")
    p_ins.add_argument("rpack_path", help="path to map .rpack (e.g. slums_PC.rpack)")

    p_dump = sub.add_parser("dump", help="dump one or more named FX records from an .rpack")
    p_dump.add_argument("rpack_path", help="path to map .rpack")
    p_dump.add_argument("names", nargs="+", help="FX record name(s) (with or without .fx)")

    args = ap.parse_args(argv)
    if args.cmd == "inspect":
        with rpack.Rpack(args.rpack_path) as rp:
            fx_li, fx_ei = find_fx_entry(rp)
            raw = rp.read_part(fx_ei)
        blob = parse_fx_blob(raw)
        rt = serialize_fx_blob(blob) == raw
        print(f"rpack       : {os.path.abspath(args.rpack_path)}")
        print(f"FX logical  : #{fx_li}, entry #{fx_ei}, bytes={len(raw)}")
        print(f"records     : {len(blob.records)}, trailer={blob.trailer!r}")
        print(f"roundtrip   : {rt}")
        return 0 if rt else 1

    if args.cmd == "dump":
        with rpack.Rpack(args.rpack_path) as rp:
            _, fx_ei = find_fx_entry(rp)
            raw = rp.read_part(fx_ei)
        blob = parse_fx_blob(raw)
        by_name = {r.name: r for r in blob.records}
        missing = 0
        for raw_name in args.names:
            key = _strip_fx(raw_name)
            rec = by_name.get(key)
            if rec is None:
                print(f"=== MISSING: {key} ===")
                missing += 1
            else:
                print(f"=== {rec.name} (tag=0x{rec.tag:02x} {TAG_TO_DEF.get(rec.tag, '?')}) ===")
                print(rec.body, end="")
                print()
        return 0 if missing == 0 else 1

    return 2


if __name__ == "__main__":
    sys.exit(main())
