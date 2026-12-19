"""Inventory of the image data the game code reads: every address in the
xex's .rdata and .data that native code names, grouped into tables, with
what each holds and who reads it. Its output is the start of the SBX table
schema (what the launcher dumps from the player's xex).

  py inventory.py IMAGE [--out DIR]

IMAGE is the decrypted, decompressed default.xex (tools/xex_image.py).
Writes DIR/inventory.tsv (one row per table) and DIR/readers.tsv (one row
per reader), and prints a summary.

A table starts at an address native code names and runs to the next address
anything names (native code, a recompiled function's address constant, a
pointer word in the image), capped at 64 KB. Recompiled readers come from
the generated code's lis/addi pairs, so they are a lower bound where code
builds an address some other way.
"""
import argparse
import bisect
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import xex_image  # noqa: E402

RECOMP = os.path.dirname(os.path.dirname(HERE))
SRC = os.path.join(RECOMP, 'src')
GENERATED = os.path.join(RECOMP, 'generated', 'default')
CAP = 0x10000

NATIVE_ADDR = re.compile(r'\b0x(8[0-9A-Fa-f]{7})\b')
NAMED = re.compile(r'\b(k\w+)\s*=\s*0x(8[0-9A-Fa-f]{7})\b')
DEFINE = re.compile(r'^DEFINE_REX_FUNC\(sub_([0-9A-F]{8})\)', re.M)
ASM = re.compile(r'^\t// (\w+)\.? (.*)$', re.M)
STORES = ('stb', 'sth', 'stw', 'std', 'stfs', 'stfd', 'stbu', 'sthu', 'stwu', 'stdu', 'stfsu', 'stfdu',
          'stbx', 'sthx', 'stwx', 'stdx', 'stvx', 'stvx128', 'stvlx', 'stvrx')


def section_of(img, addr):
    for s in img.sections:
        if s.start <= addr < s.start + s.size:
            return s.name
    return ''


def native_refs():
    """address -> [(file, line, name or '', text)] for image addresses in src/."""
    refs = collections.defaultdict(list)
    for root, _, files in os.walk(SRC):
        for f in files:
            if not f.endswith(('.cpp', '.h')):
                continue
            path = os.path.join(root, f)
            rel = os.path.relpath(path, RECOMP)
            for n, line in enumerate(open(path, encoding='utf-8', errors='replace'), 1):
                code = line.split('//')[0]
                named = {int(a, 16): k for k, a in NAMED.findall(code)}
                for a in NATIVE_ADDR.findall(code):
                    v = int(a, 16)
                    refs[v].append((rel, n, named.get(v, ''), line.strip()[:160]))
    return refs


