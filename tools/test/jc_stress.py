"""Single-player offline T06 regression. Uses no OS keyboard or mouse injection."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from datetime import datetime
from pathlib import Path
import time


def fields(line):
    return dict(t.split("=", 1) for t in line.split() if "=" in t)


def check(lines):
    events = [s.split("JCCheck ", 1)[1] for s in lines if "JCCheck " in s]
    fires = [fields(s) for s in lines if "JC_Fire:" in s]
    expected = ["JC_Normal_Ground", "JJC_Ground", "JJC_Ground", "JJC_Ground_Max"]
    if [(f.get("kind"), f.get("onGnd"), f.get("chain")) for f in fires] != [
            (name, "1", str(i)) for i, name in enumerate(expected)]:
        return "CHAIN_FAIL", 0
    spawns = [fields(s) for s in events if s.startswith("spawn ")]
    ids = [f["id"] for f in spawns]
    if len(set(ids)) != 4 or [(f.get("step"), f.get("test")) for f in spawns] != [
            (str(i), "1") for i in range(4)]:
        return "SPAWN_FAIL", 0
    if events.count("begin") != 1 or events.count("end") != 1:
        return "INCOMPLETE", 0
    by_id = {i: {} for i in ids}
    for s in events:
        name = s.split()[0]
        if name in ("expire", "gpu"):
            f = fields(s)
            if f["id"] not in by_id or name in by_id[f["id"]]:
                return "UNEXPECTED_RECORD", 0
            by_id[f["id"]][name] = f
    good = 0
    issues = []
    for i, cast in by_id.items():
        q = cast.get("gpu", {})
        reason = None
        if "expire" not in cast or float(cast["expire"]["age"]) < (.74, .78, .78, .88)[ids.index(i)]:
            reason = "LIFETIME"
        elif q.get("status") != "complete" or q.get("ready") != "3" or q.get("sent") != "3":
            reason = q.get("status", "NO_SNAPSHOT_OR_RESULT")
        elif int(q["snap"]) < 3 or int(q["draws"]) < 3:
            reason = "SHORT_DRAW"
        elif q.get("screen") != "3":
            reason = "OFFSCREEN"
        elif q.get("depth") != "3":
            reason = "DEPTH_FALLBACK"
        else:
            values = [int(n) for n in q["samples"].split(",")]
            if len(values) != 3 or min(values) <= 0:
                reason = "ZERO_OR_OCCLUDED"
        if reason:
            issues.append(i + ":" + reason)
        else:
            good += 1
    return ",".join(issues) or "PASS", good


def bind(lib, name, result, *args):
    f = getattr(lib, name)
    f.argtypes, f.restype = args, result
    return f


def run(groups):
    k, u = c.WinDLL("kernel32", use_last_error=True), c.WinDLL("user32")
    fg = bind(u, "GetForegroundWindow", w.HWND)
    getpid = bind(u, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
    key = bind(u, "GetAsyncKeyState", c.c_short, c.c_int)
    op = bind(k, "OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
    image = bind(k, "QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD,
                 w.LPWSTR, c.POINTER(w.DWORD))
    close = bind(k, "CloseHandle", w.BOOL, w.HANDLE)
    create = bind(k, "CreateEventW", w.HANDLE, c.c_void_p, w.BOOL, w.BOOL, w.LPCWSTR)
    signal = bind(k, "SetEvent", w.BOOL, w.HANDLE)

    def foreground():
        pid = w.DWORD()
        getpid(fg(), c.byref(pid))
        return pid.value

    print("仅限单人离线，关闭 VAC 和入侵。请在安全空地持阎魔刀，面向可见地面。")
    print("真实攻击会造成伤害并积累 DT。测试时请勿操作键鼠，F12 或切出游戏停止。")
    if input("确认符合条件后按回车，30 秒内切回游戏，输入其他内容取消。"):
        raise RuntimeError("取消")
    deadline = time.monotonic() + 30
    while True:
        if key(0x7B) & 0x8000 or time.monotonic() > deadline:
            raise RuntimeError("未进入游戏或已急停")
        pid = foreground()
        proc = op(0x1000, False, pid)
        if proc:
            buf, size = c.create_unicode_buffer(32768), w.DWORD(32768)
            ok = image(proc, 0, buf, c.byref(size))
            close(proc)
            if ok and Path(buf.value).name.lower() == "dyinglightgame.exe":
                break
        time.sleep(.1)
    log = Path(buf.value).parent / "mods" / "DMC5_Yamato" / "dmc5_yamato.log"
    out = Path(__file__).resolve().parents[2] / "temp"
    out.mkdir(exist_ok=True)
    path = out / datetime.now().strftime("jc-check-%Y%m%d-%H%M%S.log")
    print(path)
    with path.open("x", encoding="utf-8") as report, log.open("rb") as src:
        def record(msg):
            print(msg, flush=True)
            print(msg, file=report, flush=True)

        record("目标 %d 组 / %d 刀" % (groups, groups * 4))
        for raw in src.read(16384).splitlines()[:100]:
            if b"YamatoBuild revision=" in raw:
                record(raw.decode("utf-8", "replace").strip())
                break
        src.seek(0, 2)
        c.set_last_error(0)
        event = create(None, False, False, "Local\\YamatoJcT06_%d" % pid)
        exists = c.get_last_error() == 183
        if not event or exists:
            if event:
                close(event)
            raise RuntimeError("已有控制器或无法创建测试事件")
        good = completed = retry = corrected = 0
        passed = False
        try:
            def guard():
                if key(0x7B) & 0x8000 or foreground() != pid:
                    raise RuntimeError("F12 或游戏失焦")
            for group in range(1, groups + 1):
                guard()
                if not signal(event):
                    raise c.WinError(c.get_last_error())
                lines, partial = [], b""
                until = time.monotonic() + 12
                while True:
                    guard()
                    if time.monotonic() >= until:
                        raise RuntimeError("超时，请检查持刀、站立、菜单、插件版本及日志")
                    chunk = src.read(32768)
                    if not chunk:
                        time.sleep(.025)
                        continue
                    *rows, partial = (partial + chunk).split(b"\n")
                    for row in rows:
                        s = row.decode("utf-8", "replace").strip()
                        if not any(t in s for t in ("JCCheck ", "JC_Fire:", "YamatoRelease:",
                                                     "DX11 DepthProbe", "DepthComposited:")):
                            continue
                        print(s, file=report, flush=True)
                        lines.append(s)
                        if "JCCheck abort" in s:
                            raise RuntimeError("游戏中断连段")
                        if "JCCheck retry " in s:
                            retry += 1
                            corrected += int(fields(s)["corrected"])
                    if any("JCCheck end" in s for s in lines):
                        break
                status, count = check(lines)
                good += count
                completed += 1
                record("组 %d/%d %s  已验证 %d/%d 刀" % (group, groups, status, good, groups*4))
                if status in ("CHAIN_FAIL", "SPAWN_FAIL", "INCOMPLETE", "UNEXPECTED_RECORD"):
                    raise RuntimeError(status)
            passed = good == groups * 4
        except (KeyboardInterrupt, Exception) as exc:
            record("中止 %s" % exc)
        finally:
            close(event)
            record("%s groups=%d/%d verified=%d/%d retries=%d corrected=%d" %
                   ("PASS" if passed else "NOT_PASS", completed, groups, good, groups*4, retry, corrected))
        return 0 if passed else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--groups", type=int, default=75, help="四连组数，每组 4 刀")
    args = parser.parse_args()
    if not 1 <= args.groups <= 300:
        parser.error("组数范围 1 到 300")
    try:
        raise SystemExit(run(args.groups))
    except (OSError, RuntimeError, EOFError) as error:
        raise SystemExit(str(error))
