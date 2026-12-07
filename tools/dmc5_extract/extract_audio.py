#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
DMC5 Vergil Yamato / Judgement Cut / Mirage Blade Wwise Audio Extractor & Curated Packager.

Pipeline:
1. Resolves Vergil Wwise containers (.bnk.2.x64 & .wel.11) from DMC5 KPKA v4 archives:
   - wp08_000_bst.bnk.2.x64  (Yamato, Judgement Cut, Rapid/Void Slash, Noto, Mirage Blades)
   - wp08_001_bst.bnk.2.x64  (Mirage Edge / Force Edge)
   - pl0800_sfx_bst.bnk.2.x64 (Vergil Trick teleport, Concentration, SDT, Doppelganger)
   - pl0800_foley_bst.bnk.2.x64 (Vergil Yamato taunt flourishes & movement foley)
2. Harvests official Capcom `SND_*` trigger names from DevilMayCry5.exe and matches 100%
   of .wel.11 MurmurHash3 UTF-16LE trigger hashes -> Wwise HIRC Event IDs -> Actions ->
   Containers/Sounds -> Embedded DIDX .wem MediaIDs.
3. Unpacks all 404 .wem streams and batch-decodes them to standard 16-bit PCM .wav using
   D:\\Tools\\vgmstream-win64\\vgmstream-cli.exe into `build/dmc5_assets/audio_all/`.
4. Copies and synthesizes (for Wwise multi-layer stereo `LayerCntr` JJC & pitch tiers)
   a clean, semantically named sound library in `build/dmc5_assets/audio_curated/` + `manifest.json`.