def recompiled_refs():
    """address -> {function: 'r' or 'w'} from lis/addi/load/store pairs."""
    refs = collections.defaultdict(dict)
    for name in sorted(os.listdir(GENERATED)):
        if not name.startswith('sbx_recomp'):
            continue
        text = open(os.path.join(GENERATED, name), encoding='utf-8', errors='replace').read()
        heads = list(DEFINE.finditer(text))
        for i, h in enumerate(heads):
            body = text[h.start():heads[i + 1].start() if i + 1 < len(heads) else len(text)]
            func = h.group(1)
            hi = {}
            for op, args in ASM.findall(body):
                a = [x.strip() for x in args.split(',')]
                if op == 'lis' and len(a) == 2:
                    try:
                        hi[a[0]] = (int(a[1], 0) << 16) & 0xFFFFFFFF
                    except ValueError:
                        hi.pop(a[0], None)
                    continue
                if op in ('addi', 'ori') and len(a) == 3 and a[1] in hi:
                    try:
                        v = (hi[a[1]] + int(a[2], 0)) & 0xFFFFFFFF if op == 'addi' else hi[a[1]] | int(a[2], 0)
                    except ValueError:
                        continue
                    refs[v].setdefault(func, 'a')
                    if a[0] != a[1]:
                        hi.pop(a[0], None)
                    else:
                        hi.pop(a[0], None)
                    continue
                m = re.match(r'(-?\w+)\((r\d+)\)$', a[-1]) if a else None
                if m and m.group(2) in hi:
                    try:
                        v = (hi[m.group(2)] + int(m.group(1), 0)) & 0xFFFFFFFF
                    except ValueError:
                        continue
                    kind = 'w' if op in STORES else 'r'
                    if refs[v].get(func) != 'w':
                        refs[v][func] = kind
                    if op not in STORES and a[0] in hi:
                        hi.pop(a[0], None)
                    continue
                if a and a[0] in hi and op not in STORES and not op.startswith(('cmp', 'b')):
                    hi.pop(a[0], None)
    return refs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('image')
    ap.add_argument('--out', default=HERE)
    args = ap.parse_args()
    img = xex_image.load(args.image)
    data = [s for s in img.sections if s.name in ('.rdata', '.data')]
    in_data = lambda v: any(s.start <= v < s.start + s.size for s in data)
    nat = {v: r for v, r in native_refs().items() if in_data(v)}
    rec = recompiled_refs()
    marks = set(nat) | {v for v in rec if in_data(v)}
    for s in data:  # pointer words in the image that point at data
        for off in range(0, s.size - 3, 4):
            w = img.word(s.start + off)
            if in_data(w):
                marks.add(w)
    marks = sorted(marks)
    ends = {s.name: s.start + s.size for s in data}
    rows, readers = [], []
    for v in sorted(nat):
        sec = section_of(img, v)
        i = bisect.bisect_right(marks, v)
        end = min(marks[i] if i < len(marks) else ends[sec], ends[sec], v + CAP)
        size = end - v
        raw = img.data[v - img.base:v - img.base + size]
        words = [img.word(v + k) for k in range(0, size - size % 4, 4)]
        nonzero = any(raw)
        ptrs = sum(1 for w in words if in_data(w))
        code = sum(1 for w in words if 0x82090000 <= w < 0x825C1400)
        rfun = {f: k for a in range(v, end) for f, k in rec.get(a, {}).items()}
        writers = sorted(f for f, k in rfun.items() if k == 'w')
        names = sorted({r[2] for r in nat[v] if r[2]})
        files = sorted({r[0] for r in nat[v]})
        if sec == '.rdata':
            kind = 'vtable' if code and code * 4 >= size // 2 else 'constant'
        else:
            kind = 'initial values' if nonzero else 'zeroed global'
        if writers and sec == '.data':
            kind += ', written by recompiled code'
        rows.append((f'{v:08X}', sec, size, kind, ptrs, code, len(rfun), len(writers),
                     ','.join(names)[:120], ','.join(files)[:200]))
        for r in nat[v]:
            readers.append((f'{v:08X}', 'native', f'{r[0]}:{r[1]}', r[2], r[3]))
        for f, k in sorted(rfun.items()):
            readers.append((f'{v:08X}', 'recompiled', f'sub_{f}', k, ''))
    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, 'inventory.tsv'), 'w', newline='\n') as o:
        o.write('address\tsection\tsize\tkind\tdata_pointers\tcode_pointers\trecompiled_readers\trecompiled_writers\tnames\tnative_files\n')
        for r in rows:
            o.write('\t'.join(map(str, r)) + '\n')
    with open(os.path.join(args.out, 'readers.tsv'), 'w', newline='\n') as o:
        o.write('address\tside\twhere\tname_or_access\ttext\n')
        for r in readers:
            o.write('\t'.join(map(str, r)) + '\n')
    c = collections.Counter(r[3].split(',')[0] for r in rows)
    print(f'{len(rows)} tables named by native code:', dict(c))
    print('bytes by kind:', {k: sum(r[2] for r in rows if r[3].split(",")[0] == k) for k in c})
    print('with recompiled writers:', sum(1 for r in rows if r[7]))


if __name__ == '__main__':
    main()
