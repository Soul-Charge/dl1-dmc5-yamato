#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_yamato_audio.py -- Compile DL1 custom audio bank dist/dmc5_yamato.csb (via official
FSBCompiler.exe + FSBLinker.exe -silent -bank_flags preload|override) AND export normalized
44.1 kHz stereo WAVs to dist/sfx/ for the native C++ 16-voice PolyAudioPool.
"""

from __future__ import annotations

import argparse
import struct
import subprocess
import wave
from pathlib import Path
from typing import Dict, List, Tuple

import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[2]
FSB_DIR = Path(r"G:\SteamLibrary\steamapps\common\Dying Light Developer Tools\FSB")
FSB_COMP = FSB_DIR / "FSBCompiler.exe"
FSB_LINK = FSB_DIR / "FSBLinker.exe"
VGM = Path(r"D:\Tools\vgmstream-win64\vgmstream-cli.exe")

TARGET_SR = 44100


def read_wav_float(path: Path) -> Tuple[int, np.ndarray]:
    with wave.open(str(path), "rb") as w:
        sr = w.getframerate()
        ch = w.getnchannels()
        sw = w.getsampwidth()
        n = w.getnframes()
        raw = w.readframes(n)
    if sw != 2:
        raise ValueError(f"Expected 16-bit PCM WAV, got {sw*8}-bit in {path}")
    arr = np.frombuffer(raw, dtype=np.int16).astype(np.float32) / 32768.0
    return sr, arr.reshape(-1, ch)


def to_stereo(arr: np.ndarray) -> np.ndarray:
    if arr.shape[1] == 2:
        return arr
    if arr.shape[1] == 1:
        return np.concatenate([arr, arr], axis=1)
    # Downmix multi-channel (e.g. 6ch) cleanly to stereo
    l = arr[:, 0] + 0.707 * arr[:, 2] + (0.5 * arr[:, 4] if arr.shape[1] > 4 else 0.0)
    r = arr[:, 1] + 0.707 * arr[:, 2] + (0.5 * arr[:, 5] if arr.shape[1] > 5 else 0.0)
    return np.stack([l, r], axis=1).astype(np.float32)


def resample_linear(arr: np.ndarray, src_sr: int, dst_sr: int) -> np.ndarray:
    if src_sr == dst_sr:
        return arr
    n_in = arr.shape[0]
    n_out = max(1, int(round(n_in * dst_sr / src_sr)))
    t_in = np.linspace(0.0, n_in - 1, n_in, dtype=np.float64)
    t_out = np.linspace(0.0, n_in - 1, n_out, dtype=np.float64)
    cols = [np.interp(t_out, t_in, arr[:, c]).astype(np.float32) for c in range(arr.shape[1])]
    return np.stack(cols, axis=1)


def normalize_peak(arr: np.ndarray, peak_db: float = -1.0) -> np.ndarray:
    pk = float(np.max(np.abs(arr))) if arr.size else 0.0
    if pk < 1e-6:
        return arr
    target = 10.0 ** (peak_db / 20.0)
    return np.clip(arr * (target / pk), -1.0, 1.0)


def prep_stereo_44k(src_wav: Path, peak_db: float = -1.0) -> np.ndarray:
    sr, arr = read_wav_float(src_wav)
    arr = to_stereo(arr)
    arr = resample_linear(arr, sr, TARGET_SR)
    return normalize_peak(arr, peak_db=peak_db)


def write_wav_stereo_44k(path: Path, arr: np.ndarray) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    pcm = np.clip(np.round(arr * 32767.0), -32768, 32767).astype(np.int16)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(TARGET_SR)
        w.writeframes(pcm.tobytes())


def extract_vanilla_machete_hits(persist_csb: Path, work_dir: Path) -> Dict[str, Path]:
    want = {
        "hit_machete_00", "hit_machete_01", "hit_machete_02",
        "hit_machete_03", "hit_machete_04", "hit_machete_05",
        "hit_head_machete_00", "hit_head_machete_01", "hit_head_machete_02",
        "hit_machete_finisher_back",
    }
    raw_dir = work_dir / "vanilla_fsb"
    wav_dir = work_dir / "vanilla_wav"
    raw_dir.mkdir(parents=True, exist_ok=True)
    wav_dir.mkdir(parents=True, exist_ok=True)
    out: Dict[str, Path] = {}
    with open(persist_csb, "rb") as f:
        f.seek(0x40)
        _, count, _ = struct.unpack("<III", f.read(12))
        entries = []
        for _ in range(count):
            rec = f.read(88)
            name = rec[:64].split(b"\x00", 1)[0].decode("ascii", errors="replace")
            off, sz = struct.unpack("<II", rec[64:72])
            if name in want:
                entries.append((name, off, sz))
        for name, off, sz in entries:
            f.seek(off)
            fsb_p = raw_dir / f"{name}.fsb"
            fsb_p.write_bytes(f.read(sz))
            wav_p = wav_dir / f"{name}.wav"
            r = subprocess.run([str(VGM), "-o", str(wav_p), str(fsb_p)], capture_output=True, text=True, timeout=15)
            if r.returncode != 0 or not wav_p.exists():
                raise RuntimeError(f"Failed decoding vanilla {name}: {r.stdout} {r.stderr}")
            out[name] = wav_p
    missing = want - set(out.keys())
    if missing:
        raise RuntimeError(f"Missing vanilla hit sounds: {missing}")
    return out


def verify_csb(csb_path: Path, expected_names: List[str]) -> None:
    with open(csb_path, "rb") as f:
        f.seek(0x40)
        _, count, flags = struct.unpack("<III", f.read(12))
        got = []
        for _ in range(count):
            rec = f.read(88)
            name = rec[:64].split(b"\x00", 1)[0].decode("ascii", errors="replace")
            off, sz, ch, samples, dur_ms, _ = struct.unpack("<6I", rec[64:88])
            assert sz > 0 and samples > 0
            got.append((name, off))
        for name, off in got:
            f.seek(off)
            assert f.read(4) == b"FSB5", f"Bad FSB5 magic on {name}"
    assert {x[0] for x in got} == set(expected_names)
    assert flags == 0x00000006, f"Expected flags 0x00000006, got {flags:#010x}"
    print(f"[CSB] Verified {csb_path.name}: {count} entries, flags={flags:#010x}, size={csb_path.stat().st_size:,} B")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--curated-dir", default=str(REPO_ROOT / "build" / "dmc5_assets" / "audio_curated"))
    ap.add_argument("--work-dir", default=str(REPO_ROOT / "build" / "audio_csb"))
    ap.add_argument("--dist-dir", default=str(REPO_ROOT / "dist"))
    args = ap.parse_args()

    cur_dir = Path(args.curated_dir)
    work_dir = Path(args.work_dir)
    dist_dir = Path(args.dist_dir)
    csb_wav_dir = work_dir / "csb_wav"
    fsb_dir = work_dir / "fsb"
    csb_wav_dir.mkdir(parents=True, exist_ok=True)
    fsb_dir.mkdir(parents=True, exist_ok=True)

    # 1. Prepare CSB weapon swing & hit sounds (dmcyamato)
    right_srcs = [
        cur_dir / "yamato_swing_iai_battou_01.wav",
        cur_dir / "yamato_swing_light_01.wav",
        cur_dir / "yamato_swing_short_01.wav",
        cur_dir / "yamato_swing_short_02.wav",
    ]
    left_srcs = [
        cur_dir / "yamato_swing_light_02.wav",
        cur_dir / "yamato_swing_light_03.wav",
        cur_dir / "yamato_swing_short_03.wav",
        cur_dir / "yamato_swing_short_04.wav",
    ]

    csb_names: List[str] = []

    def emit_csb(name: str, arr: np.ndarray) -> None:
        write_wav_stereo_44k(csb_wav_dir / f"{name}.wav", arr)
        csb_names.append(name)

    for i in range(4):
        arr_r = prep_stereo_44k(right_srcs[i], peak_db=-1.2)
        arr_l = prep_stereo_44k(left_srcs[i], peak_db=-1.2)
        emit_csb(f"empty_dmcyamato_right_{i:02d}", arr_r)
        emit_csb(f"empty_dmcyamato_{i:02d}", arr_r)
        emit_csb(f"empty_dmcyamato_left_{i:02d}", arr_l)

    emit_csb("charge_dmcyamato_00", prep_stereo_44k(cur_dir / "yamato_swing_heavy_01.wav", peak_db=-0.8))
    emit_csb("charge_dmcyamato_01", prep_stereo_44k(cur_dir / "yamato_swing_combo_finisher_add.wav", peak_db=-0.8))
    emit_csb("dmcyamato_throw", prep_stereo_44k(cur_dir / "yamato_swing_short_02.wav", peak_db=-1.2))

    persist_csb = Path(args.game_root) / "DW" / "Data" / "all_in_maps_persistant.csb"
    vanilla_hits = extract_vanilla_machete_hits(persist_csb, work_dir)
    for orig_name, v_wav in sorted(vanilla_hits.items()):
        new_name = orig_name.replace("machete", "dmcyamato", 1)
        emit_csb(new_name, prep_stereo_44k(v_wav, peak_db=-1.0))

    # Compile FSBs and link CSB (strictly pass -silent -bank_flags preload|override per MOD-17!)
    fsb_paths: List[Path] = []
    for name in csb_names:
        in_w = csb_wav_dir / f"{name}.wav"
        out_f = fsb_dir / f"{name}.fsb"
        r = subprocess.run(
            [str(FSB_COMP), "-input", str(in_w), "-output", str(out_f), "-format", "OGG", "-quality", "85"],
            capture_output=True, text=True, cwd=str(FSB_DIR), timeout=20,
        )
        if r.returncode != 0 or not out_f.exists():
            raise RuntimeError(f"FSBCompiler failed on {name}: {r.stdout}\n{r.stderr}")
        fsb_paths.append(out_f)

    list_txt = work_dir / "sound_list.txt"
    list_txt.write_text("\n".join(str(p) for p in fsb_paths) + "\n", encoding="ascii")
    out_csb = dist_dir / "dmc5_yamato.csb"
    out_csb.parent.mkdir(parents=True, exist_ok=True)
    r = subprocess.run(
        [str(FSB_LINK), str(list_txt), "-silent", "-bank_flags", "preload|override", "-output", str(out_csb)],
        capture_output=True, text=True, cwd=str(FSB_DIR), timeout=30,
    )
    if r.returncode != 0 or not out_csb.exists():
        raise RuntimeError(f"FSBLinker failed: {r.stdout}\n{r.stderr}")
    verify_csb(out_csb, csb_names)

    # 2. Export normalized 44.1 kHz stereo WAVs to dist/sfx/ for C++ 16-voice PolyAudioPool
    sfx_dir = dist_dir / "sfx"
    sfx_dir.mkdir(parents=True, exist_ok=True)
    sfx_map = {
        "yamato_slash_1.wav": ("yamato_swing_iai_battou_01.wav", -1.2),
        "yamato_slash_2.wav": ("yamato_swing_light_02.wav", -1.2),
        "yamato_slash_3.wav": ("yamato_swing_combo_finisher_add.wav", -1.0),
        "yamato_noto_short.wav": ("yamato_noto_saya_click.wav", -1.0),
        "yamato_noto_full.wav": ("yamato_noto_click_02.wav", -0.8),
        "yamato_charge_ping.wav": ("yamato_charge_ready_ping.wav", -1.5),
        "yamato_jc_normal.wav": ("yamato_jc_normal.wav", -0.8),
        "yamato_jjc_00.wav": ("yamato_jjc_00.wav", -0.6),
        "yamato_jjc_01.wav": ("yamato_jjc_01.wav", -0.6),
        "yamato_jjc_02.wav": ("yamato_jjc_02.wav", -0.5),
        "yamato_space_shatter.wav": ("yamato_space_glass_crack.wav", -1.0),
        "yamato_rapid_slash.wav": ("yamato_rapid_slash_iai.wav", -0.8),
        "yamato_rapid_multihit.wav": ("yamato_rapid_slash_multihit.wav", -1.0),
        "yamato_upper_slash.wav": ("yamato_upper_slash_01.wav", -0.8),
        "yamato_void_slash.wav": ("yamato_void_slash_cast.wav", -0.8),
        "yamato_aerial_cleave.wav": ("yamato_aerial_cleave_helm_breaker.wav", -1.0),
        "mirage_spawn.wav": ("mirage_blade_spawn_condense.wav", -2.2),
        "mirage_shot.wav": ("mirage_blade_fire_shot.wav", -1.5),
        "mirage_pierce.wav": ("mirage_blade_hit_pierce.wav", -1.5),
        "mirage_spiral_appear.wav": ("mirage_blade_spiral_appear_spin.wav", -1.2),
        "mirage_spiral_shatter.wav": ("mirage_blade_spiral_shatter_disappear.wav", -1.5),
        "mirage_blistering_appear.wav": ("mirage_blade_blistering_appear.wav", -1.2),
        "mirage_blistering_volley.wav": ("mirage_blade_blistering_volley.wav", -1.2),
        "mirage_storm_appear.wav": ("mirage_blade_storm_appear.wav", -1.2),
        "mirage_storm_volley.wav": ("mirage_blade_storm_volley.wav", -1.0),
        "mirage_rain_appear.wav": ("mirage_blade_heavy_rain_appear.wav", -1.2),
        "mirage_rain_volley.wav": ("mirage_blade_heavy_rain_volley.wav", -1.2),
        "mirage_rain_pin.wav": ("mirage_blade_heavy_rain_ground_pin.wav", -1.4),
        # Judgement Cut End (JCE) full 6-phase audio suite
        "jce_vo_you_shall_die.wav": ("yamato_jce_vo_you_shall_die.wav", -0.5),
        "jce_charge_start.wav": ("yamato_jce_charge_start_composite.wav", -0.8),
        "jce_charge_loop.wav": ("yamato_jce_charge_loop_composite.wav", -1.5),
        "jce_burst_start.wav": ("yamato_jce_burst_start.wav", -0.6),
        "jce_dash_vanish.wav": ("yamato_jce_dash_vanish.wav", -0.8),
        "jce_dark_void.wav": ("yamato_jce_dark_void_composite.wav", -1.2),
        "jce_slash_storm.wav": ("yamato_jce_slash_storm_composite.wav", -0.6),
        "jce_landing_spark.wav": ("yamato_jce_landing.wav", -1.0),
        "jce_sheath_click.wav": ("yamato_noto_jce_click.wav", -0.4),
        "jce_glass_crack.wav": ("yamato_space_glass_crack.wav", -0.6),
        "jce_shatter_fin.wav": ("yamato_space_shatter_burst_composite.wav", -0.4),
    }
    for dst_name, (src_name, db) in sfx_map.items():
        arr = prep_stereo_44k(cur_dir / src_name, peak_db=db)
        write_wav_stereo_44k(sfx_dir / dst_name, arr)

    print(f"[SFX] Exported {len(sfx_map)} stereo 44.1kHz WAVs -> {sfx_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
