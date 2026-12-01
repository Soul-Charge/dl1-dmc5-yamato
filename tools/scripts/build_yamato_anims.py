#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_anims.py -- Clone Stick2Close -> DMCYamato in common_anims_PC.rpack
(anims_player & anims_player_man_all), configure both CH_LR (slot 11) and CH_RL (slot 10)
as crisp lower-left-sheath Iai quick-draw tracks for seamless JJC ping-ponging, and
attach 3D StandardDef katana slash arcs (dmc5_yamato_slash_{rl,lr,ud}_seq.fx) on r_handholder.

100% Coexistence-Safe:
  Can run on EITHER vanilla common_anims_PC.rpack OR an active common_anims_PC.rpack
  that already contains MGRBlade / MGRMura tracks — strips any old dmcyamato tracks
  (idempotent) while preserving all MGRR & vanilla tracks untouched!
"""

from __future__ import annotations

import argparse
import json
import os
import struct
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Sequence, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools" / "rp6"))
import rpack  # noqa: E402

REC_FMT = "<5I4f5I"
REC_SIZE = 56
EV_SIZE = 12


@dataclass
class TrackEntry:
    name: str
    fields: Tuple
    events: bytes
    anm_name: str


@dataclass
class CompiledAnimScript:
    tracks: List[TrackEntry]
    num_actions: int
    actions_blob: bytes


def parse_actions_end(d1: bytes) -> Tuple[int, int, int]:
    num_tracks, num_actions = struct.unpack_from("<II", d1, 0)
    pos = 8
    for _ in range(num_actions):
        ncalls = struct.unpack_from("<I", d1, pos)[0]
        pos += 4
        for _ in range(ncalls):
            end = d1.index(b"\x00", pos)
            pos = end + 1
            nargs = struct.unpack_from("<I", d1, pos)[0]
            pos += 4
            for _ in range(nargs):
                tag = chr(d1[pos])
                pos += 1
                if tag in ("i", "f"):
                    pos += 4
                elif tag == "s":
                    pos = d1.index(b"\x00", pos) + 1
                elif tag == "v":
                    pos += 12
                elif tag == "b":
                    pos += 1
                else:
                    raise ValueError(f"Unknown action arg tag {tag!r}")
    return num_tracks, num_actions, pos


def parse_animscript(d0: bytes, d1: bytes) -> CompiledAnimScript:
    num_tracks, num_actions, anm_start = parse_actions_end(d1)
    actions_blob = d1[8:anm_start]
    anm_names: List[str] = []
    pos = anm_start
    for _ in range(num_tracks):
        end = d1.index(b"\x00", pos)
        anm_names.append(d1[pos:end].decode("ascii"))
        pos = end + 1
    assert pos == len(d1)

    t_end = num_tracks * REC_SIZE
    raw_recs = [struct.unpack_from(REC_FMT, d0, i * REC_SIZE) for i in range(num_tracks)]
    total_events = sum(r[12] for r in raw_recs)
    ev_end = t_end + total_events * EV_SIZE
    strtab = d0[ev_end:]

    tracks: List[TrackEntry] = []
    ev_cursor = 0
    for i, r in enumerate(raw_recs):
        soff = r[0]
        send = strtab.index(b"\x00", soff)
        name = strtab[soff:send].decode("ascii")
        n_ev = r[12]
        ev_bytes = d0[t_end + ev_cursor * EV_SIZE : t_end + (ev_cursor + n_ev) * EV_SIZE]
        ev_cursor += n_ev
        tracks.append(TrackEntry(name=name, fields=r, events=ev_bytes, anm_name=anm_names[i]))
    return CompiledAnimScript(tracks=tracks, num_actions=num_actions, actions_blob=actions_blob)


def serialize_animscript(script: CompiledAnimScript) -> Tuple[bytes, bytes]:
    sorted_tracks = sorted(script.tracks, key=lambda t: t.name)
    for i in range(len(sorted_tracks) - 1):
        if sorted_tracks[i].name == sorted_tracks[i + 1].name:
            raise ValueError(f"Duplicate track name: {sorted_tracks[i].name}")

    str_parts, rec_parts, ev_parts, anm_parts = [], [], [], []
    str_off = 0
    for t in sorted_tracks:
        name_b = t.name.encode("ascii") + b"\x00"
        fields = list(t.fields)
        fields[0] = str_off
        rec_parts.append(struct.pack(REC_FMT, *fields))
        ev_parts.append(t.events)
        str_parts.append(name_b)
        anm_parts.append(t.anm_name.encode("ascii") + b"\x00")
        str_off += len(name_b)

    d0 = b"".join(rec_parts) + b"".join(ev_parts) + b"".join(str_parts)
    d1 = struct.pack("<II", len(sorted_tracks), script.num_actions) + script.actions_blob + b"".join(anm_parts)
    return d0, d1


def serialize_playfx_action(
    fx_name: str,
    direction: Tuple[float, float, float],
    bone: str,
    attach: int,
    offset: Tuple[float, float, float],
    stop_on_anim_end: int,
) -> bytes:
    out = bytearray()
    out += struct.pack("<I", 1)
    out += b"playfx\x00"
    out += struct.pack("<I", 6)
    out += b"s" + fx_name.encode("ascii") + b"\x00"
    out += b"v" + struct.pack("<3f", *direction)
    out += b"s" + bone.encode("ascii") + b"\x00"
    out += b"i" + struct.pack("<i", attach)
    out += b"v" + struct.pack("<3f", *offset)
    out += b"i" + struct.pack("<i", stop_on_anim_end)
    return bytes(out)


def append_action(script: CompiledAnimScript, action_bytes: bytes) -> int:
    idx = script.num_actions
    script.actions_blob = script.actions_blob + action_bytes
    script.num_actions += 1
    return idx


def insert_sorted_events(ev_bytes: bytes, new_events: Sequence[Tuple[int, int, int, int, int]]) -> bytes:
    evs = [struct.unpack_from("<HHiHH", ev_bytes, j * EV_SIZE) for j in range(len(ev_bytes) // EV_SIZE)]
    evs.extend(new_events)
    evs.sort(key=lambda e: (e[0], e[1]))
    return b"".join(struct.pack("<HHiHH", *e) for e in evs)


def clamp_rest_events(ev_bytes: bytes, new_len: float) -> bytes:
    max_x5 = int(round(new_len * 5.0))
    out = bytearray()
    for j in range(len(ev_bytes) // EV_SIZE):
        fx5, eid, aidx, p3, pad = struct.unpack_from("<HHiHH", ev_bytes, j * EV_SIZE)
        if eid == 609 and fx5 > 15:
            fx5 = 15
        elif eid == 612 and fx5 > 35:
            fx5 = min(35, max(0, max_x5 - 15))
        elif fx5 > max_x5:
            fx5 = max_x5
        out += struct.pack("<HHiHH", fx5, eid, aidx, p3, pad)
    return bytes(out)


def inject_dmcyamato(script: CompiledAnimScript) -> dict:
    # Idempotently strip any prior _dmcyamato_ tracks while keeping MGRBlade/MGRMura/vanilla intact!
    script.tracks = [t for t in script.tracks if "_dmcyamato_" not in t.name]

    added: List[TrackEntry] = []
    for t in script.tracks:
        if "_stick2close_" not in t.name:
            continue
        new_name = t.name.replace("_stick2close_", "_dmcyamato_", 1)
        added.append(TrackEntry(name=new_name, fields=t.fields, events=t.events, anm_name=t.anm_name))
    script.tracks.extend(added)

    by_name: Dict[str, TrackEntry] = {t.name: t for t in script.tracks}

    # Configure both CH_LR (slot 11) and CH_RL (slot 10) as crisp lower-left-sheath Iai draws [98..120]
    # so C++ can ping-pong 10 <-> 11 for zero-latency Triple Just Judgement Cuts!
    lr_norm = by_name.get("fpp_dmcyamato_melee_attack_lr_empty")
    iai_configured = 0
    if lr_norm is not None:
        for side in ("lr", "rl"):
            t_beg = by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_begin")
            if t_beg:
                fb = list(t_beg.fields)
                fb[5], fb[6], fb[7], fb[8], fb[12] = 0.18, 14.0, 31.5, 35.2, 0
                t_beg.fields = tuple(fb)
                t_beg.events = b""
                t_beg.anm_name = "m_fpp_baseball_dwattacks"
                iai_configured += 1

            t_lp = by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_loop")
            if t_lp:
                fl = list(t_lp.fields)
                fl[5], fl[6], fl[7], fl[8], fl[12] = 0.10, 10.0, 35.0, 35.8, 0
                t_lp.fields = tuple(fl)
                t_lp.events = b""
                t_lp.anm_name = "m_fpp_baseball_dwattacks"
                iai_configured += 1

            t_emp = by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_empty")
            if t_emp:
                fe = list(lr_norm.fields)
                fe[0] = t_emp.fields[0]
                fe[5], fe[6], fe[7], fe[8] = 0.05, 30.0, 98.0, 120.0
                norm_evs = [
                    struct.unpack_from("<HHiHH", lr_norm.events, j * EV_SIZE)
                    for j in range(len(lr_norm.events) // EV_SIZE)
                ]
                fixed_evs = [(5 if e[0] == 0 else e[0], e[1], e[2], e[3], e[4]) for e in norm_evs]
                fixed_evs.sort(key=lambda x: (x[0], x[1]))
                t_emp.events = b"".join(struct.pack("<HHiHH", *e) for e in fixed_evs)
                fe[12] = len(fixed_evs)
                t_emp.fields = tuple(fe)
                t_emp.anm_name = "m_fpp_baseball_dwattacks"
                iai_configured += 1

            t_rst = by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_empty_rest")
            if t_rst:
                fr = list(t_rst.fields)
                rs, re_f = float(fr[7]), float(fr[8])
                if re_f - rs > 18.0:
                    t_rst.events = clamp_rest_events(t_rst.events, 18.0)
                    fr[8] = rs + 18.0
                    fr[12] = len(t_rst.events) // EV_SIZE
                    t_rst.fields = tuple(fr)
                iai_configured += 1

    # Attach 3D StandardDef katana slash arcs on r_handholder (MOD-07 verified basis)
    arc_acts: Dict[str, int] = {}
    for dtag in ("rl", "lr", "ud"):
        arc_acts[dtag] = append_action(
            script,
            serialize_playfx_action(
                f"dmc5_yamato_slash_{dtag}_seq.fx",
                (1.0, 0.0, 0.0),
                "r_handholder",
                1,
                (0.0, 0.56, -0.18),
                1,
            ),
        )

    fx_map = {
        "melee_attack_rl_empty": ("rl", -0.2),
        "melee_attack_lr_empty": ("lr", 0.0),
        "melee_attack_ch_rl_empty": ("lr", -0.4),
        "melee_attack_ch_lr_empty": ("lr", -0.4),
        "melee_attack_ud_empty": ("ud", -0.2),
        "melee_attack_ud_empty1": ("ud", -0.2),
    }
    fx_injected = 0
    for suffix, (dtag, off_f) in fx_map.items():
        t = by_name.get(f"fpp_dmcyamato_{suffix}")
        if not t:
            continue
        evs = [struct.unpack_from("<HHiHH", t.events, j * EV_SIZE) for j in range(len(t.events) // EV_SIZE)]
        dmg_fx5 = next((e[0] for e in evs if e[1] == 548), None)
        if dmg_fx5 is None:
            dmg_fx5 = max(5, int(round((float(t.fields[8]) - float(t.fields[7])) * 0.35 * 5.0)))
        max_fx5 = max(5, int(round((float(t.fields[8]) - float(t.fields[7])) * 5.0)) - 2)
        arc_fx5 = max(5, min(max_fx5, dmg_fx5 + int(round(off_f * 5.0))))
        t.events = insert_sorted_events(t.events, [(arc_fx5, 0, arc_acts[dtag], 1, 0)])
        f_list = list(t.fields)
        f_list[12] = len(t.events) // EV_SIZE
        t.fields = tuple(f_list)
        fx_injected += 1

    return {"cloned": len(added), "iai_configured": iai_configured, "fx_injected": fx_injected}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "build" / "anims"))
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # Test against BOTH vanilla backup and active (MGRR-installed) common_anims_PC.rpack!
    data_dir = Path(args.game_root) / "DW" / "Data"
    for label, src_name in [
        ("vanilla", "common_anims_PC.rpack.backup-vanilla"),
        ("active_coexist", "common_anims_PC.rpack"),
    ]:
        src_p = data_dir / src_name
        if not src_p.is_file():
            continue
        with rpack.Rpack(str(src_p)) as rp:
            for lname in ("anims_player", "anims_player_man_all"):
                li = rp.find_logical(lname)
                assert li is not None
                p0_i, p1_i = rp.logical_part_indices(li)
                d0, d1 = rp.read_part(p0_i), rp.read_part(p1_i)
                parsed = parse_animscript(d0, d1)
                assert serialize_animscript(parsed) == (d0, d1)
                rep = inject_dmcyamato(parsed)
                nd0, nd1 = serialize_animscript(parsed)
                reparsed = parse_animscript(nd0, nd1)
                assert serialize_animscript(reparsed) == (nd0, nd1)
                has_mgr = any("_mgrblade_" in t.name for t in reparsed.tracks)
                has_ymt = any("_dmcyamato_" in t.name for t in reparsed.tracks)
                assert has_ymt
                if label == "vanilla":
                    (out_dir / f"{lname}.0x42.bin").write_bytes(nd0)
                    (out_dir / f"{lname}.0x43.bin").write_bytes(nd1)
                print(
                    f"[ANIMS:{label}] {lname:22s} tracks={len(reparsed.tracks)} "
                    f"(+{rep['cloned']} dmcyamato, iai={rep['iai_configured']}, fx={rep['fx_injected']}, mgr_preserved={has_mgr})"
                )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
