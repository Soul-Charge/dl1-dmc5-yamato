#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""make_pak.py -- pack a build/pak/ tree into a Dying Light .pak (= plain zip).

Usage
-----
    python make_pak.py build/pak mod/MGRR_Blades.pak
    python make_pak.py build/pak mod/MGRR_Blades.pak --dry-run

Behaviour (matches the reference archives, evidence in
tasks/dyn-blades-build/report-packaging.md):

  * recursive, deterministic (entries sorted by archive path)
  * every entry path uses "/" and starts with "data/"
  * file entries are DEFLATE (CompressionMethod 8) - identical to all five
    shipped mod paks and to the official DW/Data0.pak
  * directory entries are OFF by default, again matching DW/Data0.pak;
    --with-dirs switches to the BuyAmmo/ExpX5 style
  * "placeholder.file" is OFF by default (it is the vanilla empty-archive
    marker of DW/Data3.pak, not a loader requirement); --with-placeholder
    reproduces the stub convention
  * skeleton stubs (*.placeholder) are skipped unless --include-placeholders
  * every entry is reported with its raw size, compressed size and method

Exit codes: 0 = ok, 1 = input error (bad source tree / nothing to pack).
"""

import argparse
import datetime
import os
import shutil
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pak_common import (  # noqa: E402
    ARCHIVE_PREFIX, collect_files, deflated_size, human, method_name,
    sha256_file,
)

DEFAULT_SOURCE = "build/pak"
DEFAULT_OUTPUT = "mod/MGRR_HF_Blades.pak"


def parse_date(text):
    try:
        return datetime.datetime.strptime(text, "%Y-%m-%d")
    except ValueError:
        raise SystemExit("--date expects YYYY-MM-DD, got %r" % text)


def dir_entries_for(arcnames):
    """Ordered list of parent directory paths (with trailing /) for the files."""
    dirs = set()
    for arc in arcnames:
        parts = arc.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            dirs.add("/".join(parts[:i]) + "/")
    return sorted(dirs)


def print_entry_table(entries, title):
    print(title)
    print("  %-58s %-9s %12s %12s %8s" % (
        "entry", "method", "raw bytes", "compressed", "ratio"))
    raw_total = 0
    comp_total = 0
    for name, method, raw, comp in entries:
        ratio = (comp / float(raw)) if raw else 0.0
        raw_total += raw
        comp_total += comp
        print("  %-58s %-9s %12s %12s %8.4f" % (
            name[:58], method_name(method), human(raw), human(comp), ratio))
    print("  %-58s %-9s %12s %12s" % ("TOTAL (%d entries)" % len(entries), "",
                                     human(raw_total), human(comp_total)))
    return raw_total, comp_total


def main(argv):
    ap = argparse.ArgumentParser(
        description="Pack a build/pak/ tree into a Dying Light .pak (zip).")
    ap.add_argument("source", nargs="?", default=DEFAULT_SOURCE,
                    help="source directory containing data/ (default: %s)" % DEFAULT_SOURCE)
    ap.add_argument("output", nargs="?", default=DEFAULT_OUTPUT,
                    help="output .pak path (default: %s)" % DEFAULT_OUTPUT)
    ap.add_argument("--dry-run", action="store_true",
                    help="report what would be packed, write nothing")
    ap.add_argument("--with-dirs", action="store_true",
                    help="write explicit directory entries (BuyAmmo/ExpX5 style); "
                         "default matches official DW/Data0.pak (no dir entries)")
    ap.add_argument("--with-placeholder", action="store_true",
                    help="add the vanilla 0-byte placeholder.file stub entry")
    ap.add_argument("--include-placeholders", action="store_true",
                    help="also pack *.placeholder skeleton stubs (debug only)")
    ap.add_argument("--auto-prefix", action="store_true",
                    help="prepend data/ to entries that do not already start with it")
    ap.add_argument("--compress-level", type=int, default=6,
                    help="deflate level 0-9 (default 6)")
    ap.add_argument("--stored", action="store_true",
                    help="use STORED instead of DEFLATE (not recommended)")
    ap.add_argument("--date", default=None,
                    help="force one YYYY-MM-DD timestamp for every entry")
    args = ap.parse_args(argv)

    if not 0 <= args.compress_level <= 9:
        raise SystemExit("--compress-level must be 0..9")

    files = collect_files(args.source, include_placeholders=args.include_placeholders,
                          auto_prefix=args.auto_prefix)
    if not files:
        raise SystemExit(
            "nothing to pack: %s contains no packable file "
            "(only *.placeholder stubs? use --include-placeholders to see them)" %
            os.path.abspath(args.source))

    method = zipfile.ZIP_STORED if args.stored else zipfile.ZIP_DEFLATED
    forced_date = parse_date(args.date) if args.date else None

    # ---- dry run -------------------------------------------------------
    if args.dry_run:
        entries = []
        for abs_path, arc, _mtime in files:
            raw = os.path.getsize(abs_path)
            comp = raw if args.stored else deflated_size(abs_path, args.compress_level)
            entries.append((arc, method, raw, comp))
        if args.with_dirs:
            for d in dir_entries_for([e[0] for e in entries]):
                entries.append((d, zipfile.ZIP_STORED, 0, 0))
        if args.with_placeholder:
            entries.append(("placeholder.file", zipfile.ZIP_DEFLATED, 0, 2))
        print("DRY RUN -- nothing written")
        print("  source : %s" % os.path.abspath(args.source))
        print("  output : %s" % os.path.abspath(args.output))
        print("  method : %s" % method_name(method))
        raw_total, comp_total = print_entry_table(entries, "  entries:")
        print("  dry-run done -- no file written")
        return 0

    # ---- write ---------------------------------------------------------
    out_path = os.path.abspath(args.output)
    out_dir = os.path.dirname(out_path)
    if out_dir and not os.path.isdir(out_dir):
        os.makedirs(out_dir, exist_ok=True)

    with zipfile.ZipFile(out_path, "w", compression=method,
                         compresslevel=None if args.stored else args.compress_level) as zf:
        if args.with_dirs:
            for d in dir_entries_for([arc for _a, arc, _m in files]):
                zi = zipfile.ZipInfo(d, date_time=_dt(forced_date))
                zi.compress_type = zipfile.ZIP_STORED
                zi.external_attr = (0o40755 << 16) | 0x10
                zf.writestr(zi, b"")
        if args.with_placeholder:
            zi = zipfile.ZipInfo("placeholder.file", date_time=_dt(forced_date))
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = 0o600 << 16
            zf.writestr(zi, b"")
        for abs_path, arc, mtime in files:
            if forced_date is None:
                # zf.write() stats the file first -> local header carries the
                # real sizes -> general purpose flag 0x0000, exactly like the
                # official DW/Data0.pak (BuyAmmoOnHard.pak uses 0x0008 instead).
                zf.write(abs_path, arc, compress_type=method,
                         compresslevel=None if args.stored else args.compress_level)
            else:
                zi = zipfile.ZipInfo(arc, date_time=forced_date.timetuple()[:6])
                zi.compress_type = method
                zi.external_attr = 0o600 << 16
                with zf.open(zi, "w") as dst, open(abs_path, "rb") as src:
                    shutil.copyfileobj(src, dst, 1 << 20)

    # ---- report from the finished archive -------------------------------
    with zipfile.ZipFile(out_path, "r") as zf:
        entries = [(i.filename, i.compress_type, i.file_size, i.compress_size)
                   for i in zf.infolist()]
    raw_total, comp_total = print_entry_table(entries, "packed entries:")

    print("  source   : %s" % os.path.abspath(args.source))
    print("  output   : %s (%s bytes on disk)" % (out_path, human(os.path.getsize(out_path))))
    print("  sha256   : %s" % sha256_file(out_path))
    print("  done.")
    return 0


def _dt(forced):
    if forced is not None:
        return forced.timetuple()[:6]
    return datetime.datetime.now().timetuple()[:6]


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
