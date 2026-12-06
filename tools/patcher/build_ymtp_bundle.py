#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""build_ymtp_bundle.py -- Construct the 8 single .ymtp (v2) container specs from
built mod payloads, pack them into dist/dmc5_yamato_assets.ymtp via yamato_patcher.exe,
and verify incremental coexistence + lossless uninstall in an isolated sandbox!

Strictly zero writes to G:\\SteamLibrary\\steamapps\\common\\Dying Light (read-only).
Strictly zero physical deletions (reuses or archives build outputs to workspace Trash/).
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path
from typing import Dict, List, Sequence, Tuple

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
WORKSPACE_ROOT = REPO_ROOT.parents[1]

for _sub in ("rp6", "fx", "scripts", "tex"):
    _p = str(REPO_ROOT / "tools" / _sub)
    if _p not in sys.path:
        sys.path.insert(0, _p)

import rpack  # noqa: E402
import fx_pack  # noqa: E402
import build_yamato_anims as anim_mod  # noqa: E402
import mp_mat  # noqa: E402


def quarantine_existing(path: Path) -> None:
    if not path.exists():
        return
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    trash_dir = WORKSPACE_ROOT / "Trash" / f"yamato-build-{stamp}"
    trash_dir.mkdir(parents=True, exist_ok=True)
    dst = trash_dir / path.name
    idx = 1
    while dst.exists():
        dst = trash_dir / f"{path.name}.{idx}"
        idx += 1
    shutil.move(str(path), str(dst))


def pack_u16_ascii(text: str) -> bytes:
    raw = text.encode("ascii")
    return struct.pack("<H", len(raw)) + raw


def wrap_single_ymtp(fmt_code: int, body: bytes) -> bytes:
    """Wrap raw spec body in a 120-byte YmtpSingleHeaderV2."""
    spec_sha = hashlib.sha256(body).digest()
    zero_sig = b"\x00" * 32
    hdr = struct.pack(
        "<4sHH32sQ32sQ32s",
        b"YMTP",
        2,
        fmt_code,
        spec_sha,
        0,
        zero_sig,
        0,
        zero_sig,
    )
    assert len(hdr) == 120
    return hdr + body


def build_added_logicals_spec(logicals: Sequence[Tuple[str, int, Sequence[Tuple[int, int, bytes]]]]) -> bytes:
    """Build Rp6PatchSpec with has_fx=0, has_anim=0, and added_logicals."""
    out = bytearray()
    out += struct.pack("<BB", 0, 0)  # has_fx=0, has_anim=0
    out += struct.pack("<I", len(logicals))
    for name, lg_bitfields, parts in logicals:
        out += pack_u16_ascii(name)
        out += struct.pack("<II", lg_bitfields, len(parts))
        for sec_type_id, mid8, raw_bytes in parts:
            z_data = zlib.compress(raw_bytes, 9)
            out += struct.pack("<BBII", sec_type_id, mid8, len(raw_bytes), len(z_data)) + z_data
    return wrap_single_ymtp(1, bytes(out))


def build_fx_only_spec(fx_records_raw: bytes) -> bytes:
    """Build Rp6PatchSpec with has_fx=1, has_anim=0, added_logicals=0."""
    parsed = fx_pack.parse_fx_blob(fx_records_raw)
    assert parsed.records and parsed.trailer == b"", "Expected trailer-free FX record append blob"
    sentinel = parsed.records[0].name
    z_fx = zlib.compress(fx_records_raw, 9)

    out = bytearray()
    out += struct.pack("<B", 1)  # has_fx=1
    out += pack_u16_ascii(sentinel)
    out += struct.pack("<II", len(fx_records_raw), len(z_fx)) + z_fx
    out += struct.pack("<B", 0)  # has_anim=0
    out += struct.pack("<I", 0)  # added_logicals=0
    return wrap_single_ymtp(1, bytes(out))


