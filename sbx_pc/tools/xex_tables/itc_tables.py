"""Finds every TABLES.xml table in the other disc's executable (build "itc") and writes
its <Build Id="itc"> into TABLES.xml: where the table's bytes are in that image and
the corrections that make them SBX's, so the launcher dumps the same table files
from either disc (src/launcher/table_dump.h, "Other builds").

  python tools/xex_tables/itc_tables.py --sbx SBX.image --itc ITC.image
        --translation translation.tsv --address-map itc_address_map.tsv
        [--schema data/TABLES.xml] [--write] [--report tools/xex_tables/itc_tables.tsv]

Run from sbx_pc/. SBX.image and ITC.image are image maps (the launcher's format,
image_map.h: ITC.image is what an install from the other disc writes);
translation.tsv is image_compare.py's, itc_address_map.tsv itc_map.py's (both
from the two executables' flat images). `sbx --dump-image <disc or default.xex>
--out DIR` writes both inputs of each build: DIR/<id>.flat and DIR/<PREFIX>.image. Only addresses and corrections are
written, never either game's bytes (a delta gives SBX's value only with the other disc's).

Each table is located (as one piece, or in pieces where the data moved):
candidates are the code's address map, the comparison's copied runs and word
pairs, and a unique copy of the table's bytes; the one matching the most bytes
wins (alike: equal, an address in both, or archive ids a few apart; ties go to
where the code or a pointer says). A table that still differs is located again
with what the others' pointers give, and as one piece where that makes less to
write; a piece with no counterpart takes its neighbor's place. What still
differs in the bytes the table file is made from becomes:
  Pointer   a word holding an image address: SBX's address (layout, not data)
  IdShift   an archive id: the other build's id minus the shift of the id range
            it's in (ranges of 3 or more ids moved by the same amount, the
            archive's extra entries; printed)
  Delta     the rest, data that genuinely differs: SBX's value minus the other
            build's, per number in the field's type (wrapping integer arithmetic;
            a float's bits), per byte (mod 256) for text and raw bytes. Written
            to data/itc_corrections/itc.xml (one <Deltas> per table, the table's
            <Build Id="itc"> says how many); only the numbers and bytes that differ,
            a column of rows or a run of bytes per <Delta>.
The report lists the tables with deltas (name, bytes, differing bytes, deltas).
"""
import argparse
import bisect
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'derex'))
import image_data  # noqa: E402
import table_files  # noqa: E402

BUILD = 'itc'
ID_LOW, ID_HIGH = 0x5000, 0x6400  # BUILD and BUILD_CRS ids
ID_RUN = 3  # ids in a range that moved together
ID_GAP = 256  # ids a range spans between two seen ones
CORRECTIONS = os.path.join('itc_corrections', 'itc.xml')  # beside TABLES.xml
BYTE_GAP = 4  # equal bytes a run of byte deltas spans
ZERO_GAP = 2  # unchanged numbers a column of deltas spans


class Flat:
    """An image map's bytes by address (zeros outside the stored bytes)."""

    def __init__(self, path):
        m = image_data.read_image_map(path)
        self.base, self.size, self.data = m.base, m.image_size, m.data
        self.sections = [(s.start, s.end) for s in m.sections]

    def has(self, a, n):
        return any(s <= a and a + n <= e for s, e in self.sections)

    def get(self, a, n):
        return bytes(self.data[a - self.base:a - self.base + n])

    def word(self, a):
        return int.from_bytes(self.get(a, 4), 'big')

    def is_address(self, v):
        return self.base <= v < self.base + self.size


def read_tsv(path):
    return [line.rstrip('\n').split('\t') for line in open(path) if line.strip() and not line.startswith('#')]


