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


def make_shake(name: str, lifetime: float, radius: float, amp: float, freq: float = 24.0) -> FxRecord:
    lines = [
        "CameraShakeDef()",
        "{",
        block("LifeTime", [kf(0.0, lifetime)]),
        block("Radius", [kf(0.0, radius)]),
        block("Amplitude", [kv(0.0, amp, amp * 0.85, amp * 0.75)]),
        block("Frequency", [kv(0.0, freq, freq, freq)]),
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
        ("rl", 90.0, 0.0, 156.0, 178.0, 0.165),
        ("lr", -90.0, 0.0, 152.0, 180.0, 0.145),
        ("ud", 0.0, 90.0, 150.0, 174.0, 0.165),
    ]
    for tag, rx, ry, rz0, rz1, arc_lt in slash_configs:
        s_sun = f"dmc5_yamato_slash_{tag}_sun_std"
        s_glow = f"dmc5_yamato_slash_{tag}_glow_std"
        glow_lt = round(arc_lt - 0.005, 4)
        mid_t = round(arc_lt * 0.36, 4)
        # Clean 1P DMC5 katana crescent arc (crisp 0.145s single-stroke Iai flash on lr!)
        sc_keys = [(0.0, 0.82, 0.82, 1.0), (round(arc_lt * 0.33, 4), 1.06, 1.06, 1.0), (arc_lt, 1.16, 1.16, 1.0)]
        rt_keys = [(0.0, rx, ry, rz0), (mid_t, rx, ry, (rz0 + rz1) * 0.5), (arc_lt, rx, ry, rz1)]
        ps_keys = [(0.0, 0.0, 0.0, 0.0), (arc_lt, -0.05, 0.0, -0.03)]

        recs.append(
            make_standard_plane(
                s_sun,
                "dmc5_fx_yamato_arc_sun.mat",
                arc_lt,
                sc_keys,
                rt_keys,
                ps_keys,
                [
                    (0.0, c_ice_white, 0.0),
                    (0.012, c_azure, 0.66 if tag == "lr" else 0.62),
                    (round(arc_lt * 0.60, 4), c_cobalt, 0.36),
                    (arc_lt, c_deep_violet, 0.0),
                ],
            )
        )
        recs.append(
            make_standard_plane(
                s_glow,
                "dmc5_fx_yamato_arc.mat",
                glow_lt,
                sc_keys[:-1] + [(glow_lt, 1.16, 1.16, 1.0)],
                [(0.0, rx, ry + 3.0, rz0), (glow_lt, rx, ry + 3.0, rz1)],
                ps_keys[:-1] + [(glow_lt, -0.05, 0.0, -0.03)],
                [
                    (0.0, c_ice_white, 0.0),
                    (0.012, c_ice_white, 0.44 if tag == "lr" else 0.40),
                    (round(glow_lt * 0.58, 4), c_azure, 0.24),
                    (glow_lt, c_violet, 0.0),
                ],
            )
        )
        recs.append(
            make_sequence(
                f"dmc5_yamato_slash_{tag}_seq",
                [
                    {"delay": 0.0, "kind": "standard", "standard": s_sun},
                    {"delay": 0.0, "kind": "standard", "standard": s_glow},
                ],
                pos_xyz=(0.0, 0.0, 0.0),
                lifetime=round(arc_lt + 0.025, 4),
                repeat=1,
            )
        )

    # ------------------------------------------------------------------
    # 3. Judgement Cut CE6 World Lighting & Camera Shake (DX11 GrabPass owns sphere/cuts/glass)
    # ------------------------------------------------------------------
    # Keep void_emiter + void_particle_norm strictly for Section 4 (Void Slash);
    # removed opaque #100626 blobs and duplicate dmc5_fx_yamato_arc/crack quads from JC sphere seqs.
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
    recs.append(make_light("dmc5_jc_flash_light_norm", 5.0, c_azure, 0.18, 1.35))
    recs.append(make_light("dmc5_jc_flash_light_jjc", 6.8, c_violet, 0.24, 1.95))
    recs.append(make_light("dmc5_jc_flash_light_shatter", 7.8, c_ice_white, 0.20, 2.25))
    recs.append(make_shake("dmc5_jc_shake_norm", 0.05, 0.0, 0.0, freq=22.0))
    recs.append(make_shake("dmc5_jc_shake_jjc", 0.05, 0.0, 0.0, freq=26.0))
    recs.append(make_shake("dmc5_jc_shake_fin", 0.05, 0.0, 0.0, freq=28.0))
    recs.append(make_shake("dmc5_jc_shake_shatter", 0.05, 0.0, 0.0, freq=32.0))

    tier_defs = [
        ("dmc5_jc_normal_sphere_seq", "dmc5_jc_flash_light_norm", "dmc5_jc_shake_norm", 0.26),
        ("dmc5_jjc_sphere_seq", "dmc5_jc_flash_light_jjc", "dmc5_jc_shake_jjc", 0.32),
        ("dmc5_jjc_finisher_sphere_seq", "dmc5_jc_flash_light_jjc", "dmc5_jc_shake_fin", 0.36),
        ("dmc5_jc_shatter_shake_seq", "dmc5_jc_flash_light_shatter", "dmc5_jc_shake_shatter", 0.34),
    ]

    for seq_name, lgt_name, _shk_name, seq_life in tier_defs:
        spawns: List[Dict[str, object]] = [
            {"delay": 0.0, "kind": "light", "light": lgt_name},
        ]
        recs.append(make_sequence(seq_name, spawns, pos_xyz=(0.0, 0.0, 0.0), lifetime=seq_life, repeat=1))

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
