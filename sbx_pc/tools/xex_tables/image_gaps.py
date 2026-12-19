"""What image_compare.py couldn't find in ITC's image: SBX's data bytes with no
aligned copy, after every pointer word is counted as covered (a pointer's
value is an SBX address, which a table can carry). Each missing stretch is
attributed to the object it sits in (the nearest address below it that SBX's
code forms or a pointer word names), that object's readers (SBX functions
forming its address) and their area, and a guess at what it holds.

  py image_gaps.py SBX_IMAGE DIR [--areas libmap.pkl] [--native overrides.json]

DIR is image_compare.py's output folder. Writes DIR/gaps.tsv and
DIR/gaps_summary.txt.
"""
import argparse
import bisect
import collections
import csv
import json
import os
import pickle
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import image_compare as ic  # noqa: E402
import itc_map  # noqa: E402

RECOMP = os.path.dirname(os.path.dirname(HERE))


def guess(blob):
    if not blob.strip(b'\0'):
        return 'zeros'
    printable = sum(1 for c in blob if 32 <= c < 127 or c in (0, 10, 13))
    if printable >= 0.9 * len(blob):
        return 'text'
    if len(blob) >= 8 and sum(1 for k in range(0, len(blob) - 1, 2) if blob[k] == 0 and 32 <= blob[k + 1] < 127) \
            >= 0.6 * len(blob) / 2:
        return 'wide text'
    words = [struct.unpack_from('>I', blob, k)[0] for k in range(0, len(blob) - 3, 4)]
    if words:
        floats = sum(1 for w in words if w and 0x30000000 <= (w & 0x7FFFFFFF) <= 0x4B000000)
        small = sum(1 for w in words if w < 0x10000)
        if floats >= 0.6 * len(words):
            return 'floats'
        if small >= 0.6 * len(words):
            return 'small integers'
        pairs = sum(1 for k in range(0, len(blob) - 1, 2)
                    if (0x81 <= blob[k] <= 0x9F or 0xE0 <= blob[k] <= 0xEF) and 0x40 <= blob[k + 1] <= 0xFC)
        if pairs >= 0.4 * len(blob) / 2:
            return 'Japanese text (Shift JIS)'
    return 'binary'


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('sbx')
    ap.add_argument('dir')
    ap.add_argument('--areas', default='/home/claude/a/libmap.pkl')
    ap.add_argument('--native', default=None, help='overrides.json: address -> file of the native override')
    ap.add_argument('--reachable', help="C0's reachable.tsv (functions still recompiled and reached)")
    ap.add_argument('--tables', help="TABLES.xml: report which of the typed tables the translation covers")
    ap.add_argument('--sbx-table', default=os.path.join(RECOMP, 'generated', 'default', 'sbx_init.cpp'))
    a = ap.parse_args()
    img = ic.Image(a.sbx)
    areas = pickle.load(open(a.areas, 'rb')) if os.path.exists(a.areas) else {}
    native = json.load(open(a.native)) if a.native else {}
    reachable = set()
    if a.reachable:
        reachable = {r['addr'] for r in csv.DictReader(open(a.reachable), delimiter='\t', quoting=csv.QUOTE_NONE)}

    pointer_words = {}
    for r in csv.DictReader(open(os.path.join(a.dir, 'pointers.tsv')), delimiter='\t', quoting=csv.QUOTE_NONE):
        pointer_words[int(r['sbx_at'], 16)] = int(r['sbx_value'], 16)
    native_refs = {int(r['address'], 16): r['files'] for r in
                   csv.DictReader(open(os.path.join(a.dir, 'native_refs.tsv')), delimiter='\t', quoting=csv.QUOTE_NONE)}

    # Who forms which data address.
    starts = {int(x, 16) for x in re.findall(r'\{ 0x([0-9A-F]{8}), sub_', open(a.sbx_table).read())}
    bounds = ic.function_bounds(img, starts)
    ranges = [(s, e) for n, s, e in img.sections if n in ('.rdata', '.data')]
    is_data = lambda v: v < ic.BASE + 0x600 or any(s <= v < e for s, e in ranges)  # noqa: E731
    readers = collections.defaultdict(set)
    for f, e in bounds.items():
        for v in itc_map.data_refs(img.bytes, f, e, is_data):
            readers[v].add(f)
    named = sorted(set(readers) | {v for v in pointer_words.values() if is_data(v)} | set(native_refs))

    # Missing stretches, pointer words excluded.
    gaps = []
    for r in csv.DictReader(open(os.path.join(a.dir, 'data_missing.tsv')), delimiter='\t', quoting=csv.QUOTE_NONE):
        s, e = int(r['sbx_start'], 16), int(r['sbx_end'], 16)
        cur = None
        for x in range(s, e):
            if (x & ~3) in pointer_words:
                cur = None
                continue
            if cur and cur[1] == x:
                cur[1] += 1
            else:
                cur = [x, x + 1]
                gaps.append(cur)
    by_area = collections.Counter()
    by_kind = collections.Counter()
    by_native = collections.Counter()
    rows = []
    for s, e in gaps:
        blob = img.bytes[s - ic.BASE:e - ic.BASE]
        if not blob.strip(b'\0'):
            continue  # zero bytes: a builder writes zeros wherever nothing else is written
        j = bisect.bisect_right(named, s) - 1
        obj = named[j] if j >= 0 else s
        inside = named[bisect.bisect_left(named, s):bisect.bisect_left(named, e)]
        funcs = set()
        for v in [obj] + inside:
            funcs |= readers.get(v, set())
        area_set = sorted({areas.get(f'{f:08X}', 'game') for f in funcs})
        if not area_set:  # nothing forms this object's address: the area of the nearest object below that has readers
            k = j
            while k >= 0 and not readers.get(named[k]) and s - named[k] < 0x8000:
                k -= 1
            near = readers.get(named[k], set()) if k >= 0 else set()
            area_set = ['near ' + '+'.join(sorted({areas.get(f'{f:08X}', 'game') for f in near}))] if near \
                else ['(no code reference)']
        is_native = sorted({native.get(f'{f:08X}', '') for f in funcs} - {''})
        nref = sorted({native_refs[v] for v in [obj] + inside if v in native_refs})
        kind = guess(blob)
        area = area_set[0] if len(area_set) == 1 else '+'.join(area_set)
        nz = sum(1 for c in blob if c)
        by_area[area] += nz
        by_kind[kind] += nz
        live = sorted(f'{f:08X}' for f in funcs if f'{f:08X}' in reachable or f'{f:08X}' in native)
        use = ('native constant' if nref else 'native reader' if is_native else
               'reached recompiled reader' if live else 'no live reader' if funcs else 'no code reference')
        by_native[use] += nz
        rows.append((s, e, nz, obj, kind, area, use, ','.join(f'{f:08X}' for f in sorted(funcs)[:6]),
                     ';'.join(nref)[:160], ic.preview(blob)))
    with open(os.path.join(a.dir, 'gaps.tsv'), 'w') as o:
        o.write('sbx_start\tsbx_end\tnonzero\tobject\tguess\treader_area\tuse\treaders\tnative_files\tpreview\n')
        for s, e, nz, obj, kind, area, use, fs, nref, pv in rows:
            o.write(f'{s:08X}\t{e:08X}\t{nz}\t{obj:08X}\t{kind}\t{area}\t{use}\t{fs}\t{nref}\t{pv}\n')
    out = [f'missing stretches with nonzero bytes: {len(rows)}, {sum(r[2] for r in rows)} nonzero bytes '
           f'(pointer words excluded)']
    out.append('by reader area: ' + ', '.join(f'{k} {v}' for k, v in by_area.most_common()))
    out.append('by content: ' + ', '.join(f'{k} {v}' for k, v in by_kind.most_common()))
    out.append('by use: ' + ', '.join(f'{k} {v}' for k, v in by_native.most_common()))
    cross = collections.Counter((r[6], r[5]) for r in rows for _ in range(r[2]))
    out.append('by use and area: ' + ', '.join(f'{u}/{ar} {v}' for (u, ar), v in cross.most_common()))
    if a.tables:
        starts_ = [g[0] for g in gaps]
        stat = collections.Counter()
        with open(os.path.join(a.dir, 'tables_coverage.tsv'), 'w') as o:
            o.write('table\tsbx\tsize\titc\tnot_from_itc\n')
            for m in re.finditer(r'<Table Name="(\w+)" Size="(\d+)">(.*?)</Table>', open(a.tables).read()):
                name, size = m.group(1), int(m.group(2))
                sx = re.search(r'Id="sbx" Address="([0-9A-F]+)"', m.group(3))
                ix = re.search(r'Id="itc" Address="([0-9A-F]+)"', m.group(3))
                s = int(sx.group(1), 16)
                left = 0
                for g0, g1 in gaps:
                    lo, hi = max(g0, s), min(g1, s + size)
                    if lo < hi:
                        left += sum(1 for c in img.bytes[lo - ic.BASE:hi - ic.BASE] if c)
                stat['covered' if not left else 'partly' if left < size else 'not covered'] += 1
                stat['itc address' if ix else 'no itc address'] += 1
                o.write(f'{name}\t{s:08X}\t{size}\t{ix.group(1) if ix else ""}\t{left}\n')
        out.append('TABLES.xml tables: ' + ', '.join(f'{k} {v}' for k, v in sorted(stat.items())))
    open(os.path.join(a.dir, 'gaps_summary.txt'), 'w').write('\n'.join(out) + '\n')
    print('\n'.join(out))


if __name__ == '__main__':
    main()
