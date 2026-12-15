#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""make_release_bundle.py -- Assemble the standalone zero-dependency release folder
and ZIP archive for DL1 x DMC5 Vergil [Yamato & Mirage Blades].

Strictly zero physical deletions (reuses or moves stale outputs to a Trash/ folder).
Verifies UTF-8 BOM (EF BB BF) on all .ps1 scripts and pure ASCII (no BOM) on all .bat files.

Plan A+ (v0.6.4): the release carries the pure script pak DMC5_Yamato.pak ONLY.
The text-bearing packs (DMC5_Yamato_text_cn/en.pak, Data3_cn/en.pak) are
deliberately NOT packaged any more: the localization entries are injected in
place into the installed language packs by installer/lib_textsbin.ps1, so an
English client can never show hollow squares (U+25A1).
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import os
import shutil
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
WORKSPACE_ROOT = REPO_ROOT.parents[1]

# Pure script pak + native/audio/patch payloads. The deprecated text-bearing
# paks (DMC5_Yamato_text_cn.pak / DMC5_Yamato_text_en.pak / Data3_cn.pak /
# Data3_en.pak) are intentionally absent: they are not distributed any more.
REQUIRED_DIST_FILES = [
    "yamato_patcher.exe",
    "dmc5_yamato_assets.ymtp",
    "msacm32.dll",
    "dmc5_yamato.csb",
    "mirage_blade_gpu.bin",
    "yamato_vfx_gpu.bin",
    "DMC5_Yamato.pak",
]

# Files copied into installer/files/ from dist/.
DIST_FILES_TO_PACK = [
    "msacm32.dll",
    "dmc5_yamato.csb",
    "mirage_blade_gpu.bin",
    "yamato_vfx_gpu.bin",
    "DMC5_Yamato.pak",
]

# PowerShell scripts that must be UTF-8 with BOM (EF BB BF).
PS_SCRIPTS_TO_PACK = [
    "install.ps1",
    "uninstall.ps1",
    "configure_mod.ps1",
    "backup_saves.ps1",
    "lib_textsbin.ps1",
]

# Batch launchers that must stay pure ASCII without BOM.
BAT_FILES_TO_PACK = [
    "Install_Mod.bat",
    "Uninstall_Mod.bat",
    "Configure_Mod.bat",
    "Backup_Saves.bat",
]

VERSION_PLACEHOLDER = "__YAMATO_VERSION__"

# Directories that must never end up inside the release ZIP.
EXCLUDED_ZIP_DIR_NAMES = {"work"}


def _pick_trash_root() -> Path:
    """Prefer the workspace-wide Trash/, fall back to the repo-local one.

    The workspace-root Trash/ may live outside the writable sandbox; the
    repo-local Trash/ always does.
    """
    for candidate in (WORKSPACE_ROOT / "Trash", REPO_ROOT / "Trash"):
        try:
            candidate.mkdir(parents=True, exist_ok=True)
            probe = candidate / ".yamato-release-probe"
            probe.write_text("ok", encoding="utf-8")
            probe.unlink()
            return candidate
        except OSError:
            continue
    raise SystemExit("No writable Trash/ directory found for quarantining stale outputs.")


def quarantine_existing(path: Path) -> None:
    if not path.exists():
        return
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    trash_root = _pick_trash_root()
    trash_dir = trash_root / f"yamato-release-{stamp}"
    trash_dir.mkdir(parents=True, exist_ok=True)
    dst = trash_dir / path.name
    idx = 1
    while dst.exists():
        dst = trash_dir / f"{path.name}.{idx}"
        idx += 1
    shutil.move(str(path), str(dst))
    print(f"[QUARANTINE] {path} -> {dst}")


