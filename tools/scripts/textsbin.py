# -*- coding: utf-8 -*-
"""
textsbin.py - read / write / patch DL1 localisable text tables.

Target file: data/maps/common_texts_all.bin (shipped inside the per-language
packs DW/Data<Lang>.pak of Dying Light).

CONTAINER LAYOUT (measured 2026-11 against DW/DataEn.pak and DW/DataCn.pak,
not assumed):

    offset  size   meaning
    0       4      u32   version           (1 in every retail table)
    4       4      u32   entry_count
    8       ...    entry_count records, stored back to back:
                     u16   key_len         (bytes, ASCII)
                     u8[]  key             (key_len bytes)
                     u16   value_len       (UTF-16 code units, NOT bytes)
                     u16[] value           (value_len * 2 bytes, UTF-16LE)

MEASURED FACTS
  * EN and CN tables both hold exactly 20098 records. The u32 count field
    equals the number of records actually present.
  * There is NO index section and NO trailing padding: the last record ends
    exactly at EOF.
  * Keys are stored in insertion order and are NOT sorted.
  * Keys are pure ASCII (0 hits for non-ASCII keys in both tables).
  * Every language pack uses the SAME key order, so EN and CN tables are
    positional twins. A text patch therefore has to be applied to each
    language table separately.

PUBLIC API
    parse(path)              -> dict[str, str]      key -> value
    write(path, entries)     -> int                 bytes written
    upsert(entries, new)     -> dict[str, str]      new table
    serialize(entries)       -> bytes
    parse_bytes(data)        -> dict[str, str]

    Existing keys keep their position and get their value replaced.
    New keys are appended at the end of the table.

CLI
    python textsbin.py --selftest FILE [FILE ...]
    python textsbin.py parse FILE [--limit N] [--grep SUBSTR]
    python textsbin.py upsert BASE --out OUT (--set KEY=VALUE ... | --json FILE)
    python textsbin.py write OUT --json FILE
"""

import json
import os
import struct
import sys

VERSION = 1
_HDR = struct.Struct('<II')
_U16 = struct.Struct('<H')


class TextsBinError(Exception):
    pass


def _read_all(source):
    if hasattr(source, 'read'):
        data = source.read()
        if isinstance(data, str):
            data = data.encode('latin-1')
        return data
    with open(source, 'rb') as fh:
        return fh.read()


def parse_bytes(data):
    """Parse a text table held in memory -> ordered dict {key: value}."""
    if len(data) < _HDR.size:
        raise TextsBinError('file too short: %d bytes' % len(data))
    version, count = _HDR.unpack_from(data, 0)
    if version != VERSION:
        raise TextsBinError('unexpected version %d (expected %d)' % (version, VERSION))
    off = _HDR.size
    total = len(data)
    out = {}
    for idx in range(count):
        if off + 2 > total:
            raise TextsBinError('truncated: no key_len for record %d at 0x%x' % (idx, off))
        (klen,) = _U16.unpack_from(data, off)
        off += 2
        if off + klen + 2 > total:
            raise TextsBinError('truncated: key of record %d at 0x%x' % (idx, off))
        key = data[off:off + klen].decode('latin-1')
        off += klen
        (vlen,) = _U16.unpack_from(data, off)
        off += 2
        need = vlen * 2
        if off + need > total:
            raise TextsBinError('truncated: value of record %d at 0x%x' % (idx, off))
        out[key] = data[off:off + need].decode('utf-16-le')
        off += need
    if off != total:
        raise TextsBinError('trailing garbage: %d bytes after %d records' % (total - off, count))
    return out


def parse(file):
    """Parse a text table file -> dict {key: value} (insertion order kept)."""
    return parse_bytes(_read_all(file))


def serialize(entries):
    """Serialise a {key: value} mapping back into the binary container."""
    chunks = []
    count = 0
    for key, value in entries.items():
        kb = key.encode('latin-1')
        vb = value.encode('utf-16-le')
        vlen = len(vb) // 2
        if len(kb) > 0xFFFF:
            raise TextsBinError('key too long (%d bytes): %s' % (len(kb), key))
        if vlen > 0xFFFF:
            raise TextsBinError('value too long (%d chars) for key %s' % (vlen, key))
        chunks.append(_U16.pack(len(kb)))
        chunks.append(kb)
        chunks.append(_U16.pack(vlen))
        chunks.append(vb)
        count += 1
    return _HDR.pack(VERSION, count) + b''.join(chunks)


def write(file, entries):
    """Write {key: value} to a text table file. Returns bytes written."""
    blob = serialize(entries)
    if hasattr(file, 'write'):
        file.write(blob)
    else:
        with open(file, 'wb') as fh:
            fh.write(blob)
    return len(blob)


