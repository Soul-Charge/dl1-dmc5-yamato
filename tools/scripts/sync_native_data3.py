#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""sync_native_data3.py -- Zero-race native VFS synchronizer for Dying Light 1.

Eliminates DLMM (dsound.dll) async startup race conditions by merging all
enabled `[PakMounts]` from `mods\\mods.ini` into native engine-mounted archives:
  1. All non-text script/UI/skill/loot entries (normalized to lowercase `/`,
     last-wins in `mods.ini` order, skipping `placeholder.file`) -> `DW\\Data3.pak`
  2. The winning Chinese localization `data/maps/common_texts_all.bin`
     (losslessly replacing ONLY that entry on top of vanilla `DW\\DataCn.pak`,
     because DL1 mounts `DataCn.pak` AFTER `Data3.pak` with the same PREPEND
     flag 0x109, so `DataCn.pak` shadows `Data3.pak` for `common_texts_all.bin`)
     -> `DW\\DataCn.pak`
  3. Sets `[General] EnableMod = 0` in `mods\\dlmm_config.ini` so DLMM no longer
     races or installs an extra DX11 Present hook (all `.pak` files stay untouched).

Safety invariants:
  - Never physically deletes any file or mod archive.
  - Never overwrites existing backups:
      DW\\Data3.pak            -> DW\\Data3.pak.backup-pre-yamato
      DW\\DataCn.pak           -> DW\\DataCn.pak.backup-vanilla
      mods\\dlmm_config.ini    -> mods\\dlmm_config.ini.backup-pre-native
  - Builds archives in memory first and runs full CRC + content self-checks
    before touching disk; after `--apply`, re-reads from disk and re-verifies.
  - `--restore` cleanly restores all 3 targets from their backups via copy.
  - Refuses `--apply` / `--restore` while `DyingLightGame.exe` is running.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path
from typing import Dict, List, Optional, Tuple


DEFAULT_GAME_ROOT = r"G:\SteamLibrary\steamapps\common\Dying Light"
CN_TEXT_REL = "data/maps/common_texts_all.bin"
DETERMINISTIC_DT = (2026, 12, 6, 0, 0, 0)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def is_game_running() -> bool:
    if os.name != "nt":
        return False
    try:
        r = subprocess.run(
            ["tasklist", "/FI", "IMAGENAME eq DyingLightGame.exe", "/NH"],
            capture_output=True,
            text=True,
            timeout=10,
        )
        return "dyinglightgame.exe" in (r.stdout or "").lower()
    except Exception:
        return False


def normalize_zip_path(name: str) -> str:
    return name.replace("\\", "/").lstrip("/").lower()