def split_anim_actions(d1: bytes) -> List[bytes]:
    _, num_actions = struct.unpack_from("<II", d1, 0)
    pos = 8
    acts: List[bytes] = []
    for _ in range(num_actions):
        start = pos
        ncalls = struct.unpack_from("<I", d1, pos)[0]
        pos += 4
        for _c in range(ncalls):
            pos = d1.index(b"\x00", pos) + 1
            nargs = struct.unpack_from("<I", d1, pos)[0]
            pos += 4
            for _a in range(nargs):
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
                    raise ValueError(f"Unsupported anim action arg tag: {tag!r}")
        acts.append(d1[start:pos])
    return acts


def build_one_anim_merge_entry(lname: str, o_d0: bytes, o_d1: bytes, n_d0: bytes, n_d1: bytes) -> bytes:
    so = anim_mod.parse_animscript(o_d0, o_d1)
    sn = anim_mod.parse_animscript(n_d0, n_d1)
    acts_o = split_anim_actions(o_d1)
    acts_n = split_anim_actions(n_d1)
    assert acts_n[: len(acts_o)] == acts_o, f"{lname}: existing vanilla actions mutated"

    orig_by_name = {t.name: t for t in so.tracks}
    added_tracks = [t for t in sn.tracks if t.name not in orig_by_name]
    assert added_tracks, f"{lname}: no added dmcyamato tracks"

    used_orig_act_indices: List[int] = []
    seen_orig = set()
    for t in added_tracks:
        ev_cnt = len(t.events) // 12
        for j in range(ev_cnt):
            _, _, aidx, _, _ = struct.unpack_from("<HHiHH", t.events, j * 12)
            if 0 <= aidx < len(acts_o) and aidx not in seen_orig:
                seen_orig.add(aidx)
                used_orig_act_indices.append(aidx)

    action_refs: List[Tuple[int, bytes]] = []
    orig_to_ref_slot: Dict[int, int] = {}
    for aidx in used_orig_act_indices:
        orig_to_ref_slot[aidx] = len(action_refs)
        action_refs.append((aidx, acts_o[aidx]))
    for new_aidx in range(len(acts_o), len(acts_n)):
        orig_to_ref_slot[new_aidx] = len(action_refs)
        action_refs.append((-1, acts_n[new_aidx]))

    out = bytearray()
    out += pack_u16_ascii(lname)
    out += struct.pack("<I", len(action_refs))
    for pref_idx, abytes in action_refs:
        out += struct.pack("<iI", pref_idx, len(abytes)) + abytes

    out += struct.pack("<I", len(added_tracks))
    for t in added_tracks:
        out += pack_u16_ascii(t.name)
        fields_zero = list(t.fields)
        fields_zero[0] = 0
        out += struct.pack(anim_mod.REC_FMT, *fields_zero)
        ev_cnt = len(t.events) // 12
        out += struct.pack("<I", ev_cnt)
        for j in range(ev_cnt):
            fx5, eid, aidx, p3, pad = struct.unpack_from("<HHiHH", t.events, j * 12)
            mapped_slot = orig_to_ref_slot[aidx] if aidx >= 0 else aidx
            out += struct.pack("<HHiHH", fx5, eid, mapped_slot, p3, pad)
        out += pack_u16_ascii(t.anm_name)
    return bytes(out)