def write_utf8_bom(path: Path, text: str) -> None:
    """Write a .ps1 as UTF-8 with BOM (EF BB BF), Windows PowerShell 5.1 safe."""
    data = text.encode("utf-8-sig")
    path.write_bytes(data)
    assert path.read_bytes()[:3] == b"\xef\xbb\xbf", f"UTF-8 BOM invariant failed: {path}"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dist-dir", default=str(REPO_ROOT / "dist"))
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "release"))
    ap.add_argument("--version", default="0.6.4")
    args = ap.parse_args()

    dist_dir = Path(args.dist_dir)
    out_dir = Path(args.out_dir)
    tpl_dir = HERE / "templates"
    patches_src = REPO_ROOT / "patches"

    for fn in REQUIRED_DIST_FILES:
        fp = dist_dir / fn
        if not fp.is_file():
            raise SystemExit(f"Missing required dist artifact: {fp}")

    sfx_src = dist_dir / "sfx"
    wavs = sorted(sfx_src.glob("*.wav")) if sfx_src.is_dir() else []
    if len(wavs) < 28:
        raise SystemExit(f"Expected >= 28 Vergil WAVs in {sfx_src}, found {len(wavs)}")

    out_dir.mkdir(parents=True, exist_ok=True)
    stage_root = out_dir / f"DL1_DMC5_Yamato_v{args.version}"
    quarantine_existing(stage_root)

    inst_dir = stage_root / "installer"
    inst_patches = inst_dir / "patches"
    inst_files = inst_dir / "files"
    inst_sfx = inst_files / "sfx"
    inst_patches.mkdir(parents=True, exist_ok=True)
    inst_sfx.mkdir(parents=True, exist_ok=True)

    print("=== [1/3] Staging patcher, YMTP patches, native plugin, audio & dynamic VFS templates ===")
    shutil.copy2(dist_dir / "yamato_patcher.exe", inst_dir / "yamato_patcher.exe")
    shutil.copy2(dist_dir / "dmc5_yamato_assets.ymtp", inst_patches / "dmc5_yamato_assets.ymtp")
    single_dir = REPO_ROOT / "build" / "ymtp_single"
    for single_ymtp in sorted(single_dir.glob("*.ymtp")):
        shutil.copy2(single_ymtp, inst_patches / single_ymtp.name)

    for fn in DIST_FILES_TO_PACK:
        shutil.copy2(dist_dir / fn, inst_files / fn)

    for w in wavs:
        shutil.copy2(w, inst_sfx / w.name)

    # Copy raw script snippets & localization JSON deltas so install.ps1 can
    # dynamically merge ANY combination of active DLMM mods in mods/mods.ini
    # without Python, and so lib_textsbin.ps1 can inject the 6 text entries
    # into every installed language pack in place.
    shutil.copy2(patches_src / "yamato_items_snippet.scr", inst_files / "yamato_items_snippet.scr")
    shutil.copy2(
        patches_src / "new_files" / "data" / "scripts" / "audio" / "dmc5_snd_groups.scr",
        inst_files / "dmc5_snd_groups.scr",
    )
    shutil.copy2(patches_src / "texts" / "newtexts_cn.json", inst_files / "newtexts_cn.json")
    shutil.copy2(patches_src / "texts" / "newtexts_en.json", inst_files / "newtexts_en.json")

    print("=== [2/3] Copying installer entrypoints & verifying BOM / ASCII invariants ===")
    for bat in BAT_FILES_TO_PACK:
        src = tpl_dir / bat
        dst = stage_root / bat
        shutil.copy2(src, dst)
        raw = dst.read_bytes()
        assert not raw.startswith(b"\xef\xbb\xbf") and all(b < 128 for b in raw), f"ASCII invariant failed: {bat}"

    for ps in PS_SCRIPTS_TO_PACK:
        src = tpl_dir / ps
        dst = inst_dir / ps
        raw = src.read_bytes()
        assert raw[:3] == b"\xef\xbb\xbf", f"UTF-8 BOM invariant failed (template): {ps}"
        text = raw.decode("utf-8-sig")
        if ps == "install.ps1":
            # The version is baked in at packaging time (no hardcoded 0.3.0 left).
            if VERSION_PLACEHOLDER not in text:
                raise SystemExit(f"Version placeholder {VERSION_PLACEHOLDER} missing from {src}")
            text = text.replace(VERSION_PLACEHOLDER, args.version)
            if VERSION_PLACEHOLDER in text:
                raise SystemExit(f"Version placeholder {VERSION_PLACEHOLDER} not fully replaced in {src}")
        write_utf8_bom(dst, text)
        assert dst.read_bytes()[:3] == b"\xef\xbb\xbf", f"UTF-8 BOM invariant failed: {ps}"
        if ps == "install.ps1":
            packed = dst.read_bytes().decode("utf-8-sig")
            if args.version not in packed:
                raise SystemExit(f"Version {args.version} not found in the packed {dst}")
            if VERSION_PLACEHOLDER in packed:
                raise SystemExit(f"Version placeholder still present in the packed {dst}")

    shutil.copy2(tpl_dir / "README_INSTALL.txt", stage_root / "安装说明_README.txt")
    shutil.copy2(tpl_dir / "README_EN.txt", stage_root / "README_EN.txt")
    shutil.copy2(REPO_ROOT / "LICENSE", stage_root / "LICENSE.txt")

    # The installer/work/ staging folder must never ship inside the release.
    work_dir = inst_dir / "work"
    if work_dir.exists():
        quarantine_existing(work_dir)

    zip_name = f"DL1-DMC5-Yamato-v{args.version}.zip"
    zip_path = out_dir / zip_name
    quarantine_existing(zip_path)

    print(f"=== [3/3] Packing standalone archive {zip_name} ===")
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for root, dirs, files in os.walk(stage_root):
            dirs[:] = [d for d in dirs if d not in EXCLUDED_ZIP_DIR_NAMES]
            for fn in sorted(files):
                abs_p = Path(root) / fn
                rel_p = abs_p.relative_to(stage_root).as_posix()
                zf.write(abs_p, rel_p)

    zip_sz = zip_path.stat().st_size
    zip_sha = hashlib.sha256(zip_path.read_bytes()).hexdigest()
    print(f"[OK] Release folder : {stage_root}")
    print(f"[OK] Release ZIP    : {zip_path}")
    print(f"     Size           : {zip_sz:,} bytes ({zip_sz / 1024 / 1024:.2f} MB)")
    print(f"     SHA-256        : {zip_sha}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
