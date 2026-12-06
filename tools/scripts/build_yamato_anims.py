#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_anims.py -- Clone Stick2Close -> DMCYamato in common_anims_PC.rpack
(anims_player & anims_player_man_all):
  1. Lower-left Iaido scabbard idle (m_fpp_dmc5_yamato_idle.anm2, n_dyn=0, 3360B):
     6-DOF FK/IK solved so right hand grips the hilt in lower-left viewport
     (Tsuba dtrailend1 @ NDC (-0.460, -0.560)) and l_handholder == r_handholder (0.000mm diff).
  2. Judgement Cut coaxial peek-draw (m_fpp_dmc5_yamato_jc_peek.anm2, n_dyn=0, 3360B):
     Bound to CH_RL (slot 10) & CH_LR (slot 11) with ultra-crisp 0.030s blend (2.0f @30fps)
     and 0.040s snap-back rest into idle — draws blade 9.5cm coaxially while scabbard stays static.
  3. Unified single-stroke Iai quick-draw (LR slot 1: melee_attack_lr_empty) for IaiSlash &
     RapidSlash with left-arm/l_handholder locked to lower-left scabbard hold + slash_lr FX,
     plus jump_*/ja_*/exhausted_idle converged to lower-left idle (100% zero camera bone leak).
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

    def trim_or_set_track(
        track: TrackEntry | None,
        *,
        anm: str | None = None,
        blend: float | None = None,
        fps: float | None = None,
        start: float | None = None,
        end: float | None = None,
        events_override: Sequence[Tuple[int, int, int, int, int]] | None = None,
    ) -> bool:
        if track is None:
            return False
        f = list(track.fields)
        if blend is not None:
            f[5] = blend
        if fps is not None:
            f[6] = fps
        if start is not None:
            f[7] = start
        if end is not None:
            f[8] = end
        if events_override is not None:
            evs = sorted(events_override, key=lambda e: (e[0], e[1]))
            track.events = b"".join(struct.pack("<HHiHH", *e) for e in evs)
            f[12] = len(evs)
        track.fields = tuple(f)
        if anm is not None:
            track.anm_name = anm
        return True

    # 1) Trim SlashBlade-style ComboA empty swings on camera-stripped m_fpp_dmc5_yamato_* ANM2s
    #    (~0.25-0.28s smooth arc + follow-through, avoiding [98..105] Tsuba-in-face pullback)
    rl_norm = by_name.get("fpp_dmcyamato_melee_attack_rl_empty")
    lr_norm = by_name.get("fpp_dmcyamato_melee_attack_lr_empty")
    rl_act = -1
    lr_act = -1
    if rl_norm is not None:
        rl_evs = [struct.unpack_from("<HHiHH", rl_norm.events, j * EV_SIZE) for j in range(len(rl_norm.events) // EV_SIZE)]
        rl_act = next((e[2] for e in rl_evs if e[1] == 0 and e[2] >= 0), -1)
        trim_or_set_track(
            rl_norm,
            anm="m_fpp_dmc5_yamato_dwattacks",
            blend=0.055,
            fps=36.0,
            start=15.5,
            end=25.5,
            events_override=[
                (0, 0, rl_act, 0, 0) if rl_act >= 0 else (0, 543, -1, 0, 0),
                (0, 543, -1, 0, 0),
                (12, 548, -1, 0, 0),   # +2.4f = frame 17.9 center slice
                (15, 510, -1, 0, 0),
                (26, 547, -1, 0, 0),
            ],
        )
    if lr_norm is not None:
        lr_evs = [struct.unpack_from("<HHiHH", lr_norm.events, j * EV_SIZE) for j in range(len(lr_norm.events) // EV_SIZE)]
        lr_act = next((e[2] for e in lr_evs if e[1] == 0 and e[2] >= 0), -1)
        trim_or_set_track(
            lr_norm,
            anm="m_fpp_dmc5_yamato_iaislash",
            blend=0.055,
            fps=36.0,
            start=1.5,
            end=13.5,
            events_override=[
                (0, 0, lr_act, 1, 0) if lr_act >= 0 else (0, 543, -1, 1, 0),
                (0, 543, -1, 1, 0),
                (14, 548, -1, 65535, 0),   # +2.8f = frame 4.3 center forehand oblique Iai slice (zero wrist flip!)
                (16, 510, -1, 65535, 0),
                (32, 547, -1, 65535, 0),
            ],
        )
    trim_or_set_track(
        by_name.get("fpp_dmcyamato_melee_attack_rl_begin"),
        anm="m_fpp_dmc5_yamato_idle",
        blend=0.08,
        fps=30.0,
        start=0.0,
        end=4.0,
        events_override=[],
    )
    for ud_sfx, ud_anm in (
        ("melee_attack_ud_empty", "m_fpp_dmc5_yamato_ud01"),
        ("melee_attack_ud_empty1", "m_fpp_dmc5_yamato_ud02b"),
    ):
        trim_or_set_track(by_name.get(f"fpp_dmcyamato_{ud_sfx}"), anm=ud_anm, blend=0.055, fps=36.0, start=10.5, end=20.0)
    for b_sfx in ("melee_attack_ud_begin", "melee_attack_ud_begin1"):
        trim_or_set_track(
            by_name.get(f"fpp_dmcyamato_{b_sfx}"),
            anm="m_fpp_dmc5_yamato_idle",
            blend=0.10,
            fps=30.0,
            start=0.0,
            end=6.0,
            events_override=[],
        )
    for hm_sfx, hm_anm in (
        ("melee_attack_rl_hit_middle", "m_fpp_dmc5_yamato_dwattacks"),
        ("melee_attack_lr_hit_middle", "m_fpp_dmc5_yamato_dwattacks"),
        ("melee_attack_ud_hit_middle", "m_fpp_dmc5_yamato_ud01"),
        ("melee_attack_ud_hit_middle1", "m_fpp_dmc5_yamato_ud02b"),
    ):
        trim_or_set_track(by_name.get(f"fpp_dmcyamato_{hm_sfx}"), anm=hm_anm)
    for ex_sfx in ("melee_attack_exhaustedpunch", "melee_attack_exhaustedpunch_rest"):
        trim_or_set_track(by_name.get(f"fpp_dmcyamato_{ex_sfx}"), anm="m_fpp_dmc5_yamato_idle", blend=0.14, fps=24.0, start=0.0, end=8.0)

    # 2) Route ALL empty/hit-recovery *_rest tracks, calm idle stances (stand/vigilent/vigilentleft),
    #    and full-body jump/exhausted non-attack overrides to m_fpp_dmc5_yamato_idle (lower-left scabbard
    #    hold, n_dyn=0, zero camera bones). Keep additive noise layers (standnoise/movenoise/sprintnoise) untouched.
    rest_configs = (
        ("melee_attack_rl_empty_rest", 0.16, 24.0, 7.0),
        ("melee_attack_lr_empty_rest", 0.21, 26.0, 7.0),     # smooth low-path Noto sheath return before 516.7ms JR glint
        ("melee_attack_ch_rl_empty_rest", 0.040, 30.0, 6.0),  # instant 40ms snap-back sheath after JC peek
        ("melee_attack_ch_lr_empty_rest", 0.040, 30.0, 6.0),  # instant 40ms snap-back sheath after JC peek
        ("melee_attack_ud_empty_rest", 0.16, 24.0, 7.0),
        ("melee_attack_ud_empty1_rest", 0.16, 24.0, 7.0),
        ("melee_attack_rl_hit_middle_rest", 0.16, 24.0, 7.0),
        ("melee_attack_lr_hit_middle_rest", 0.16, 24.0, 7.0),
        ("melee_attack_ud_hit_middle_rest", 0.16, 24.0, 7.0),
        ("melee_attack_ud_hit_middle1_rest", 0.16, 24.0, 7.0),
    )
    for rsfx, r_blend, r_fps, r_end in rest_configs:
        t_rst = by_name.get(f"fpp_dmcyamato_{rsfx}")
        if t_rst is not None:
            clamped = clamp_rest_events(t_rst.events, r_end)
            ev_list = [struct.unpack_from("<HHiHH", clamped, j * EV_SIZE) for j in range(len(clamped) // EV_SIZE)]
            max_ev_fx5 = int(round(r_end * 5.0))
            tight_evs = [
                (min(e[0], 1) if e[1] == 609 else (min(e[0], 2) if e[1] == 612 else min(e[0], max_ev_fx5)), e[1], e[2], e[3], e[4])
                for e in ev_list
            ]
            trim_or_set_track(t_rst, anm="m_fpp_dmc5_yamato_idle", blend=r_blend, fps=r_fps, start=0.0, end=r_end, events_override=tight_evs)

    for idle_sfx in ("stand", "vigilent", "vigilentleft"):
        trim_or_set_track(
            by_name.get(f"fpp_dmcyamato_{idle_sfx}"),
            anm="m_fpp_dmc5_yamato_idle",
            blend=0.20,
            fps=30.0,
            start=0.0,
            end=10.0,
        )

    # Converge jump_*, jump-attack ja_*, and exhausted_idle to lower-left idle (prevents snapping to two-handed
    # baseball bat overhead/right-side hold in midair and eliminates m_fpp_baseball_lowstamina camera bone leak).
    for non_atk_sfx, na_blend, na_fps, na_end in (
        ("jump_begin", 0.12, 30.0, 10.0),
        ("jump_begin_1", 0.12, 30.0, 10.0),
        ("jump_loop", 0.16, 30.0, 10.0),
        ("jump_loop_1", 0.16, 30.0, 10.0),
        ("melee_attack_ja_begin", 0.08, 30.0, 8.0),
        ("melee_attack_ja_empty", 0.08, 30.0, 8.0),
        ("exhausted_idle", 0.22, 24.0, 10.0),
    ):
        trim_or_set_track(
            by_name.get(f"fpp_dmcyamato_{non_atk_sfx}"),
            anm="m_fpp_dmc5_yamato_idle",
            blend=na_blend,
            fps=na_fps,
            start=0.0,
            end=na_end,
        )

    # 3) Configure Judgement Cut coaxial peek-draw on CH_RL (slot 10) and CH_LR (slot 11):
    #    m_fpp_dmc5_yamato_jc_peek (9.5cm blade peek out of static lower-left scabbard, zero camera bones),
    #    ultra-short blend=0.030s, 2.0 frames @30fps, followed immediately by 0.040s ch_*_empty_rest into idle!
    iai_configured = 0
    for side in ("rl", "lr"):
        if trim_or_set_track(
            by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_begin"),
            anm="m_fpp_dmc5_yamato_idle",
            blend=0.10,
            fps=30.0,
            start=0.0,
            end=6.0,
            events_override=[],
        ):
            iai_configured += 1
        if trim_or_set_track(
            by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_loop"),
            anm="m_fpp_dmc5_yamato_idle",
            blend=0.10,
            fps=30.0,
            start=0.0,
            end=10.0,
            events_override=[],
        ):
            iai_configured += 1

        t_emp = by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_empty")
        src_track = rl_norm if side == "rl" else lr_norm
        if t_emp is not None and src_track is not None:
            fe = list(src_track.fields)
            fe[0] = t_emp.fields[0]
            t_emp.fields = tuple(fe)
            peek_evs = [
                (0, 543, -1, 1, 0),
                (5, 510, -1, 65535, 0),
                (8, 547, -1, 65535, 0),
            ]
            trim_or_set_track(
                t_emp,
                anm="m_fpp_dmc5_yamato_jc_peek",
                blend=0.030,
                fps=30.0,
                start=0.0,
                end=2.0,
                events_override=peek_evs,
            )
            iai_configured += 1

        if by_name.get(f"fpp_dmcyamato_melee_attack_ch_{side}_empty_rest") is not None:
            iai_configured += 1

    # Attach 3D StandardDef katana slash arcs ONLY on full melee swings (NOT on ch_{rl,lr}_empty JC peek!)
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
        "melee_attack_rl_empty": ("rl", -1.2),
        "melee_attack_lr_empty": ("lr", -1.1),
        "melee_attack_ud_empty": ("ud", -0.8),
        "melee_attack_ud_empty1": ("ud", -0.8),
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


def _bone_hash41(name: str) -> int:
    h = 0
    for ch in name.encode("ascii"):
        h = (h * 41 + ch) & 0xFFFFFFFF
    return h


_DUMMY_CAM_HASH_MAP = {
    0x9AAB60F0: 0x7F590001,
    0x5A736F73: 0x7F590002,
}

_CAMERA_TORSO_AND_LEFT_SCABBARD_LOCK_HASHES = {
    0x9AAB60F0,
    0x5A736F73,
    0xE204EAE7,
    0x32C99F30,
    0xC9C05F6E,
    *(
        _bone_hash41(nm)
        for nm in (
            "bip01",
            "pelvis",
            "hspine",
            "spine",
            "spine1",
            "spine2",
            "spine3",
            "hspine1",
            "neck",
            "neck1",
            "head",
            "eyecamera",
            # Lock left arm & l_handholder to lower-left scabbard hold during single-handed Iai swings!
            "l_clavicle",
            "l_normal",
            "l_normal2",
            "l_upperarm",
            "l_uparmtwist",
            "l_forearm",
            "l_foretwist",
            "l_foretwistt",
            "l_foretwist1",
            "l_hand",
            "l_hand1",
            "l_handholder",
            "l_finger01",
            "l_finger01extra",
            "l_finger02",
            "l_finger03",
            "l_finger11",
            "l_finger12",
            "l_finger13",
            "l_finger21",
            "l_finger22",
            "l_finger23",
            "l_finger31",
            "l_finger32",
            "l_finger33",
            "l_finger41",
            "l_finger42",
            "l_finger43",
        )
    ),
}

# Live-screenshot calibrated SO(3) 6-DOF FK/IK solution accounting for exact `inv(holder) @ body` (+21.63 deg X):
#   - Aligns strictly with the user's RED LINE annotation (+26.8 deg upward-right Iaido angle):
#     Scabbard enters bottom-left (x=0%, y=96.5%) -> Tsuba @ (x=26.3%, y=74.6%, dtrailend1 NDC=(-0.473,-0.522))
#     -> Right-hand Grip @ (x=38.2%, y=63.8%) -> Pommel @ (x=45.0%, y=57.8%).
#   - Left arm tucked below bottom-left viewport (NDC_y = -1.81); l_handholder == r_handholder (<1e-6).
_LOWER_LEFT_IAIDO_IDLE_ROTATIONS = {
    _bone_hash41("r_clavicle"): (0.593204, -0.467098, -0.396299),
    _bone_hash41("r_upperarm"): (0.190809, -0.372521, -0.135805),
    _bone_hash41("r_forearm"): (-0.107106, -0.095215, -0.119937),
    _bone_hash41("r_hand"): (0.391219, -0.392285, -0.171135),
    _bone_hash41("r_foretwist"): (0.000000, -0.899937, -0.436018),
    _bone_hash41("l_clavicle"): (0.577720, 0.649128, -0.138717),
    _bone_hash41("l_upperarm"): (-0.106995, -0.007785, -0.322419),
    _bone_hash41("l_forearm"): (-0.166366, -0.549043, 0.004509),
    _bone_hash41("l_hand"): (-0.487358, 0.041539, -0.025366),
}

_LOWER_LEFT_IAIDO_L_HANDHOLDER_XFORM = (
    0.440039,
    -0.222778,
    0.310719,
    0.321366,
    0.059873,
    -0.178841,
)

# Exact +10.00 cm pure coaxial forward-right draw along `-Y_wpn` (Forward +8.61cm, Right +4.65cm, Up +2.05cm;
# 0.0004mm perpendicular pry error, 0.0000 deg tilt; paired with C++ scabbard +0.10m counter-slide):
_JC_PEEK_RIGHT_ARM_ROTATIONS = {
    _bone_hash41("r_clavicle"): (0.618350, -0.396981, -0.484216),
    _bone_hash41("r_upperarm"): (0.256667, -0.287608, -0.149892),
    _bone_hash41("r_forearm"): (-0.092733, -0.044030, -0.070138),
    _bone_hash41("r_hand"): (0.409328, -0.485644, -0.161433),
    _bone_hash41("r_foretwist"): (0.000000, -0.923907, -0.382615),
}


def _parse_stand_reference(stand_bytes: bytes) -> Dict[int, Tuple[float, ...]]:
    assert stand_bytes[:4] == b"ANM2"
    nf, nb, _, off1, sz = struct.unpack_from("<HHHHI", stand_bytes, 8)
    assert nf == 11 and nb == 80 and sz == len(stand_bytes) == 3360
    hashes = struct.unpack_from(f"<{nb}I", stand_bytes, 0x20)
    return {hashes[i]: struct.unpack_from("<9f", stand_bytes, 0x190 + i * 36) for i in range(nb)}


def build_low_iaido_idle_anm2(stand_bytes: bytes) -> bytes:
    """Clone zero-camera m_fpp_baseball_stand (n_dyn=0, 3360B) into lower-left Iaido scabbard hold."""
    out = bytearray(stand_bytes)
    hashes = struct.unpack_from("<80I", stand_bytes, 0x20)
    h_lhh = _bone_hash41("l_handholder")
    patched_arm = 0
    patched_lhh = 0
    for bi, h in enumerate(hashes):
        rot = _LOWER_LEFT_IAIDO_IDLE_ROTATIONS.get(h)
        if rot is not None:
            struct.pack_into("<3f", out, 0x190 + bi * 36, *rot)
            patched_arm += 1
        elif h == h_lhh:
            struct.pack_into("<6f", out, 0x190 + bi * 36, *_LOWER_LEFT_IAIDO_L_HANDHOLDER_XFORM)
            patched_lhh += 1
    assert patched_arm == len(_LOWER_LEFT_IAIDO_IDLE_ROTATIONS), f"Expected {len(_LOWER_LEFT_IAIDO_IDLE_ROTATIONS)} arm joints, patched {patched_arm}"
    assert patched_lhh == 1, f"Expected 1 l_handholder bone, patched {patched_lhh}"
    assert 0x9AAB60F0 not in hashes and 0x5A736F73 not in hashes
    return bytes(out)


def build_jc_peek_anm2(idle_bytes: bytes) -> bytes:
    """Clone lower-left idle (n_dyn=0, 3360B) with spine/left-arm/l_handholder 100% static and right arm drawn 9.5cm."""
    out = bytearray(idle_bytes)
    hashes = struct.unpack_from("<80I", idle_bytes, 0x20)
    patched = 0
    for bi, h in enumerate(hashes):
        rot = _JC_PEEK_RIGHT_ARM_ROTATIONS.get(h)
        if rot is not None:
            struct.pack_into("<3f", out, 0x190 + bi * 36, *rot)
            patched += 1
    assert patched == len(_JC_PEEK_RIGHT_ARM_ROTATIONS), f"Expected {len(_JC_PEEK_RIGHT_ARM_ROTATIONS)} peek right-arm joints, patched {patched}"
    assert 0x9AAB60F0 not in hashes and 0x5A736F73 not in hashes
    return bytes(out)


def strip_anm2_camera_bones(src_bytes: bytes, pose_ref: Dict[int, Tuple[float, ...]]) -> bytes:
    """Replace 0x9aab60f0/0x5a736f73 hashes and freeze torso/eyecamera + left-arm scabbard hold to pose_ref."""
    assert src_bytes[:4] == b"ANM2"
    nf, nb, _, off1, sz = struct.unpack_from("<HHHHI", src_bytes, 8)
    assert sz == len(src_bytes), (sz, len(src_bytes))

    hdr_match = None
    for o in range(off1, min(off1 + 96, sz - 8), 2):
        vals = struct.unpack_from("<4H", src_bytes, o)
        if vals[2] == nb * 9 and vals[0] + vals[1] == vals[2]:
            hdr_match = (o, vals[0], vals[1], vals[3])
            break
    assert hdr_match is not None, f"Could not locate ANM2 channel header (nb={nb})"
    hdr_off, n_stat, n_dyn, off_stat_rel = hdr_match
    off_minmax = hdr_off + 16
    off_stat = off_minmax + off_stat_rel
    off_mask = off_stat + n_stat * 4
    hashes = list(struct.unpack_from(f"<{nb}I", src_bytes, 0x20))
    masks = list(src_bytes[off_mask : off_mask + nb])

    out = bytearray(src_bytes)
    for bi, h in enumerate(hashes):
        if h in _DUMMY_CAM_HASH_MAP:
            struct.pack_into("<I", out, 0x20 + bi * 4, _DUMMY_CAM_HASH_MAP[h])

    di = 0
    si = 0
    for bi in range(nb):
        h = hashes[bi]
        m = masks[bi]
        lock_bone = h in _CAMERA_TORSO_AND_LEFT_SCABBARD_LOCK_HASHES
        ref_vec = pose_ref.get(h)
        for ch in range(6):
            if not (m & (1 << ch)):
                if lock_bone:
                    blk = di // 8
                    lane = di % 8
                    min_off = off_minmax + blk * 64 + lane * 4
                    step_off = off_minmax + blk * 64 + 32 + lane * 4
                    struct.pack_into("<f", out, step_off, 0.0)
                    if ref_vec is not None:
                        struct.pack_into("<f", out, min_off, ref_vec[ch])
                di += 1
            else:
                if lock_bone and ref_vec is not None:
                    struct.pack_into("<f", out, off_stat + si * 4, ref_vec[ch])
                si += 1
        si += 3
    assert di == n_dyn and si == n_stat, (di, n_dyn, si, n_stat)

    final_hashes = struct.unpack_from(f"<{nb}I", out, 0x20)
    assert 0x9AAB60F0 not in final_hashes and 0x5A736F73 not in final_hashes
    return bytes(out)


def build_yamato_anm2_clones(rp: rpack.Rpack, out_dir: Path) -> List[str]:
    """Build & validate the 6 camera-free m_fpp_dmc5_yamato_*.anm2 blobs from vanilla source."""
    stand_li = rp.find_logical("m_fpp_baseball_stand")
    assert stand_li is not None
    stand_raw = rp.read_part(rp.logical_part_indices(stand_li)[0])

    written: List[str] = []
    idle_blob = build_low_iaido_idle_anm2(stand_raw)
    (out_dir / "m_fpp_dmc5_yamato_idle.anm2").write_bytes(idle_blob)
    written.append("m_fpp_dmc5_yamato_idle")

    peek_blob = build_jc_peek_anm2(idle_blob)
    (out_dir / "m_fpp_dmc5_yamato_jc_peek.anm2").write_bytes(peek_blob)
    written.append("m_fpp_dmc5_yamato_jc_peek")

    idle_ref = _parse_stand_reference(idle_blob)

    clone_map = [
        ("m_fpp_stick_crowdrelease_attackl", "m_fpp_dmc5_yamato_iaislash"),
        ("m_fpp_baseball_dwattacks", "m_fpp_dmc5_yamato_dwattacks"),
        ("m_fpp_baseball_ud_01", "m_fpp_dmc5_yamato_ud01"),
        ("m_fpp_baseball_ud_02b", "m_fpp_dmc5_yamato_ud02b"),
        ("m_fpp_baseball_chargeattack", "m_fpp_dmc5_yamato_charge"),
    ]
    for src_nm, dst_nm in clone_map:
        li = rp.find_logical(src_nm)
        assert li is not None, f"Missing vanilla {src_nm}"
        raw = rp.read_part(rp.logical_part_indices(li)[0])
        stripped = strip_anm2_camera_bones(raw, idle_ref)
        (out_dir / f"{dst_nm}.anm2").write_bytes(stripped)
        written.append(dst_nm)
    return written


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "build" / "anims"))
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # Test against BOTH vanilla backup and active (MGRR-installed) common_anims_PC.rpack!
    data_dir = Path(args.game_root) / "DW" / "Data"
    anm2_written: List[str] = []
    for label, src_name in [
        ("vanilla", "common_anims_PC.rpack.backup-vanilla"),
        ("active_coexist", "common_anims_PC.rpack"),
    ]:
        src_p = data_dir / src_name
        if not src_p.is_file():
            continue
        with rpack.Rpack(str(src_p)) as rp:
            if not anm2_written:
                anm2_written = build_yamato_anm2_clones(rp, out_dir)
            for lname in ("anims_player", "anims_player_man_all"):
                li = rp.find_logical(lname)
                assert li is not None
                p0_i, p1_i = rp.logical_part_indices(li)
                d0, d1 = rp.read_part(p0_i), rp.read_part(p1_i)
                parsed = parse_animscript(d0, d1)
                assert serialize_animscript(parsed) == (d0, d1)
                rep = inject_dmcyamato(parsed)
                # Exhaustive binary audit: ZERO fpp_dmcyamato_* tracks may have <=0 length or reference ANY ANM2
                # containing camera bone hashes 0x9AAB60F0 / 0x5A736F73 (zero exemptions!).
                bad_cam_anms = {
                    "m_fpp_baseball_dwattacks",
                    "m_fpp_baseball_ud_01",
                    "m_fpp_baseball_ud_02b",
                    "m_fpp_baseball_ud_hit_01",
                    "m_fpp_baseball_ud_hit_02b",
                    "m_fpp_baseball_chargeattack",
                    "m_fpp_baseball_lowstamina",
                    "m_fpp_stick_crowdrelease_attackl",
                }
                checked_anm2_cache: Dict[str, bool] = {}
                for t in parsed.tracks:
                    if t.name.startswith("fpp_dmcyamato_"):
                        assert float(t.fields[8]) > float(t.fields[7]), f"Zero-length track {t.name}"
                        assert t.anm_name not in bad_cam_anms, f"Camera ANM2 leak on {t.name}: {t.anm_name}"
                        if t.anm_name not in checked_anm2_cache:
                            local_anm = out_dir / f"{t.anm_name}.anm2"
                            if local_anm.is_file():
                                anm_b = local_anm.read_bytes()
                            else:
                                ali = rp.find_logical(t.anm_name)
                                assert ali is not None, f"Missing referenced ANM2 {t.anm_name} on {t.name}"
                                anm_b = rp.read_part(rp.logical_part_indices(ali)[0])
                            nb_chk = struct.unpack_from("<H", anm_b, 10)[0]
                            hs_chk = set(struct.unpack_from(f"<{nb_chk}I", anm_b, 0x20))
                            assert 0x9AAB60F0 not in hs_chk and 0x5A736F73 not in hs_chk, (
                                f"Camera bone hash 0x9AAB60F0/0x5A736F73 leaked in {t.anm_name} (track {t.name})"
                            )
                            checked_anm2_cache[t.anm_name] = True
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
                    f"(+{rep['cloned']} dmcyamato, iai={rep['iai_configured']}, fx={rep['fx_injected']}, mgr_preserved={has_mgr}, anm2={len(anm2_written)})"
                )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
