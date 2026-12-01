#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_coexist_pak.py - Build DMC5_Yamato.pak and DMC5_Yamato_text_{cn,en}.pak
with 100% idempotent, coexistence-safe structural script & texts.bin merging.

Supports two modes:
  1. Pure vanilla base (default): reads DW/Data0.pak + DW/DataCn.pak + DW/DataEn.pak
     to produce clean standalone dist/*.pak and dist/Data3_{cn,en}.pak.
  2. Multi-mod VFS overlay (--overlay-mods-ini): layers any active DLMM paks in
     mods/mods.ini (such as MGRR_HF_Blades.pak, BuyAmmo, ExpX5, etc.) on top of
     Data0/DataCn/DataEn before injecting DMC5_Yamato entries, ensuring zero
     conflict when DMC5_Yamato is mounted at the bottom (highest priority) of mods.ini!
"""

from __future__ import annotations

import argparse
import datetime
import json
import pathlib
import re
import shutil
import subprocess
import sys
import zipfile
from typing import Dict, List, Optional

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
WORKSPACE_ROOT = REPO_ROOT.parent.parent
sys.path.insert(0, str(SCRIPT_DIR))
import textsbin  # noqa: E402


def quarantine_dir(p: pathlib.Path) -> None:
    if not p.exists():
        return
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    td = WORKSPACE_ROOT / "Trash" / f"pak-build-{stamp}"
    td.mkdir(parents=True, exist_ok=True)
    dst = td / p.name
    idx = 1
    while dst.exists():
        dst = td / f"{p.name}.{idx}"
        idx += 1
    shutil.move(str(p), str(dst))


TARGET_SCRIPTS = [
    "data/default_player_setup.scr",
    "data/restclient.scr",
    "data/characters/animations/animscripts/playerblendparams.scr",
    "data/scripts/audio/audiodata.scr",
    "data/scripts/audio/snd_groups.scr",
    "data/scripts/inventory/inventory_special.scr",
    "data/scripts/inventory/validitemids.scr",
    "data/scripts/inventory/tricky_weapons.scr",
]


def detect_eol(text: str) -> str:
    return "\r\n" if "\r\n" in text else "\n"


def inject_default_player_setup(text: str) -> str:
    if 'Craftplan_DMC5_Yamato"' in text:
        return text
    eol = detect_eol(text)
    m = re.search(r"(sub\s+Items_Common\s*\(\s*\)\s*\{)", text)
    if not m:
        raise ValueError("default_player_setup.scr: could not find 'sub Items_Common(){'")
    ins = (
        f"{eol}\tItem(\"Craftplan_DMC5_Yamato\", 1);"
        f"{eol}\tItem(\"Craftplan_DMC5_Yamato_Resonance\", 1);"
    )
    pos = m.end()
    return text[:pos] + ins + text[pos:]


def inject_restclient(text: str) -> str:
    return re.sub(r"\bEnablePLS\s*\(\s*1\s*\)", "EnablePLS(0)", text)


def inject_playerblendparams(text: str) -> str:
    if '"DMCYamato"' in text:
        return text
    # Insert "DMCYamato" right after "Stick2Close" in every Weapon(...) list
    out, count = re.subn(
        r'("Stick2Close")',
        r'\1, "DMCYamato"',
        text,
    )
    if count == 0:
        raise ValueError('playerblendparams.scr: could not find "Stick2Close"')
    return out


def inject_audiodata(text: str) -> str:
    if 'LoadAudioBanks("dmc5_yamato")' in text:
        return text
    eol = detect_eol(text)
    # Insert right after LoadAudioBanks("all_in_maps_persistant") (or mgrr_hf_blades if present)
    lines = text.splitlines(keepends=True)
    out: List[str] = []
    inserted = 0
    for ln in lines:
        out.append(ln)
        if 'LoadAudioBanks("all_in_maps_persistant")' in ln:
            indent_m = re.match(r"^(\s*)", ln)
            indent = indent_m.group(1) if indent_m else "    "
            out.append(f'{indent}LoadAudioBanks("dmc5_yamato"){eol}')
            inserted += 1
    if inserted == 0:
        raise ValueError('audiodata.scr: could not find LoadAudioBanks("all_in_maps_persistant")')
    return "".join(out)


def inject_snd_groups(text: str) -> str:
    if 'dmc5_snd_groups.scr' in text:
        return text
    eol = detect_eol(text)
    stripped = text.rstrip("\r\n")
    return f'{stripped}{eol}!include("dmc5_snd_groups.scr"){eol}'


def inject_inventory_special(text: str, yamato_snippet: str) -> str:
    if 'Item("DMC5_Yamato"' in text:
        return text
    eol = detect_eol(text)
    norm_snippet = yamato_snippet.replace("\r\n", "\n").replace("\n", eol).strip("\r\n")
    anchor = 'DamageAndForceSpreadCurve(Color_White, "wpn_melee_damage_spread_white");'
    idx = text.find(anchor)
    if idx == -1:
        raise ValueError(f"inventory_special.scr: could not find anchor {anchor!r}")
    line_start = text.rfind("\n", 0, idx)
    insert_pos = 0 if line_start == -1 else line_start + 1
    return text[:insert_pos] + norm_snippet + eol + eol + text[insert_pos:]


def inject_validitemids(text: str) -> str:
    if '"DMC5_Yamato"' in text:
        return text
    eol = detect_eol(text)
    last_brace = text.rfind("}")
    if last_brace == -1:
        raise ValueError("validitemids.scr: missing closing brace")
    ins = (
        f'\tItem(3210, "DMC5_Yamato");{eol}'
        f'\tItem(3215, "Craftplan_DMC5_Yamato");{eol}'
        f'\tItem(3216, "Craftplan_DMC5_Yamato_Resonance");{eol}'
    )
    return text[:last_brace] + ins + text[last_brace:]


def inject_tricky_weapons(text: str) -> str:
    if 'Item("DMC5_Yamato")' in text:
        return text
    eol = detect_eol(text)
    last_brace = text.rfind("}")
    if last_brace == -1:
        raise ValueError("tricky_weapons.scr: missing closing brace")
    ins = (
        f"{eol}\t/////////////////////////////////////////////////////{eol}"
        f"\t//////////// DMC5 YAMATO (ASTRAL IDLE AURA) /////////{eol}"
        f"\t/////////////////////////////////////////////////////{eol}"
        f'\tItem("DMC5_Yamato"){eol}'
        f"\t{{{eol}"
        f'\t\tTrick("Hold"){eol}'
        f"\t\t{{{eol}"
        f'\t\t\tForcePostHitFx("dmc5_yamato_idle_aura_seq.fx");{eol}'
        f"\t\t}}{eol}"
        f"\t}}{eol}"
    )
    return text[:last_brace] + ins + text[last_brace:]


def parse_active_dlmm_paks(game_root: pathlib.Path) -> List[pathlib.Path]:
    """Return ordered list of prior DLMM pak files from mods/mods.ini (excluding DMC5_Yamato itself)."""
    mods_ini = game_root / "mods" / "mods.ini"
    if not mods_ini.is_file():
        return []
    paks: List[pathlib.Path] = []
    for raw_line in mods_ini.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if "=" in line and "DMC5_Yamato" not in line:
            _, rhs = line.split("=", 1)
            rel = rhs.strip().strip('"').replace("/", "\\")
            cand = game_root / rel
            if cand.is_file():
                paks.append(cand)
    return paks


def read_vfs_file(base_pak: pathlib.Path, overlay_paks: List[pathlib.Path], rel_path: str) -> bytes:
    """Read a file from base_pak, overridden by the last matching entry in overlay_paks."""
    key = rel_path.lower().replace("\\", "/")
    data: Optional[bytes] = None
    for pak in [base_pak] + overlay_paks:
        if not pak.is_file():
            continue
        with zipfile.ZipFile(pak, "r") as zf:
            for name in zf.namelist():
                if name.lower().replace("\\", "/") == key:
                    data = zf.read(name)
                    break
    if data is None:
        raise KeyError(f"{rel_path!r} not found in {base_pak}")
    return data


def build_all(game_root: pathlib.Path, out_build: pathlib.Path, overlay_mods_ini: bool) -> List[tuple]:
    base_pak = game_root / "DW" / "Data0.pak"
    if not base_pak.is_file():
        raise FileNotFoundError(f"Missing {base_pak}")

    overlay_paks = parse_active_dlmm_paks(game_root) if overlay_mods_ini else []
    if overlay_paks:
        print(f"  [VFS] Layering {len(overlay_paks)} active DLMM paks before injecting DMC5_Yamato:")
        for p in overlay_paks:
            print(f"        + {p.relative_to(game_root)}")

    pak_out = out_build / "pak"
    quarantine_dir(pak_out)
    pak_out.mkdir(parents=True, exist_ok=True)

    yamato_snippet = (REPO_ROOT / "patches" / "yamato_items_snippet.scr").read_text(encoding="utf-8")

    for rel in TARGET_SCRIPTS:
        raw = read_vfs_file(base_pak, overlay_paks, rel)
        text = raw.decode("latin-1")
        if rel.endswith("default_player_setup.scr"):
            patched = inject_default_player_setup(text)
        elif rel.endswith("restclient.scr"):
            patched = inject_restclient(text)
        elif rel.endswith("playerblendparams.scr"):
            patched = inject_playerblendparams(text)
        elif rel.endswith("audiodata.scr"):
            patched = inject_audiodata(text)
        elif rel.endswith("snd_groups.scr"):
            patched = inject_snd_groups(text)
        elif rel.endswith("inventory_special.scr"):
            patched = inject_inventory_special(text, yamato_snippet)
        elif rel.endswith("validitemids.scr"):
            patched = inject_validitemids(text)
        elif rel.endswith("tricky_weapons.scr"):
            patched = inject_tricky_weapons(text)
        else:
            raise ValueError(f"Unhandled script {rel}")

        out_bytes = patched.encode("latin-1")
        dst = pak_out / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(out_bytes)
        coexist_tag = " (+MGRR preserved)" if ("MGR_HF_Blade" in patched or "mgrr_hf_blades" in patched or "MGRBlade" in patched) else ""
        print(f"  [SCR] {rel:58s} OK ({len(out_bytes)} B){coexist_tag}")

    # Copy new_files (dmc5_snd_groups.scr)
    snd_src = REPO_ROOT / "patches" / "new_files" / "data" / "scripts" / "audio" / "dmc5_snd_groups.scr"
    snd_dst = pak_out / "data" / "scripts" / "audio" / "dmc5_snd_groups.scr"
    snd_dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(snd_src, snd_dst)
    print(f"  [NEW] {'data/scripts/audio/dmc5_snd_groups.scr':58s} OK ({snd_dst.stat().st_size} B)")

    # Build localization tables
    built_langs = []
    lang_specs = [
        ("cn", "DW/DataCn.pak", "patches/texts/newtexts_cn.json", "pak-text-cn"),
        ("en", "DW/DataEn.pak", "patches/texts/newtexts_en.json", "pak-text-en"),
    ]
    for lang, pak_rel, delta_rel, out_name in lang_specs:
        lang_pak = game_root / pak_rel
        if not lang_pak.is_file():
            continue
        # Only overlay text paks matching this language (or generic paks)
        lang_overlays = [
            p for p in overlay_paks
            if ("_text_" not in p.name.lower()) or (f"_text_{lang}" in p.name.lower())
        ]
        raw_bin = read_vfs_file(lang_pak, lang_overlays, "data/maps/common_texts_all.bin")
        delta_obj: Dict[str, str] = json.loads((REPO_ROOT / delta_rel).read_text(encoding="utf-8"))
        entries = textsbin.parse_bytes(raw_bin)
        merged = textsbin.upsert(entries, delta_obj)
        patched_bin = textsbin.serialize(merged)

        dst = out_build / out_name / "data" / "maps" / "common_texts_all.bin"
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(patched_bin)
        mgr_txt = " (+MGRR texts preserved)" if "MGR_HF_Blade_N" in merged else ""
        print(f"  [TXT] {lang.upper()}: {len(entries)} -> {len(merged)} entries ({len(patched_bin)} B){mgr_txt}")
        built_langs.append((lang, out_build / out_name))

    return built_langs


def pack_all(out_build: pathlib.Path, dist_dir: pathlib.Path, built_langs: List[tuple], prefix: str) -> None:
    make_pak = SCRIPT_DIR / "make_pak.py"
    verify_pak = SCRIPT_DIR / "verify_pak.py"
    dist_dir.mkdir(parents=True, exist_ok=True)

    main_pak = dist_dir / f"{prefix}.pak"
    subprocess.run([sys.executable, str(make_pak), str(out_build / "pak"), str(main_pak)], check=True)
    subprocess.run([sys.executable, str(verify_pak), str(main_pak)], check=True)

    for lang, folder in built_langs:
        tpak = dist_dir / f"{prefix}_text_{lang}.pak"
        subprocess.run([sys.executable, str(make_pak), str(folder), str(tpak)], check=True)
        subprocess.run([sys.executable, str(verify_pak), str(tpak)], check=True)

        # Also build combined standalone Data3_{lang}.pak for non-DLMM users when building vanilla base
        if prefix == "DMC5_Yamato":
            combo_dir = out_build / f"pak-combined-{lang}"
            quarantine_dir(combo_dir)
            shutil.copytree(out_build / "pak", combo_dir)
            src_bin = folder / "data" / "maps" / "common_texts_all.bin"
            dst_bin = combo_dir / "data" / "maps" / "common_texts_all.bin"
            dst_bin.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_bin, dst_bin)
            d3pak = dist_dir / f"Data3_{lang}.pak"
            subprocess.run([sys.executable, str(make_pak), str(combo_dir), str(d3pak)], check=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", required=True)
    ap.add_argument("--out-build", default=str(REPO_ROOT / "build"))
    ap.add_argument("--dist-dir", default=str(REPO_ROOT / "dist"))
    ap.add_argument("--overlay-mods-ini", action="store_true")
    ap.add_argument("--pack", action="store_true")
    ap.add_argument("--prefix", default="DMC5_Yamato")
    args = ap.parse_args()

    built_langs = build_all(
        pathlib.Path(args.game_root),
        pathlib.Path(args.out_build),
        args.overlay_mods_ini,
    )
    if args.pack:
        pack_all(pathlib.Path(args.out_build), pathlib.Path(args.dist_dir), built_langs, args.prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