def build_anims_spec(vanilla_anims_rpack: Path, anims_build_dir: Path) -> bytes:
    anim_raw = bytearray()
    logical_names = ("anims_player", "anims_player_man_all")
    anim_raw += struct.pack("<I", len(logical_names))
    with rpack.Rpack(str(vanilla_anims_rpack)) as ro:
        for lname in logical_names:
            li = ro.find_logical(lname)
            assert li is not None, f"Missing {lname} in {vanilla_anims_rpack}"
            p0_i, p1_i = ro.logical_part_indices(li)
            o_d0, o_d1 = ro.read_part(p0_i), ro.read_part(p1_i)
            n_d0 = (anims_build_dir / f"{lname}.0x42.bin").read_bytes()
            n_d1 = (anims_build_dir / f"{lname}.0x43.bin").read_bytes()
            anim_raw += build_one_anim_merge_entry(lname, o_d0, o_d1, n_d0, n_d1)

    z_anim = zlib.compress(bytes(anim_raw), 9)
    anm2_files = sorted(anims_build_dir.glob("m_fpp_dmc5_yamato_*.anm2"))
    anm2_stems = {af.stem for af in anm2_files}
    for req_anm in (
        "m_fpp_dmc5_yamato_idle",
        "m_fpp_dmc5_yamato_jc_peek",
        "m_fpp_dmc5_yamato_iaislash",
        "m_fpp_dmc5_yamato_dwattacks",
    ):
        assert req_anm in anm2_stems, f"Missing required ANM2 in {anims_build_dir}: {req_anm}"
    out = bytearray()
    out += struct.pack("<B", 0)  # has_fx=0
    out += struct.pack("<BII", 1, len(anim_raw), len(z_anim)) + z_anim
    out += struct.pack("<I", len(anm2_files))
    for af in anm2_files:
        raw_anm = af.read_bytes()
        z_anm = zlib.compress(raw_anm, 9)
        out += pack_u16_ascii(af.stem)
        out += struct.pack("<II", 0x1400001, 1)
        out += struct.pack("<BBII", 64, 0, len(raw_anm), len(z_anm)) + z_anm
    return wrap_single_ymtp(1, bytes(out))


def build_abdm_spec(vanilla_mp: Path, patched_mp: Path) -> bytes:
    orig_abdm = mp_mat.AbdmFile(str(vanilla_mp))
    pat_abdm = mp_mat.AbdmFile(str(patched_mp))
    orig_sh = {e[0] for e in orig_abdm.string_entries}
    orig_mh = {e[0] for e in orig_abdm.material_entries}

    ops: List[Tuple[int, int, int, bytes]] = []
    for h, off, l1, _ in pat_abdm.string_entries:
        if h not in orig_sh:
            s_bytes = pat_abdm.raw[off : off + l1]
            assert s_bytes.endswith(b"\x00")
            ops.append((off, 1, h, s_bytes))
    for h, off, l1, _ in pat_abdm.material_entries:
        if h not in orig_mh:
            m_bytes = pat_abdm.raw[off : off + l1]
            ops.append((off, 2, h, m_bytes))

    ops.sort(key=lambda x: x[0])
    assert ops, "No added ABDM materials/strings found"

    raw_ops = bytearray()
    raw_ops += struct.pack("<I", len(ops))
    for _off, op_code, h, payload in ops:
        raw_ops += struct.pack("<BII", op_code, h, len(payload)) + payload

    z_ops = zlib.compress(bytes(raw_ops), 9)
    body = struct.pack("<II", len(raw_ops), len(z_ops)) + z_ops
    return wrap_single_ymtp(2, body)


def load_mesh_5parts(folder: Path, prefix: str) -> List[Tuple[int, int, bytes]]:
    part_types = [
        (16, 0, "part00.bin"),
        (18, 0, "part01.bin"),
        (17, 0, "part02.bin"),
        (240, 0, "part03.bin"),
        (241, 0, "part04.bin"),
    ]
    return [(tid, mid8, (folder / f"{prefix}_{suf}").read_bytes()) for tid, mid8, suf in part_types]


def load_tex_3parts(folder: Path, tex_name: str) -> List[Tuple[int, int, bytes]]:
    return [
        (32, 0, (folder / f"{tex_name}.0x20.bin").read_bytes()),
        (33, 0, (folder / f"{tex_name}.0x21.bin").read_bytes()),
        (34, 1, (folder / f"{tex_name}.0x22.bin").read_bytes()),
    ]


