#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""pak_common.py -- shared helpers for make_pak.py and verify_pak.py.

Stdlib only, so the packaging pipeline runs on a bare Windows python install.

Conventions encoded here (the evidence behind each of them is in
tasks/dyn-blades-build/report-packaging.md):

  * archive entries are relative paths that start with "data/" and use "/"
  * file entries are DEFLATE (zip CompressionMethod 8) - same as every
    shipped mod pak and as the official DW/Data0.pak
  * directory entries are optional; the official DW/Data0.pak has none
  * "placeholder.file" is the vanilla empty-archive marker of DW/Data3.pak
    (a 132 byte stub whose only entry is that file).  It is NOT required by
    the engine nor by DLMM, so it is never written by default.
"""

import hashlib
import os
import zlib

ARCHIVE_PREFIX = "data/"
BSLASH = chr(92)

#: files whose name ends with one of these are never packed (skeleton stubs)
DEFAULT_EXCLUDE_SUFFIXES = (".placeholder",)
#: exact file names that are never packed (bookkeeping next to the tree)
DEFAULT_EXCLUDE_NAMES = ("SKELETON.md", ".gitkeep", ".DS_Store", "Thumbs.db")
#: any path component starting with "." is skipped (.git, .svn, ...)
HIDDEN_PREFIX = "."

METHOD_NAMES = {0: "STORED", 8: "DEFLATE"}


def method_name(code):
    return METHOD_NAMES.get(code, "METHOD_%d" % code)


def is_excluded(relpath, include_placeholders=False):
    """True when the source-relative path must not end up in the archive."""
    parts = relpath.replace(BSLASH, "/").split("/")
    if any(p.startswith(HIDDEN_PREFIX) for p in parts):
        return True
    name = parts[-1]
    if name in DEFAULT_EXCLUDE_NAMES:
        return True
    if not include_placeholders and name.endswith(DEFAULT_EXCLUDE_SUFFIXES):
        return True
    return False


def collect_files(source_root, include_placeholders=False, auto_prefix=False):
    """Walk *source_root* and return [(abs_path, arcname, mtime), ...].

    arcname is the path inside the archive: POSIX separators, normally
    starting with "data/".  Files that do not start with "data/" are a hard
    error unless *auto_prefix* is set, in which case "data/" is prepended.
    """
    source_root = os.path.abspath(source_root)
    if not os.path.isdir(source_root):
        raise SystemExit("source directory not found: %s" % source_root)
    found = []
    problems = []
    for dirpath, dirnames, filenames in os.walk(source_root):
        dirnames.sort()
        for fn in sorted(filenames):
            abs_path = os.path.join(dirpath, fn)
            rel = os.path.relpath(abs_path, source_root).replace(BSLASH, "/")
            if is_excluded(rel, include_placeholders):
                continue
            if rel.startswith(ARCHIVE_PREFIX):
                arc = rel
            elif auto_prefix:
                arc = ARCHIVE_PREFIX + rel
            else:
                problems.append(rel)
                continue
            found.append((abs_path, arc, os.path.getmtime(abs_path)))
    if problems:
        raise SystemExit(
            "these files are not under 'data/' -- refusing to pack:\n  "
            + "\n  ".join(problems)
            + "\n(use --auto-prefix to prepend 'data/' automatically)")
    found.sort(key=lambda t: t[1])
    return found


def deflated_size(path, level=6):
    """Size of the raw-deflate stream zipfile would store for *path*.

    zipfile compresses with zlib.compressobj(level, DEFLATED, -15), so this
    matches the compressed size of the finished archive byte for byte.
    """
    comp = zlib.compressobj(level, zlib.DEFLATED, -15)
    total = 0
    with open(path, "rb") as fh:
        while True:
            chunk = fh.read(1 << 20)
            if not chunk:
                break
            total += len(comp.compress(chunk))
    total += len(comp.flush())
    return total


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def human(n):
    return "{:,}".format(int(n))