def parse_mods_ini(mods_ini: Path) -> Tuple[List[Tuple[str, str]], List[str]]:
    """Return (data3_mounts, skipped_other_targets) preserving exact order."""
    if not mods_ini.is_file():
        raise FileNotFoundError(f"mods.ini not found: {mods_ini}")

    in_pak_mounts = False
    data3_mounts: List[Tuple[str, str]] = []
    other_targets: List[str] = []

    raw_text = mods_ini.read_text(encoding="utf-8-sig")
    for lineno, raw_line in enumerate(raw_text.splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            in_pak_mounts = (line[1:-1].strip().lower() == "pakmounts")
            continue
        if not in_pak_mounts:
            continue
        if "=" not in line:
            raise ValueError(f"Malformed line {lineno} in {mods_ini}: {raw_line!r}")
        target, rel_pak = [part.strip() for part in line.split("=", 1)]
        if target.lower() == "data3.pak":
            data3_mounts.append((target, rel_pak))
        else:
            other_targets.append(f"{target} = {rel_pak}")
    return data3_mounts, other_targets


def resolve_pak_path(game_root: Path, rel_pak: str) -> Path:
    p = Path(rel_pak)
    return p if p.is_absolute() else (game_root / p)


def collect_merged_entries(
    game_root: Path,
    base_data3_pak: Path,
    mounts: List[Tuple[str, str]],
) -> Tuple[Dict[str, Tuple[bytes, str]], Optional[Tuple[bytes, str]], List[str]]:
    """Merge non-placeholder base Data3 entries + all [PakMounts] in order.

    Returns:
      - script_entries: norm_path -> (payload_bytes, source_label)
      - cn_text_entry:  (payload_bytes, source_label) or None
      - notes:          human-readable merge log lines
    """
    script_entries: Dict[str, Tuple[bytes, str]] = {}
    cn_text_entry: Optional[Tuple[bytes, str]] = None
    notes: List[str] = []

    # Optional non-placeholder base layer from original Data3 backup/file
    if base_data3_pak.is_file():
        with zipfile.ZipFile(base_data3_pak, "r") as zf:
            base_added = 0
            for info in zf.infolist():
                if info.is_dir():
                    continue
                norm = normalize_zip_path(info.filename)
                if not norm or norm == "placeholder.file":
                    continue
                data = zf.read(info.filename)
                if norm == CN_TEXT_REL:
                    cn_text_entry = (data, base_data3_pak.name)
                else:
                    script_entries[norm] = (data, base_data3_pak.name)
                base_added += 1
            if base_added == 0:
                notes.append(f"Base {base_data3_pak.name}: empty/placeholder stub (0 real entries)")
            else:
                notes.append(f"Base {base_data3_pak.name}: carried forward {base_added} non-placeholder entries")

    for idx, (_target, rel_pak) in enumerate(mounts, start=1):
        pak_path = resolve_pak_path(game_root, rel_pak)
        if not pak_path.is_file():
            raise FileNotFoundError(f"Mounted pak #{idx} missing on disk: {pak_path}")

        added = 0
        overridden = 0
        with zipfile.ZipFile(pak_path, "r") as zf:
            bad = zf.testzip()
            if bad is not None:
                raise zipfile.BadZipFile(f"Corrupt entry {bad!r} in {pak_path}")
            for info in zf.infolist():
                if info.is_dir():
                    continue
                orig_name = info.filename
                norm = normalize_zip_path(orig_name)
                if not norm or norm == "placeholder.file":
                    continue
                if orig_name.replace("\\", "/").lstrip("/") != norm:
                    notes.append(f"  [NORM] [{idx}] {rel_pak}: {orig_name!r} -> {norm!r}")
                data = zf.read(orig_name)
                if norm == CN_TEXT_REL:
                    if cn_text_entry is not None:
                        overridden += 1
                    cn_text_entry = (data, rel_pak)
                    added += 1
                else:
                    if norm in script_entries:
                        overridden += 1
                    script_entries[norm] = (data, rel_pak)
                    added += 1
        notes.append(f"  [{idx:02d}] {rel_pak} ({pak_path.stat().st_size:,} B): +{added} entries ({overridden} overrides)")

    return script_entries, cn_text_entry, notes


def build_data3_zip_bytes(script_entries: Dict[str, Tuple[bytes, str]]) -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for norm_path in sorted(script_entries.keys()):
            data, _src = script_entries[norm_path]
            zi = zipfile.ZipInfo(norm_path, date_time=DETERMINISTIC_DT)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = 0o600 << 16
            zf.writestr(zi, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=6)
    return buf.getvalue()


def build_datacn_zip_bytes(vanilla_datacn: Path, cn_text_bytes: bytes) -> Tuple[bytes, int]:
    """Losslessly copy vanilla DataCn.pak, replacing ONLY data/maps/common_texts_all.bin."""
    buf = io.BytesIO()
    replaced = False
    entry_count = 0
    with zipfile.ZipFile(vanilla_datacn, "r") as src_zf, zipfile.ZipFile(buf, "w") as dst_zf:
        bad = src_zf.testzip()
        if bad is not None:
            raise zipfile.BadZipFile(f"Corrupt entry {bad!r} in vanilla {vanilla_datacn}")
        for info in src_zf.infolist():
            norm = normalize_zip_path(info.filename)
            entry_count += 1
            if not info.is_dir() and norm == CN_TEXT_REL:
                zi = zipfile.ZipInfo(CN_TEXT_REL, date_time=DETERMINISTIC_DT)
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = info.external_attr or (0o600 << 16)
                dst_zf.writestr(zi, cn_text_bytes, compress_type=zipfile.ZIP_DEFLATED, compresslevel=6)
                replaced = True
            else:
                payload = src_zf.read(info.filename)
                zi = zipfile.ZipInfo(info.filename, date_time=info.date_time)
                zi.compress_type = info.compress_type
                zi.external_attr = info.external_attr
                zi.create_system = info.create_system
                zi.flag_bits = info.flag_bits & ~0x08  # no data descriptor needed with writestr
                if info.compress_type == zipfile.ZIP_DEFLATED:
                    dst_zf.writestr(zi, payload, compress_type=zipfile.ZIP_DEFLATED, compresslevel=6)
                else:
                    dst_zf.writestr(zi, payload, compress_type=info.compress_type)
    if not replaced:
        raise RuntimeError(f"Expected {CN_TEXT_REL!r} inside {vanilla_datacn}, not found!")
    return buf.getvalue(), entry_count


def patch_dlmm_config_text(raw_bytes: bytes, enable_mod_value: str) -> bytes:
    """Set [General] EnableMod = <value> preserving comments, line endings, and UTF-8 without BOM."""
    has_bom = raw_bytes.startswith(b"\xef\xbb\xbf")
    text = raw_bytes[3:].decode("utf-8") if has_bom else raw_bytes.decode("utf-8")
    eol = "\r\n" if "\r\n" in text else "\n"
    trailing_nl = text.endswith("\n")
    lines = text.splitlines()

    in_general = False
    found_general = False
    replaced = False
    general_idx = -1
    out_lines: List[str] = []

    for idx, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            sec = stripped[1:-1].strip().lower()
            in_general = (sec == "general")
            if in_general:
                found_general = True
                general_idx = len(out_lines)
            out_lines.append(line)
            continue
        if in_general and not replaced and re.match(r"^\s*EnableMod\s*=", line, flags=re.IGNORECASE):
            m = re.match(r"^(\s*EnableMod\s*=\s*)([^#;\r\n]*?)(\s*(?:[#;].*)?)$", line, flags=re.IGNORECASE)
            if m:
                out_lines.append(f"{m.group(1)}{enable_mod_value}{m.group(3)}")
            else:
                out_lines.append(f"EnableMod = {enable_mod_value}")
            replaced = True
            continue
        out_lines.append(line)

    if not replaced:
        if found_general and general_idx >= 0:
            out_lines.insert(general_idx + 1, f"EnableMod = {enable_mod_value}")
        else:
            out_lines.insert(0, f"EnableMod = {enable_mod_value}")
            out_lines.insert(0, "[General]")

    result = eol.join(out_lines) + (eol if trailing_nl else "")
    return result.encode("utf-8")


def read_dlmm_enable_mod(raw_bytes: bytes) -> Optional[str]:
    text = raw_bytes.decode("utf-8-sig")
    in_general = False
    for line in text.splitlines():
        s = line.strip()
        if not s or s.startswith("#") or s.startswith(";"):
            continue
        if s.startswith("[") and s.endswith("]"):
            in_general = (s[1:-1].strip().lower() == "general")
            continue
        if in_general and "=" in s:
            k, v = [p.strip() for p in s.split("=", 1)]
            if k.lower() == "enablemod":
                return v.split("#", 1)[0].split(";", 1)[0].strip()
    return None


def verify_data3_archive(
    zip_source,
    expected_entries: Dict[str, Tuple[bytes, str]],
    mounted_pak_names_lower: List[str],
) -> None:
    with zipfile.ZipFile(zip_source, "r") as zf:
        bad = zf.testzip()
        if bad is not None:
            raise AssertionError(f"Data3.pak ZIP CRC failed on entry: {bad}")

        names = zf.namelist()
        if len(names) != len(expected_entries):
            raise AssertionError(f"Data3.pak entry count mismatch: got {len(names)}, expected {len(expected_entries)}")

        for n in names:
            if n != n.lower() or "\\" in n or n.startswith("/") or n.endswith("/"):
                raise AssertionError(f"Data3.pak non-normalized entry path: {n!r}")
            if n == "placeholder.file":
                raise AssertionError("Data3.pak must not contain placeholder.file")
            if n == CN_TEXT_REL:
                raise AssertionError("Data3.pak must not contain common_texts_all.bin (belongs in DataCn.pak)")
            actual_bytes = zf.read(n)
            exp_bytes = expected_entries[n][0]
            if actual_bytes != exp_bytes:
                raise AssertionError(f"Data3.pak payload mismatch for {n}")

        has_yamato = any("dmc5_yamato.pak" in p for p in mounted_pak_names_lower)
        has_mgrr = any("mgrr_hf_blades.pak" in p for p in mounted_pak_names_lower)

        if has_yamato:
            for req in (
                "data/scripts/audio/dmc5_snd_groups.scr",
                "data/scripts/inventory/inventory_special.scr",
                "data/scripts/inventory/validitemids.scr",
                "data/restclient.scr",
            ):
                if req not in names:
                    raise AssertionError(f"Data3.pak missing required Yamato file: {req}")
            inv_sp = zf.read("data/scripts/inventory/inventory_special.scr").decode("utf-8", errors="replace")
            val_id = zf.read("data/scripts/inventory/validitemids.scr").decode("utf-8", errors="replace")
            rc_scr = zf.read("data/restclient.scr").decode("utf-8", errors="replace")
            if "DMC5_Yamato" not in inv_sp or "DMC5_Yamato" not in val_id:
                raise AssertionError("Data3.pak missing DMC5_Yamato in inventory_special.scr / validitemids.scr")
            if "EnablePLS(0)" not in rc_scr:
                raise AssertionError("Data3.pak restclient.scr missing EnablePLS(0)")

        if has_mgrr:
            for req in (
                "data/scripts/audio/mgrr_snd_groups.scr",
                "data/scripts/inventory/tricky_weapons.scr",
            ):
                if req not in names:
                    raise AssertionError(f"Data3.pak missing required MGRR file: {req}")
            inv_sp = zf.read("data/scripts/inventory/inventory_special.scr").decode("utf-8", errors="replace")
            val_id = zf.read("data/scripts/inventory/validitemids.scr").decode("utf-8", errors="replace")
            for item_id in ("MGR_HF_Blade", "MGR_HF_Murasama"):
                if item_id not in inv_sp or item_id not in val_id:
                    raise AssertionError(f"Data3.pak missing {item_id} in inventory_special.scr / validitemids.scr")


def verify_datacn_archive(
    zip_source,
    vanilla_datacn: Path,
    expected_cn_text: bytes,
    mounted_pak_names_lower: List[str],
) -> None:
    with zipfile.ZipFile(vanilla_datacn, "r") as vzf, zipfile.ZipFile(zip_source, "r") as nzf:
        bad = nzf.testzip()
        if bad is not None:
            raise AssertionError(f"DataCn.pak ZIP CRC failed on entry: {bad}")

        v_infos = vzf.infolist()
        n_infos = nzf.infolist()
        if len(v_infos) != len(n_infos):
            raise AssertionError(f"DataCn.pak entry count mismatch: got {len(n_infos)}, vanilla {len(v_infos)}")

        checked_cn_text = False
        for vi, ni in zip(v_infos, n_infos):
            vnorm = normalize_zip_path(vi.filename)
            nnorm = normalize_zip_path(ni.filename)
            if vnorm != nnorm:
                raise AssertionError(f"DataCn.pak entry order/name changed: {vi.filename!r} -> {ni.filename!r}")
            if not vi.is_dir() and vnorm == CN_TEXT_REL:
                actual = nzf.read(ni.filename)
                if actual != expected_cn_text:
                    raise AssertionError("DataCn.pak common_texts_all.bin byte mismatch against winning source pak")
                if any("dmc5_yamato" in p for p in mounted_pak_names_lower) and b"DMC5_Yamato" not in actual:
                    raise AssertionError("DataCn.pak common_texts_all.bin missing DMC5_Yamato localization keys")
                if any("mgrr_hf_blades" in p for p in mounted_pak_names_lower):
                    for key in (b"MGR_HF_Blade", b"MGR_HF_Murasama"):
                        if key not in actual:
                            raise AssertionError(f"DataCn.pak common_texts_all.bin missing {key.decode()} keys")
                checked_cn_text = True
            else:
                if vzf.read(vi.filename) != nzf.read(ni.filename):
                    raise AssertionError(f"DataCn.pak non-text entry altered unexpectedly: {vi.filename!r}")
        if not checked_cn_text:
            raise AssertionError("DataCn.pak verification did not encounter common_texts_all.bin")


def ensure_backup_no_overwrite(src: Path, dst: Path, apply: bool) -> str:
    if dst.exists():
        return f"[KEEP EXISTING BACKUP] {dst} ({dst.stat().st_size:,} B, sha256={sha256_file(dst)[:16]})"
    if not src.is_file():
        raise FileNotFoundError(f"Cannot create backup, source missing: {src}")
    if apply:
        shutil.copy2(src, dst)
        return f"[CREATED BACKUP] {dst} ({dst.stat().st_size:,} B, sha256={sha256_file(dst)[:16]})"
    return f"[WOULD BACKUP] {src} -> {dst} ({src.stat().st_size:,} B)"


def run_sync(game_root: Path, apply: bool) -> int:
    dw_dir = game_root / "DW"
    mods_dir = game_root / "mods"
    mods_ini = mods_dir / "mods.ini"
    dlmm_cfg = mods_dir / "dlmm_config.ini"
    data3_pak = dw_dir / "Data3.pak"
    datacn_pak = dw_dir / "DataCn.pak"

    data3_bk = dw_dir / "Data3.pak.backup-pre-yamato"
    datacn_bk = dw_dir / "DataCn.pak.backup-vanilla"
    dlmm_bk = mods_dir / "dlmm_config.ini.backup-pre-native"

    mode_str = "APPLY" if apply else "DRY-RUN"
    print(f"=== sync_native_data3.py [{mode_str}] ===")
    print(f"GameRoot : {game_root}")

    if apply and is_game_running():
        print("[ERROR] DyingLightGame.exe is currently running! Close the game first.", file=sys.stderr)
        return 2

    mounts, other_targets = parse_mods_ini(mods_ini)
    if not mounts:
        print(f"[ERROR] No Data3.pak mounts found under [PakMounts] in {mods_ini}", file=sys.stderr)
        return 1

    print(f"Enabled Data3.pak mounts in mods.ini: {len(mounts)}")
    if other_targets:
        print(f"[WARN] Non-Data3.pak mounts left untouched: {other_targets}")

    # Always read original Data3 / vanilla DataCn from backup if it already exists (idempotent re-runs!)
    base_data3_src = data3_bk if data3_bk.is_file() else data3_pak
    vanilla_datacn_src = datacn_bk if datacn_bk.is_file() else datacn_pak
    if not vanilla_datacn_src.is_file():
        raise FileNotFoundError(f"Vanilla DataCn.pak not found: {vanilla_datacn_src}")

    script_entries, cn_text_entry, notes = collect_merged_entries(game_root, base_data3_src, mounts)
    for ln in notes:
        print(ln)

    print(f"\nMerged Data3.pak unique script/UI entries: {len(script_entries)}")
    for norm_path in sorted(script_entries.keys()):
        payload, src_label = script_entries[norm_path]
        print(f"  - {norm_path:54s} {len(payload):8,d} B  <- {src_label}")

    mounted_lower = [rel.lower() for _, rel in mounts]

    # Build & verify in memory BEFORE touching any file on disk
    data3_bytes = build_data3_zip_bytes(script_entries)
    verify_data3_archive(io.BytesIO(data3_bytes), script_entries, mounted_lower)
    print(
        f"\n[MEM-CHECK PASS] Data3.pak: {len(script_entries)} entries, "
        f"{len(data3_bytes):,} B, sha256={sha256_bytes(data3_bytes)}"
    )

    datacn_bytes: Optional[bytes] = None
    datacn_entries = 0
    if cn_text_entry is not None:
        cn_bytes, cn_src = cn_text_entry
        print(f"\nWinning CN localization: {CN_TEXT_REL} ({len(cn_bytes):,} B, sha256={sha256_bytes(cn_bytes)[:16]}) <- {cn_src}")
        datacn_bytes, datacn_entries = build_datacn_zip_bytes(vanilla_datacn_src, cn_bytes)
        verify_datacn_archive(io.BytesIO(datacn_bytes), vanilla_datacn_src, cn_bytes, mounted_lower)
        print(
            f"[MEM-CHECK PASS] DataCn.pak: {datacn_entries} entries (all non-text entries bit-exact to vanilla), "
            f"{len(datacn_bytes):,} B, sha256={sha256_bytes(datacn_bytes)}"
        )
    else:
        print("\n[INFO] No data/maps/common_texts_all.bin in [PakMounts]; DW\\DataCn.pak will not be modified.")

    dlmm_new_bytes: Optional[bytes] = None
    if dlmm_cfg.is_file():
        dlmm_orig_bytes = dlmm_cfg.read_bytes()
        cur_val = read_dlmm_enable_mod(dlmm_orig_bytes)
        dlmm_new_bytes = patch_dlmm_config_text(dlmm_orig_bytes, "0")
        new_val = read_dlmm_enable_mod(dlmm_new_bytes)
        if new_val != "0":
            raise AssertionError(f"Failed to set EnableMod=0 in dlmm_config.ini (got {new_val!r})")
        print(f"\n[MEM-CHECK PASS] dlmm_config.ini: EnableMod {cur_val!r} -> {new_val!r}")
    else:
        print(f"\n[WARN] {dlmm_cfg} not found; skipping EnableMod update.")

    # Backup plan / execution
    print("\nBackups:")
    print("  " + ensure_backup_no_overwrite(data3_pak, data3_bk, apply=apply))
    if datacn_bytes is not None:
        print("  " + ensure_backup_no_overwrite(datacn_pak, datacn_bk, apply=apply))
    if dlmm_new_bytes is not None:
        print("  " + ensure_backup_no_overwrite(dlmm_cfg, dlmm_bk, apply=apply))

    if not apply:
        print("\n[DRY-RUN PASS] Zero files modified on disk. Re-run with --apply to commit changes.")
        return 0

    # Write verified payloads to disk
    data3_pak.write_bytes(data3_bytes)
    if datacn_bytes is not None:
        datacn_pak.write_bytes(datacn_bytes)
    if dlmm_new_bytes is not None:
        dlmm_cfg.write_bytes(dlmm_new_bytes)

    # Post-write disk re-verification
    verify_data3_archive(data3_pak, script_entries, mounted_lower)
    if datacn_bytes is not None and cn_text_entry is not None:
        verify_datacn_archive(datacn_pak, datacn_bk, cn_text_entry[0], mounted_lower)
    if dlmm_new_bytes is not None:
        disk_val = read_dlmm_enable_mod(dlmm_cfg.read_bytes())
        if disk_val != "0":
            raise AssertionError(f"Post-write disk dlmm_config.ini EnableMod mismatch: {disk_val!r}")

    print("\n[APPLY + DISK VERIFY PASS]")
    print(f"  DW\\Data3.pak      : {data3_pak.stat().st_size:,} B | sha256={sha256_file(data3_pak)}")
    if datacn_bytes is not None:
        print(f"  DW\\DataCn.pak     : {datacn_pak.stat().st_size:,} B | sha256={sha256_file(datacn_pak)}")
    if dlmm_new_bytes is not None:
        print(f"  mods\\dlmm_config  : EnableMod = 0 | sha256={sha256_file(dlmm_cfg)}")
    return 0


def run_restore(game_root: Path) -> int:
    print("=== sync_native_data3.py [RESTORE] ===")
    print(f"GameRoot : {game_root}")

    if is_game_running():
        print("[ERROR] DyingLightGame.exe is currently running! Close the game first.", file=sys.stderr)
        return 2

    pairs = [
        (game_root / "DW" / "Data3.pak.backup-pre-yamato", game_root / "DW" / "Data3.pak"),
        (game_root / "DW" / "DataCn.pak.backup-vanilla", game_root / "DW" / "DataCn.pak"),
        (game_root / "mods" / "dlmm_config.ini.backup-pre-native", game_root / "mods" / "dlmm_config.ini"),
    ]
    missing = [bk for bk, _dst in pairs if not bk.is_file()]
    if missing:
        print("[ERROR] Missing required backup file(s), aborting restore cleanly:", file=sys.stderr)
        for m in missing:
            print(f"  - {m}", file=sys.stderr)
        return 1

    for bk, dst in pairs:
        shutil.copy2(bk, dst)
        bk_sha = sha256_file(bk)
        dst_sha = sha256_file(dst)
        if bk_sha != dst_sha:
            raise AssertionError(f"Restore hash mismatch for {dst}")
        print(f"  [RESTORED] {dst} <- {bk.name} ({dst.stat().st_size:,} B, sha256={dst_sha[:16]})")

    print("\n[RESTORE PASS] All 3 files restored bit-exact (backup files preserved, zero files deleted).")
    return 0


def main(argv: List[str]) -> int:
    ap = argparse.ArgumentParser(
        description="Synchronize DLMM mods.ini paks into native zero-race DW\\Data3.pak + DW\\DataCn.pak."
    )
    ap.add_argument(
        "--game-root",
        default=DEFAULT_GAME_ROOT,
        help=f"Dying Light game root directory (default: {DEFAULT_GAME_ROOT})",
    )
    grp = ap.add_mutually_exclusive_group()
    grp.add_argument("--dry-run", action="store_true", help="Simulate merge and run all checks without modifying disk (default)")
    grp.add_argument("--apply", action="store_true", help="Backup originals and write native Data3.pak, DataCn.pak, and EnableMod=0")
    grp.add_argument("--restore", action="store_true", help="Restore Data3.pak, DataCn.pak, and dlmm_config.ini from backups")
    args = ap.parse_args(argv)

    game_root = Path(args.game_root)
    if not game_root.is_dir():
        print(f"[ERROR] Game root directory does not exist: {game_root}", file=sys.stderr)
        return 1

    if args.restore:
        return run_restore(game_root)
    return run_sync(game_root, apply=bool(args.apply))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