def find_clean_vanilla(data_dir: Path, fname: str) -> Path:
    bk = data_dir / f"{fname}.backup-vanilla"
    if bk.is_file():
        return bk
    cur = data_dir / fname
    if cur.is_file():
        return cur
    raise FileNotFoundError(f"Could not locate {fname} in {data_dir}")


def sha256_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game-root", default=r"G:\SteamLibrary\steamapps\common\Dying Light")
    ap.add_argument("--out-bundle", default=str(REPO_ROOT / "dist" / "dmc5_yamato_assets.ymtp"))
    ap.add_argument("--run-sandbox-test", action="store_true")
    args = ap.parse_args()

    game_root = Path(args.game_root)
    data_dir = game_root / "DW" / "Data"
    build_dir = REPO_ROOT / "build"
    patcher_exe = REPO_ROOT / "dist" / "yamato_patcher.exe"
    assert patcher_exe.is_file(), f"Missing {patcher_exe}"

    single_dir = build_dir / "ymtp_single"
    single_dir.mkdir(parents=True, exist_ok=True)

    print("=== [1/3] Building 8 single YMTP v2 dynamic container specs ===")
    # 1. common_meshes_PC.rpack (Yamato world mesh + native 1P PBR scabbard + Tower rooftop shrine chair & sheathed Yamato)
    p_cm = single_dir / "common_meshes_PC.rpack.ymtp"
    p_cm.write_bytes(
        build_added_logicals_spec(
            [
                ("dmc5_yamato", 0x01100005, load_mesh_5parts(build_dir / "msh" / "low", "dmc5_yamato")),
                ("dmc5_yamato_scabbard", 0x01100005, load_mesh_5parts(build_dir / "msh" / "scabbard", "dmc5_yamato_scabbard")),
                ("dmc5_plastic_chair", 0x01100005, load_mesh_5parts(build_dir / "msh" / "shrine", "dmc5_plastic_chair")),
                ("dmc5_yamato_sheathed", 0x01100005, load_mesh_5parts(build_dir / "msh" / "shrine", "dmc5_yamato_sheathed")),
            ]
        )
    )

    # 2. weapons_PC.rpack (1P HQ mesh + 4 Yamato textures + 2 shrine chair textures + 3 FX textures)
    wp_tex_names = [
        "dmc5_yamato_dif",
        "dmc5_yamato_nrm",
        "dmc5_yamato_spc",
        "dmc5_yamato_ems",
        "dmc5_plastic_chair_dif",
        "dmc5_plastic_chair_nrm",
        "dmc5_fx_yamato_arc",
        "dmc5_fx_space_crack",
        "dmc5_fx_void_core",
    ]
    wp_logicals: List[Tuple[str, int, List[Tuple[int, int, bytes]]]] = [
        ("dmc5_yamato_hq", 0x01100005, load_mesh_5parts(build_dir / "msh" / "hq", "dmc5_yamato_hq")),
    ]
    for tn in wp_tex_names:
        wp_logicals.append((tn, 0x21200003, load_tex_3parts(build_dir / "tex" / "rpack_parts", tn)))
    p_wp = single_dir / "weapons_PC.rpack.ymtp"
    p_wp.write_bytes(build_added_logicals_spec(wp_logicals))

    # 3. optimized_dx11.mp
    p_mp = single_dir / "optimized_dx11.mp.ymtp"
    p_mp.write_bytes(
        build_abdm_spec(
            find_clean_vanilla(data_dir, "optimized_dx11.mp"),
            build_dir / "tex" / "optimized_dx11.mp",
        )
    )

    # 4. menu_shop_items_PC.rpack
    p_ui = single_dir / "menu_shop_items_PC.rpack.ymtp"
    p_ui.write_bytes(
        build_added_logicals_spec(
            [
                ("dmc5_yamato#default", 0x21200003, load_tex_3parts(build_dir / "ui" / "rpack_parts", "dmc5_yamato#default")),
            ]
        )
    )

    # 5. common_anims_PC.rpack
    p_an = single_dir / "common_anims_PC.rpack.ymtp"
    p_an.write_bytes(
        build_anims_spec(
            find_clean_vanilla(data_dir, "common_anims_PC.rpack"),
            build_dir / "anims",
        )
    )

    # 6, 7, 8. Map FX rpacks (slums, old_town, optional wasteland)
    fx_bytes = build_fx_only_spec((build_dir / "fx" / "dmc5_fx_records.bin").read_bytes())
    p_sl = single_dir / "slums_PC.rpack.ymtp"
    p_ot = single_dir / "old_town_PC.rpack.ymtp"
    p_wl = single_dir / "wasteland_PC.rpack.ymtp"
    p_sl.write_bytes(fx_bytes)
    p_ot.write_bytes(fx_bytes)
    p_wl.write_bytes(fx_bytes)

    targets = [
        (r"DW\Data\common_meshes_PC.rpack", p_cm),
        (r"DW\Data\weapons_PC.rpack", p_wp),
        (r"DW\Data\optimized_dx11.mp", p_mp),
        (r"DW\Data\menu_shop_items_PC.rpack", p_ui),
        (r"DW\Data\common_anims_PC.rpack", p_an),
        (r"DW\Data\slums_PC.rpack", p_sl),
        (r"DW\Data\old_town_PC.rpack", p_ot),
        (r"?DW_DLC17\Data\wasteland_PC.rpack", p_wl),
    ]
    for rel, sp in targets:
        print(f"  {sp.name:32s} -> {sp.stat().st_size / 1024:8.1f} KB  ({rel})")

    print("=== [2/3] Packing unified bundle dist/dmc5_yamato_assets.ymtp ===")
    out_bundle = Path(args.out_bundle)
    out_bundle.parent.mkdir(parents=True, exist_ok=True)
    cmd = [str(patcher_exe), "--pack-bundle", str(out_bundle)] + [f"{rel}={sp}" for rel, sp in targets]
    subprocess.run(cmd, check=True)

    print("=== [3/3] Read-only check against live game containers (including HF Blades coexistence) ===")
    for rel, sp in targets:
        clean_rel = rel.lstrip("?")
        live_p = game_root / clean_rel
        if not live_p.is_file():
            print(f"  [OPT-SKIP] {clean_rel} not present")
            continue
        res = subprocess.run([str(patcher_exe), "check", str(sp), str(live_p)], capture_output=True, text=True)
        print(f"  check {clean_rel:36s} -> rc={res.returncode} {res.stdout.strip()}")
        assert res.returncode in (0, 1, 2), f"Expected READY_BASE(1)/ALREADY_PATCHED(0)/UPGRADE(2) on {live_p}, got {res.returncode}: {res.stdout}"

    if args.run_sandbox_test:
        print("=== [SANDBOX] End-to-end incremental install + idempotent re-install + lossless uninstall ===")
        sb = build_dir / "test_sandbox_install"
        quarantine_existing(sb)
        (sb / "DW" / "Data").mkdir(parents=True, exist_ok=True)

        # Build a partial bundle with the 5 fast real containers (including active MGRR-patched files!)
        fast_targets = [
            (r"DW\Data\common_meshes_PC.rpack", p_cm),
            (r"DW\Data\optimized_dx11.mp", p_mp),
            (r"DW\Data\menu_shop_items_PC.rpack", p_ui),
            (r"DW\Data\common_anims_PC.rpack", p_an),
            (r"DW\Data\slums_PC.rpack", p_sl),
            (r"?DW_DLC17\Data\wasteland_PC.rpack", p_wl),  # intentionally absent in sandbox to test ?optional!
        ]
        sb_bundle = sb / "sandbox_bundle.ymtp"
        subprocess.run(
            [str(patcher_exe), "--pack-bundle", str(sb_bundle)] + [f"{r}={p}" for r, p in fast_targets],
            check=True,
        )

        orig_hashes: Dict[str, str] = {}
        for rel, _ in fast_targets:
            if rel.startswith("?"):
                continue
            pre_bk = game_root / f"{rel}.backup-pre-yamato"
            src = pre_bk if pre_bk.is_file() else (game_root / rel)
            dst = sb / rel
            shutil.copy2(src, dst)
            orig_hashes[rel] = sha256_file(dst)

        # 1) Install onto active MGRR-patched containers
        subprocess.run([str(patcher_exe), "--install", str(sb), str(sb_bundle)], check=True)

        # Verify both MGRR and Yamato coexist inside patched containers!
        with rpack.Rpack(str(sb / r"DW\Data\common_meshes_PC.rpack")) as rp:
            assert rp.find_logical("mgr_hf_murasama") is not None, "MGRR Murasama lost!"
            for mname in ("dmc5_yamato", "dmc5_yamato_scabbard", "dmc5_plastic_chair", "dmc5_yamato_sheathed"):
                mli = rp.find_logical(mname)
                assert mli is not None, f"Mesh {mname} missing!"
                e3 = rp.entries[rp.logical_part_indices(mli)[3]]
                assert (e3.data_offset % 160) == 0, (
                    f"{mname} Part3 (0xF0) data_offset={e3.data_offset} is not 160-byte aligned "
                    f"(%20={e3.data_offset % 20}, %32={e3.data_offset % 32})!"
                )
        with rpack.Rpack(str(sb / r"DW\Data\common_anims_PC.rpack")) as rp:
            assert rp.find_logical("m_fpp_dmc5_yamato_idle") is not None, "Yamato idle ANM2 missing!"
            assert rp.find_logical("m_fpp_dmc5_yamato_jc_peek") is not None, "Yamato jc_peek ANM2 missing!"
            assert rp.find_logical("m_fpp_dmc5_yamato_iaislash") is not None, "Yamato iaislash ANM2 missing!"
            li = rp.find_logical("anims_player")
            d0, d1 = rp.logical_parts(li)
            sc = anim_mod.parse_animscript(d0, d1)
            assert any("_mgrblade_" in t.name for t in sc.tracks), "MGRR anim tracks lost!"
            assert any("_dmcyamato_" in t.name for t in sc.tracks), "Yamato anim tracks missing!"
        with rpack.Rpack(str(sb / r"DW\Data\slums_PC.rpack")) as rp:
            _, fx_ei = fx_pack.find_fx_entry(rp)
            fxb = fx_pack.parse_fx_blob(rp.read_part(fx_ei))
            rnames = {r.name for r in fxb.records}
            assert any(n.startswith("mgr_") for n in rnames), "MGRR FX lost!"
            assert "dmc5_jc_just_seq.fx" in rnames or "dmc5_jc_just_seq" in rnames or any(n.startswith("dmc5_") for n in rnames), "Yamato FX missing!"

        # 2) Status & Idempotent Re-install -> rc=0 (ALREADY_PATCHED)
        st_rc = subprocess.run([str(patcher_exe), "--status", str(sb), str(sb_bundle)]).returncode
        assert st_rc == 0, f"Expected status rc=0 after install, got {st_rc}"
        subprocess.run([str(patcher_exe), "--install", str(sb), str(sb_bundle)], check=True)

        # 3) Uninstall -> bit-for-bit identical to pre-Yamato (MGRR-patched) state!
        subprocess.run([str(patcher_exe), "--uninstall", str(sb)], check=True)
        for rel, expected_sha in orig_hashes.items():
            got_sha = sha256_file(sb / rel)
            assert got_sha == expected_sha, f"SHA mismatch after uninstall on {rel}: {got_sha} != {expected_sha}"
            assert not (sb / f"{rel}.backup-pre-yamato").exists(), f"Leftover .backup-pre-yamato on {rel}"
        print("[SANDBOX PASS] 100% coexistence + idempotent re-install + bit-exact .backup-pre-yamato restore verified!")
        quarantine_existing(sb)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
