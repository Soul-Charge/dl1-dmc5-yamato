#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_fx.py -- Generate & validate all Chrome Engine 6 FX (0x50) records for
DMC5 Yamato:
  1. dmc5_yamato_idle_aura_seq        (Space("local") subtle astral blade sheen for Trick("Hold"))
  2. dmc5_yamato_slash_{rl,lr,ud}_seq (3D StandardDef katana crescents on r_handholder)
  3. dmc5_jc_normal_sphere_seq        (World-space Normal Judgement Cut 3D multi-plane slash sphere)
  4. dmc5_jjc_sphere_seq              (World-space Perfect Just Judgement Cut #1/#2 3D sphere)
  5. dmc5_jjc_finisher_sphere_seq     (World-space JJC #3 Finisher massive violet-ice shatter sphere)
  6. dmc5_void_slash_seq              (World-space Void Slash wide dimensional rift)
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
for p in (str(HERE), str(REPO_ROOT / "tools" / "rp6")):
    if p not in sys.path:
        sys.path.insert(0, p)

import fx_pack  # noqa: E402
from fx_pack import FxBlob, FxRecord, parse_fx_blob, serialize_fx_blob  # noqa: E402
import rpack  # noqa: E402


def hex_rgb(h: str, scale: float = 1.0) -> Tuple[float, float, float]:
    s = h.lstrip("#")
    return (
        int(s[0:2], 16) / 255.0 * scale,
        int(s[2:4], 16) / 255.0 * scale,
        int(s[4:6], 16) / 255.0 * scale,
    )


def kf(t: float, v: float) -> str:
    return "keyf(%.6f, %.6f)" % (t, v)


def rf(t: float, lo: float, hi: float) -> str:
    return "randf(%.6f, %.6f, %.6f)" % (t, lo, hi)


def kv(t: float, x: float, y: float, z: float) -> str:
    return "keyv(%.6f, %.6f, %.6f, %.6f)" % (t, x, y, z)


def kv4(t: float, r: float, g: float, b: float, a: float) -> str:
    return "keyv4(%.6f, %.6f, %.6f, %.6f, %.6f)" % (t, r, g, b, a)


def block(title: str, lines: Sequence[str]) -> str:
    return "%s()\n{\n%s\n}" % (title, "\n".join(lines))


def make_rec(name: str, tag: int, lines: Sequence[str]) -> FxRecord:
    return FxRecord(name=name, tag=tag, body="\n".join(lines) + "\n")


def make_standard_plane(
    name: str,
    material: str,
    lifetime: float,
    scale_keys: Sequence[Tuple[float, float, float, float]],
    rot_keys: Sequence[Tuple[float, float, float, float]],
    pos_keys: Sequence[Tuple[float, float, float, float]],
    color_keys: Sequence[Tuple[float, Tuple[float, float, float], float]],
) -> FxRecord:
    lines = [
        "StandardDef()",
        "{",
        "Meter()",
        block("LifeTime", [kf(0.0, lifetime)]),
        'Material("%s")' % material,
        block("LocalScale", [kv(t, sx, sy, sz) for t, sx, sy, sz in scale_keys]),
        block("LocalRotation", [kv(t, rx, ry, rz) for t, rx, ry, rz in rot_keys]),
        block("LocalPosition", [kv(t, px, py, pz) for t, px, py, pz in pos_keys]),
        block("Color", [kv4(t, c[0], c[1], c[2], a) for t, c, a in color_keys]),
        'Orientation("arbitrary")',
        "}",
    ]
    return make_rec(name, 0x01, lines)


def make_onetime_emiter(
    name: str,
    num_particles: int,
    radius: float = 0.25,
    start_vel: float = 0.2,
    space: str = "world",
) -> FxRecord:
    lines = [
        "EmiterDef()",
        "{",
        "Meter()",
        'Space("%s")' % space,
        'GenType("one_time")',
        'GenArea("sphere")',
        block("NumParticles", [kf(0.0, float(num_particles))]),
        block("Radius", [kf(0.0, radius)]),
        block("StartVelocity", [kf(0.0, start_vel)]),
        block("StartVelocityRand", [kv(0.0, 0.15, 0.15, 0.15)]),
        block("Direction", [kv(0.0, 0.0, 1.0, 0.0)]),
        block("TurnOffDistance", [kf(0.0, 60.0)]),
        "}",
    ]
    return make_rec(name, 0x00, lines)


def make_local_aura_emiter(name: str) -> FxRecord:
    lines = [
        "EmiterDef()",
        "{",
        "Meter()",
        'Space("local")',
        'GenType("continous")',
        'GenArea("box")',
        block("LifeTime", [kf(0.0, 0.0)]),
        block("ParticleRate", [kf(0.0, 14.0)]),
        block("StartVelocity", [kf(0.0, 0.02)]),
        block("StartVelocityRand", [kv(0.0, 0.01, 0.04, 0.01)]),
        block("Span", [kv(0.0, 0.008, 0.42, 0.008)]),
        block("Direction", [kv(0.0, 0.0, 1.0, 0.0)]),
        block("TurnOffDistance", [kf(0.0, 25.0)]),
        "}",
    ]
    return make_rec(name, 0x00, lines)


def make_particle(
    name: str,
    material: str,
    lifetime: Tuple[float, float],
    size_keys: Sequence[Tuple[float, float, float]],
    color_keys: Sequence[Tuple[float, Tuple[float, float, float], float]],
    rotation: Tuple[float, float] = (0.0, 360.0),
) -> FxRecord:
    lt_l = [kf(0.0, lifetime[0])] if lifetime[0] == lifetime[1] else [rf(0.0, lifetime[0], lifetime[1])]
    sz_l = [kf(t, a) if a == b else rf(t, a, b) for t, a, b in size_keys]
    col_l = [kv4(t, c[0], c[1], c[2], al) for t, c, al in color_keys]
    lines = [
        "ParticleDef()",
        "{",
        "Meter()",
        block("LifeTime", lt_l),
        block("GravityMul", [kf(0.0, 0.0)]),
        block("Drag", [kf(0.0, 4.0)]),
        block("WindInfluence", [kf(0.0, 0.0)]),
        block("Color", col_l),
        block("Size", sz_l),
        block("Rotation", [rf(0.0, rotation[0], rotation[1])]),
        'Material("%s", "%s")' % (material, material),
        "}",
    ]
    return make_rec(name, 0x02, lines)


def make_light(name: str, radius: float, rgb: Tuple[float, float, float], lifetime: float, peak: float) -> FxRecord:
    lines = [
        "LightDef()",
        "{",
        "Meter()",
        block("LifeTime", [kf(0.0, lifetime)]),
        block("Position", [kv(0.0, 0.0, 0.0, 0.0)]),
        block("Scale", [kv(0.0, radius, radius, radius)]),
        block("Colour", [kv(0.0, rgb[0], rgb[1], rgb[2])]),
        block("Intensity", [kf(0.0, 0.0), kf(0.025, peak), kf(lifetime, 0.0)]),
        block("TurnOffDistance", [kf(0.0, 60.0)]),
        "}",
    ]
    return make_rec(name, 0x09, lines)


def make_shake(name: str, lifetime: float, radius: float, amp: float) -> FxRecord:
    lines = [
        "CameraShakeDef()",
        "{",
        block("LifeTime", [kf(0.0, lifetime)]),
        block("Radius", [kf(0.0, radius)]),
        block("Amplitude", [kv(0.0, amp, amp * 0.8, amp * 0.85)]),
        block("Frequency", [kv(0.0, 56.0, 56.0, 56.0)]),
        "}",
    ]
    return make_rec(name, 0x0B, lines)


def make_sequence(
    name: str,
    spawns: Sequence[Dict[str, object]],
    *,
    pos_xyz: Optional[Tuple[float, float, float]] = None,
    lifetime: float = 0.0,
    repeat: int = 1,
) -> FxRecord:
    # Strictly obey MOD-07: Repeat(1) whenever non-zero Delay exists; Delay(x) is incremental!
    lines = [
        "SequenceDef()",
        "{",
        "Meter()",
        block("LifeTime", [kf(0.0, lifetime)]),
    ]
    if pos_xyz is not None:
        lines.append(block("Position", [kv(0.0, *pos_xyz)]))
    lines.extend(
        [
            block("Color", [kv4(0.0, 1.0, 1.0, 1.0, 1.0)]),
            "Repeat(%d)" % repeat,
            block("TurnOffDistance", [kf(0.0, 65.0)]),
        ]
    )
    for sp in spawns:
        lines.append("Delay(%.6f)" % float(sp.get("delay", 0.0)))
        lines.append("Spawn()")
        lines.append("{")
        if "pos" in sp and sp["pos"] is not None:
            lines.append(block("Position", [kv(0.0, *sp["pos"])]))  # type: ignore[arg-type]
        kind = sp["kind"]
        if kind == "standard":
            lines.append('Standard("%s.fx")' % sp["standard"])
        elif kind == "emiter":
            lines.append('ParticleEmiter("%s.fx", "%s.fx")' % (sp["emiter"], sp["particle"]))
        elif kind == "light":
            lines.append('Light("%s.fx")' % sp["light"])
        elif kind == "camerashake":
            lines.append('CameraShake("%s.fx")' % sp["camerashake"])
        else:
            raise ValueError(f"Unknown spawn kind {kind}")
        lines.append("}")
    lines.append("}")
    return make_rec(name, 0x06, lines)


def build_all_yamato_fx() -> List[FxRecord]:
    recs: List[FxRecord] = []

    c_ice_white = hex_rgb("#DCF8FF")
    c_azure = hex_rgb("#4AC8FF")
    c_cobalt = hex_rgb("#1E6BFF")
    c_violet = hex_rgb("#8B54FF")
    c_deep_violet = hex_rgb("#421898")
    c_void_dark = hex_rgb("#100626")

    # ------------------------------------------------------------------
    # 1. Local-space subtle astral blade glint (Trick("Hold"))
    # ------------------------------------------------------------------
    recs.append(make_local_aura_emiter("dmc5_yamato_idle_emiter"))
    recs.append(
        make_particle(
            "dmc5_yamato_idle_particle",
            "dmc5_fx_yamato_arc.mat",
            (0.22, 0.30),
            [(0.0, 0.05, 0.08), (0.14, 0.08, 0.12), (0.30, 0.02, 0.04)],
            [(0.0, c_azure, 0.0), (0.06, c_ice_white, 0.16), (0.20, c_cobalt, 0.09), (0.30, c_deep_violet, 0.0)],
        )
    )
    recs.append(
        make_sequence(
            "dmc5_yamato_idle_aura_seq",
            [{"delay": 0.0, "kind": "emiter", "emiter": "dmc5_yamato_idle_emiter", "particle": "dmc5_yamato_idle_particle"}],
            pos_xyz=(0.0, 0.64, 0.0),
            lifetime=0.0,
            repeat=0,
        )
    )

    # ------------------------------------------------------------------
    # 2. First-person 3D StandardDef katana slash arcs on r_handholder
    # ------------------------------------------------------------------
    slash_configs = [
        ("rl", 90.0, 0.0, 156.0, 178.0),
        ("lr", -90.0, 0.0, 156.0, 178.0),
        ("ud", 0.0, 90.0, 150.0, 174.0),
    ]
    for tag, rx, ry, rz0, rz1 in slash_configs:
        s_sun = f"dmc5_yamato_slash_{tag}_sun_std"
        s_glow = f"dmc5_yamato_slash_{tag}_glow_std"
        s_crack = f"dmc5_yamato_slash_{tag}_crack_std"
        sc_keys = [(0.0, 1.18, 1.18, 1.0), (0.055, 1.52, 1.52, 1.0), (0.175, 1.66, 1.66, 1.0)]
        rt_keys = [(0.0, rx, ry, rz0), (0.065, rx, ry, (rz0 + rz1) * 0.5), (0.175, rx, ry, rz1)]
        ps_keys = [(0.0, 0.0, 0.0, 0.0), (0.175, -0.08, 0.0, -0.05)]

        recs.append(
            make_standard_plane(
                s_sun,
                "dmc5_fx_yamato_arc_sun.mat",
                0.175,
                sc_keys,
                rt_keys,
                ps_keys,
                [(0.0, c_ice_white, 0.0), (0.014, c_azure, 0.66), (0.110, c_cobalt, 0.42), (0.175, c_deep_violet, 0.0)],
            )
        )
        recs.append(
            make_standard_plane(
                s_glow,
                "dmc5_fx_yamato_arc.mat",
                0.170,
                sc_keys[:-1] + [(0.170, 1.66, 1.66, 1.0)],
                [(0.0, rx, ry + 3.0, rz0), (0.170, rx, ry + 3.0, rz1)],
                ps_keys[:-1] + [(0.170, -0.08, 0.0, -0.05)],
                [(0.0, c_ice_white, 0.0), (0.014, c_ice_white, 0.44), (0.105, c_azure, 0.28), (0.170, c_violet, 0.0)],
            )
        )
        recs.append(
            make_standard_plane(
                s_crack,
                "dmc5_fx_space_crack.mat",
                0.150,
                [(0.0, 0.95, 0.95, 1.0), (0.150, 1.38, 1.38, 1.0)],
                [(0.0, rx, ry - 4.0, rz0 + 8.0), (0.150, rx, ry - 4.0, rz1 + 12.0)],
                [(0.0, 0.0, 0.0, 0.0)],
                [(0.0, c_violet, 0.0), (0.015, c_ice_white, 0.34), (0.150, c_violet, 0.0)],
            )
        )
        recs.append(
            make_sequence(
                f"dmc5_yamato_slash_{tag}_seq",
                [
                    {"delay": 0.0, "kind": "standard", "standard": s_sun},
                    {"delay": 0.0, "kind": "standard", "standard": s_glow},
                    {"delay": 0.008, "kind": "standard", "standard": s_crack},
                ],
                pos_xyz=(0.0, 0.0, 0.0),
                lifetime=0.21,
                repeat=1,
            )
        )

    # ------------------------------------------------------------------
    # 3. Judgement Cut 3D Spatial Slash Spheres (Normal JC / JJC #1-2 / JJC #3 Finisher)
    # ------------------------------------------------------------------
    recs.append(make_onetime_emiter("dmc5_jc_void_emiter", num_particles=2, radius=0.12, start_vel=0.04))
    recs.append(
        make_particle(
            "dmc5_jc_void_particle_norm",
            "dmc5_fx_void_core.mat",
            (0.30, 0.34),
            [(0.0, 0.8, 0.9), (0.05, 3.6, 3.9), (0.24, 3.8, 4.1), (0.34, 0.6, 0.8)],
            [(0.0, c_void_dark, 0.0), (0.03, c_void_dark, 0.68), (0.22, c_void_dark, 0.55), (0.34, c_void_dark, 0.0)],
        )
    )
    recs.append(
        make_particle(
            "dmc5_jc_void_particle_jjc",
            "dmc5_fx_void_core.mat",
            (0.36, 0.40),
            [(0.0, 1.0, 1.2), (0.045, 4.6, 5.0), (0.28, 4.9, 5.3), (0.40, 0.8, 1.0)],
            [(0.0, c_void_dark, 0.0), (0.025, c_void_dark, 0.78), (0.26, c_void_dark, 0.64), (0.40, c_void_dark, 0.0)],
        )
    )
    recs.append(make_light("dmc5_jc_flash_light_norm", 5.5, c_azure, 0.24, 1.45))
    recs.append(make_light("dmc5_jc_flash_light_jjc", 7.5, c_violet, 0.32, 2.15))
    recs.append(make_shake("dmc5_jc_shake_norm", 0.18, 18.0, 0.26))
    recs.append(make_shake("dmc5_jc_shake_jjc", 0.24, 24.0, 0.42))
    recs.append(make_shake("dmc5_jc_shake_fin", 0.34, 30.0, 0.68))

    # 12 spherical cut plane orientations covering all 3D axes around target center C
    cut_angles = [
        (18.0, 24.0, 0.0),
        (72.0, -35.0, 45.0),
        (-42.0, 62.0, 110.0),
        (115.0, 18.0, 165.0),
        (-78.0, -48.0, 220.0),
        (34.0, -82.0, 285.0),
        (142.0, 54.0, 330.0),
        (-22.0, 118.0, 80.0),
        (88.0, 86.0, 140.0),
        (-112.0, 28.0, 205.0),
        (52.0, 138.0, 260.0),
        (-64.0, -115.0, 315.0),
    ]

    tier_defs = [
        ("dmc5_jc_normal_sphere_seq", "norm", 8, 2.55, 0.018, "dmc5_jc_void_particle_norm", "dmc5_jc_flash_light_norm", "dmc5_jc_shake_norm", c_azure, c_cobalt),
        ("dmc5_jjc_sphere_seq", "jjc", 11, 3.25, 0.014, "dmc5_jc_void_particle_jjc", "dmc5_jc_flash_light_jjc", "dmc5_jc_shake_jjc", c_ice_white, c_violet),
        ("dmc5_jjc_finisher_sphere_seq", "fin", 12, 3.95, 0.012, "dmc5_jc_void_particle_jjc", "dmc5_jc_flash_light_jjc", "dmc5_jc_shake_fin", c_ice_white, c_azure),
    ]

    for seq_name, pfx, n_cuts, diam, step_dt, void_part, lgt_name, shk_name, col_hot, col_tail in tier_defs:
        spawns: List[Dict[str, object]] = [
            {"delay": 0.0, "kind": "emiter", "emiter": "dmc5_jc_void_emiter", "particle": void_part},
            {"delay": 0.0, "kind": "light", "light": lgt_name},
            {"delay": 0.0, "kind": "camerashake", "camerashake": shk_name},
        ]
        for ci in range(n_cuts):
            rx, ry, rz = cut_angles[ci % len(cut_angles)]
            arc_std = f"dmc5_{pfx}_arc_{ci:02d}_std"
            arc_sun = f"dmc5_{pfx}_sun_{ci:02d}_std"
            dur = 0.20 if pfx == "norm" else 0.25
            recs.append(
                make_standard_plane(
                    arc_sun,
                    "dmc5_fx_yamato_arc_sun.mat",
                    dur,
                    [(0.0, diam * 0.65, diam * 0.65, 1.0), (0.04, diam, diam, 1.0), (dur, diam * 1.08, diam * 1.08, 1.0)],
                    [(0.0, rx, ry, rz), (dur, rx, ry, rz + 125.0)],
                    [(0.0, 0.0, 0.0, 0.0)],
                    [(0.0, col_hot, 0.0), (0.015, col_hot, 0.72), (dur * 0.65, col_tail, 0.45), (dur, c_deep_violet, 0.0)],
                )
            )
            recs.append(
                make_standard_plane(
                    arc_std,
                    "dmc5_fx_yamato_arc.mat",
                    dur,
                    [(0.0, diam * 0.65, diam * 0.65, 1.0), (0.04, diam, diam, 1.0), (dur, diam * 1.08, diam * 1.08, 1.0)],
                    [(0.0, rx + 4.0, ry, rz), (dur, rx + 4.0, ry, rz + 125.0)],
                    [(0.0, 0.0, 0.0, 0.0)],
                    [(0.0, c_ice_white, 0.0), (0.015, col_hot, 0.48), (dur * 0.65, col_tail, 0.30), (dur, c_deep_violet, 0.0)],
                )
            )
            spawns.append({"delay": step_dt if ci > 0 else 0.005, "kind": "standard", "standard": arc_sun})
            spawns.append({"delay": 0.0, "kind": "standard", "standard": arc_std})

            # Every 3rd cut spawns an intersecting 3D shattered-space glass fracture plane!
            if ci % 3 == 0:
                crk_std = f"dmc5_{pfx}_crk_{ci:02d}_std"
                crk_sun = f"dmc5_{pfx}_crksun_{ci:02d}_std"
                cdur = dur + 0.08
                recs.append(
                    make_standard_plane(
                        crk_sun,
                        "dmc5_fx_space_crack_sun.mat",
                        cdur,
                        [(0.0, diam * 0.72, diam * 0.72, 1.0), (0.035, diam * 0.98, diam * 0.98, 1.0), (cdur, diam * 1.04, diam * 1.04, 1.0)],
                        [(0.0, -ry, rx, rz + 30.0), (cdur, -ry, rx, rz + 36.0)],
                        [(0.0, 0.0, 0.0, 0.0)],
                        [(0.0, c_ice_white, 0.0), (0.02, col_hot, 0.68), (cdur * 0.70, c_violet, 0.42), (cdur, c_deep_violet, 0.0)],
                    )
                )
                recs.append(
                    make_standard_plane(
                        crk_std,
                        "dmc5_fx_space_crack.mat",
                        cdur,
                        [(0.0, diam * 0.72, diam * 0.72, 1.0), (0.035, diam * 0.98, diam * 0.98, 1.0), (cdur, diam * 1.04, diam * 1.04, 1.0)],
                        [(0.0, -ry, rx, rz + 30.0), (cdur, -ry, rx, rz + 36.0)],
                        [(0.0, 0.0, 0.0, 0.0)],
                        [(0.0, c_ice_white, 0.0), (0.02, c_ice_white, 0.46), (cdur * 0.70, c_violet, 0.28), (cdur, c_deep_violet, 0.0)],
                    )
                )
                spawns.append({"delay": 0.0, "kind": "standard", "standard": crk_sun})
                spawns.append({"delay": 0.0, "kind": "standard", "standard": crk_std})

        recs.append(make_sequence(seq_name, spawns, pos_xyz=(0.0, 0.0, 0.0), lifetime=0.55, repeat=1))

    # ------------------------------------------------------------------
    # 4. Void Slash (Spaceslash) wide dimensional tear
    # ------------------------------------------------------------------
    recs.append(
        make_standard_plane(
            "dmc5_void_arc_sun_std",
            "dmc5_fx_yamato_arc_sun.mat",
            0.38,
            [(0.0, 2.2, 2.2, 1.0), (0.07, 3.6, 3.6, 1.0), (0.38, 3.9, 3.9, 1.0)],
            [(0.0, -78.0, 14.0, 120.0), (0.38, -78.0, 14.0, 195.0)],
            [(0.0, 0.0, 0.0, 0.0)],
            [(0.0, c_violet, 0.0), (0.025, c_ice_white, 0.74), (0.24, c_violet, 0.48), (0.38, c_deep_violet, 0.0)],
        )
    )
    recs.append(
        make_standard_plane(
            "dmc5_void_crack_std",
            "dmc5_fx_space_crack.mat",
            0.46,
            [(0.0, 2.0, 2.0, 1.0), (0.06, 3.4, 3.4, 1.0), (0.46, 3.6, 3.6, 1.0)],
            [(0.0, -78.0, 14.0, 145.0), (0.46, -78.0, 14.0, 155.0)],
            [(0.0, 0.0, 0.0, 0.0)],
            [(0.0, c_ice_white, 0.0), (0.03, c_azure, 0.56), (0.32, c_violet, 0.36), (0.46, c_deep_violet, 0.0)],
        )
    )
    recs.append(
        make_sequence(
            "dmc5_void_slash_seq",
            [
                {"delay": 0.0, "kind": "emiter", "emiter": "dmc5_jc_void_emiter", "particle": "dmc5_jc_void_particle_norm"},
                {"delay": 0.0, "kind": "standard", "standard": "dmc5_void_arc_sun_std"},
                {"delay": 0.015, "kind": "standard", "standard": "dmc5_void_crack_std"},
                {"delay": 0.0, "kind": "light", "light": "dmc5_jc_flash_light_jjc"},
            ],
            pos_xyz=(0.0, 0.0, 0.0),
            lifetime=0.52,
            repeat=1,
        )
    )

    return recs


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "build" / "fx"))
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    recs = build_all_yamato_fx()
    # Verify unique names & serialize cleanly as raw FX record stream (without trailing 0x00)
    seen = set()
    for r in recs:
        assert r.name not in seen, f"Duplicate FX record {r.name}"
        seen.add(r.name)
        assert fx_pack.infer_def_kind(r.body) == fx_pack.TAG_TO_DEF[r.tag]

    raw_records_no_trailer = serialize_fx_blob(FxBlob(records=recs, trailer=b""))
    (out_dir / "dmc5_fx_records.bin").write_bytes(raw_records_no_trailer)

    # Test roundtrip merge against vanilla slums_PC.rpack!
    slums_p = Path(args.game_root) / "DW" / "Data" / "slums_PC.rpack.backup-vanilla"
    if not slums_p.is_file():
        slums_p = Path(args.game_root) / "DW" / "Data" / "slums_PC.rpack"
    with rpack.Rpack(str(slums_p)) as rp:
        li = rp.find_logical("FX")
        assert li is not None
        orig_fx = rp.read_part(rp.logical_part_indices(li)[0])
    blob = parse_fx_blob(orig_fx)
    blob.records = [r for r in blob.records if not r.name.startswith("dmc5_")] + recs
    merged_fx = serialize_fx_blob(blob)
    reparsed = parse_fx_blob(merged_fx)
    assert serialize_fx_blob(reparsed) == merged_fx

    print(
        f"[FX] Built & verified {len(recs)} DMC5 FX records ({len(raw_records_no_trailer):,} B) "
        f"| slums FX merge test OK ({len(reparsed.records)} total records)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
