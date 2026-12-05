#!/usr/bin/env python3
"""Deterministic sub-millisecond Win32 input preset replayer for Dying Light 1.

Designed for 60fps frame-exact combat timing tests (e.g. 3-5 frame Just Judgement Cut
windows) where turn-by-turn agent dispatch jitter (130ms+) is unacceptable.

Compatibility: Python 3.8+ on Windows (zero third-party dependencies).
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import datetime
import json
import os
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

# ---------------------------------------------------------------------------
# Win32 API bindings & structures
# ---------------------------------------------------------------------------

if os.name != "nt":
    raise RuntimeError("play_input_preset.py requires Windows (Win32 SendInput/QPC).")

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
winmm = ctypes.WinDLL("winmm", use_last_error=True)

INPUT_MOUSE = 0
INPUT_KEYBOARD = 1

KEYEVENTF_EXTENDEDKEY = 0x0001
KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_SCANCODE = 0x0008

MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_RIGHTDOWN = 0x0008
MOUSEEVENTF_RIGHTUP = 0x0010
MOUSEEVENTF_MIDDLEDOWN = 0x0020
MOUSEEVENTF_MIDDLEUP = 0x0040

VK_F12 = 0x7B
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
THREAD_PRIORITY_HIGHEST = 2
THREAD_PRIORITY_ERROR_RETURN = 0x7FFFFFFF

ULONG_PTR = ctypes.c_uint64 if ctypes.sizeof(ctypes.c_void_p) == 8 else ctypes.c_uint32


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", wintypes.LONG),
        ("dy", wintypes.LONG),
        ("mouseData", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD),
        ("dwExtraInfo", ULONG_PTR),
    ]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ("wVk", wintypes.WORD),
        ("wScan", wintypes.WORD),
        ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD),
        ("dwExtraInfo", ULONG_PTR),
    ]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [
        ("uMsg", wintypes.DWORD),
        ("wParamL", wintypes.WORD),
        ("wParamH", wintypes.WORD),
    ]


class _INPUT_UNION(ctypes.Union):
    _fields_ = [
        ("mi", MOUSEINPUT),
        ("ki", KEYBDINPUT),
        ("hi", HARDWAREINPUT),
    ]


class INPUT(ctypes.Structure):
    _fields_ = [
        ("type", wintypes.DWORD),
        ("union", _INPUT_UNION),
    ]


user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(INPUT), ctypes.c_int]
user32.SendInput.restype = wintypes.UINT

user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = wintypes.HWND

user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetWindowThreadProcessId.restype = wintypes.DWORD

user32.GetAsyncKeyState.argtypes = [ctypes.c_int]
user32.GetAsyncKeyState.restype = ctypes.c_short

kernel32.QueryPerformanceFrequency.argtypes = [ctypes.POINTER(ctypes.c_int64)]
kernel32.QueryPerformanceFrequency.restype = wintypes.BOOL

kernel32.QueryPerformanceCounter.argtypes = [ctypes.POINTER(ctypes.c_int64)]
kernel32.QueryPerformanceCounter.restype = wintypes.BOOL

kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.OpenProcess.restype = wintypes.HANDLE

kernel32.QueryFullProcessImageNameW.argtypes = [
    wintypes.HANDLE,
    wintypes.DWORD,
    wintypes.LPWSTR,
    ctypes.POINTER(wintypes.DWORD),
]
kernel32.QueryFullProcessImageNameW.restype = wintypes.BOOL

kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL

kernel32.GetCurrentThread.argtypes = []
kernel32.GetCurrentThread.restype = wintypes.HANDLE

kernel32.GetThreadPriority.argtypes = [wintypes.HANDLE]
kernel32.GetThreadPriority.restype = ctypes.c_int

kernel32.SetThreadPriority.argtypes = [wintypes.HANDLE, ctypes.c_int]
kernel32.SetThreadPriority.restype = wintypes.BOOL

winmm.timeBeginPeriod.argtypes = [wintypes.UINT]
winmm.timeBeginPeriod.restype = wintypes.UINT

winmm.timeEndPeriod.argtypes = [wintypes.UINT]
winmm.timeEndPeriod.restype = wintypes.UINT

# IBM Set 1 hardware ScanCode table: canonical key -> (scancode, is_extended)
SCANCODE_MAP: Dict[str, Tuple[int, bool]] = {
    "esc": (0x01, False),
    "escape": (0x01, False),
    "1": (0x02, False),
    "2": (0x03, False),
    "3": (0x04, False),
    "4": (0x05, False),
    "5": (0x06, False),
    "6": (0x07, False),
    "7": (0x08, False),
    "8": (0x09, False),
    "9": (0x0A, False),
    "0": (0x0B, False),
    "minus": (0x0C, False),
    "-": (0x0C, False),
    "equals": (0x0D, False),
    "=": (0x0D, False),
    "backspace": (0x0E, False),
    "tab": (0x0F, False),
    "q": (0x10, False),
    "w": (0x11, False),
    "e": (0x12, False),
    "r": (0x13, False),
    "t": (0x14, False),
    "y": (0x15, False),
    "u": (0x16, False),
    "i": (0x17, False),
    "o": (0x18, False),
    "p": (0x19, False),
    "lbracket": (0x1A, False),
    "[": (0x1A, False),
    "rbracket": (0x1B, False),
    "]": (0x1B, False),
    "enter": (0x1C, False),
    "return": (0x1C, False),
    "ctrl": (0x1D, False),
    "lctrl": (0x1D, False),
    "a": (0x1E, False),
    "s": (0x1F, False),
    "d": (0x20, False),
    "f": (0x21, False),
    "g": (0x22, False),
    "h": (0x23, False),
    "j": (0x24, False),
    "k": (0x25, False),
    "l": (0x26, False),
    "semicolon": (0x27, False),
    ";": (0x27, False),
    "apostrophe": (0x28, False),
    "'": (0x28, False),
    "grave": (0x29, False),
    "tilde": (0x29, False),
    "`": (0x29, False),
    "shift": (0x2A, False),
    "lshift": (0x2A, False),
    "backslash": (0x2B, False),
    "\\": (0x2B, False),
    "z": (0x2C, False),
    "x": (0x2D, False),
    "c": (0x2E, False),
    "v": (0x2F, False),
    "b": (0x30, False),
    "n": (0x31, False),
    "m": (0x32, False),
    "comma": (0x33, False),
    ",": (0x33, False),
    "period": (0x34, False),
    ".": (0x34, False),
    "slash": (0x35, False),
    "/": (0x35, False),
    "rshift": (0x36, False),
    "alt": (0x38, False),
    "lalt": (0x38, False),
    "space": (0x39, False),
    "capslock": (0x3A, False),
    "f1": (0x3B, False),
    "f2": (0x3C, False),
    "f3": (0x3D, False),
    "f4": (0x3E, False),
    "f5": (0x3F, False),
    "f6": (0x40, False),
    "f7": (0x41, False),
    "f8": (0x42, False),
    "f9": (0x43, False),
    "f10": (0x44, False),
    "f11": (0x57, False),
    "f12": (0x58, False),
    # Extended scan codes
    "rctrl": (0x1D, True),
    "ralt": (0x38, True),
    "home": (0x47, True),
    "up": (0x48, True),
    "pageup": (0x49, True),
    "left": (0x4B, True),
    "right": (0x4D, True),
    "end": (0x4F, True),
    "down": (0x50, True),
    "pagedown": (0x51, True),
    "insert": (0x52, True),
    "delete": (0x53, True),
    "del": (0x53, True),
}

ACTION_ALIASES: Dict[str, str] = {
    "lmb_down": "lmb_down",
    "mouse_left_down": "lmb_down",
    "lmb_up": "lmb_up",
    "mouse_left_up": "lmb_up",
    "rmb_down": "rmb_down",
    "mouse_right_down": "rmb_down",
    "rmb_up": "rmb_up",
    "mouse_right_up": "rmb_up",
    "mmb_down": "mmb_down",
    "mouse_middle_down": "mmb_down",
    "mmb_up": "mmb_up",
    "mouse_middle_up": "mmb_up",
    "key_down": "key_down",
    "key_up": "key_up",
    "wait": "noop",
    "noop": "noop",
}

MOUSE_DOWN_FLAG: Dict[str, Tuple[str, int]] = {
    "lmb_down": ("lmb", MOUSEEVENTF_LEFTDOWN),
    "rmb_down": ("rmb", MOUSEEVENTF_RIGHTDOWN),
    "mmb_down": ("mmb", MOUSEEVENTF_MIDDLEDOWN),
}

MOUSE_UP_FLAG: Dict[str, Tuple[str, int]] = {
    "lmb_up": ("lmb", MOUSEEVENTF_LEFTUP),
    "rmb_up": ("rmb", MOUSEEVENTF_RIGHTUP),
    "mmb_up": ("mmb", MOUSEEVENTF_MIDDLEUP),
}

MOUSE_BUTTON_UP_FLAG: Dict[str, int] = {
    "lmb": MOUSEEVENTF_LEFTUP,
    "rmb": MOUSEEVENTF_RIGHTUP,
    "mmb": MOUSEEVENTF_MIDDLEUP,
}

QUEUE_EVENT_MAP: Dict[Tuple[str, Optional[str]], str] = {
    ("lmb_down", None): "LMB_DOWN",
    ("lmb_up", None): "LMB_UP",
    ("rmb_down", None): "RMB_DOWN",
    ("rmb_up", None): "RMB_UP",
    ("key_down", "space"): "SPACE_DOWN",
    ("key_up", "space"): "SPACE_UP",
    ("key_down", "lshift"): "SHIFT_DOWN",
    ("key_up", "lshift"): "SHIFT_UP",
    ("key_down", "shift"): "SHIFT_DOWN",
    ("key_up", "shift"): "SHIFT_UP",
    ("key_down", "w"): "W_DOWN",
    ("key_up", "w"): "W_UP",
    ("key_down", "s"): "S_DOWN",
    ("key_up", "s"): "S_UP",
}


def format_queue_blocks(
    preset_blocks: List[Tuple[str, float, List[Dict[str, Any]]]]
) -> str:
    """Format presets into in-process preset_queue.txt format (PRESET / <t_ms> <EVENT> / END)."""
    lines: List[str] = []
    for name, post_wait_ms, events in preset_blocks:
        if any(c.isspace() for c in name) or not name:
            raise ValueError(f"Preset name for preset_queue.txt cannot be empty or contain whitespace: {name!r}")
        pw_int = int(round(post_wait_ms))
        lines.append(f"PRESET {name} {pw_int}")
        for idx, ev in enumerate(events):
            action = ev["action"]
            key = ev["key"]
            if action == "noop":
                continue
            token = QUEUE_EVENT_MAP.get((action, key))
            if token is None:
                raise ValueError(
                    f"Preset {name!r} event[{idx}] ({action}, key={key!r}) has no preset_queue.txt mapping."
                )
            t_ms = float(ev["target_ms"])
            lines.append(f"{t_ms:.1f} {token}")
        lines.append("END")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# High-resolution QPC timer & Win32 helpers
# ---------------------------------------------------------------------------


def qpc_freq() -> int:
    freq = ctypes.c_int64(0)
    if not kernel32.QueryPerformanceFrequency(ctypes.byref(freq)) or freq.value <= 0:
        raise OSError("QueryPerformanceFrequency failed")
    return int(freq.value)


def qpc_now() -> int:
    counter = ctypes.c_int64(0)
    kernel32.QueryPerformanceCounter(ctypes.byref(counter))
    return int(counter.value)


def local_wall_time_ms() -> str:
    """Return local HH:MM:SS.mmm matching dmc5_yamato.log timestamps."""
    now = datetime.datetime.now()
    return now.strftime("%H:%M:%S.") + f"{now.microsecond // 1000:03d}"


def get_process_basename_for_hwnd(hwnd: int) -> Tuple[int, Optional[str]]:
    if not hwnd:
        return 0, None
    pid = wintypes.DWORD(0)
    user32.GetWindowThreadProcessId(wintypes.HWND(hwnd), ctypes.byref(pid))
    if not pid.value:
        return 0, None
    hproc = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid.value)
    if not hproc:
        return int(pid.value), None
    try:
        buf_len = wintypes.DWORD(1024)
        buf = ctypes.create_unicode_buffer(buf_len.value)
        if kernel32.QueryFullProcessImageNameW(hproc, 0, buf, ctypes.byref(buf_len)):
            return int(pid.value), os.path.basename(buf.value)
        return int(pid.value), None
    finally:
        kernel32.CloseHandle(hproc)


def is_f12_pressed() -> bool:
    return (user32.GetAsyncKeyState(VK_F12) & 0x8000) != 0


def send_mouse_flag(dw_flags: int) -> None:
    inp = INPUT(type=INPUT_MOUSE)
    inp.union.mi = MOUSEINPUT(dx=0, dy=0, mouseData=0, dwFlags=dw_flags, time=0, dwExtraInfo=0)
    sent = user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
    if sent != 1:
        err = ctypes.get_last_error()
        raise OSError(f"SendInput(mouse, flags=0x{dw_flags:X}) failed (win32={err})")


def send_key_scancode(canonical_key: str, key_up: bool) -> None:
    scancode, extended = SCANCODE_MAP[canonical_key]
    flags = KEYEVENTF_SCANCODE
    if extended:
        flags |= KEYEVENTF_EXTENDEDKEY
    if key_up:
        flags |= KEYEVENTF_KEYUP
    inp = INPUT(type=INPUT_KEYBOARD)
    inp.union.ki = KEYBDINPUT(wVk=0, wScan=scancode, dwFlags=flags, time=0, dwExtraInfo=0)
    sent = user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
    if sent != 1:
        err = ctypes.get_last_error()
        raise OSError(
            f"SendInput(key={canonical_key}, scan=0x{scancode:X}, up={key_up}) failed (win32={err})"
        )


# ---------------------------------------------------------------------------
# Preset loading & validation
# ---------------------------------------------------------------------------


def load_preset_events(
    raw_data: Any,
    preset_name: Optional[str],
    cli_fps: Optional[float],
) -> Tuple[str, float, List[Dict[str, Any]], Dict[str, Any]]:
    suite_fps: float = 60.0
    resolved_name = preset_name or "default"
    raw_events: Any = None
    preset_fps: Optional[float] = None
    preset_meta: Dict[str, Any] = {}

    if isinstance(raw_data, list):
        raw_events = raw_data
    elif isinstance(raw_data, dict):
        if "fps" in raw_data and raw_data["fps"] is not None:
            suite_fps = float(raw_data["fps"])

        if isinstance(raw_data.get("presets"), dict):
            presets_map = raw_data["presets"]
            if preset_name is None:
                if len(presets_map) == 1:
                    resolved_name = next(iter(presets_map.keys()))
                else:
                    avail = ", ".join(sorted(presets_map.keys()))
                    raise ValueError(
                        f"Suite JSON contains multiple presets; specify --preset. Available: {avail}"
                    )
            else:
                if preset_name not in presets_map:
                    avail = ", ".join(sorted(presets_map.keys()))
                    raise ValueError(f"Preset {preset_name!r} not found. Available: {avail}")
                resolved_name = preset_name
            entry = presets_map[resolved_name]
            if isinstance(entry, list):
                raw_events = entry
            elif isinstance(entry, dict) and isinstance(entry.get("events"), list):
                raw_events = entry["events"]
                if entry.get("fps") is not None:
                    preset_fps = float(entry["fps"])
                for mk in ("description", "category", "recommended_post_wait_ms", "expected"):
                    if mk in entry:
                        preset_meta[mk] = entry[mk]
            else:
                raise ValueError(f"Preset {resolved_name!r} must be a list or dict with 'events'.")
        elif isinstance(raw_data.get("events"), list):
            if preset_name and raw_data.get("name") and raw_data.get("name") != preset_name:
                raise ValueError(
                    f"Single preset name {raw_data.get('name')!r} does not match --preset {preset_name!r}."
                )
            resolved_name = str(raw_data.get("name") or resolved_name)
            raw_events = raw_data["events"]
            if raw_data.get("fps") is not None:
                preset_fps = float(raw_data["fps"])
            for mk in ("description", "category", "recommended_post_wait_ms", "expected"):
                if mk in raw_data:
                    preset_meta[mk] = raw_data[mk]
        elif preset_name and preset_name in raw_data:
            entry = raw_data[preset_name]
            resolved_name = preset_name
            if isinstance(entry, list):
                raw_events = entry
            elif isinstance(entry, dict) and isinstance(entry.get("events"), list):
                raw_events = entry["events"]
                if entry.get("fps") is not None:
                    preset_fps = float(entry["fps"])
                for mk in ("description", "category", "recommended_post_wait_ms", "expected"):
                    if mk in entry:
                        preset_meta[mk] = entry[mk]
            else:
                raise ValueError(f"Preset {preset_name!r} must be a list or dict with 'events'.")
        else:
            raise ValueError(
                "Unrecognized preset JSON structure (expected list, {'events': [...]}, or {'presets': {...}})."
            )
    else:
        raise ValueError("Preset JSON root must be a list or object.")

    fps = float(cli_fps) if cli_fps is not None else (preset_fps if preset_fps is not None else suite_fps)
    if fps <= 0.0:
        raise ValueError(f"fps must be > 0, got {fps}")

    if not isinstance(raw_events, list) or not raw_events:
        raise ValueError("Preset event list must be non-empty.")

    parsed: List[Tuple[float, int, Dict[str, Any]]] = []
    for idx, ev in enumerate(raw_events):
        if not isinstance(ev, dict):
            raise ValueError(f"Event[{idx}] must be a JSON object.")

        if "t_ms" in ev and ev["t_ms"] is not None:
            target_ms = float(ev["t_ms"])
        elif "frame" in ev and ev["frame"] is not None:
            target_ms = float(ev["frame"]) * (1000.0 / fps)
            if "offset_ms" in ev and ev["offset_ms"] is not None:
                target_ms += float(ev["offset_ms"])
        else:
            raise ValueError(f"Event[{idx}] must define either 't_ms' or 'frame'.")

        if target_ms < 0.0:
            raise ValueError(f"Event[{idx}] has negative timestamp: {target_ms}")

        raw_action = str(ev.get("action", "")).strip().lower()
        if raw_action not in ACTION_ALIASES:
            supported = ", ".join(sorted(ACTION_ALIASES.keys()))
            raise ValueError(f"Event[{idx}] unknown action {raw_action!r}. Supported: {supported}")
        action = ACTION_ALIASES[raw_action]

        key_name: Optional[str] = None
        if action in ("key_down", "key_up"):
            raw_key = ev.get("key")
            if not raw_key or not isinstance(raw_key, str):
                raise ValueError(f"Event[{idx}] action {action!r} requires a 'key' string.")
            key_name = raw_key.strip().lower()
            if key_name not in SCANCODE_MAP:
                raise ValueError(f"Event[{idx}] unsupported key {raw_key!r}.")

        item: Dict[str, Any] = {
            "target_ms": target_ms,
            "action": action,
            "key": key_name,
        }
        if "note" in ev:
            item["note"] = ev["note"]
        elif "label" in ev:
            item["note"] = ev["label"]

        parsed.append((target_ms, idx, item))

    parsed.sort(key=lambda t: (t[0], t[1]))
    events = [item for _, _, item in parsed]
    return resolved_name, fps, events, preset_meta


# ---------------------------------------------------------------------------
# Guarded sub-millisecond replay engine
# ---------------------------------------------------------------------------


class SafetyGuard:
    """Checks foreground process ownership and F12 emergency abort with minimal overhead."""

    def __init__(self, expected_process: str, dry_run: bool) -> None:
        self.expected_lower = expected_process.strip().lower()
        self.dry_run = dry_run
        self._cached_hwnd: int = 0
        self._cached_pid: int = 0
        self._cached_proc: Optional[str] = None

    def check(self) -> Optional[str]:
        if self.dry_run:
            return None
        if is_f12_pressed():
            return "ABORT_KEY_F12_PRESSED"
        hwnd = int(user32.GetForegroundWindow() or 0)
        if not hwnd:
            return "NO_FOREGROUND_WINDOW"
        if hwnd != self._cached_hwnd:
            pid, proc_name = get_process_basename_for_hwnd(hwnd)
            if not proc_name or proc_name.lower() != self.expected_lower:
                return f"FOREGROUND_NOT_TARGET (actual={proc_name or 'UNKNOWN'}, pid={pid}, expected={self.expected_lower})"
            self._cached_hwnd = hwnd
            self._cached_pid = pid
            self._cached_proc = proc_name
        return None


def replay_preset(
    events: List[Dict[str, Any]],
    *,
    preset_name: str,
    fps: float,
    process_filter: str,
    dry_run: bool,
    spin_ms: float = 2.0,
    pre_delay_ms: float = 0.0,
    post_wait_ms: float = 0.0,
    elevate_thread: bool = True,
    preset_meta: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    freq = qpc_freq()
    ticks_per_ms = freq / 1000.0
    spin_ticks = max(0.0, spin_ms) * ticks_per_ms
    guard_poll_s = 0.010

    guard = SafetyGuard(process_filter, dry_run=dry_run)
    held_mouse: List[str] = []
    held_keys: List[str] = []
    released_mouse: List[str] = []
    released_keys: List[str] = []
    results: List[Dict[str, Any]] = []

    aborted = False
    abort_reason: Optional[str] = None
    timer_1ms_ok = False
    prev_priority = THREAD_PRIORITY_ERROR_RETURN
    h_thread = kernel32.GetCurrentThread()
    start_qpc = 0
    end_qpc = 0
    start_wall_time: Optional[str] = None
    end_wall_time: Optional[str] = None

    try:
        # 1. Pre-flight safety gate before touching timer or input
        pre_err = guard.check()
        if pre_err is not None:
            aborted = True
            abort_reason = pre_err
            now_wall = local_wall_time_ms()
            return _build_summary(
                preset_name=preset_name,
                fps=fps,
                process_filter=process_filter,
                dry_run=dry_run,
                aborted=True,
                abort_reason=abort_reason,
                events=events,
                results=[],
                total_duration_ms=0.0,
                timer_1ms_ok=False,
                qpc_freq_hz=freq,
                released_mouse=[],
                released_keys=[],
                start_wall_time=now_wall,
                end_wall_time=now_wall,
                preset_meta=preset_meta,
            )

        # 2. Acquire 1ms OS multimedia timer resolution & optional thread priority boost
        if winmm.timeBeginPeriod(1) == 0:
            timer_1ms_ok = True
            # Allow Windows scheduler to settle into the new 1ms tick cadence before t=0
            time.sleep(0.016)

        if elevate_thread:
            cur_prio = kernel32.GetThreadPriority(h_thread)
            if cur_prio != THREAD_PRIORITY_ERROR_RETURN:
                if kernel32.SetThreadPriority(h_thread, THREAD_PRIORITY_HIGHEST):
                    prev_priority = cur_prio

        if pre_delay_ms > 0.0:
            pre_deadline = qpc_now() + int(round(pre_delay_ms * ticks_per_ms))
            while True:
                err = guard.check()
                if err is not None:
                    aborted = True
                    abort_reason = err
                    break
                rem_ticks = pre_deadline - qpc_now()
                if rem_ticks <= 0:
                    break
                if rem_ticks > spin_ticks:
                    sleep_s = min(guard_poll_s, (rem_ticks - spin_ticks) / float(freq))
                    if sleep_s > 0.0005:
                        time.sleep(sleep_s)

        if not aborted:
            start_wall_time = local_wall_time_ms()
            start_qpc = qpc_now()

            for idx, ev in enumerate(events):
                target_ms = float(ev["target_ms"])
                target_qpc = start_qpc + int(round(target_ms * ticks_per_ms))

                # Coarse interruptible sleep until within spin_ms of target_qpc
                while True:
                    now = qpc_now()
                    rem_ticks = target_qpc - now
                    if rem_ticks <= spin_ticks:
                        break
                    err = guard.check()
                    if err is not None:
                        aborted = True
                        abort_reason = err
                        break
                    sleep_s = min(guard_poll_s, (rem_ticks - spin_ticks) / float(freq))
                    if sleep_s >= 0.0008:
                        time.sleep(sleep_s)
                    else:
                        break

                if aborted:
                    break

                # Tight QPC spin-wait for the final ~2ms
                while qpc_now() < target_qpc:
                    pass

                # Final microsecond safety check immediately before dispatching
                err = guard.check()
                if err is not None:
                    aborted = True
                    abort_reason = err
                    break

                action = ev["action"]
                key_name = ev["key"]
                dispatched = False

                if not dry_run:
                    if action in MOUSE_DOWN_FLAG:
                        btn, flag = MOUSE_DOWN_FLAG[action]
                        send_mouse_flag(flag)
                        if btn not in held_mouse:
                            held_mouse.append(btn)
                        dispatched = True
                    elif action in MOUSE_UP_FLAG:
                        btn, flag = MOUSE_UP_FLAG[action]
                        send_mouse_flag(flag)
                        if btn in held_mouse:
                            held_mouse.remove(btn)
                        dispatched = True
                    elif action == "key_down":
                        assert key_name is not None
                        send_key_scancode(key_name, key_up=False)
                        if key_name not in held_keys:
                            held_keys.append(key_name)
                        dispatched = True
                    elif action == "key_up":
                        assert key_name is not None
                        send_key_scancode(key_name, key_up=True)
                        if key_name in held_keys:
                            held_keys.remove(key_name)
                        dispatched = True

                actual_qpc = qpc_now()
                actual_ms = (actual_qpc - start_qpc) / ticks_per_ms
                drift_ms = actual_ms - target_ms

                rec: Dict[str, Any] = {
                    "index": idx,
                    "action": action,
                    "key": key_name,
                    "target_ms": round(target_ms, 4),
                    "actual_ms": round(actual_ms, 4),
                    "drift_ms": round(drift_ms, 4),
                    "dispatched": dispatched,
                }
                if "note" in ev:
                    rec["note"] = ev["note"]
                results.append(rec)

            if not aborted and post_wait_ms > 0.0:
                post_deadline = qpc_now() + int(round(post_wait_ms * ticks_per_ms))
                while qpc_now() < post_deadline:
                    err = guard.check()
                    if err is not None:
                        aborted = True
                        abort_reason = err
                        break
                    rem_s = (post_deadline - qpc_now()) / float(freq)
                    if rem_s > 0.002:
                        time.sleep(min(guard_poll_s, rem_s - 0.002))

            end_qpc = qpc_now()
            end_wall_time = local_wall_time_ms()
    finally:
        # Always release any held buttons/keys in reverse order
        if not dry_run:
            for btn in reversed(list(held_mouse)):
                try:
                    send_mouse_flag(MOUSE_BUTTON_UP_FLAG[btn])
                    released_mouse.append(btn)
                except OSError:
                    pass
            held_mouse.clear()

            for k in reversed(list(held_keys)):
                try:
                    send_key_scancode(k, key_up=True)
                    released_keys.append(k)
                except OSError:
                    pass
            held_keys.clear()

        if prev_priority != THREAD_PRIORITY_ERROR_RETURN:
            kernel32.SetThreadPriority(h_thread, prev_priority)
        if timer_1ms_ok:
            winmm.timeEndPeriod(1)

    total_ms = ((end_qpc - start_qpc) / ticks_per_ms) if (start_qpc and end_qpc >= start_qpc) else 0.0
    return _build_summary(
        preset_name=preset_name,
        fps=fps,
        process_filter=process_filter,
        dry_run=dry_run,
        aborted=aborted,
        abort_reason=abort_reason,
        events=events,
        results=results,
        total_duration_ms=total_ms,
        timer_1ms_ok=timer_1ms_ok,
        qpc_freq_hz=freq,
        released_mouse=released_mouse,
        released_keys=released_keys,
        start_wall_time=start_wall_time,
        end_wall_time=end_wall_time or local_wall_time_ms(),
        preset_meta=preset_meta,
    )


def _build_summary(
    *,
    preset_name: str,
    fps: float,
    process_filter: str,
    dry_run: bool,
    aborted: bool,
    abort_reason: Optional[str],
    events: List[Dict[str, Any]],
    results: List[Dict[str, Any]],
    total_duration_ms: float,
    timer_1ms_ok: bool,
    qpc_freq_hz: int,
    released_mouse: List[str],
    released_keys: List[str],
    start_wall_time: Optional[str] = None,
    end_wall_time: Optional[str] = None,
    preset_meta: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    abs_drifts = [abs(float(r["drift_ms"])) for r in results]
    max_abs_drift = max(abs_drifts) if abs_drifts else 0.0
    mean_abs_drift = (sum(abs_drifts) / len(abs_drifts)) if abs_drifts else 0.0
    out: Dict[str, Any] = {
        "ok": not aborted and len(results) == len(events),
        "dry_run": dry_run,
        "preset": preset_name,
        "fps": fps,
        "process_filter": process_filter,
        "start_wall_time": start_wall_time,
        "end_wall_time": end_wall_time,
        "aborted": aborted,
        "abort_reason": abort_reason,
        "event_count": len(events),
        "executed_count": len(results),
        "total_duration_ms": round(total_duration_ms, 4),
        "max_abs_drift_ms": round(max_abs_drift, 4),
        "mean_abs_drift_ms": round(mean_abs_drift, 4),
        "timer_period_1ms_ok": timer_1ms_ok,
        "qpc_freq_hz": qpc_freq_hz,
        "released_in_finally": {
            "mouse": released_mouse,
            "keys": released_keys,
        },
        "events": results,
    }
    if preset_meta:
        out["meta"] = preset_meta
    return out


# ---------------------------------------------------------------------------
# CLI entrypoint
# ---------------------------------------------------------------------------


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Deterministic sub-millisecond Win32 SendInput preset replayer for DL1."
    )
    p.add_argument(
        "preset_file",
        nargs="?",
        help="Path to a preset JSON file or a suite JSON file (use --inline-json to pass JSON directly).",
    )
    p.add_argument("--preset", default=None, help="Preset name inside a suite JSON file.")
    p.add_argument("--all", action="store_true", help="Run or export every preset in a suite JSON sequentially.")
    p.add_argument(
        "--export-queue",
        default=None,
        help="Export selected preset (or --all) to an in-process preset_queue.txt file instead of replaying.",
    )
    p.add_argument("--inline-json", default=None, help="Inline JSON string instead of a preset file.")
    p.add_argument("--list", action="store_true", help="List available preset names in a suite JSON and exit.")
    p.add_argument("--dry-run", action="store_true", help="Run QPC scheduler without sending Win32 inputs or checking game focus.")
    p.add_argument("--fps", type=float, default=None, help="Override frame rate for 'frame' timestamps (default 60.0).")
    p.add_argument(
        "--process",
        default="DyingLightGame.exe",
        help="Required foreground process basename (default: DyingLightGame.exe).",
    )
    p.add_argument(
        "--spin-ms",
        type=float,
        default=2.0,
        help="Final QPC spin-wait window in milliseconds (default: 2.0).",
    )
    p.add_argument(
        "--pre-delay-ms",
        type=float,
        default=0.0,
        help="Optional guarded delay before t=0 in milliseconds.",
    )
    p.add_argument(
        "--post-wait-ms",
        type=float,
        default=None,
        help="Optional guarded hold after the final event before releasing remaining keys.",
    )
    p.add_argument(
        "--use-preset-post-wait",
        action="store_true",
        help="If --post-wait-ms is omitted, use preset's recommended_post_wait_ms.",
    )
    p.add_argument(
        "--repeat",
        type=int,
        default=1,
        help="Number of times to replay the selected preset (default: 1).",
    )
    p.add_argument(
        "--repeat-gap-ms",
        type=float,
        default=1500.0,
        help="Delay in ms between repeated runs or between presets in --all mode (default: 1500.0).",
    )
    p.add_argument(
        "--no-priority-boost",
        action="store_true",
        help="Do not elevate playback thread to THREAD_PRIORITY_HIGHEST.",
    )
    return p


def _resolve_post_wait(args: argparse.Namespace, meta: Dict[str, Any]) -> float:
    if args.post_wait_ms is not None:
        return float(args.post_wait_ms)
    if args.use_preset_post_wait and meta.get("recommended_post_wait_ms") is not None:
        return float(meta["recommended_post_wait_ms"])
    return 0.0


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.inline_json is not None:
        raw_data = json.loads(args.inline_json)
    elif args.preset_file is not None:
        p = Path(args.preset_file)
        raw_data = json.loads(p.read_text(encoding="utf-8-sig"))
    else:
        parser.error("Provide either preset_file or --inline-json.")
        return 2

    if args.list:
        if isinstance(raw_data, dict) and isinstance(raw_data.get("presets"), dict):
            print(json.dumps({"presets": list(raw_data["presets"].keys())}, ensure_ascii=False, indent=2))
            return 0
        print(json.dumps({"presets": []}, ensure_ascii=False, indent=2))
        return 0

    if args.export_queue is not None:
        blocks: List[Tuple[str, float, List[Dict[str, Any]]]] = []
        if args.all:
            if not (isinstance(raw_data, dict) and isinstance(raw_data.get("presets"), dict)):
                parser.error("--export-queue with --all requires a suite JSON with a 'presets' object.")
                return 2
            names = list(raw_data["presets"].keys())
        else:
            names = [args.preset]

        for pname in names:
            resolved_name, _fps, events, meta = load_preset_events(raw_data, pname, args.fps)
            if args.post_wait_ms is not None:
                pw = float(args.post_wait_ms)
            elif meta.get("recommended_post_wait_ms") is not None:
                pw = float(meta["recommended_post_wait_ms"])
            else:
                pw = 1500.0
            blocks.append((resolved_name, pw, events))

        queue_text = format_queue_blocks(blocks)
        out_path = Path(args.export_queue)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        with out_path.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(queue_text)
        print(
            json.dumps(
                {
                    "ok": True,
                    "exported_to": str(out_path),
                    "preset_count": len(blocks),
                    "presets": [b[0] for b in blocks],
                    "bytes": len(queue_text.encode("utf-8")),
                },
                ensure_ascii=False,
                indent=2,
            )
        )
        return 0

    if args.all:
        if not (isinstance(raw_data, dict) and isinstance(raw_data.get("presets"), dict)):
            parser.error("--all requires a suite JSON with a 'presets' object.")
            return 2
        preset_names = list(raw_data["presets"].keys())
        runs: List[Dict[str, Any]] = []
        all_ok = True
        for i, pname in enumerate(preset_names):
            resolved_name, fps, events, meta = load_preset_events(raw_data, pname, args.fps)
            pw = _resolve_post_wait(args, meta)
            res = replay_preset(
                events,
                preset_name=resolved_name,
                fps=fps,
                process_filter=args.process,
                dry_run=args.dry_run,
                spin_ms=args.spin_ms,
                pre_delay_ms=args.pre_delay_ms,
                post_wait_ms=pw,
                elevate_thread=not args.no_priority_boost,
                preset_meta=meta,
            )
            runs.append(res)
            if not res["ok"]:
                all_ok = False
                break
            if i + 1 < len(preset_names) and args.repeat_gap_ms > 0.0:
                time.sleep(args.repeat_gap_ms / 1000.0)
        max_drift = max((float(r["max_abs_drift_ms"]) for r in runs), default=0.0)
        suite_summary = {
            "ok": all_ok and len(runs) == len(preset_names),
            "dry_run": args.dry_run,
            "preset_count": len(preset_names),
            "completed_count": len(runs),
            "max_abs_drift_ms": round(max_drift, 4),
            "runs": runs,
        }
        print(json.dumps(suite_summary, ensure_ascii=False, indent=2))
        return 0 if suite_summary["ok"] else 2

    if args.repeat < 1:
        parser.error("--repeat must be >= 1.")
        return 2

    preset_name, fps, events, meta = load_preset_events(raw_data, args.preset, args.fps)
    pw = _resolve_post_wait(args, meta)

    if args.repeat == 1:
        summary = replay_preset(
            events,
            preset_name=preset_name,
            fps=fps,
            process_filter=args.process,
            dry_run=args.dry_run,
            spin_ms=args.spin_ms,
            pre_delay_ms=args.pre_delay_ms,
            post_wait_ms=pw,
            elevate_thread=not args.no_priority_boost,
            preset_meta=meta,
        )
        print(json.dumps(summary, ensure_ascii=False, indent=2))
        return 0 if summary["ok"] else 2

    runs = []
    all_ok = True
    for i in range(args.repeat):
        res = replay_preset(
            events,
            preset_name=preset_name,
            fps=fps,
            process_filter=args.process,
            dry_run=args.dry_run,
            spin_ms=args.spin_ms,
            pre_delay_ms=args.pre_delay_ms,
            post_wait_ms=pw,
            elevate_thread=not args.no_priority_boost,
            preset_meta=meta,
        )
        res["repeat_index"] = i
        runs.append(res)
        if not res["ok"]:
            all_ok = False
            break
        if i + 1 < args.repeat and args.repeat_gap_ms > 0.0:
            time.sleep(args.repeat_gap_ms / 1000.0)
    max_drift = max((float(r["max_abs_drift_ms"]) for r in runs), default=0.0)
    rep_summary = {
        "ok": all_ok and len(runs) == args.repeat,
        "dry_run": args.dry_run,
        "preset": preset_name,
        "repeat": args.repeat,
        "completed_runs": len(runs),
        "max_abs_drift_ms": round(max_drift, 4),
        "runs": runs,
    }
    print(json.dumps(rep_summary, ensure_ascii=False, indent=2))
    return 0 if rep_summary["ok"] else 2


if __name__ == "__main__":
    sys.exit(main())