class Candidates:
    def __init__(self, translation, address_map, itc):
        self.runs = sorted((int(r[1], 16), int(r[3], 16), int(r[2])) for r in translation if r[0] == 'copy')
        self.run_starts = [r[0] for r in self.runs]
        self.words = {int(r[1], 16): int(r[2], 16) for r in translation if r[0] in ('code', 'data', 'other', 'toc')}
        self.amap = sorted((int(r[0], 16), int(r[1], 16)) for r in address_map[1:])
        self.amap_starts = [a for a, _ in self.amap]
        self.itc = itc
        self.targets = {}  # SBX address -> the other build's, from the located tables' pointers

    def run_delta(self, a):
        j = bisect.bisect_right(self.run_starts, a) - 1
        if j >= 0 and self.runs[j][0] <= a < self.runs[j][0] + self.runs[j][2]:
            return self.runs[j][1] - self.runs[j][0]
        w = self.words.get(a & ~3)
        return None if w is None else w - (a & ~3)

    def near(self, a, n):
        out = set()
        j = bisect.bisect_left(self.amap_starts, a - 64)
        while j < len(self.amap) and self.amap[j][0] < a + n + 64:
            out.add(self.amap[j][1] - self.amap[j][0])
            j += 1
        out |= {d for x, d in self.targets.items() if a <= x < a + n}
        for k in range(0, n, 4):
            d = self.run_delta(a + k)
            if d is not None:
                out.add(d)
        return out

    def content(self, sbx, a, n):
        out = set()
        blob = sbx.get(a, n)
        for off in range(0, max(1, n - 7), max(4, n // 4)):
            piece = blob[off:off + 32]
            if len(piece) < 8 or len(piece.strip(b'\0')) < 6:
                continue
            hits = [m.start() for m in re.finditer(re.escape(piece), self.itc.data)][:5]
            if 0 < len(hits) <= 4:
                out |= {self.itc.base + h - (a + off) for h in hits}
        return out


def is_id_pair(x, y):
    return ID_LOW <= x < ID_HIGH and ID_LOW <= y < ID_HIGH and abs(x - y) <= 8


def score(sbx, itc, a, n, d):
    """Bytes alike: equal, or a word that is an address in both, or an archive id in both a few apart."""
    if d is None or not itc.has(a + d, n):
        return -1
    x, y = sbx.get(a, n), itc.get(a + d, n)
    if x == y:
        return n
    ok = 0
    k = 0
    while k < n:
        if (a + k) % 4 == 0 and k + 4 <= n:
            xw, yw = x[k:k + 4], y[k:k + 4]
            xv, yv = int.from_bytes(xw, 'big'), int.from_bytes(yw, 'big')
            if xw == yw or (sbx.is_address(xv) and itc.is_address(yv)) or is_id_pair(xv, yv):
                ok += 4
            k += 4
        else:
            ok += x[k] == y[k]
            k += 1
    return ok


def best(sbx, itc, cand, a, n, extra=()):
    ds = cand.near(a, n) | {d for d in extra if d is not None}
    scored = {d: score(sbx, itc, a, n, d) for d in ds}
    if not scored or max(scored.values()) < n:
        for d in cand.content(sbx, a, n):
            scored[d] = score(sbx, itc, a, n, d)
    if not scored:
        return None, -1
    # Ties: where a located table's pointer or the code says the table is.
    j = bisect.bisect_left(cand.amap_starts, a)
    said = {cand.targets.get(a)}
    if j < len(cand.amap) and cand.amap[j][0] == a:
        said.add(cand.amap[j][1] - a)
    d = max(scored, key=lambda d: (scored[d], d in said, -abs(d)))
    return d, scored[d]


def locate(t, sbx, itc, cand):
    """[(offset in the table's bytes, size, delta)] covering the table."""
    spans = t.spans()
    if t.kind == 'constants':
        out, at = [], 0
        for a, n in spans:
            d, _ = best(sbx, itc, cand, a, n)
            out.append((at, n, d))
            at += n
        return out
    (a, n), = spans
    d, s = best(sbx, itc, cand, a, n)
    if s == n:
        return [(0, n, d)]
    # In pieces: the comparison's runs, gaps taking a neighbor's delta.
    deltas = [cand.run_delta(a + k) for k in range(n)]
    for k in range(n):
        if deltas[k] is None:
            deltas[k] = next((deltas[j] for j in range(k - 1, -1, -1) if deltas[j] is not None), None)
    for k in range(n - 1, -1, -1):
        if deltas[k] is None:
            deltas[k] = next((deltas[j] for j in range(k + 1, n) if deltas[j] is not None), d)
    out, k = [], 0
    while k < n:
        j = k
        while j < n and deltas[j] == deltas[k] and j - k < 256:
            j += 1
        pd, _ = best(sbx, itc, cand, a + k, j - k, [deltas[k], d])
        out.append((k, j - k, pd))
        k = j
    return out


def sbx_address(t, offset):
    at = 0
    for a, n in t.spans():
        if offset < at + n:
            return a + offset - at
        at += n
    raise ValueError(offset)


def written_offsets(t):
    """The table bytes its file is made from (a rows table: its fields)."""
    out = set()
    if t.typed and t.kind != 'constants':
        for r in range(t.count):
            for f in t.fields:
                o = r * t.stride + f.offset
                out.update(range(o, o + f.bytes))
    else:
        out.update(range(t.nbytes))
    return out


def compare(t, sbx, itc, pieces):
    """The differing words of the table's written bytes: [(offset, sbx word, itc word or None)], and the bytes
    that differ outside any word."""
    words, loose = {}, 0
    written = written_offsets(t)
    for off, n, d in pieces:
        if d is None:
            continue
        for k in range(off, off + n):
            if k not in written:
                continue
            a = sbx_address(t, k)
            if itc.has(a + d, 1) and sbx.get(a, 1) == itc.get(a + d, 1):
                continue
            w = a & ~3
            wo = k - (a - w)
            if wo < 0 or wo + 4 > t.nbytes or sbx_address(t, wo) != w or sbx_address(t, wo + 3) != w + 3:
                loose += 1
                continue
            if wo not in words:
                words[wo] = (int.from_bytes(sbx.get(w, 4), 'little' if t.little else 'big'),
                             int.from_bytes(itc.get(w + d, 4), 'little' if t.little else 'big')
                             if itc.has(w + d, 4) else None)
    return words, loose


def id_ranges(pairs):
    """[(first, last, shift)] in SBX's ids: runs of ID_RUN or more ids (no gap over ID_GAP) moved by one shift."""
    by_id = {}
    for s, i in pairs:
        by_id.setdefault(s, set()).add(i - s)
    ids = sorted(s for s, shifts in by_id.items() if len(shifts) == 1)
    ranges, run = [], []
    for s in ids:
        shift = next(iter(by_id[s]))
        if run and (shift != run[-1][1] or s - run[-1][0] > ID_GAP):
            ranges.append(run)
            run = []
        run.append((s, shift))
    ranges.append(run)
    return [(r[0][0], r[-1][0], r[0][1]) for r in ranges if len(r) >= ID_RUN and r[0][1]]


def fill_missing(t, pieces, sbx, itc, cand):
    """A piece with no counterpart (or out of the other image) reads its neighbor's place, else the
    nearest place the address map gives: the deltas then carry the bytes."""
    known = [d for _, n, d in sorted(pieces, key=lambda p: -p[1]) if d is not None]
    out = []
    for off, n, d in pieces:
        a = sbx_address(t, off)
        if d is None or not itc.has(a + d, n):
            j = bisect.bisect_left(cand.amap_starts, a)
            nearest = [cand.amap[k][1] - cand.amap[k][0] for k in (j - 1, j) if 0 <= k < len(cand.amap)]
            options = [x for x in known + sorted(cand.near(a, n), key=abs) + nearest if itc.has(a + x, n)]
            if not options:
                raise SystemExit(f'{t.name}: no place in the other image for +{off} ({n} bytes)')
            d = max(options, key=lambda x: score(sbx, itc, a, n, x))
        out.append((off, n, d))
    return out


def units(t):
    """{offset: (size, type)} for the numbers the table's file holds; text and raw bytes as (1, None)."""
    out = {}
    if not t.typed:
        return {k: (1, None) for k in range(t.nbytes)}
    rows = 1 if t.kind == 'constants' else t.count
    for r in range(rows):
        for f in t.fields:
            o = r * t.stride + f.offset
            if f.text:
                out.update({o + k: (1, None) for k in range(f.size)})
            else:
                size = table_files.SIZES[f.type]
                out.update({o + k * size: (size, f.type) for k in range(f.count)})
    return out


def signed(v, size):
    v &= (1 << 8 * size) - 1
    return v - (1 << 8 * size) if v >> (8 * size - 1) else v


def repeats(values):
    """'v v v' with a value repeated 3 or more times as 'v*n'."""
    out = []
    for v in values:
        if out and out[-1][0] == v:
            out[-1][1] += 1
        else:
            out.append([v, 1])
    return ' '.join(f'{v}*{n}' if n >= 3 else ' '.join([str(v)] * n) for v, n in out)


def apply_deltas(t, data, elements):
    """The launcher's reading of the <Delta> elements (table_dump.cpp, ApplyDeltas), over `data`."""
    order = 'little' if t.little else 'big'
    for e in elements:
        at = int(re.search(r'Offset="(\d+)"', e).group(1))
        raw = re.search(r'Bytes="([0-9a-f]*)"', e)
        if raw:
            for k, v in enumerate(bytes.fromhex(raw.group(1))):
                data[at + k] = (data[at + k] + v) & 0xFF
            continue
        kind = re.search(r'Type="(\w+)"', e).group(1)
        size = table_files.SIZES[kind]
        stride = re.search(r'Stride="(\d+)"', e)
        step = int(stride.group(1)) if stride else size
        values = []
        for token in re.search(r'Values="([^"]*)"', e).group(1).split():
            v, _, n = token.partition('*')
            values += [int(v)] * int(n or 1)
        for v in values:
            old = int.from_bytes(data[at:at + size], order)
            data[at:at + size] = ((old + v) & ((1 << 8 * size) - 1)).to_bytes(size, order)
            at += step
    return data


def deltas(t, want, have):
    """<Delta> elements turning `have` (the other build's bytes, corrected) into `want` (SBX's)."""
    order = 'little' if t.little else 'big'
    us = units(t)

    def delta(o):
        size, _ = us[o]
        return signed(int.from_bytes(want[o:o + size], order) - int.from_bytes(have[o:o + size], order), size)

    differ = sorted(o for o, (size, _) in us.items() if want[o:o + size] != have[o:o + size])
    out = []
    # Bytes: runs, spanning a few equal bytes.
    run = []
    for o in [o for o in differ if us[o][1] is None] + [None]:
        if run and (o is None or o - run[-1] > BYTE_GAP + 1 or
                    any(us.get(k, (0, 0))[1] is not None for k in range(run[-1] + 1, o))):
            body = bytes((want[k] - have[k]) & 0xFF for k in range(run[0], run[-1] + 1)).hex()
            out.append((run[0], f'<Delta Offset="{run[0]}" Bytes="{body}"/>'))
            run = []
        if o is not None:
            run.append(o)
    # Numbers: a column (or a run) of one type at one step, spanning a few unchanged numbers.
    numbers = [o for o in differ if us[o][1] is not None]
    left = set(numbers)

    def column(first, step):
        taken, zeros, o = [first], [], first + step
        while us.get(o, (0, None))[1] == us[first][1] and (o in left or o not in differ):
            if o in left:
                taken += zeros + [o]
                zeros = []
            elif len(zeros) == ZERO_GAP:
                break
            else:
                zeros.append(o)
            o += step
        return taken

    for i, first in enumerate(numbers):
        if first not in left:
            continue
        size, kind = us[first]
        best_run = [first]
        for other in [o for o in numbers[i + 1:] if o in left and us[o][1] == kind][:32]:
            r = column(first, other - first)
            if sum(o in left for o in r) > sum(o in left for o in best_run):
                best_run = r
        left -= set(best_run)
        step = best_run[1] - best_run[0] if len(best_run) > 1 else size
        stride = f' Stride="{step}"' if step != size else ''
        values = repeats([delta(o) for o in best_run])
        out.append((first, f'<Delta Offset="{first}"{stride} Type="{kind}" Values="{values}"/>'))
    return [e for _, e in sorted(out)], len(set(k for o in differ for k in range(o, o + us[o][0])))


def corrected(t, sbx, itc, pieces, words, ranges):
    """The table's bytes from the other build with its pointers and id shifts made SBX's; the
    Pointer and IdShift elements."""
    have = bytearray()
    for off, n, d in pieces:
        have += itc.get(sbx_address(t, off) + d, n)
    order = 'little' if t.little else 'big'
    fixes = []
    for off in sorted(words):
        s, i = words[off]
        if sbx.is_address(s):
            fixes.append(f'<Pointer Offset="{off}" Value="{s:08X}"/>')
            have[off:off + 4] = s.to_bytes(4, order)
            continue
        shift = next((sh for first, last, sh in ranges if first <= s <= last and i - s == sh), None)
        if i is not None and shift is not None:
            fixes.append(f'<IdShift Offset="{off}" Shift="{shift}"/>')
            have[off:off + 4] = (i - shift).to_bytes(4, order)
    return bytes(have), fixes


def build_of(t, sbx, itc, pieces, words, ranges):
    """(the <Build Id="itc"> text, its deltas, differing bytes)."""
    want = b''.join(sbx.get(a, n) for a, n in t.spans())
    have, fixes = corrected(t, sbx, itc, pieces, words, ranges)
    elements, differ = deltas(t, want, have)
    made = apply_deltas(t, bytearray(have), elements)
    bad = [o for o, (size, _) in units(t).items() if made[o:o + size] != want[o:o + size]]
    if bad:
        raise SystemExit(f'{t.name}: the deltas don\'t give SBX\'s bytes at +{bad[0]}')
    base = max(pieces, key=lambda p: p[1])[2]
    body = ''.join(f'<Move Offset="{o}" Size="{n}" Address="{sbx_address(t, o) + d:08X}"/>'
                   for o, n, d in pieces if d != base) + ''.join(fixes)
    head = f'<Build Id="{BUILD}" Address="{t.address + base:08X}"' + (f' Deltas="{len(elements)}"' if elements else '')
    return head + (f'>{body}</Build>' if body else '/>'), elements, differ


def write_corrections(path, deltas_of):
    lines = ['<?xml version="1.0" encoding="utf-8"?>',
             '<!-- Generated by tools/xex_tables/itc_tables.py: what the other disc\'s executable (build itc) has',
             '     differently in each table, as deltas over its bytes (src/launcher/table_dump.h, "Other builds").',
             '     Differences only: they make SBX\'s table files from that disc\'s data and mean nothing without it. -->',
             f'<Corrections Build="{BUILD}">']
    for name, elements in deltas_of:
        lines.append(f'  <Deltas Table="{name}">')
        lines += ['    ' + e for e in elements]
        lines.append('  </Deltas>')
    lines.append('</Corrections>')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', newline='\n') as o:
        o.write('\n'.join(lines) + '\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--sbx', required=True)
    ap.add_argument('--itc', required=True)
    ap.add_argument('--translation', required=True)
    ap.add_argument('--address-map', required=True)
    ap.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'))
    ap.add_argument('--report', default=os.path.join('tools', 'xex_tables', 'itc_tables.tsv'))
    ap.add_argument('--write', action='store_true',
                    help="write the itc builds into the schema, the deltas to itc_corrections/itc.xml beside it")
    a = ap.parse_args()
    sbx, itc = Flat(a.sbx), Flat(a.itc)
    cand = Candidates(read_tsv(a.translation), read_tsv(a.address_map), itc)
    schema = [t for t in table_files.read_schema(a.schema) if t.address]

    found = {}
    for t in schema:
        pieces = locate(t, sbx, itc, cand)
        found[t.name] = (pieces,) + compare(t, sbx, itc, pieces)
    # The pointers in what's placed say where the tables they point at are: place the ones that
    # still differ again with that.
    cand.targets = {s: i - s for _, words, _ in found.values() for s, i in words.values()
                    if i is not None and sbx.is_address(s) and itc.is_address(i)}
    for t in schema:
        pieces, words, loose = found[t.name]
        if words or loose or any(d is None for _, _, d in pieces):
            pieces = locate(t, sbx, itc, cand)
            found[t.name] = (pieces,) + compare(t, sbx, itc, pieces)
    pairs = [(s, i) for _, words, _ in found.values() for s, i in words.values()
             if i is not None and s != i and is_id_pair(s, i)]
    ranges = id_ranges(pairs)
    for first, last, shift in ranges:
        print(f'ids {first}-{last}: {shift:+d}')

    builds, report, deltas_of = {}, [], []
    counts = collections.Counter()
    for t in schema:
        pieces, words, loose = found[t.name]
        pieces = fill_missing(t, pieces, sbx, itc, cand)
        build, elements, differ = build_of(t, sbx, itc, pieces, words, ranges)
        if elements and t.kind != 'constants':
            # Data that differs may sit better as one piece where the code reads it.
            d, _ = best(sbx, itc, cand, t.address, t.nbytes)
            if d is not None and itc.has(t.address + d, t.nbytes):
                whole = [(0, t.nbytes, d)]
                other = build_of(t, sbx, itc, whole, compare(t, sbx, itc, whole)[0], ranges)
                if len(other[0]) + sum(map(len, other[1])) < len(build) + sum(map(len, elements)):
                    build, elements, differ = other
        builds[t.name] = build
        kind = 'differ' if elements else 'corrected' if build.endswith('</Build>') else 'same'
        counts[kind] += 1
        if elements:
            deltas_of.append((t.name, elements))
            report.append((t.name, t.nbytes, differ, len(elements)))
    for key, tag in (('moves', '<Move '), ('pointers', '<Pointer '), ('shifts', '<IdShift ')):
        counts[key] = sum(b.count(tag) for b in builds.values())
    total = sum(t.nbytes for t in schema)
    print(f'{len(schema)} tables ({total} bytes): {counts["same"]} the same, {counts["corrected"]} corrected '
          f'({counts["moves"]} moved pieces, {counts["pointers"]} pointers, {counts["shifts"]} id shifts), '
          f'{counts["differ"]} with deltas ({sum(r[1] for r in report)} bytes; {sum(r[2] for r in report)} differ, '
          f'{sum(r[3] for r in report)} deltas)')

    with open(a.report, 'w', newline='\n') as o:
        o.write('# The tables whose data differs in the other disc\'s executable (build itc): deltas make them SBX\'s '
                '(itc_tables.py).\ntable\tbytes\tdiffering\tdeltas\n')
        for r in sorted(report, key=lambda r: (r[0].startswith('Unnamed_'), -r[2])):
            o.write('\t'.join(map(str, r)) + '\n')
    if a.write:
        corrections = os.path.join(os.path.dirname(a.schema), CORRECTIONS)
        write_corrections(corrections, deltas_of)
        print(f'{corrections}: {os.path.getsize(corrections)} bytes')
        text = open(a.schema, newline='').read()
        text = re.sub(r'<Build Id="itc"[^>]*?(/>|>.*?</Build>)', '', text)
        ref = f'<Corrections Build="{BUILD}" File="{CORRECTIONS.replace(os.sep, "/")}"/>'
        if ref not in text:
            text = re.sub(r'(<Tables [^>]*>)(\r?\n)', lambda m: m.group(1) + m.group(2) + '  ' + ref + m.group(2),
                          text, count=1)

        def add(m):
            name = m.group(1)
            return m.group(0) + builds.get(name, '')
        text = re.sub(r'<Table Name="([^"]+)"[^>]*>\s*<Build Id="sbx"[^>]*/>', add, text)
        open(a.schema, 'w', newline='').write(text)


if __name__ == '__main__':
    main()
