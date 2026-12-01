#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_pak.py -- static validator for a Dying Light .pak (= plain zip).

Usage
-----
    python verify_pak.py mod/MGRR_Blades.pak
    python verify_pak.py mod/MGRR_Blades.pak --source build/pak
    python verify_pak.py mod/MGRR_Blades.pak --source build/pak --json

Checks
------
  1. the archive opens and every entry passes its CRC (testzip)
  2. every entry path starts with "data/", uses "/" separators, has no
     leading "/", no ".." and no duplicate names
  3. no suspicious 0-byte file entries (whitelist: placeholder.file, plus
     anything given with --allow-zero)
  4. no leftover *.placeholder skeleton stubs (unless --allow-placeholder)
  5. every file entry uses DEFLATE (unless --allow-method)
  6. full entry listing with raw / compressed sizes
  7. optional byte-level comparison against the source tree (--source):
     missing / extra / size-mismatch / CRC-mismatch are all reported

Exit codes: 0 = all checks passed, 1 = at least one check failed,
2 = the pak could not be opened at all.
"""

import argparse
import json
import os
import sys
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pak_common import (  # noqa: E402
    ARCHIVE_PREFIX, BSLASH, collect_files, human, method_name, sha256_file,
)

#: 0-byte entries that are legitimate (vanilla DW/Data3.pak stub marker)
DEFAULT_ZERO_WHITELIST = ("placeholder.file",)


class Report(object):
    def __init__(self):
        self.checks = []
        self.failed = 0

    def check(self, ok, name, detail=""):
        self.checks.append({"check": name, "ok": bool(ok), "detail": detail})
        if not ok:
            self.failed += 1
        return ok

    def as_dict(self):
        return {"checks": self.checks, "failed": self.failed,
                "passed": len(self.checks) - self.failed}


def crc32_of(path):
    crc = 0
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            crc = zlib.crc32(chunk, crc)
    return crc & 0xFFFFFFFF


def main(argv):
    ap = argparse.ArgumentParser(
        description="Static validation of a Dying Light .pak (zip).")
    ap.add_argument("pak", help="the .pak file to validate")
    ap.add_argument("--source", default=None,
                    help="source tree to compare against (e.g. build/pak)")
    ap.add_argument("--allow-zero", action="append", default=[],
                    help="entry name allowed to be 0 bytes (repeatable)")
    ap.add_argument("--allow-placeholder", action="store_true",
                    help="allow *.placeholder skeleton stubs inside the pak")
    ap.add_argument("--allow-method", action="append", default=[],
                    help="zip method number allowed besides DEFLATE (repeatable)")
    ap.add_argument("--include-placeholders", action="store_true",
                    help="also expect *.placeholder stubs from the source tree")
    ap.add_argument("--json", action="store_true", help="emit JSON only")
    args = ap.parse_args(argv)

    rep = Report()
    if not os.path.isfile(args.pak):
        print("ERROR: pak not found: %s" % args.pak)
        return 2
    try:
        zf = zipfile.ZipFile(args.pak, "r")
    except Exception as exc:  # noqa: BLE001
        print("ERROR: cannot open %s: %s" % (args.pak, exc))
        return 2

    with zf:
        infos = zf.infolist()
        bad = zf.testzip()
        rep.check(bad is None, "zip CRC integrity",
                  "all %d entries pass CRC" % len(infos) if bad is None
                  else "corrupt entry: %s" % bad)

        names = [i.filename for i in infos]
        files = [i for i in infos if not i.is_dir()]
        dirs = [i for i in infos if i.is_dir()]

        not_data = [n for n in names if not n.startswith(ARCHIVE_PREFIX)]
        rep.check(not not_data,
                  "all entries start with '%s'" % ARCHIVE_PREFIX,
                  "ok (%d entries)" % len(names) if not not_data
                  else "offenders: %s" % ", ".join(not_data[:10]))

        back = [n for n in names if BSLASH in n]
        rep.check(not back, "no backslash separators",
                  "ok" if not back else "offenders: %s" % ", ".join(back[:10]))

        weird = [n for n in names
                 if n.startswith("/") or ".." in n.split("/") or n.endswith("/")]
        rep.check(not weird, "no absolute or parent-relative paths",
                  "ok" if not weird else "offenders: %s" % ", ".join(weird[:10]))

        dupes = sorted(set(n for n in names if names.count(n) > 1))
        rep.check(not dupes, "no duplicate entry names",
                  "ok" if not dupes else "duplicates: %s" % ", ".join(dupes[:10]))

        whitelist = set(DEFAULT_ZERO_WHITELIST) | set(args.allow_zero)
        zeros = [i.filename for i in files
                 if i.file_size == 0 and i.filename not in whitelist]
        rep.check(not zeros, "no suspicious 0-byte files",
                  "ok (whitelist: %s)" % ", ".join(sorted(whitelist)) if not zeros
                  else "offenders: %s" % ", ".join(zeros[:10]))

        stubs = [i.filename for i in files
                 if i.filename.endswith(".placeholder") and not args.allow_placeholder]
        rep.check(not stubs, "no *.placeholder skeleton stubs",
                  "ok" if not stubs else "offenders: %s" % ", ".join(stubs[:10]))

        allowed_methods = set([8]) | set(int(m) for m in args.allow_method)
        bad_method = sorted(set(i.compress_type for i in files) - allowed_methods)
        rep.check(not bad_method, "all file entries use DEFLATE",
                  "ok" if not bad_method
                  else "unexpected method(s): %s" % ", ".join(
                      "%d=%s" % (m, method_name(m)) for m in bad_method))

        # ---- comparison against the source tree ------------------------
        comparison = None
        if args.source:
            expected = collect_files(args.source,
                                     include_placeholders=args.include_placeholders)
            exp_map = dict((arc, abs_path) for abs_path, arc, _m in expected)
            pak_map = dict((i.filename, i) for i in files)
            missing = sorted(set(exp_map) - set(pak_map))
            extra = sorted(set(pak_map) - set(exp_map) - set(whitelist))
            mismatch = []
            crc_mismatch = []
            for arc, abs_path in sorted(exp_map.items()):
                if arc not in pak_map:
                    continue
                size_disk = os.path.getsize(abs_path)
                if size_disk != pak_map[arc].file_size:
                    mismatch.append("%s (disk %s vs pak %s)" % (
                        arc, human(size_disk), human(pak_map[arc].file_size)))
                    continue
                if crc32_of(abs_path) != pak_map[arc].CRC:
                    crc_mismatch.append(arc)
            rep.check(not missing, "every source file is in the pak",
                      "ok (%d files)" % len(exp_map) if not missing
                      else "missing: %s" % ", ".join(missing[:10]))
            rep.check(not extra, "no unexpected entries in the pak",
                      "ok" if not extra else "extra: %s" % ", ".join(extra[:10]))
            rep.check(not mismatch, "file sizes match the source tree",
                      "ok" if not mismatch else "mismatch: %s" % "; ".join(mismatch[:10]))
            rep.check(not crc_mismatch, "file CRCs match the source tree",
                      "ok" if not crc_mismatch
                      else "crc mismatch: %s" % ", ".join(crc_mismatch[:10]))
            comparison = {
                "source_files": len(exp_map),
                "pak_file_entries": len(pak_map),
                "missing": missing,
                "extra": extra,
                "size_mismatch": mismatch,
                "crc_mismatch": crc_mismatch,
            }

        entries = [{"name": i.filename, "is_dir": i.is_dir(),
                    "method": i.compress_type,
                    "method_name": method_name(i.compress_type),
                    "raw": i.file_size, "compressed": i.compress_size,
                    "crc32": "%08x" % i.CRC} for i in infos]

    if args.json:
        out = rep.as_dict()
        out["pak"] = os.path.abspath(args.pak)
        out["entries"] = entries
        out["comparison"] = comparison
        print(json.dumps(out, indent=2, ensure_ascii=False))
        return 1 if rep.failed else 0

    print("=" * 92)
    print("VERIFY: %s" % os.path.abspath(args.pak))
    print("  size on disk : %s bytes" % human(os.path.getsize(args.pak)))
    print("  sha256       : %s" % sha256_file(args.pak))
    print("  entries      : %d (%d files, %d dir entries)" % (
        len(entries), len([e for e in entries if not e["is_dir"]]),
        len([e for e in entries if e["is_dir"]])))
    print("-" * 92)
    for c in rep.checks:
        print("  [%s] %-46s %s" % ("PASS" if c["ok"] else "FAIL",
                                   c["check"], c["detail"]))
    print("-" * 92)
    print("  %-58s %-9s %12s %12s" % ("entry", "method", "raw bytes", "compressed"))
    for e in entries:
        print("  %-58s %-9s %12s %12s" % (
            e["name"][:58], e["method_name"], human(e["raw"]), human(e["compressed"])))
    print("-" * 92)
    if comparison:
        print("  source comparison: %d source files, %d pak file entries, "
              "%d missing, %d extra, %d size mismatch, %d crc mismatch" % (
                  comparison["source_files"], comparison["pak_file_entries"],
                  len(comparison["missing"]), len(comparison["extra"]),
                  len(comparison["size_mismatch"]), len(comparison["crc_mismatch"])))
    passed = len(rep.checks) - rep.failed
    print("  RESULT: %s (%d/%d checks passed)" % (
        "OK" if not rep.failed else "FAILED", passed, len(rep.checks)))
    return 1 if rep.failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
