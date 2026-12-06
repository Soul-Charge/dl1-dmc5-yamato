#!/usr/bin/env python3
"""Read-only automated verifier for DL1 x DMC5 Yamato streamlined Iaido & JC/JJC preset runs.

Slices `dmc5_yamato.log` by each preset run's `[start_wall_time .. end_wall_time + tail_buffer]`
(clamped before the next run's start so adjacent presets never bleed into each other), or by
in-process `PresetStart:` / `PresetEnd:` markers, parses the structured combat log lines,
asserts all `expected` contracts from `jc_feel_presets.json` (plus global guards against
removed ComboA_2/3 / UpperSlash / VoidSlash / AerialRave / AerialCleave moves and any
aerial hover/lift impulses), and prints a PASS/FAIL table plus exact failure diagnostics.

Compatibility: Python 3.8+ (zero third-party dependencies, strictly read-only).
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Set, Tuple

# ---------------------------------------------------------------------------
# Log line regexes (matched 1:1 to tools/native/yamato_combat.cpp)
# ---------------------------------------------------------------------------

RE_LOG_LINE = re.compile(r"^\[(\d{2}):(\d{2}):(\d{2})\.(\d{3})\]\s+(.*)$")
RE_SESSION_HDR = re.compile(r"^=== DL1 x DMC5 Yamato & Mirage Blades Native Log")

RE_ATTACK = re.compile(
    r"^YamatoAttack:\s+move=(\S+)\s+step=(\d+)\s+onGnd=(\d+)\s+buffered=(\d+)\s+elapsed=([\-0-9.]+)ms"
)
RE_IGNORED_STARTUP = re.compile(
    r"^YamatoInput:\s+IGNORED_IN_STARTUP\s+move=(\S+)\s+elapsed=([\-0-9.]+)ms\s+\(<\s*reserve=([\-0-9.]+)ms\)"
)
RE_JUMP_PRECHARGE = re.compile(
    r"^YamatoInput:\s+JUMP_PRECHARGE\s+elapsed=([\-0-9.]+)ms\s+\(<=\s*([\-0-9.]+)ms\)"
)
RE_RELEASE = re.compile(
    r"^YamatoRelease:\s+move=(\S+)\s+onGnd=(\d+)\s+hold=([\-0-9.]+)ms\s+charge=([\-0-9.]+)ms\s+"
    r"elapsed=([\-0-9.]+)ms\s+verdict=(\S+)\s+chain=(\d+)"
)
RE_JC_FIRE = re.compile(
    r"^JC_Fire:\s+kind=(\S+)\s+onGnd=(\d+)\s+chain=(\d+)\s+drawAt=\+?([\-0-9.]+)ms\s+"
    r"shellAt=\+?([\-0-9.]+)ms\s+pulses=(\d+)"
)
RE_MOVE_DETAIL = re.compile(r"^Yamato move:\s+(\S+)(.*)$")
RE_KV_SLOT = re.compile(r"\bslot=(\d+)")
RE_KV_TARGET_DIST = re.compile(r"\btargetDist=([0-9.]+)m")
RE_AERIAL_LIFT_HINT = re.compile(
    r"(\blifts=\d+/\d+|AerialRave_\d+|AerialCleave|UpperSlash\s+hold-to-follow|air[_\s-]?hover|air[_\s-]?lift)",
    re.IGNORECASE,
)
RE_NOTO = re.compile(
    r"^Noto sheath click \((SHORT|FULL)\):\s+\+?([\-0-9.]+)\s+DT\s+->\s+([\-0-9.]+)/([\-0-9.]+)"
)
RE_PRESET_START = re.compile(r"^PresetStart:\s+(\S+)(.*)$")
RE_PRESET_END = re.compile(r"^PresetEnd:\s+(\S+)(.*)$")
RE_KV_EVENTS = re.compile(r"\bevents=(\d+)")
RE_KV_POSTWAIT = re.compile(r"\bpostWaitMs=([0-9.]+)")
RE_KV_ELAPSED = re.compile(r"\belapsedMs=([0-9.]+)")
RE_CRASH_HINT = re.compile(
    r"\b(SEH|EXCEPTION|ACCESS_VIOLATION|CRASH|FATAL)\b", re.IGNORECASE
)

# Streamlined spec hard guard: these legacy LMB moves must NEVER appear.
REMOVED_LEGACY_MOVES: Set[str] = {
    "ComboA_1",
    "ComboA_2",
    "ComboA_3",
    "UpperSlash",
    "VoidSlash",
    "AerialRave_1",
    "AerialRave_2",
    "AerialCleave",
}

MS_PER_DAY = 86400 * 1000


def parse_wall_time_ms(ts: str) -> int:
    m = re.match(r"^(\d{2}):(\d{2}):(\d{2})\.(\d{3})$", ts.strip())
    if not m:
        raise ValueError(f"Invalid wall time format (expected HH:MM:SS.mmm): {ts!r}")
    hh, mm, ss, ms = (int(x) for x in m.groups())
    return ((hh * 3600 + mm * 60 + ss) * 1000) + ms


def rel_delta_ms(ts_ms: int, ref_ms: int) -> int:
    """Signed delta (ts_ms - ref_ms) handling midnight wraparound within +-12h."""
    diff = ts_ms - ref_ms
    half_day = MS_PER_DAY // 2
    if diff < -half_day:
        diff += MS_PER_DAY
    elif diff > half_day:
        diff -= MS_PER_DAY
    return diff


# ---------------------------------------------------------------------------
# Loaders
# ---------------------------------------------------------------------------


def load_log_entries(log_path: Path, last_session_only: bool = True) -> List[Dict[str, Any]]:
    raw_lines = log_path.read_text(encoding="utf-8", errors="replace").splitlines()
    start_idx = 0
    if last_session_only:
        for i, line in enumerate(raw_lines):
            if RE_SESSION_HDR.search(line):
                start_idx = i

    entries: List[Dict[str, Any]] = []
    for line_no in range(start_idx, len(raw_lines)):
        line = raw_lines[line_no]
        m = RE_LOG_LINE.match(line)
        if not m:
            continue
        hh, mm, ss, ms, body = m.groups()
        t_ms = ((int(hh) * 3600 + int(mm) * 60 + int(ss)) * 1000) + int(ms)
        entries.append(
            {
                "line_no": line_no + 1,
                "wall_time": f"{hh}:{mm}:{ss}.{ms}",
                "t_ms": t_ms,
                "body": body,
                "raw": line,
            }
        )
    return entries


def extract_runs(obj: Any) -> List[Dict[str, Any]]:
    if isinstance(obj, list):
        out: List[Dict[str, Any]] = []
        for item in obj:
            out.extend(extract_runs(item))
        return out
    if isinstance(obj, dict):
        if isinstance(obj.get("runs"), list):
            return [r for r in obj["runs"] if isinstance(r, dict)]
        if "preset" in obj and ("events" in obj or "start_wall_time" in obj):
            return [obj]
    raise ValueError("Unsupported playback JSON structure (expected run dict, list of runs, or {'runs': [...]})")


def load_playback_runs(paths: List[Path]) -> List[Dict[str, Any]]:
    runs: List[Dict[str, Any]] = []
    for p in paths:
        data = json.loads(p.read_text(encoding="utf-8-sig"))
        runs.extend(extract_runs(data))
    return runs


def load_presets_map(presets_path: Path) -> Dict[str, Dict[str, Any]]:
    data = json.loads(presets_path.read_text(encoding="utf-8-sig"))
    if isinstance(data, dict) and isinstance(data.get("presets"), dict):
        return data["presets"]
    raise ValueError(f"{presets_path} must contain a top-level 'presets' object.")


# ---------------------------------------------------------------------------
# Log slicing & structured parsing
# ---------------------------------------------------------------------------


def slice_log_for_run(
    log_entries: List[Dict[str, Any]],
    start_wall: str,
    end_wall: str,
    *,
    lead_buffer_ms: int,
    tail_buffer_ms: int,
    next_start_wall: Optional[str] = None,
) -> Tuple[List[Dict[str, Any]], int, int]:
    s_ms = parse_wall_time_ms(start_wall)
    e_ms = parse_wall_time_ms(end_wall)
    dur_ms = max(0, rel_delta_ms(e_ms, s_ms))

    win_lo = -abs(lead_buffer_ms)
    win_hi = dur_ms + max(0, tail_buffer_ms)

    if next_start_wall is not None:
        ns_ms = parse_wall_time_ms(next_start_wall)
        gap_to_next = rel_delta_ms(ns_ms, s_ms)
        if gap_to_next > 0:
            # Clamp strictly before next preset starts (minus lead guard)
            clamp_hi = gap_to_next - max(50, abs(lead_buffer_ms))
            if clamp_hi >= dur_ms:
                win_hi = min(win_hi, clamp_hi)
            else:
                win_hi = min(win_hi, max(dur_ms, gap_to_next - 10))

    matched: List[Dict[str, Any]] = []
    for ent in log_entries:
        rel = rel_delta_ms(ent["t_ms"], s_ms)
        if win_lo <= rel <= win_hi:
            matched.append(ent)
    return matched, win_lo, win_hi


def slice_log_by_markers(
    log_entries: List[Dict[str, Any]],
) -> List[Dict[str, Any]]:
    """Slice log entries into blocks bounded by `PresetStart: <name>` .. `PresetEnd: <name>`."""
    blocks: List[Dict[str, Any]] = []
    cur: Optional[Dict[str, Any]] = None

    for ent in log_entries:
        body = ent["body"]
        ms = RE_PRESET_START.match(body)
        if ms:
            if cur is not None:
                cur["missing_end"] = True
                blocks.append(cur)
            name = ms.group(1)
            rest = ms.group(2)
            ev_m = RE_KV_EVENTS.search(rest)
            pw_m = RE_KV_POSTWAIT.search(rest)
            cur = {
                "preset": name,
                "start_wall_time": ent["wall_time"],
                "end_wall_time": None,
                "events_logged": int(ev_m.group(1)) if ev_m else None,
                "post_wait_ms": float(pw_m.group(1)) if pw_m else None,
                "elapsed_ms": None,
                "missing_end": False,
                "sliced": [ent],
            }
            continue

        me = RE_PRESET_END.match(body)
        if me:
            end_name = me.group(1)
            rest = me.group(2)
            el_m = RE_KV_ELAPSED.search(rest)
            if cur is not None and cur["preset"] == end_name:
                cur["sliced"].append(ent)
                cur["end_wall_time"] = ent["wall_time"]
                cur["elapsed_ms"] = float(el_m.group(1)) if el_m else None
                blocks.append(cur)
                cur = None
            elif cur is not None:
                # Mismatched PresetEnd closes previous incomplete block
                cur["missing_end"] = True
                cur["mismatched_end"] = end_name
                blocks.append(cur)
                cur = None
            continue

        if cur is not None:
            cur["sliced"].append(ent)

    if cur is not None:
        cur["missing_end"] = True
        blocks.append(cur)

    return blocks


def parse_sliced_events(sliced: List[Dict[str, Any]]) -> Dict[str, Any]:
    attacks: List[Dict[str, Any]] = []
    ignored_startups: List[Dict[str, Any]] = []
    jump_precharges: List[Dict[str, Any]] = []
    releases: List[Dict[str, Any]] = []
    jc_fires: List[Dict[str, Any]] = []
    move_details: List[Dict[str, Any]] = []
    aerial_lift_lines: List[str] = []
    notos: List[Dict[str, Any]] = []
    crash_lines: List[str] = []

    for ent in sliced:
        body = ent["body"]
        ln = ent["line_no"]
        wt = ent["wall_time"]

        if RE_CRASH_HINT.search(body):
            crash_lines.append(ent["raw"])

        if RE_AERIAL_LIFT_HINT.search(body):
            aerial_lift_lines.append(ent["raw"])

        m = RE_ATTACK.match(body)
        if m:
            attacks.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "move": m.group(1),
                    "step": int(m.group(2)),
                    "on_gnd": int(m.group(3)),
                    "buffered": int(m.group(4)),
                    "elapsed_ms": float(m.group(5)),
                }
            )
            continue

        m = RE_IGNORED_STARTUP.match(body)
        if m:
            ignored_startups.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "move": m.group(1),
                    "elapsed_ms": float(m.group(2)),
                    "reserve_ms": float(m.group(3)),
                }
            )
            continue

        m = RE_JUMP_PRECHARGE.match(body)
        if m:
            jump_precharges.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "elapsed_ms": float(m.group(1)),
                    "grace_ms": float(m.group(2)),
                }
            )
            continue

        m = RE_RELEASE.match(body)
        if m:
            releases.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "move": m.group(1),
                    "on_gnd": int(m.group(2)),
                    "hold_ms": float(m.group(3)),
                    "charge_ms": float(m.group(4)),
                    "elapsed_ms": float(m.group(5)),
                    "verdict": m.group(6),
                    "chain": int(m.group(7)),
                }
            )
            continue

        m = RE_JC_FIRE.match(body)
        if m:
            jc_fires.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "kind": m.group(1),
                    "on_gnd": int(m.group(2)),
                    "chain": int(m.group(3)),
                    "draw_ms": float(m.group(4)),
                    "shell_ms": float(m.group(5)),
                    "pulses": int(m.group(6)),
                }
            )
            continue

        m = RE_MOVE_DETAIL.match(body)
        if m:
            mv_name = m.group(1)
            rest = m.group(2)
            slot_m = RE_KV_SLOT.search(rest)
            dist_m = RE_KV_TARGET_DIST.search(rest)
            move_details.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "move": mv_name,
                    "slot": int(slot_m.group(1)) if slot_m else None,
                    "target_dist_m": float(dist_m.group(1)) if dist_m else None,
                    "raw": body,
                }
            )
            continue

        m = RE_NOTO.match(body)
        if m:
            notos.append(
                {
                    "line_no": ln,
                    "wall_time": wt,
                    "kind": m.group(1),
                    "dt_gain": float(m.group(2)),
                    "dt_after": float(m.group(3)),
                    "dt_max": float(m.group(4)),
                }
            )
            continue

    return {
        "attacks": attacks,
        "ignored_startups": ignored_startups,
        "jump_precharges": jump_precharges,
        "releases": releases,
        "jc_fires": jc_fires,
        "move_details": move_details,
        "aerial_lift_lines": aerial_lift_lines,
        "notos": notos,
        "crash_lines": crash_lines,
    }


# ---------------------------------------------------------------------------
# Contract assertion engine
# ---------------------------------------------------------------------------


def assert_single_run(
    run: Dict[str, Any],
    preset_def: Optional[Dict[str, Any]],
    sliced: List[Dict[str, Any]],
    *,
    max_drift_ms: float,
    mode: str = "walltime",
) -> Dict[str, Any]:
    preset_name = str(run.get("preset", "UNKNOWN"))
    parsed = parse_sliced_events(sliced)
    failures: List[str] = []

    # 1. Playback health & drift assertions
    drift: Optional[float] = None
    if mode == "walltime":
        if not run.get("ok", False):
            failures.append(f"playback ok=False (aborted={run.get('aborted')}, reason={run.get('abort_reason')})")
        if run.get("aborted", False):
            failures.append(f"playback aborted=True (reason={run.get('abort_reason')})")
        drift = float(run.get("max_abs_drift_ms", 0.0))
        if drift > max_drift_ms:
            failures.append(f"max_abs_drift_ms={drift:.4f}ms exceeds limit {max_drift_ms:.2f}ms")
    else:
        if run.get("missing_end", False):
            mm = run.get("mismatched_end")
            extra = f" (saw PresetEnd for {mm!r})" if mm else ""
            failures.append(f"incomplete preset block: missing PresetEnd for {preset_name!r}{extra}")

    if parsed["crash_lines"]:
        failures.append(f"crash/SEH indicator in log ({len(parsed['crash_lines'])} line(s))")

    # 2. Global streamlined combat invariants (no removed legacy moves ever)
    actual_moves = [a["move"] for a in parsed["attacks"]]
    actual_on_gnd = [a["on_gnd"] for a in parsed["attacks"]]
    actual_release_moves = [r["move"] for r in parsed["releases"]]
    actual_detail_moves = [d["move"] for d in parsed["move_details"]]
    actual_verdicts = [r["verdict"] for r in parsed["releases"]]
    actual_fires = parsed["jc_fires"]

    leaked_legacy = sorted(
        {m for m in (actual_moves + actual_release_moves + actual_detail_moves) if m in REMOVED_LEGACY_MOVES}
    )
    if leaked_legacy:
        failures.append(f"removed legacy move(s) observed in log: {leaked_legacy}")

    # 3. Expected contract assertions
    expected: Dict[str, Any] = {}
    if isinstance(preset_def, dict) and isinstance(preset_def.get("expected"), dict):
        expected = preset_def["expected"]
    elif isinstance(run.get("meta"), dict) and isinstance(run["meta"].get("expected"), dict):
        expected = run["meta"]["expected"]
    else:
        failures.append(f"no 'expected' contract found for preset {preset_name!r}")

    if "moves" in expected:
        exp_moves = list(expected["moves"])
        if actual_moves != exp_moves:
            failures.append(f"moves mismatch: expected={exp_moves}, actual={actual_moves}")

    if "attack_on_gnd" in expected:
        exp_gnd = [int(x) for x in expected["attack_on_gnd"]]
        if actual_on_gnd != exp_gnd:
            failures.append(f"attack onGnd mismatch: expected={exp_gnd}, actual={actual_on_gnd}")

    if "forbidden_moves" in expected:
        forb = set(expected["forbidden_moves"])
        hit_forb = sorted({m for m in (actual_moves + actual_detail_moves) if m in forb})
        if hit_forb:
            failures.append(f"forbidden move(s) observed: {hit_forb}")

    if "buffered_transitions" in expected:
        exp_buf = list(expected["buffered_transitions"])
        actual_buf = [a["move"] for a in parsed["attacks"] if a["buffered"] == 1]
        for mv in exp_buf:
            if mv not in actual_buf:
                failures.append(
                    f"expected buffered transition {mv!r} not observed (actual buffered={actual_buf})"
                )

    if "min_buffered_elapsed_ms" in expected:
        min_el = float(expected["min_buffered_elapsed_ms"])
        buf_attacks = [a for a in parsed["attacks"] if a["buffered"] == 1]
        if not buf_attacks:
            failures.append(f"min_buffered_elapsed_ms={min_el:.1f}ms check failed: no buffered attack observed")
        else:
            too_fast = [a["elapsed_ms"] for a in buf_attacks if a["elapsed_ms"] < min_el]
            if too_fast:
                failures.append(
                    f"buffered attack fired too fast (anti-spam cadence violation): elapsed={too_fast}ms < {min_el:.1f}ms"
                )

    if "ignored_in_startup_min" in expected:
        min_ign = int(expected["ignored_in_startup_min"])
        got_ign = len(parsed["ignored_startups"])
        if got_ign < min_ign:
            failures.append(
                f"IGNORED_IN_STARTUP count={got_ign} < expected minimum {min_ign}"
            )

    if "verdicts" in expected:
        exp_verdicts = list(expected["verdicts"])
        if actual_verdicts != exp_verdicts:
            failures.append(f"verdicts mismatch: expected={exp_verdicts}, actual={actual_verdicts}")

    if "jc_fire_count" in expected:
        exp_cnt = int(expected["jc_fire_count"])
        if len(actual_fires) != exp_cnt:
            failures.append(f"JC_Fire count mismatch: expected={exp_cnt}, actual={len(actual_fires)}")

    if "jc_fires" in expected:
        exp_fire_specs = list(expected["jc_fires"])
        if len(actual_fires) != len(exp_fire_specs):
            failures.append(
                f"JC_Fire list length mismatch: expected={len(exp_fire_specs)}, actual={len(actual_fires)}"
            )
        else:
            for idx, (exp_f, act_f) in enumerate(zip(exp_fire_specs, actual_fires)):
                if "kind_one_of" in exp_f:
                    allowed = list(exp_f["kind_one_of"])
                    if act_f.get("kind") not in allowed:
                        failures.append(
                            f"JC_Fire[{idx}].kind mismatch: expected one of {allowed!r}, actual={act_f.get('kind')!r}"
                        )
                for key in ("kind", "on_gnd", "chain", "pulses"):
                    if key in exp_f and act_f.get(key) != exp_f[key]:
                        failures.append(
                            f"JC_Fire[{idx}].{key} mismatch: expected={exp_f[key]!r}, actual={act_f.get(key)!r}"
                        )
                for key in ("draw_ms", "shell_ms"):
                    if key in exp_f:
                        diff = abs(float(act_f[key]) - float(exp_f[key]))
                        if diff > 0.25:
                            failures.append(
                                f"JC_Fire[{idx}].{key} mismatch: expected={exp_f[key]}, actual={act_f[key]} (diff={diff:.2f}ms)"
                            )

    if expected.get("noto_expected"):
        if not parsed["notos"]:
            failures.append("expected Noto sheath click log, but none observed in slice")

    if expected.get("jump_precharge_expected"):
        if not parsed["jump_precharges"]:
            failures.append("expected YamatoInput: JUMP_PRECHARGE log, but none observed in slice")

    if expected.get("no_aerial_hover_or_lift") and parsed["aerial_lift_lines"]:
        failures.append(
            f"unexpected aerial hover/lift log line(s) observed ({len(parsed['aerial_lift_lines'])} line(s))"
        )

    if "expected_wmc_slot" in expected:
        exp_slot = int(expected["expected_wmc_slot"])
        observed_slots = [d["slot"] for d in parsed["move_details"] if d["slot"] is not None]
        if not observed_slots:
            failures.append(f"expected WMC slot={exp_slot}, but no 'Yamato move: ... slot=N' line observed")
        elif any(s != exp_slot for s in observed_slots):
            failures.append(f"WMC slot mismatch: expected={exp_slot}, actual={observed_slots}")

    if "min_rapid_target_dist_m" in expected:
        min_dist = float(expected["min_rapid_target_dist_m"])
        rapid_dists = [
            d["target_dist_m"]
            for d in parsed["move_details"]
            if d["move"] == "RapidSlash" and d.get("target_dist_m") is not None
        ]
        if not rapid_dists:
            failures.append(
                f"expected RapidSlash targetDist>={min_dist:.1f}m log, but no 'targetDist=...m' observed"
            )
        elif any(dist < min_dist for dist in rapid_dists):
            failures.append(
                f"RapidSlash targetDist too short: actual={rapid_dists}m < min={min_dist:.1f}m"
            )

    if "post_max_attack_move" in expected:
        exp_mv = str(expected["post_max_attack_move"])
        exp_buf_flag = 1 if expected.get("post_max_attack_buffered", True) else 0
        max_fires = [f for f in actual_fires if "Max" in f["kind"]]
        if not max_fires:
            failures.append("post_max_attack check failed: no JJC_*_Max fire observed")
        else:
            max_line = max_fires[-1]["line_no"]
            post_attacks = [a for a in parsed["attacks"] if a["line_no"] > max_line]
            if not post_attacks:
                failures.append(
                    f"post_max_attack swallowed: no YamatoAttack after JJC_*_Max (line {max_line})"
                )
            else:
                first_post = post_attacks[0]
                if first_post["move"] != exp_mv:
                    failures.append(
                        f"post_max_attack move mismatch: expected={exp_mv!r}, actual={first_post['move']!r}"
                    )
                if expected.get("post_max_attack_buffered") is not None and first_post["buffered"] != exp_buf_flag:
                    failures.append(
                        f"post_max_attack buffered mismatch: expected={exp_buf_flag}, actual={first_post['buffered']}"
                    )

    move_slots_by_name: Dict[str, List[int]] = {}
    for det in parsed["move_details"]:
        if det["slot"] is not None:
            move_slots_by_name.setdefault(det["move"], []).append(det["slot"])

    return {
        "preset": preset_name,
        "mode": mode,
        "status": "PASS" if not failures else "FAIL",
        "max_abs_drift_ms": round(drift, 4) if drift is not None else None,
        "elapsed_ms": run.get("elapsed_ms"),
        "start_wall_time": run.get("start_wall_time"),
        "end_wall_time": run.get("end_wall_time"),
        "log_lines_in_slice": len(sliced),
        "observed": {
            "moves": actual_moves,
            "attack_on_gnd": actual_on_gnd,
            "buffered_moves": [a["move"] for a in parsed["attacks"] if a["buffered"] == 1],
            "ignored_startup_count": len(parsed["ignored_startups"]),
            "jump_precharge_count": len(parsed["jump_precharges"]),
            "verdicts": actual_verdicts,
            "jc_fires": [
                {
                    "kind": f["kind"],
                    "on_gnd": f["on_gnd"],
                    "chain": f["chain"],
                    "draw_ms": f["draw_ms"],
                    "shell_ms": f["shell_ms"],
                    "pulses": f["pulses"],
                }
                for f in actual_fires
            ],
            "move_slots": move_slots_by_name,
            "noto_count": len(parsed["notos"]),
            "aerial_lift_line_count": len(parsed["aerial_lift_lines"]),
        },
        "failures": failures,
        "sliced_log": [e["raw"] for e in sliced],
        "_expects_shared_rapid_slot": bool(expected.get("rapid_slash_shares_iai_slot", False)),
    }


def apply_suite_cross_checks(results: List[Dict[str, Any]]) -> None:
    """Enforce cross-preset invariants such as RapidSlash reusing the exact IaiSlash 1P WMC slot."""
    iai_slots: Set[int] = set()
    rapid_slots: Set[int] = set()
    for r in results:
        ms = r["observed"].get("move_slots", {})
        iai_slots.update(ms.get("IaiSlash", []))
        rapid_slots.update(ms.get("RapidSlash", []))

    for r in results:
        expects_shared = bool(r.pop("_expects_shared_rapid_slot", False))
        if not expects_shared:
            continue
        r_rapid = set(r["observed"].get("move_slots", {}).get("RapidSlash", []))
        if r_rapid and iai_slots and r_rapid != iai_slots:
            r["failures"].append(
                f"RapidSlash WMC slot(s) {sorted(r_rapid)} != IaiSlash WMC slot(s) {sorted(iai_slots)}"
            )
            r["status"] = "FAIL"


# ---------------------------------------------------------------------------
# Pretty table & CLI
# ---------------------------------------------------------------------------


def print_report(results: List[Dict[str, Any]], missing_presets: List[str], mode: str) -> None:
    passed = sum(1 for r in results if r["status"] == "PASS")
    total = len(results)
    print(f"=== Yamato Streamlined Preset Verification Summary [{mode}]: {passed}/{total} PASS (missing={len(missing_presets)}) ===")
    metric_hdr = "Drift" if mode == "walltime" else "Elapsed"
    hdr = f"{'Preset':<36} | {'Status':<4} | {metric_hdr:>9} | {'JC':>2} | {'Verdicts / Observed'}"
    print(hdr)
    print("-" * len(hdr))
    for r in results:
        obs = r["observed"]
        if mode == "walltime" and r.get("max_abs_drift_ms") is not None:
            metric = f"{r['max_abs_drift_ms']:>7.3f}ms"
        elif r.get("elapsed_ms") is not None:
            metric = f"{float(r['elapsed_ms']):>7.1f}ms"
        else:
            metric = f"{'N/A':>9}"
        summary_str = (
            f"verdicts={obs['verdicts']} moves={obs['moves']} gnd={obs['attack_on_gnd']} ign={obs['ignored_startup_count']}"
        )
        print(
            f"{r['preset']:<36} | {r['status']:<4} | {metric} | "
            f"{len(obs['jc_fires']):>2} | {summary_str}"
        )

    if missing_presets:
        print("\n[MISSING PRESETS NOT OBSERVED]:")
        for mp in missing_presets:
            print(f"  - {mp}")

    failed = [r for r in results if r["status"] != "PASS"]
    if failed:
        print("\n=== FAILURE DIAGNOSTICS & SLICED LOGS ===")
        for r in failed:
            metric_note = (
                f"drift={r['max_abs_drift_ms']:.4f}ms"
                if r.get("max_abs_drift_ms") is not None
                else f"elapsed={r.get('elapsed_ms')}ms"
            )
            print(
                f"\n[FAIL] {r['preset']} (window={r['start_wall_time']}..{r['end_wall_time']}, "
                f"{metric_note}, lines={r['log_lines_in_slice']})"
            )
            for reason in r["failures"]:
                print(f"  * {reason}")
            print("  --- Sliced dmc5_yamato.log ---")
            if r["sliced_log"]:
                for line in r["sliced_log"]:
                    print(f"    {line}")
            else:
                print("    <empty slice — verify log markers or start_wall_time match session>")


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Read-only automated verifier for Yamato streamlined Iaido & JC presets against dmc5_yamato.log."
    )
    p.add_argument(
        "--mode",
        choices=("auto", "markers", "walltime"),
        default="auto",
        help="Slicing mode: 'markers' (PresetStart/PresetEnd in log), 'walltime' (play_input_preset.py JSON), or 'auto' (default).",
    )
    p.add_argument(
        "--playback",
        nargs="+",
        default=None,
        help="One or more playback JSON files produced by play_input_preset.py (required for --mode walltime).",
    )
    p.add_argument(
        "--log",
        required=True,
        help="Path to dmc5_yamato.log.",
    )
    p.add_argument(
        "--presets",
        default=str(Path(__file__).resolve().parent / "jc_feel_presets.json"),
        help="Path to jc_feel_presets.json (default: sibling jc_feel_presets.json).",
    )
    p.add_argument(
        "--lead-buffer-ms",
        type=int,
        default=50,
        help="[walltime] Milliseconds before start_wall_time to include in slice (default: 50).",
    )
    p.add_argument(
        "--tail-buffer-ms",
        type=int,
        default=1500,
        help="[walltime] Milliseconds after end_wall_time to include in slice (default: 1500, clamped before next run).",
    )
    p.add_argument(
        "--max-drift-ms",
        type=float,
        default=2.0,
        help="[walltime] Maximum allowed live max_abs_drift_ms per preset (default: 2.0).",
    )
    p.add_argument(
        "--all-sessions",
        action="store_true",
        help="Search entire log file instead of only the latest session header.",
    )
    p.add_argument(
        "--require-all",
        action="store_true",
        help="Fail with non-zero exit code if any preset from jc_feel_presets.json is missing.",
    )
    p.add_argument(
        "--json-out",
        action="store_true",
        help="Output machine-readable JSON instead of human table.",
    )
    return p


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    mode = args.mode
    if mode == "auto":
        mode = "walltime" if args.playback else "markers"

    if mode == "walltime" and not args.playback:
        parser.error("--mode walltime requires --playback <json_file>...")
        return 2

    log_path = Path(args.log)
    presets_path = Path(args.presets)
    presets_map = load_presets_map(presets_path)
    log_entries = load_log_entries(log_path, last_session_only=not args.all_sessions)

    results: List[Dict[str, Any]] = []

    if mode == "markers":
        blocks = slice_log_by_markers(log_entries)
        for blk in blocks:
            pname = str(blk["preset"])
            res = assert_single_run(
                blk,
                presets_map.get(pname),
                blk["sliced"],
                max_drift_ms=args.max_drift_ms,
                mode="markers",
            )
            results.append(res)
    else:
        playback_paths = [Path(x) for x in args.playback]
        runs = load_playback_runs(playback_paths)
        indexed_runs = list(enumerate(runs))
        for i, (_, run) in enumerate(indexed_runs):
            pname = str(run.get("preset", "UNKNOWN"))
            sw = run.get("start_wall_time")
            ew = run.get("end_wall_time")
            next_sw: Optional[str] = None
            if i + 1 < len(indexed_runs):
                next_sw = indexed_runs[i + 1][1].get("start_wall_time")

            if sw and ew:
                sliced, _, _ = slice_log_for_run(
                    log_entries,
                    str(sw),
                    str(ew),
                    lead_buffer_ms=args.lead_buffer_ms,
                    tail_buffer_ms=args.tail_buffer_ms,
                    next_start_wall=str(next_sw) if next_sw else None,
                )
            else:
                sliced = []

            res = assert_single_run(
                run,
                presets_map.get(pname),
                sliced,
                max_drift_ms=args.max_drift_ms,
                mode="walltime",
            )
            if not sw or not ew:
                res["status"] = "FAIL"
                res["failures"].append("missing start_wall_time or end_wall_time in playback JSON")
            results.append(res)

    apply_suite_cross_checks(results)

    seen = {r["preset"] for r in results}
    missing = [k for k in presets_map.keys() if k not in seen]

    all_pass = (
        len(results) > 0
        and all(r["status"] == "PASS" for r in results)
        and (not args.require_all or not missing)
    )

    if args.json_out:
        payload = {
            "ok": all_pass,
            "mode": mode,
            "passed": sum(1 for r in results if r["status"] == "PASS"),
            "total": len(results),
            "missing_presets": missing,
            "results": results,
        }
        print(json.dumps(payload, ensure_ascii=False, indent=2))
    else:
        print_report(results, missing, mode)

    return 0 if all_pass else 1


if __name__ == "__main__":
    sys.exit(main())