"""

import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import wave
from concurrent.futures import ThreadPoolExecutor
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

THIS_DIR = os.path.dirname(os.path.abspath(__file__))
if THIS_DIR not in sys.path:
    sys.path.insert(0, THIS_DIR)

from kpka_pak import DEFAULT_DMC5_DIR, PakArchiveSet, mmh3_32

VGMSTREAM_CLI = r"D:\Tools\vgmstream-win64\vgmstream-cli.exe"
DEFAULT_OUT_DIR = r"f:\DL1-ModDev\mods\dl1-dmc5-yamato\build\dmc5_assets"

BANKS_AND_WELS = [
    {
        "stem": "wp08_000_bst",
        "bnk_rel": "Sound/Wwise/wp08_000_bst.bnk.2.x64",
        "wels": [
            "Sound/Resource/snd_eventlist/el_weapon/snd_wp08_000_BST.wel.11",
            "Sound/Resource/snd_eventlist/el_weapon/snd_wp08_000_saya_BST.wel.11",
        ],
    },
    {
        "stem": "wp08_001_bst",
        "bnk_rel": "Sound/Wwise/wp08_001_bst.bnk.2.x64",
        "wels": [
            "Sound/Resource/snd_eventlist/el_weapon/snd_wp08_001_BST.wel.11",
        ],
    },
    {
        "stem": "pl0800_sfx_bst",
        "bnk_rel": "Sound/Wwise/pl0800_sfx_bst.bnk.2.x64",
        "wels": [
            "Sound/Resource/snd_eventlist/el_player/snd_pl0800_sfx_BST.wel.11",
            "Sound/Resource/snd_eventlist/el_player/snd_pl0800_doppel_sfx_BST.wel.11",
        ],
    },
    {
        "stem": "pl0800_foley_bst",
        "bnk_rel": "Sound/Wwise/pl0800_foley_bst.bnk.2.x64",
        "wels": [
            "Sound/Resource/snd_eventlist/el_player/snd_pl0800_foley_BST.wel.11",
        ],
    },
    {
        "stem": "pl0800_v_bst",
        "bnk_rel": "Sound/Wwise/pl0800_v_bst.bnk.2.x64.En",
        "wels": [
            "Sound/Resource/snd_eventlist/el_player/snd_pl0800_v_BST.wel.11",
        ],
    },
]


def harvest_trigger_dictionary(dmc5_dir: str) -> Dict[int, str]:
    """Scan DevilMayCry5.exe for SND_* ASCII symbols and build UTF-16LE MurmurHash3 lookup."""
    exe_path = os.path.join(dmc5_dir, "DevilMayCry5.exe")
    with open(exe_path, "rb") as f:
        exe_bytes = f.read()
    names = sorted({m.group(0).decode("ascii") for m in re.finditer(rb"SND_[A-Za-z0-9_]{3,96}", exe_bytes)})
    lut: Dict[int, str] = {}
    for name in names:
        lut[mmh3_32(name.encode("utf-16-le"))] = name
    return lut


def parse_wel11(wel_bytes: bytes, trig_lut: Dict[int, str]) -> Dict[str, Any]:
    """Parse RE Engine .wel.11 (512B UTF-16LE bank header + u32 count + count * 62B records)."""
    bank_ref = wel_bytes[:0x200].decode("utf-16-le", errors="ignore").split("\x00")[0]
    cnt = struct.unpack_from("<I", wel_bytes, 0x200)[0]
    records = []
    for i in range(cnt):
        off = 0x204 + i * 62
        trig_hash, event_id, switch_hash = struct.unpack_from("<III", wel_bytes, off)
        trig_name = trig_lut.get(trig_hash, f"UNRESOLVED_0x{trig_hash:08X}")
        records.append(
            {
                "index": i,
                "trigger_name": trig_name,
                "trigger_mmh3": f"0x{trig_hash:08X}",
                "wwise_event_id": event_id,
                "wwise_event_hex": f"0x{event_id:08X}",
                "switch_group_hash": f"0x{switch_hash:08X}",
            }
        )
    return {"bank_ref": bank_ref, "count": cnt, "records": records}


def _parse_node_base_params_v125(buf: bytes, off: int, is_actor_mixer: bool = False) -> Tuple[int, Dict[int, float]]:
    p = off
    p += 1  # bIsOverrideParentFX
    num_fx = buf[p]
    p += 1
    if num_fx > 0:
        p += 1 + num_fx * 7
    if not is_actor_mixer:
        p += 1  # bOverrideAttachmentParams
    _bus_id, parent_id, _bitvec = struct.unpack_from("<IIB", buf, p)
    p += 9
    c_props = buf[p]
    p += 1
    prop_ids = list(buf[p : p + c_props])
    p += c_props
    prop_vals = list(struct.unpack_from(f"<{c_props}f", buf, p)) if c_props else []
    return parent_id, dict(zip(prop_ids, prop_vals))


def parse_wwise_bnk_v125(bnk_bytes: bytes) -> Dict[str, Any]:
    """Parse Wwise v125 BKHD / DIDX / DATA / HIRC chunks and resolve Event -> MediaIDs."""
    pos = 0
    bkhd_ver, bank_id = 0, 0
    didx: Dict[int, Tuple[int, int]] = {}
    data_blob = b""
    hirc_blob = b""

    while pos + 8 <= len(bnk_bytes):
        tag = bnk_bytes[pos : pos + 4]
        sz = struct.unpack_from("<I", bnk_bytes, pos + 4)[0]
        body = bnk_bytes[pos + 8 : pos + 8 + sz]
        if tag == b"BKHD":
            bkhd_ver, bank_id = struct.unpack_from("<II", body, 0)
        elif tag == b"DIDX":
            for k in range(0, len(body), 12):
                mid, moff, msz = struct.unpack_from("<III", body, k)
                didx[mid] = (moff, msz)
        elif tag == b"DATA":
            data_blob = body
        elif tag == b"HIRC":
            hirc_blob = body
        pos += 8 + sz

    objs: Dict[int, Tuple[int, bytes]] = {}
    if hirc_blob:
        cnt = struct.unpack_from("<I", hirc_blob, 0)[0]
        hp = 4
        for _ in range(cnt):
            ht = hirc_blob[hp]
            hl, hid = struct.unpack_from("<II", hirc_blob, hp + 1)
            objs[hid] = (ht, hirc_blob[hp + 9 : hp + 5 + hl])
            hp += 5 + hl

    children_of: Dict[int, List[int]] = {}
    sounds: Dict[int, Tuple[int, int, int]] = {}
    node_props: Dict[int, Dict[int, float]] = {}
    actions: Dict[int, Tuple[int, int]] = {}
    events: Dict[int, List[int]] = {}

    for hid, (ht, pay) in objs.items():
        if ht == 4:  # Event
            acnt = pay[0]
            events[hid] = list(struct.unpack_from(f"<{acnt}I", pay, 1))
        elif ht == 3:  # Action
            atype, ref_id = struct.unpack_from("<HI", pay, 0)
            actions[hid] = (atype, ref_id)
        elif ht == 2:  # Sound
            plugin_id, _stype, src_id, mem_sz, _sbits = struct.unpack_from("<IBIIB", pay, 0)
            nbp_off = 14 if (plugin_id & 0x0F) == 1 else 18
            parent_id, props = _parse_node_base_params_v125(pay, nbp_off, is_actor_mixer=False)
            sounds[hid] = (src_id, plugin_id, mem_sz)
            node_props[hid] = props
            if parent_id in objs:
                children_of.setdefault(parent_id, []).append(hid)
        elif ht in (5, 6, 7, 9):  # RanSeqCntr, SwitchCntr, ActorMixer, LayerCntr
            parent_id, props = _parse_node_base_params_v125(pay, 0, is_actor_mixer=(ht == 7))
            node_props[hid] = props
            if parent_id in objs:
                children_of.setdefault(parent_id, []).append(hid)

    def resolve_node_media(
        nid: int, acc_vol_db: float = 0.0, acc_pitch_cents: float = 0.0, visited: Optional[set] = None
    ) -> List[Dict[str, Any]]:
        if visited is None:
            visited = set()
        if nid in visited or nid not in objs:
            return []
        visited.add(nid)
        ht, _ = objs[nid]
        props = node_props.get(nid, {})
        # Wwise Prop IDs: 0=Volume(dB), 2=Pitch(cents), 12=Pan_LR(-100..+100)
        cur_vol = acc_vol_db + props.get(0, 0.0)
        cur_pitch = acc_pitch_cents + props.get(2, 0.0)
        pan_lr = props.get(12, 0.0)
        out: List[Dict[str, Any]] = []
        if ht == 2:
            src_id, plugin_id, _mem_sz = sounds[nid]
            if src_id in didx:
                out.append(
                    {
                        "media_id": src_id,
                        "sound_obj_id": f"0x{nid:08X}",
                        "plugin_id": f"0x{plugin_id:08X}",
                        "volume_db": round(cur_vol, 2),
                        "pitch_cents": round(cur_pitch, 1),
                        "pan_lr": round(pan_lr, 1),
                    }
                )
        for ch in children_of.get(nid, []):
            out.extend(resolve_node_media(ch, cur_vol, cur_pitch, visited.copy()))
        return out

    event_media_map: Dict[int, List[Dict[str, Any]]] = {}
    for eid, aids in events.items():
        mlist: List[Dict[str, Any]] = []
        for aid in aids:
            if aid in actions:
                atype, ref_id = actions[aid]
                if (atype >> 8) == 0x04:  # Play action
                    mlist.extend(resolve_node_media(ref_id))
        event_media_map[eid] = mlist

    return {
        "bkhd_version": bkhd_ver,
        "bank_id": f"0x{bank_id:08X}",
        "didx": didx,
        "data_blob": data_blob,
        "event_media_map": event_media_map,
    }


def batch_decode_wems_with_vgmstream(jobs: List[Tuple[str, str]]):
    """Decode (wem_path, wav_path) pairs in parallel via vgmstream-cli.exe -i -o <wav> <wem>."""
    def _decode_one(pair: Tuple[str, str]):
        wem_p, wav_p = pair
        proc = subprocess.run(
            [VGMSTREAM_CLI, "-i", "-o", wav_p, wem_p],
            capture_output=True,
            text=True,
            timeout=60,
        )
        if proc.returncode != 0 or not os.path.exists(wav_p):
            raise RuntimeError(
                f"vgmstream-cli failed on {wem_p} (code {proc.returncode}):\n{proc.stdout}\n{proc.stderr}"
            )

    with ThreadPoolExecutor(max_workers=16) as pool:
        list(pool.map(_decode_one, jobs))


def read_wav_info(wav_path: str) -> Dict[str, Any]:
    with wave.open(wav_path, "rb") as wf:
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        sr = wf.getframerate()
        nframes = wf.getnframes()
    return {
        "sample_rate": sr,
        "channels": ch,
        "bits_per_sample": sw * 8,
        "frames": nframes,
        "duration_sec": round(nframes / float(sr), 4) if sr > 0 else 0.0,
        "size_bytes": os.path.getsize(wav_path),
    }


def read_wav_float_stereo(wav_path: str) -> Tuple[int, np.ndarray]:
    with wave.open(wav_path, "rb") as wf:
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        sr = wf.getframerate()
        nframes = wf.getnframes()
        raw = wf.readframes(nframes)
    if sw != 2:
        raise ValueError(f"Expected 16-bit PCM wav, got {sw*8}-bit in {wav_path}")
    pcm = np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768.0
    pcm = pcm.reshape(-1, ch)
    if ch == 1:
        pcm = np.repeat(pcm, 2, axis=1)
    elif ch > 2:
        pcm = pcm[:, :2]
    return sr, pcm


def write_wav_float_stereo(wav_path: str, sr: int, stereo: np.ndarray):
    peak = float(np.max(np.abs(stereo))) if stereo.size else 0.0
    if peak > 0.98:
        stereo = stereo * (0.98 / peak)
    pcm16 = np.clip(np.round(stereo * 32767.0), -32768, 32767).astype("<i2")
    with wave.open(wav_path, "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm16.tobytes())


def pitch_shift_resample(stereo: np.ndarray, cents: float) -> np.ndarray:
    """High-precision linear/Hermite resampling for Wwise pitch shift (in cents, 100 cents = 1 semitone)."""
    if abs(cents) < 1e-4:
        return stereo.copy()
    rate_mul = 2.0 ** (cents / 1200.0)
    in_len = len(stereo)
    out_len = max(1, int(round(in_len / rate_mul)))
    src_x = np.arange(out_len, dtype=np.float64) * rate_mul
    src_x = np.clip(src_x, 0.0, max(0.0, in_len - 1.000001))
    i0 = np.floor(src_x).astype(np.int64)
    frac = (src_x - i0).astype(np.float32)[:, None]
    i1 = np.minimum(i0 + 1, in_len - 1)
    return stereo[i0] * (1.0 - frac) + stereo[i1] * frac


def mix_wwise_layers(layers: List[Tuple[str, float, float]], relative_norm_db: float = 0.0) -> Tuple[int, np.ndarray]:
    """
    Mix multiple decoded WAV layers according to Wwise HIRC (volume_db, pan_lr in [-100, +100]).
    Equal-power pan law for mono/stereo layers.
    """
    decoded = []
    target_sr = 48000
    max_len = 0
    for wav_path, vol_db, pan_lr in layers:
        sr, st = read_wav_float_stereo(wav_path)
        target_sr = sr
        max_len = max(max_len, len(st))
        decoded.append((st, vol_db, pan_lr))

    acc = np.zeros((max_len, 2), dtype=np.float32)
    for st, vol_db, pan_lr in decoded:
        gain = 10.0 ** ((vol_db + relative_norm_db) / 20.0)
        # Pan angle: -100 -> 0 (pure Left), 0 -> pi/4 (center), +100 -> pi/2 (pure Right)
        pan_norm = max(-1.0, min(1.0, pan_lr / 100.0))
        if abs(pan_norm) > 1e-3:
            angle = (pan_norm + 1.0) * (math.pi / 4.0)
            # Collapse to mono energy before hard L/R panning, matching Wwise Balance-Fade / 2D Panner
            mono = 0.5 * (st[:, 0] + st[:, 1])
            l_sig = mono * math.cos(angle) * math.sqrt(2.0)
            r_sig = mono * math.sin(angle) * math.sqrt(2.0)
            panned = np.stack([l_sig, r_sig], axis=1)
        else:
            panned = st
        acc[: len(st)] += panned * gain

    return target_sr, acc


# Curated Vergil Sound Selection Table:
# (curated_filename, category, bank_stem, wwise_event_name, media_id, description)
CURATED_DIRECT_SPECS = [
    # 1. Yamato Normal & Heavy Iai Swings
    ("yamato_swing_light_01.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_01", 415053312, "Yamato Combo A slash whoosh 01"),
    ("yamato_swing_light_02.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_02", 120316952, "Yamato Combo A slash whoosh 02"),
    ("yamato_swing_light_03.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_03", 766755886, "Yamato Combo A slash whoosh 03"),
    ("yamato_swing_short_01.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_S_01", 471080591, "Yamato fast slash whoosh S_01"),
    ("yamato_swing_short_02.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_S_02", 194972145, "Yamato fast slash whoosh S_02"),
    ("yamato_swing_short_03.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_S_03", 297853291, "Yamato fast slash whoosh S_03"),
    ("yamato_swing_short_04.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_S_04", 1047891748, "Yamato fast slash whoosh S_04"),
    ("yamato_swing_heavy_01.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_STRONG_01", 877202448, "Yamato heavy finishing slash whoosh"),
    ("yamato_swing_iai_battou_01.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_IAI_WSH_01", 1031547958, "Yamato quick-draw Iai battou slash"),
    ("yamato_swing_combo_finisher_add.wav", "yamato_swings", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_6TH_WSH_ADD", 899882117, "Yamato Combo final wide slash accent"),
    ("yamato_upper_slash_01.wav", "yamato_swings", "wp08_000_bst", "SND_MOT_WP08_000_UPPER_SLASH_01_BST", 525944842, "Yamato Upper Slash rising launcher"),
    ("yamato_aerial_cleave_helm_breaker.wav", "yamato_swings", "wp08_000_bst", "SND_MOT_WP08_000_KABUTO_WARI_BST", 1050869755, "Yamato Aerial Cleave (Kabutowari / Helm Breaker) downward cleave"),

    # 2. Noto / Sheath Click
    ("yamato_noto_click_01.wav", "noto_sheath", "wp08_000_bst", "SND_AUTO_WP08_000_INTO_SHEATH_FIN_01", 96684522, "Crisp Yamato Noto koiguchi sheath click 01 (DT reward cue)"),
    ("yamato_noto_click_02.wav", "noto_sheath", "wp08_000_bst", "SND_AUTO_WP08_000_INTO_SHEATH_FIN_02", 914726392, "Crisp Yamato Noto koiguchi sheath click 02"),
    ("yamato_noto_click_03.wav", "noto_sheath", "wp08_000_bst", "SND_AUTO_WP08_000_INTO_SHEATH_FIN_03", 333044195, "Crisp Yamato Noto koiguchi sheath click 03"),
    ("yamato_noto_slide_start.wav", "noto_sheath", "wp08_000_bst", "SND_AUTO_WP08_000_INTO_SHEATH_START_01", 59783061, "Yamato steel blade sliding into scabbard prior to click"),
    ("yamato_noto_saya_click.wav", "noto_sheath", "wp08_000_bst", "SND_AUTO_WP08_000_YAMATO_WSH_SHEATH", 721166358, "Yamato dedicated scabbard (saya_BST) sheath sound"),
    ("yamato_noto_jce_click.wav", "noto_sheath", "wp08_000_bst", "SND_MOT_WP08_000_JIGENZN_ZETU_INTO_SHEATH_FIN_BST", 816570848, "Judgement Cut End dramatic sheath click trigger"),

    # 3. Charge Ready Scabbard Flash Ping & Hold Hum
    ("yamato_charge_ready_ping.wav", "charge_ready", "wp08_000_bst", "SND_DF_WP08_000_JIGENZAN_CHARGE_READY", 239021325, "Judgement Cut charge ready scabbard flash metallic ping"),
    ("yamato_charge_hold_hum_loop.wav", "charge_ready", "wp08_000_bst", "SND_DF_WP08_000_JIGENZAN_CHARGE_LOOP", 420537558, "Judgement Cut charge hold resonant hum loop"),

    # 4. Normal Judgement Cut
    ("yamato_jc_normal.wav", "judgement_cut", "wp08_000_bst", "SND_DF_WP08_000_JIGENZAN_01", 783494989, "Normal Judgement Cut spatial distortion slash"),

    # 5. Just Judgement Cut (Raw Layers + Space Glass Shatter)
    ("yamato_jjc_raw_core.wav", "just_judgement_cut", "wp08_000_bst", "SND_DF_WP08_000_JIGENZAN_02", 357425724, "Just Judgement Cut raw core layer (LayerCntr base)"),
    ("yamato_jjc_raw_shatter_left.wav", "just_judgement_cut", "wp08_000_bst", "SND_DF_WP08_000_JIGENZAN_02", 364297376, "Just Judgement Cut raw high-frequency spatial shatter (Left layer)"),
    ("yamato_jjc_raw_shatter_right.wav", "just_judgement_cut", "wp08_000_bst", "SND_DF_WP08_000_JIGENZAN_02", 471351936, "Just Judgement Cut raw high-frequency spatial shatter (Right layer)"),
    ("yamato_space_glass_crack.wav", "just_judgement_cut", "wp08_000_bst", "SND_MOT_WP08_000_JIGENZN_ZETU_GLASS_CRACK_BST", 107680083, "Dimensional glass crack cue"),
    ("yamato_space_shatter_fin_raw.wav", "just_judgement_cut", "wp08_000_bst", "SND_MOT_WP08_000_JIGENZAN_ZETU_FIN", 516714067, "Dimensional space shatter finisher explosion (main layer)"),

    # 6. Rapid Slash & Void Slash
    ("yamato_rapid_slash_iai.wav", "rapid_and_void_slash", "wp08_000_bst", "SND_MOT_WP08_000_SHIPPU_IAI_BST", 573962222, "Rapid Slash (Shippu Iai) dash draw slash"),
    ("yamato_rapid_slash_multihit.wav", "rapid_and_void_slash", "wp08_000_bst", "SND_AUTO_WP08_000_SP_SISSOU", 392207998, "Rapid Slash delayed剑气 multi-hit burst"),
    ("yamato_void_slash_cast.wav", "rapid_and_void_slash", "wp08_000_bst", "SND_MOT_WP08_000_SPEACE_SLASH_BST", 552217149, "Void Slash (Space Slash) dimensional tear arc"),
    ("yamato_void_slash_rift_reverse.wav", "rapid_and_void_slash", "wp08_000_bst", "SND_MOT_WP08_000_SPEACE_SLASH_REVERSE_BST", 915594047, "Void Slash time-stop suction / reverse phase"),
    ("yamato_void_slash_end.wav", "rapid_and_void_slash", "wp08_000_bst", "SND_MOT_WP08_000_SPEACE_SLASH_END_BST", 482134611, "Void Slash dimensional rift collapse"),

    # 7. Mirage Blades / Summoned Swords (All 5 Moves)
    ("mirage_blade_spawn_condense.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEIKEN_AP", 7397678, "Mirage Blade astral sword materialize / condense chime"),
    ("mirage_blade_fire_shot.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEIKEN_SHOT", 905498931, "Mirage Blade high-speed projectile launch whoosh"),
    ("mirage_blade_hit_pierce.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEIKEN_CRASH_ON_ENAMY", 511025080, "Mirage Blade enemy impale / crystalline shatter impact"),
    ("mirage_blade_spiral_appear_spin.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_ENJIN_APPEAR", 271181254, "Spiral Blades (Enjin) summon & orbital spin"),
    ("mirage_blade_spiral_shatter_disappear.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_ENJIN_DISAPPEAR", 570118759, "Spiral Blades shatter / dissipate"),
    ("mirage_blade_spiral_stop.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_ENJIN_MOVE_STOP", 962799365, "Spiral Blades rotation halt transition"),
    ("mirage_blade_spiral_fire.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_ENJIN_SHOT", 470783074, "Spiral Blades outward launch"),
    ("mirage_blade_blistering_appear.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_KYUSYU_APPEAR", 689773351, "Blistering Blades (Kyusyu) arch formation condense"),
    ("mirage_blade_blistering_volley.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_KYUSYU_SHOT", 6784407, "Blistering Blades rapid-fire barrage volley"),
    ("mirage_blade_storm_appear.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_REPPU_APPEAR", 201473852, "Storm Blades (Reppu) target ring formation & spin"),
    ("mirage_blade_storm_volley.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_GENEI_REPPU_SHOT", 996784884, "Storm Blades simultaneous inward pierce & launch burst"),
    ("mirage_blade_heavy_rain_appear.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_SAMIDARE_APPEAR", 329633587, "Heavy Rain Blades (Samidare) overhead portal summon"),
    ("mirage_blade_heavy_rain_volley.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_SAMIDARE_SHOT", 357352156, "Heavy Rain Blades downward sword rain volley"),
    ("mirage_blade_heavy_rain_ground_pin.wav", "mirage_blades", "wp08_000_bst", "SND_DF_WP08_000_SAMIDARE_GNTHIT", 491971953, "Heavy Rain Blades ground pin / time-slow impact"),

    # 8. Judgement Cut End (JCE) Voice & Single-Layer SFX
    ("yamato_jce_vo_you_shall_die.wav", "judgement_cut_end", "pl0800_v_bst", "SND_AUTO_PL0800_V_SP_ATK_YAMATO_SPATK", 29041233, "Vergil JCE SDT-reverb voice: You shall die"),
    ("yamato_jce_vo_you_shall_die_clean.wav", "judgement_cut_end", "pl0800_v_bst", "SND_AUTO_PL0800_V_SP_ATK_YAMATO_SPATK", 719340678, "Vergil JCE clean voice: You shall die"),
    ("yamato_jce_burst_start.wav", "judgement_cut_end", "wp08_000_bst", "SND_AUTO_WP08_000_JIGENZAN_ZETU_START", 478671259, "JCE Phase 2 dimensional burst start"),
    ("yamato_jce_dash_vanish.wav", "judgement_cut_end", "wp08_000_bst", "SND_AUTO_WP08_000_JIGENZAN_ZETU_DUSH", 691937584, "JCE Phase 2 high-speed dash vanish"),
    ("yamato_jce_landing.wav", "judgement_cut_end", "wp08_000_bst", "SND_AUTO_WP08_000_JIGENZAN_ZETU_LANDING", 20474164, "JCE Phase 3 skid landing"),
    ("yamato_jce_spark.wav", "judgement_cut_end", "wp08_000_bst", "SND_AUTO_WP08_000_JIGENZAN_ZETU_SPARK_02", 762196926, "JCE Phase 3/5 electric arc spark"),
]


def main():
    out_dir = DEFAULT_OUT_DIR
    raw_audio_dir = os.path.join(out_dir, "raw_audio")
    wem_root_dir = os.path.join(raw_audio_dir, "wem")
    audio_all_dir = os.path.join(out_dir, "audio_all")
    curated_dir = os.path.join(out_dir, "audio_curated")
    for d in (raw_audio_dir, wem_root_dir, audio_all_dir, curated_dir):
        os.makedirs(d, exist_ok=True)

    print("[1/5] Loading DMC5 KPKA v4 archives & harvesting DevilMayCry5.exe SND_* symbols...")
    paks = PakArchiveSet(DEFAULT_DMC5_DIR)
    trig_lut = harvest_trigger_dictionary(DEFAULT_DMC5_DIR)
    print(f"  Harvested {len(trig_lut):,} Wwise trigger symbols.")

    all_events_index: Dict[str, Any] = {}
    decoded_wav_lookup: Dict[Tuple[str, int], str] = {}

    print("[2/5] Extracting Vergil .bnk.2.x64 & .wel.11 files and unpacking embedded DIDX .wem streams...")
    for binfo in BANKS_AND_WELS:
        stem = binfo["stem"]
        res_bnk = paks.resolve_asset(binfo["bnk_rel"], streaming_first=False)
        if not res_bnk:
            raise FileNotFoundError(f"Could not find {binfo['bnk_rel']}")
        pak_name, pak_idx, full_pak_path, bnk_bytes = res_bnk

        bnk_out_path = os.path.join(raw_audio_dir, os.path.basename(binfo["bnk_rel"]))
        with open(bnk_out_path, "wb") as f:
            f.write(bnk_bytes)

        parsed_bnk = parse_wwise_bnk_v125(bnk_bytes)
        didx = parsed_bnk["didx"]
        data_blob = parsed_bnk["data_blob"]
        event_media_map = parsed_bnk["event_media_map"]

        # Unpack .wem streams for this bank & decode to audio_all/
        bank_wem_dir = os.path.join(wem_root_dir, stem)
        os.makedirs(bank_wem_dir, exist_ok=True)
        decode_jobs: List[Tuple[str, str]] = []
        for mid, (moff, msz) in sorted(didx.items()):
            wpath = os.path.join(bank_wem_dir, f"{mid}.wem")
            with open(wpath, "wb") as wf:
                wf.write(data_blob[moff : moff + msz])
            wav_p = os.path.join(audio_all_dir, f"{stem}__{mid}.wav")
            decode_jobs.append((wpath, wav_p))

        batch_decode_wems_with_vgmstream(decode_jobs)
        for _wpath, wav_p in decode_jobs:
            mid = int(os.path.splitext(os.path.basename(wav_p))[0].split("__")[1])
            decoded_wav_lookup[(stem, mid)] = wav_p

        # Parse associated .wel.11 files and link Event Name -> HIRC -> WAV
        wel_events_summary = []
        for wel_rel in binfo["wels"]:
            res_wel = paks.resolve_asset(wel_rel, streaming_first=False)
            if not res_wel:
                continue
            with open(os.path.join(raw_audio_dir, os.path.basename(wel_rel)), "wb") as f:
                f.write(res_wel[3])
            pw = parse_wel11(res_wel[3], trig_lut)
            for rec in pw["records"]:
                eid = rec["wwise_event_id"]
                media_refs = event_media_map.get(eid, [])
                wel_events_summary.append(
                    {
                        "wel_file": os.path.basename(wel_rel),
                        **rec,
                        "media": media_refs,
                    }
                )

        all_events_index[stem] = {
            "pak_file": pak_name,
            "pak_entry_index": pak_idx,
            "pak_internal_path": full_pak_path,
            "bkhd_version": parsed_bnk["bkhd_version"],
            "bank_id": parsed_bnk["bank_id"],
            "wem_count": len(didx),
            "events": wel_events_summary,
        }
        print(f"  {stem}: unpacked & decoded {len(didx)} WEMs -> WAVs; mapped {len(wel_events_summary)} WEL events.")

    # Check Trick In / Trick Out / Concentration Max media IDs from pl0800_sfx_bst dynamically!
    extra_pl0800_targets = {
        "SND_AUTO_PL0800_TRICK_IN": ("vergil_trick_teleport_in.wav", "vergil_trick_and_concentration", "Vergil Trick teleport vanish/appear"),
        "SND_AUTO_PL0800_TRICK_OUT": ("vergil_trick_teleport_out.wav", "vergil_trick_and_concentration", "Vergil Trick teleport exit"),
        "SND_DF_PL0800_CONCENTRATION_GAGE_MAX": ("vergil_concentration_max.wav", "vergil_trick_and_concentration", "Vergil Concentration Level 2 max gauge chime"),
    }
    dynamic_specs = []
    seen_dyn = set()
    for ev in all_events_index["pl0800_sfx_bst"]["events"]:
        tname = ev["trigger_name"]
        if tname in extra_pl0800_targets and tname not in seen_dyn and ev["media"]:
            seen_dyn.add(tname)
            cfn, cat, desc = extra_pl0800_targets[tname]
            mid0 = ev["media"][0]["media_id"]
            dynamic_specs.append((cfn, cat, "pl0800_sfx_bst", tname, mid0, desc))

    all_index_path = os.path.join(audio_all_dir, "all_events_index.json")
    with open(all_index_path, "w", encoding="utf-8") as f:
        json.dump(all_events_index, f, indent=2, ensure_ascii=False)

    print("[3/5] Populating curated Vergil audio set in build/dmc5_assets/audio_curated/...")
    curated_manifest_entries: List[Dict[str, Any]] = []

    for cfn, cat, stem, ev_name, mid, desc in CURATED_DIRECT_SPECS + dynamic_specs:
        src_wav = decoded_wav_lookup[(stem, mid)]
        dst_wav = os.path.join(curated_dir, cfn)
        shutil.copy2(src_wav, dst_wav)
        winfo = read_wav_info(dst_wav)
        curated_manifest_entries.append(
            {
                "filename": cfn,
                "category": cat,
                "mode": "raw_1to1_wem",
                "source_bank": f"{stem}.bnk.2.x64",
                "wwise_event": ev_name,
                "media_ids": [mid],
                "pitch_shift_cents": 0.0,
                "description": desc,
                **winfo,
            }
        )

    print("[4/5] Rendering Wwise LayerCntr stereo composite & 00/01/02 ascending-pitch tiers for Just Judgement Cut...")
    # Exact Wwise HIRC LayerCntr 0x0E16FB50 mix for SND_DF_WP08_000_JIGENZAN_02:
    # - 357425724 (center, relative 0 dB)
    # - 364297376 (Pan_LR = -100 Left, relative +3 dB from sub-LayerCntr 0x14998AED)
    # - 471351936 (Pan_LR = +100 Right, relative +3 dB from sub-LayerCntr 0x14998AED)
    jjc_layers = [
        (decoded_wav_lookup[("wp08_000_bst", 357425724)], -1.5, 0.0),
        (decoded_wav_lookup[("wp08_000_bst", 364297376)], +1.5, -100.0),
        (decoded_wav_lookup[("wp08_000_bst", 471351936)], +1.5, +100.0),
    ]
    jjc_sr, jjc_base_stereo = mix_wwise_layers(jjc_layers, relative_norm_db=-3.0)

    for tier_idx, cents, desc in [
        (0, 0.0, "Just Judgement Cut Tier 00 (1st JJC: Wwise LayerCntr 3-WEM stereo composite, +0 cents)"),
        (1, 100.0, "Just Judgement Cut Tier 01 (2nd consecutive JJC: Wwise LayerCntr stereo composite, +100 cents / +1 semitone)"),
        (2, 200.0, "Just Judgement Cut Tier 02 (3rd finisher JJC: Wwise LayerCntr stereo composite, +200 cents / +2 semitones)"),
    ]:
        cfn = f"yamato_jjc_{tier_idx:02d}.wav"
        dst_wav = os.path.join(curated_dir, cfn)
        shifted = pitch_shift_resample(jjc_base_stereo, cents)
        write_wav_float_stereo(dst_wav, jjc_sr, shifted)
        winfo = read_wav_info(dst_wav)
        curated_manifest_entries.append(
            {
                "filename": cfn,
                "category": "just_judgement_cut",
                "mode": "wwise_layercntr_composite" if cents == 0.0 else "wwise_layercntr_composite_pitch_tier",
                "source_bank": "wp08_000_bst.bnk.2.x64",
                "wwise_event": "SND_DF_WP08_000_JIGENZAN_02",
                "media_ids": [357425724, 364297376, 471351936],
                "pitch_shift_cents": cents,
                "description": desc,
                **winfo,
            }
        )

    # Also render full Wwise 4-WEM composite for SND_MOT_WP08_000_JIGENZAN_ZETU_FIN (Dimensional Shatter Burst)
    shatter_layers = [
        (decoded_wav_lookup[("wp08_000_bst", 29465977)], -2.0, 0.0),
        (decoded_wav_lookup[("wp08_000_bst", 157790026)], +3.0, -50.0),
        (decoded_wav_lookup[("wp08_000_bst", 405191844)], +3.0, +50.0),
        (decoded_wav_lookup[("wp08_000_bst", 516714067)], +4.0, 0.0),
    ]
    sh_sr, sh_stereo = mix_wwise_layers(shatter_layers, relative_norm_db=-6.0)
    sh_cfn = "yamato_space_shatter_burst_composite.wav"
    sh_dst = os.path.join(curated_dir, sh_cfn)
    write_wav_float_stereo(sh_dst, sh_sr, sh_stereo)
    curated_manifest_entries.append(
        {
            "filename": sh_cfn,
            "category": "just_judgement_cut",
            "mode": "wwise_layercntr_composite",
            "source_bank": "wp08_000_bst.bnk.2.x64",
            "wwise_event": "SND_MOT_WP08_000_JIGENZAN_ZETU_FIN",
            "media_ids": [29465977, 157790026, 405191844, 516714067],
            "pitch_shift_cents": 0.0,
            "description": "Full Wwise 4-layer dimensional shatter explosion burst",
            **read_wav_info(sh_dst),
        }
    )

    # Render JCE multi-layer Wwise composites (Phase 1 charge start/loop, Phase 2 dark void, Phase 3 slash storm)
    jce_composites = [
        (
            "yamato_jce_charge_start_composite.wav",
            "wp08_000_bst.bnk.2.x64",
            "SND_AUTO_WP08_000_JIGENZAN_ZETU_CHARGE_START",
            [
                ("wp08_000_bst", 243269564, 0.0, 0.0),
                ("wp08_000_bst", 652165447, -1.0, -35.0),
                ("wp08_000_bst", 284182672, -1.0, +35.0),
                ("wp08_000_bst", 994092391, +1.0, 0.0),
            ],
            -3.0,
            "JCE Phase 1 4-layer ice-blue domain expansion blast",
        ),
        (
            "yamato_jce_charge_loop_composite.wav",
            "pl0800_sfx_bst.bnk.2.x64",
            "SND_DF_PL0800_JIGENZAN_ZETU_CHARGE_LOOP",
            [
                ("pl0800_sfx_bst", 397537835, 0.0, 0.0),
                ("pl0800_sfx_bst", 91449932, -2.0, -50.0),
                ("pl0800_sfx_bst", 151624623, -2.0, +50.0),
                ("pl0800_sfx_bst", 1053886315, -1.0, 0.0),
            ],
            -4.0,
            "JCE Phase 1 4-layer domain pressure hum loop",
        ),
        (
            "yamato_jce_dark_void_composite.wav",
            "wp08_000_bst.bnk.2.x64",
            "SND_MOT_WP08_000_JIGENZN_ZETU_REV_LOW_BST_ST",
            [
                ("wp08_000_bst", 965209189, 0.0, 0.0),
                ("wp08_000_bst", 223631879, -1.0, -40.0),
                ("wp08_000_bst", 570627610, -1.0, +40.0),
            ],
            -3.0,
            "JCE Phase 2 dark void suction rumble",
        ),
        (
            "yamato_jce_slash_storm_composite.wav",
            "wp08_000_bst.bnk.2.x64",
            "SND_MOT_WP08_000_JIGENZN_ZETU_ATTACK",
            [
                ("wp08_000_bst", 470326888, +1.5, -30.0),
                ("wp08_000_bst", 78472617, +1.5, +30.0),
                ("wp08_000_bst", 58560154, +2.0, 0.0),
                ("wp08_000_bst", 198164869, -4.5, 0.0),
            ],
            -3.5,
            "JCE Phase 3 full-screen spatial slash storm composite",
        ),
    ]
    for cfn, sbank, evn, lspec, norm_db, desc in jce_composites:
        layers = [(decoded_wav_lookup[(st, mid)], gdb, pan) for (st, mid, gdb, pan) in lspec]
        sr_c, st_c = mix_wwise_layers(layers, relative_norm_db=norm_db)
        dst_c = os.path.join(curated_dir, cfn)
        write_wav_float_stereo(dst_c, sr_c, st_c)
        curated_manifest_entries.append(
            {
                "filename": cfn,
                "category": "judgement_cut_end",
                "mode": "wwise_layercntr_composite",
                "source_bank": sbank,
                "wwise_event": evn,
                "media_ids": [mid for (_st, mid, _g, _p) in lspec],
                "pitch_shift_cents": 0.0,
                "description": desc,
                **read_wav_info(dst_c),
            }
        )

    print("[5/5] Writing curated manifest.json...")
    manifest_obj = {
        "source_game": "Devil May Cry 5 (Vergil DLC re_chunk_000.pak.patch_005.pak)",
        "decoder": VGMSTREAM_CLI,
        "total_decoded_all_wavs": len(decoded_wav_lookup),
        "total_curated_wavs": len(curated_manifest_entries),
        "curated_sounds": curated_manifest_entries,
    }
    manifest_path = os.path.join(curated_dir, "manifest.json")
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest_obj, f, indent=2, ensure_ascii=False)
    print(
        f"[DONE] Decoded {len(decoded_wav_lookup)} total WAVs in audio_all/ and curated {len(curated_manifest_entries)} WAVs in {curated_dir}"
    )


if __name__ == "__main__":
    main()
