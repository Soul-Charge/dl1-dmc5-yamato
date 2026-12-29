#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
DMC5 Classic Default Stylish Rank Announcer Voice Extractor.

Resolves the 7 official classic announcer events from:
  - Sound/Wwise/ingame_cmn_v.bnk.2.x64.En (14 embedded 5.1 .wem streams, 2 variants per rank)
Decodes via vgmstream-cli.exe, downmixes 5.1 -> stereo (FL/FR + C + surrounds + gentle LFE),
resamples to 44.1 kHz 16-bit PCM WAV, normalizes cleanly to -1.00 dBFS peak ceiling, and writes:
  dist/sfx/style_rank_{d,c,b,a,s,ss,sss}_{00,01}.wav
"""

from __future__ import annotations

import math
import subprocess
import sys
import wave
from pathlib import Path

import numpy as np

THIS_DIR = Path(__file__).resolve().parent
REPO_ROOT = THIS_DIR.parents[1]
if str(THIS_DIR) not in sys.path:
    sys.path.insert(0, str(THIS_DIR))

from kpka_pak import DEFAULT_DMC5_DIR, PakArchiveSet
from extract_audio import VGMSTREAM_CLI, parse_wwise_bnk_v125

EVENTS = [
    ("d",   0x208F90F4, [246421525, 140364327]),
    ("c",   0x208F90F3, [701157301, 579914627]),
    ("b",   0x208F90F2, [372246628, 227448895]),
    ("a",   0x208F90F1, [339798387, 136465450]),
    ("s",   0x208F90E3, [377269022, 1028053244]),
    ("ss",  0x2501152A, [173494605, 891289060]),
    ("sss", 0x6AB4516D, [734180193, 335015489]),
]


def extract_style_announcer_wavs(repo_root: Path = REPO_ROOT, dmc5_dir: str = DEFAULT_DMC5_DIR) -> int:
    raw_dir = repo_root / "build" / "dmc5_assets" / "style_audio_raw"
    out_sfx_dir = repo_root / "dist" / "sfx"
    raw_dir.mkdir(parents=True, exist_ok=True)
    out_sfx_dir.mkdir(parents=True, exist_ok=True)

    pak = PakArchiveSet(dmc5_dir)
    res = pak.resolve_asset("Sound/Wwise/ingame_cmn_v.bnk.2.x64.En", streaming_first=False)
    if not res:
        raise RuntimeError("Missing Sound/Wwise/ingame_cmn_v.bnk.2.x64.En in DMC5 archives")
    bnk = parse_wwise_bnk_v125(res[3])
    target_peak = 10.0 ** (-1.0 / 20.0)
    target_sr = 44100
    extracted = 0

    for rank_slug, eid, mids in EVENTS:
        ev_map = {m["media_id"]: m for m in bnk["event_media_map"].get(eid, [])}
        for vi, mid in enumerate(mids):
            if mid not in bnk["didx"]:
                raise RuntimeError(f"Missing Wwise media ID {mid} for rank {rank_slug}")
            moff, msz = bnk["didx"][mid]
            wem_path = raw_dir / f"style_rank_{rank_slug}_{vi:02d}_{mid}.wem"
            tmp_wav = raw_dir / f"style_rank_{rank_slug}_{vi:02d}.wav"
            dst_wav = out_sfx_dir / f"style_rank_{rank_slug}_{vi:02d}.wav"
            wem_path.write_bytes(bnk["data_blob"][moff : moff + msz])

            proc = subprocess.run(
                [VGMSTREAM_CLI, "-i", "-o", str(tmp_wav), str(wem_path)],
                capture_output=True,
                text=True,
                timeout=60,
            )
            if proc.returncode != 0 or not tmp_wav.is_file():
                raise RuntimeError(f"vgmstream failed for {wem_path}: {proc.stderr}")

            with wave.open(str(tmp_wav), "rb") as wf:
                ch = wf.getnchannels()
                sw = wf.getsampwidth()
                sr = wf.getframerate()
                nf = wf.getnframes()
                raw_pcm = wf.readframes(nf)
            if sw != 2:
                raise RuntimeError(f"Expected 16-bit PCM WAV from vgmstream, got width={sw}")

            x = np.frombuffer(raw_pcm, dtype=np.int16).astype(np.float32).reshape(nf, ch) / 32768.0
            if ch == 6:
                left = x[:, 0] + 0.7071 * x[:, 2] + 0.50 * x[:, 4] + 0.35 * x[:, 3]
                right = x[:, 1] + 0.7071 * x[:, 2] + 0.50 * x[:, 5] + 0.35 * x[:, 3]
                stereo = np.stack([left, right], axis=1)
            elif ch == 2:
                stereo = x
            elif ch == 1:
                stereo = np.repeat(x, 2, axis=1)
            else:
                raise RuntimeError(f"Unsupported channel count {ch} in {tmp_wav}")

            if sr != target_sr:
                new_nf = int(round(nf * target_sr / float(sr)))
                t_old = np.linspace(0.0, 1.0, nf, endpoint=False)
                t_new = np.linspace(0.0, 1.0, new_nf, endpoint=False)
                stereo = np.stack(
                    [
                        np.interp(t_new, t_old, stereo[:, 0]),
                        np.interp(t_new, t_old, stereo[:, 1]),
                    ],
                    axis=1,
                ).astype(np.float32)
                sr = target_sr
                nf = new_nf

            vol_db = ev_map.get(mid, {}).get("volume_db", 0.0)
            stereo *= 10.0 ** (vol_db / 20.0)
            peak_raw = float(np.max(np.abs(stereo)))
            if peak_raw > 1e-4:
                stereo *= target_peak / peak_raw

            peak_final = float(np.max(np.abs(stereo)))
            rms_final = float(np.sqrt(np.mean(stereo ** 2)))
            out_i16 = np.clip(np.round(stereo * 32767.0), -32768, 32767).astype(np.int16)
            with wave.open(str(dst_wav), "wb") as wf_out:
                wf_out.setnchannels(2)
                wf_out.setsampwidth(2)
                wf_out.setframerate(sr)
                wf_out.writeframes(out_i16.tobytes())

            print(
                f"  [WAV] {dst_wav.name:24s} src={ch}ch sr={sr} dur={nf/float(sr):.2f}s "
                f"peak={20.0*math.log10(max(peak_final,1e-9)):+.2f}dBFS "
                f"rms={20.0*math.log10(max(rms_final,1e-9)):+.2f}dBFS"
            )
            extracted += 1

    print(f"[OK] Extracted {extracted}/14 classic DMC5 stylish rank announcer WAVs -> {out_sfx_dir}")
    return extracted


if __name__ == "__main__":
    extract_style_announcer_wavs()