def upsert(entries, new):
    """Return a new table: existing keys keep position and get the new value,
    keys that do not exist yet are appended at the end."""
    out = dict(entries)
    for key, value in new.items():
        out[key] = value
    return out


def selftest(path, verbose=True):
    """parse -> serialise -> parse. Checks entry count, key set, every value,
    and additionally that the re-serialised bytes are identical to the
    original file (proves the container layout is fully understood)."""
    raw = _read_all(path)
    first = parse_bytes(raw)
    blob = serialize(first)
    second = parse_bytes(blob)

    checks = []
    checks.append(('entry count', len(first) == len(second), '%d -> %d' % (len(first), len(second))))
    checks.append(('key set', set(first.keys()) == set(second.keys()), 'symmetric difference: %d' % len(set(first) ^ set(second))))
    checks.append(('key order', list(first.keys()) == list(second.keys()), 'preserved' if list(first.keys()) == list(second.keys()) else 'CHANGED'))
    bad = [k for k in first if first[k] != second.get(k)]
    checks.append(('values', not bad, '%d mismatched' % len(bad)))
    checks.append(('byte-identical round trip', blob == raw, '%d bytes in, %d bytes out' % (len(raw), len(blob))))

    ok = all(c[1] for c in checks)
    if verbose:
        print('SELFTEST %s' % path)
        print('  entries: %d   header: version=%d count=%d' % (len(first), VERSION, len(first)))
        for name, passed, detail in checks:
            print('  [%s] %-28s %s' % ('PASS' if passed else 'FAIL', name, detail))
        print('  RESULT: %s' % ('PASS' if ok else 'FAIL'))
    return ok


def _cmd_parse(args):
    entries = parse(args.file)
    print('file: %s' % args.file)
    print('entries: %d' % len(entries))
    keys = list(entries.keys())
    if args.grep:
        keys = [k for k in keys if args.grep in k]
        print('matching %r: %d' % (args.grep, len(keys)))
    shown = keys if args.limit is None else keys[:args.limit]
    for k in shown:
        print('  %-42s | %s' % (k, entries[k]))
    return 0


def _load_json_map(path):
    with open(path, 'r', encoding='utf-8') as fh:
        data = json.load(fh)
    if not isinstance(data, dict):
        raise TextsBinError('%s does not contain a JSON object' % path)
    return data


def _cmd_upsert(args):
    base = parse(args.file)
    new = {}
    if args.json:
        new.update(_load_json_map(args.json))
    for pair in args.set or []:
        if '=' not in pair:
            raise TextsBinError('--set expects KEY=VALUE, got %r' % pair)
        key, value = pair.split('=', 1)
        new[key] = value
    before = len(base)
    added = [k for k in new if k not in base]
    replaced = [k for k in new if k in base]
    merged = upsert(base, new)
    written = write(args.out, merged)
    print('base   : %s (%d entries)' % (args.file, before))
    print('output : %s (%d entries, %d bytes)' % (args.out, len(merged), written))
    print('added   : %d  %s' % (len(added), added))
    print('replaced: %d  %s' % (len(replaced), replaced))
    return 0


def _cmd_write(args):
    entries = _load_json_map(args.json)
    written = write(args.out, entries)
    print('wrote %s (%d entries, %d bytes)' % (args.out, len(entries), written))
    return 0


def main(argv):
    argv = list(argv)
    if argv and argv[0] == 'parse':
        import argparse
        p = argparse.ArgumentParser(prog='textsbin.py parse')
        p.add_argument('file')
        p.add_argument('--limit', type=int, default=None)
        p.add_argument('--grep', default=None)
        return _cmd_parse(p.parse_args(argv[1:]))
    if argv and argv[0] == 'upsert':
        import argparse
        p = argparse.ArgumentParser(prog='textsbin.py upsert')
        p.add_argument('file')
        p.add_argument('--out', required=True)
        p.add_argument('--set', action='append')
        p.add_argument('--json', default=None)
        return _cmd_upsert(p.parse_args(argv[1:]))
    if argv and argv[0] == 'write':
        import argparse
        p = argparse.ArgumentParser(prog='textsbin.py write')
        p.add_argument('out')
        p.add_argument('--json', required=True)
        return _cmd_write(p.parse_args(argv[1:]))

    import argparse
    p = argparse.ArgumentParser(prog='textsbin.py', description='DL1 localisable text table tool')
    p.add_argument('--selftest', nargs='+', metavar='FILE', help='round-trip self test')
    args = p.parse_args(argv)

    if args.selftest:
        allok = True
        for f in args.selftest:
            allok = selftest(f) and allok
            print('')
        print('SELFTEST SUMMARY: %s' % ('ALL PASS' if allok else 'FAILURES PRESENT'))
        return 0 if allok else 1

    p.print_help()
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv[1:]))
    except TextsBinError as exc:
        sys.stderr.write('textsbin error: %s' % exc)
        sys.exit(2)
