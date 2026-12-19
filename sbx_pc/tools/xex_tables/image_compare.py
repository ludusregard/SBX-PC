"""Compares SBX's image with ITC's (the other disc's executable): sections,
functions, the data sections word by word, and what SBX's native code reads.
Its output is the translation table build_image.py uses to make an
SBX-layout image from ITC's, and the numbers behind it.

  py image_compare.py SBX_IMAGE ITC_IMAGE --out DIR
        [--functions docs/itc_to_sbx_functions.tsv] [--src sbx_pc/src]
        [--inventory inventory.tsv]

The images are flat dumps from the launcher's loader (base 0x82000000).

Functions: SBX's list is the generated function table (sbx_init.cpp); the
other image's is its .pdata plus the starts the function map names. A
function ends where the next one starts (trailing zero words dropped). Each
matched pair is 'identical' (same bytes), 'relocated' (differs only in
branch displacements and 16-bit immediates of address-forming instructions)
or 'changed'.

Data: each image's .rdata and .data (the initialized part; both end in
zeros) are read as words. A word that holds an image address is a pointer:
a code pointer becomes the SBX function the function map gives, a data
pointer a generic token. The two word lists are aligned on 8-word windows
unique on both sides (kept in order), runs grown while the words agree, and
the gaps aligned again with difflib (then byte by byte where small). Each
SBX byte is then: copied (same bytes at the aligned ITC address), pointer
(a pointer word whose ITC value translates to SBX's), zero (in the zero
tail), or missing.

Writes to DIR: sections.tsv, functions.tsv, data_runs.tsv (SBX range ->
ITC range), data_missing.tsv, pointers.tsv, native_refs.tsv, summary.txt,
and translation.tsv (the table build_image.py reads).
"""
import argparse
import bisect
import collections
import csv
import difflib
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
RECOMP = os.path.dirname(os.path.dirname(HERE))
BASE = 0x82000000
IMAGE_END = 0x82A00000
WINDOW = 8

ADDRESS_FORMING = {14, 15, 24, 25} | set(range(32, 56)) | {58, 62}


# ---------------------------------------------------------------- images

class Image:
    def __init__(self, path):
        self.bytes = open(path, 'rb').read()
        e = struct.unpack_from('<I', self.bytes, 0x3C)[0]
        n = struct.unpack_from('<H', self.bytes, e + 6)[0]
        o = e + 24 + struct.unpack_from('<H', self.bytes, e + 20)[0]
        self.sections = []
        for _ in range(n):
            name = self.bytes[o:o + 8].rstrip(b'\0').decode()
            size, va = struct.unpack_from('<II', self.bytes, o + 8)
            self.sections.append((name, BASE + va, BASE + va + size))
            o += 40

    def section(self, name):
        return next((s, e) for n, s, e in self.sections if n == name)

    def section_of(self, a):
        return next((n for n, s, e in self.sections if s <= a < e), '')

    def word(self, a):
        return struct.unpack_from('>I', self.bytes, a - BASE)[0]

    def code(self, a):
        return self.section_of(a) in ('.text', '.embsec_')

    def initialized_end(self, name):
        """End of a data section's last nonzero word."""
        s, e = self.section(name)
        blob = self.bytes[s - BASE:e - BASE]
        return min(e, s + (len(blob.rstrip(b'\0')) + 3) // 4 * 4)

    def pdata(self):
        s, e = self.section('.pdata')
        out = {}
        for at in range(s, e, 8):
            start, info = struct.unpack_from('>II', self.bytes, at - BASE)
            if start:
                out[start] = start + ((info >> 8) & 0x3FFFFF) * 4
        return out


def function_bounds(img, starts):
    """start -> end: the next start (or the section's end), zero words dropped."""
    starts = sorted(a for a in starts if img.code(a))
    out = {}
    for i, a in enumerate(starts):
        sec_end = next(e for n, s, e in img.sections if s <= a < e)
        end = min(starts[i + 1] if i + 1 < len(starts) else sec_end, sec_end)
        while end > a and img.word(end - 4) == 0:
            end -= 4
        out[a] = end
    return out


# ---------------------------------------------------------------- functions

def compare_function(sbx, itc, s, se, i, ie, fmap):
    """('identical' | 'relocated' | 'changed', differing words, call targets agreeing/checked)."""
    a = sbx.bytes[s - BASE:se - BASE]
    b = itc.bytes[i - BASE:ie - BASE]
    if a == b:
        return 'identical', 0, 0, 0
    if len(a) != len(b):
        return 'changed', abs(len(a) - len(b)) // 4, 0, 0
    diff = agree = checked = 0
    reloc_only = True
    for k in range(0, len(a), 4):
        x, y = struct.unpack_from('>I', a, k)[0], struct.unpack_from('>I', b, k)[0]
        if x == y:
            continue
        diff += 1
        op = x >> 26
        if op != y >> 26:
            reloc_only = False
            continue
        if op == 18 and (x & 3) == (y & 3):  # b / bl
            tx = s + k + sign(x & 0x3FFFFFC, 26)
            ty = i + k + sign(y & 0x3FFFFFC, 26)
            checked += 1
            agree += fmap.get(ty) == tx
            continue
        if op == 16 and (x & 0xFFFF0003) == (y & 0xFFFF0003):  # bc
            continue
        if op in ADDRESS_FORMING and (x >> 16) == (y >> 16):
            continue
        reloc_only = False
    return ('relocated' if reloc_only else 'changed'), diff, agree, checked


def signature(img, s, e):
    """The function's words with branch displacements and address immediates masked."""
    out = []
    for a in range(s, e, 4):
        w = img.word(a)
        op = w >> 26
        if op == 18:
            w &= 0xFC000003
        elif op == 16:
            w &= 0xFFFF0003
        elif op in ADDRESS_FORMING:
            w &= 0xFFFF0000
        out.append(w)
    return tuple(out)


def rematch(sbx, itc, sb, ib, fmap):
    """More pairs for functions the map leaves out: 'masked' (the same masked words, unique on both
    sides), then 'between' (equal counts of unmatched functions between two matched neighbors, paired
    in order; less sure)."""
    inverse = {v: k for k, v in fmap.items()}
    us = [s for s in sb if s not in inverse]
    ui = [i for i in ib if i not in fmap]
    by_sig = collections.defaultdict(list)
    for i in ui:
        by_sig[signature(itc, i, ib[i])].append(i)
    sbx_sig = collections.defaultdict(list)
    for s in us:
        sbx_sig[signature(sbx, s, sb[s])].append(s)
    found = {}
    for key, ss in sbx_sig.items():
        if len(ss) == 1 and len(key) > 2 and len(by_sig.get(key, ())) == 1:
            found[by_sig[key][0]] = (ss[0], 'masked')
    taken = dict(fmap)
    taken.update({i: s for i, (s, _) in found.items()})
    inverse = {v: k for k, v in taken.items()}
    S, I = sorted(sb), sorted(ib)
    at = {a: n for n, a in enumerate(I)}
    matched = [(n, s) for n, s in enumerate(S) if s in inverse and inverse[s] in at]
    for (n1, s1), (n2, s2) in zip(matched, matched[1:]):
        j1, j2 = at[inverse[s1]], at[inverse[s2]]
        if j2 <= j1:
            continue
        gs = S[n1 + 1:n2]
        gi = I[j1 + 1:j2]
        if gs and len(gs) == len(gi) and not any(i in taken for i in gi):
            for s, i in zip(gs, gi):
                found[i] = (s, 'between')
    return [(i, s, how) for i, (s, how) in found.items()]


def sign(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


# ---------------------------------------------------------------- data alignment

def data_words(img, sections):
    """[(address, word)] over the initialized part of the sections."""
    out = []
    for name in sections:
        s, _ = img.section(name)
        if name == '.rdata':
            s = BASE  # the header page is mapped with .rdata
        e = img.initialized_end(name)
        out += [(a, img.word(a)) for a in range(s, e, 4)]
    return out


def tokens(img, words, translate):
    out = []
    for a, w in words:
        if BASE <= w < IMAGE_END and img.section_of(w):
            if img.code(w):
                out.append(('C', translate(w)))
            else:
                out.append(('D',))
        else:
            out.append(w)
    return out


def unique_windows(seq, lo, hi, k):
    seen = {}
    for p in range(lo, hi - k + 1):
        key = tuple(seq[p:p + k])
        seen[key] = -1 if key in seen else p
    return {key: p for key, p in seen.items() if p >= 0}


def lis(pairs):
    """Longest chain increasing on both coordinates (pairs sorted by the first)."""
    tails, prev, idx = [], [None] * len(pairs), []
    for n, (_, y) in enumerate(pairs):
        j = bisect.bisect_left(tails, y)
        if j == len(tails):
            tails.append(y)
            idx.append(n)
        else:
            tails[j] = y
            idx[j] = n
        prev[n] = idx[j - 1] if j else None
    out, n = [], idx[-1] if idx else None
    while n is not None:
        out.append(pairs[n])
        n = prev[n]
    return out[::-1]


def align(a, b, alo, ahi, blo, bhi, k, blocks):
    """Appends (a_start, b_start, length) equal blocks for a[alo:ahi] vs b[blo:bhi]."""
    if ahi <= alo or bhi <= blo:
        return
    if (ahi - alo) * (bhi - blo) <= 4_000_000 or k < 2:
        if (ahi - alo) * (bhi - blo) > 400_000_000:
            return
        sm = difflib.SequenceMatcher(None, a[alo:ahi], b[blo:bhi], autojunk=False)
        for x, y, n in sm.get_matching_blocks():
            if n >= 2 or (n and a[alo + x] != 0):
                blocks.append((alo + x, blo + y, n))
        return
    ua = unique_windows(a, alo, ahi, k)
    ub = unique_windows(b, blo, bhi, k)
    pairs = sorted((p, ub[key]) for key, p in ua.items() if key in ub)
    chain = lis(pairs)
    if not chain:
        align(a, b, alo, ahi, blo, bhi, k // 2, blocks)
        return
    # Grow each anchor into a run, then recurse into the gaps.
    runs = []
    for x, y in chain:
        if runs and x < runs[-1][0] + runs[-1][2]:
            continue
        s, t = x, y
        while s > (runs[-1][0] + runs[-1][2] if runs else alo) and t > (runs[-1][1] + runs[-1][2] if runs else blo) \
                and a[s - 1] == b[t - 1]:
            s -= 1
            t -= 1
        e = x + k
        f = y + k
        while e < ahi and f < bhi and a[e] == b[f]:
            e += 1
            f += 1
        if runs and t < runs[-1][1] + runs[-1][2]:
            continue
        runs.append((s, t, e - s))
    pa, pb = alo, blo
    for s, t, n in runs:
        align(a, b, pa, s, pb, t, k // 2, blocks)
        blocks.append((s, t, n))
        pa, pb = s + n, t + n
    align(a, b, pa, ahi, pb, bhi, k // 2, blocks)


# ---------------------------------------------------------------- native references

NATIVE_ADDR = re.compile(r'\b0x(82[0-9A-Fa-f]{6})\b')


def native_refs(src):
    refs = collections.defaultdict(set)
    for root, _, files in os.walk(src):
        for f in files:
            if not f.endswith(('.cpp', '.h', '.inc')):
                continue
            path = os.path.join(root, f)
            for line in open(path, encoding='utf-8', errors='replace'):
                code = line.split('//')[0]
                for a in NATIVE_ADDR.findall(code):
                    refs[int(a, 16)].add(os.path.relpath(path, src))
    return refs


# ---------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('sbx')
    ap.add_argument('itc')
    ap.add_argument('--out', required=True)
    ap.add_argument('--functions', default=os.path.join(RECOMP, '..', 'docs', 'itc_to_sbx_functions.tsv'))
    ap.add_argument('--sbx-table', default=os.path.join(RECOMP, 'generated', 'default', 'sbx_init.cpp'))
    ap.add_argument('--itc-starts', help='extra function starts of the other image (toml or one per line)')
    ap.add_argument('--src', default=os.path.join(RECOMP, 'src'))
    ap.add_argument('--toc-map', default=os.path.join(RECOMP, '..', 'assets', 'REMAP', 'itc_build_map.xml'))
    ap.add_argument('--address-map', help="itc_map.py's itc_address_map.tsv (SBX data address -> ITC's)")
    ap.add_argument('--inventory', help="inventory.py's inventory.tsv: table sizes for native references")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    sbx, itc = Image(a.sbx), Image(a.itc)
    summary = []

    def say(*x):
        line = ' '.join(str(v) for v in x)
        print(line)
        summary.append(line)

    # Sections side by side.
    with open(os.path.join(a.out, 'sections.tsv'), 'w') as o:
        o.write('section\tsbx_start\tsbx_end\tsbx_size\titc_start\titc_end\titc_size\n')
        for (n, s, e), (m, t, f) in zip(sbx.sections, itc.sections):
            o.write(f'{n}\t{s:08X}\t{e:08X}\t{e - s:X}\t{t:08X}\t{f:08X}\t{f - t:X}\n')

    # Functions.
    sbx_starts = {int(x, 16) for x in re.findall(r'\{ 0x([0-9A-F]{8}), sub_', open(a.sbx_table).read())}
    fmap_rows = list(csv.DictReader(open(a.functions), delimiter='\t', quoting=csv.QUOTE_NONE))
    fmap = {int(r['src'], 16): int(r['dst'], 16) for r in fmap_rows}
    method = {int(r['dst'], 16): r['method'] for r in fmap_rows}
    itc_starts = set(itc.pdata()) | set(fmap)
    if a.itc_starts:
        itc_starts |= {int(x, 16) for x in re.findall(r'0x(82[0-9A-Fa-f]{6})', open(a.itc_starts).read())}
    sb = function_bounds(sbx, sbx_starts)
    ib = function_bounds(itc, itc_starts)
    for i, s, how in rematch(sbx, itc, sb, ib, fmap):
        fmap[i] = s
        method[s] = how
    with open(os.path.join(a.out, 'function_map.tsv'), 'w') as o:
        o.write('itc\tsbx\tmethod\n')
        for i in sorted(fmap):
            o.write(f'{i:08X}\t{fmap[i]:08X}\t{method[fmap[i]]}\n')
    inverse = {v: k for k, v in fmap.items()}
    counts = collections.Counter()
    size_by = collections.Counter()
    with open(os.path.join(a.out, 'functions.tsv'), 'w') as o:
        o.write('sbx\titc\tmatch\tclass\tsbx_bytes\titc_bytes\tdiff_words\tcalls_agree\n')
        for s in sorted(sb):
            i = inverse.get(s)
            if i is None or i not in ib:
                cls, d, ag, ch = 'unmatched', 0, 0, 0
                o.write(f'{s:08X}\t\t\t{cls}\t{sb[s] - s}\t\t\t\n')
            else:
                cls, d, ag, ch = compare_function(sbx, itc, s, sb[s], i, ib[i], fmap)
                o.write(f'{s:08X}\t{i:08X}\t{method[s]}\t{cls}\t{sb[s] - s}\t{ib[i] - i}\t{d}\t{ag}/{ch}\n')
            counts[cls] += 1
            size_by[cls] += sb[s] - s
    itc_unmatched = [i for i in ib if i not in fmap]
    say(f'functions: SBX {len(sb)} ({sum(e - s for s, e in sb.items())} bytes), ITC {len(ib)} '
        f'({sum(e - s for s, e in ib.items())} bytes); ITC functions with no SBX match {len(itc_unmatched)} '
        f'({sum(ib[i] - i for i in itc_unmatched)} bytes)')
    for c in ('identical', 'relocated', 'changed', 'unmatched'):
        say(f'  SBX {c}: {counts[c]} functions, {size_by[c]} bytes')

    starts_sorted = sorted(ib)

    def to_sbx_code(w):
        """An ITC code address as SBX's: a function start, or inside a function of the same length."""
        if w in fmap:
            return fmap[w]
        j = bisect.bisect_right(starts_sorted, w) - 1
        if j >= 0:
            f = starts_sorted[j]
            g = fmap.get(f)
            if g is not None and g in sb and ib[f] - f == sb[g] - g and w < ib[f]:
                return g + (w - f)
        return None

    def to_sbx_code_fast(w, _cache={}):
        if w not in _cache:
            _cache[w] = to_sbx_code(w)
        return _cache[w]

    # Data alignment.
    sw = data_words(sbx, ['.rdata', '.data'])
    iw = data_words(itc, ['.rdata', '.data'])
    st = tokens(sbx, sw, lambda w: w)
    it = tokens(itc, iw, lambda w: to_sbx_code_fast(w) or ('itc', w))
    blocks = []
    align(st, it, 0, len(st), 0, len(it), WINDOW * 8, blocks)
    blocks.sort()
    # SBX word -> ITC word index.
    s2i = {}
    for x, y, n in blocks:
        for k in range(n):
            s2i[x + k] = y + k
    # Address-level maps for data pointers.
    sbx_index = {addr: n for n, (addr, _) in enumerate(sw)}
    itc_to_sbx = {iw[y][0]: sw[x][0] for x, y in s2i.items()}
    # Positional pairs: a stretch of unaligned SBX words between two aligned words whose ITC stretch has
    # the same length is paired word for word (same layout, different values).
    toc_to_sbx = load_toc_map(a.toc_map)
    # Between solid runs (4 words or more), realign with ITC's TOC ids read as SBX's; keep that where it
    # pairs more words than the plain alignment did.
    solid = sorted((x, y, n) for x, y, n in blocks if n >= 4)
    for (x0, y0, n0), (x1, y1, _) in zip(solid, solid[1:]):
        s, e, i0, i1 = x0 + n0, x1, y0 + n0, y1
        if e <= s or i1 <= i0 or (e - s) * (i1 - i0) > 4_000_000:
            continue
        before = sum(1 for k in range(s, e) if k in s2i)
        norm = [toc_to_sbx(v) if isinstance(v, int) and toc_to_sbx(v) is not None else v for v in it[i0:i1]]
        sm = difflib.SequenceMatcher(None, st[s:e], norm, autojunk=False)
        pairs = [(s + x + k, i0 + y + k) for x, y, ln in sm.get_matching_blocks() if ln >= 2 for k in range(ln)]
        if len(pairs) > before:
            for k in range(s, e):
                s2i.pop(k, None)
            for k, j in pairs:
                if st[k] == it[j]:
                    s2i[k] = j
            for k, j in pairs:
                TOC_PAIRS[k] = j
    pos = dict(s2i)
    pos.update(TOC_PAIRS)
    itc_to_sbx = {iw[y][0]: sw[x][0] for x, y in s2i.items()}
    n = 1
    while n < len(sw):
        if n in pos:
            n += 1
            continue
        s = n
        while n < len(sw) and n not in pos:
            n += 1
        if s - 1 in pos and n in pos and pos[n] - pos[s - 1] == n - s + 1 \
                and sw[n - 1][0] - sw[s][0] == (n - 1 - s) * 4:
            for k in range(s, n):
                pos[k] = pos[s - 1] + (k - s + 1)

    # Pointers: every SBX pointer word against ITC's translated word.
    pstat = collections.Counter()
    pointer_from_itc = {}
    with open(os.path.join(a.out, 'pointers.tsv'), 'w') as o:
        o.write('sbx_at\tsbx_value\tkind\titc_at\titc_value\tstatus\n')
        for n, (addr, w) in enumerate(sw):
            tok = st[n]
            if not isinstance(tok, tuple):
                continue
            kind = 'code' if tok[0] == 'C' else 'data'
            if n not in pos:
                status = 'no counterpart'
                ia = iv = ''
            else:
                ia, iv = iw[pos[n]]
                if kind == 'code':
                    t = to_sbx_code_fast(iv)
                else:
                    t = itc_to_sbx.get(iv)
                    if t is None:  # inside an object: the same offset from the nearest aligned word below
                        t = nearest_translate(itc_to_sbx, iv)
                status = 'ok' if t == w else 'unmapped' if t is None else 'wrong'
                if t == w:
                    pointer_from_itc[addr] = (kind, ia, iv)
                ia, iv = f'{ia:08X}', f'{iv:08X}'
            pstat[(kind, status)] += 1
            o.write(f'{addr:08X}\t{w:08X}\t{kind}\t{ia}\t{iv}\t{status}\n')
    for k in sorted(pstat):
        say(f'  pointer words {k[0]} {k[1]}: {pstat[k]}')
    itc_code = [w for (_, w), tok in zip(iw, it) if isinstance(tok, tuple) and tok[0] == 'C']
    mapped = sum(1 for w in itc_code if to_sbx_code_fast(w) is not None)
    targets = {w for w in itc_code}
    say(f'  ITC code pointer words {len(itc_code)} ({len(targets)} targets): {mapped} map to an SBX function '
        f'({sum(1 for w in targets if to_sbx_code_fast(w) is not None)} targets)')

    # Byte coverage of SBX's data.
    COPY, POINTER, TOC, ADDRESS, CHANGED, ABSENT = 1, 2, 3, 4, 5, 0
    covered = bytearray(len(sw) * 4)
    toc_words = {}
    for n, (addr, w) in enumerate(sw):
        mark = ABSENT
        if n in pos:
            ia, iv = iw[pos[n]]
            if iv == w and (n in s2i or not isinstance(st[n], tuple)):
                mark = COPY
            elif addr in pointer_from_itc:
                mark = POINTER
            elif toc_to_sbx(iv) == w and w != iv:
                mark = TOC
                toc_words[addr] = ia
            else:
                mark = CHANGED
        if mark in (CHANGED, ABSENT) and isinstance(st[n], tuple):
            mark = ADDRESS
        covered[n * 4:n * 4 + 4] = bytes([mark]) * 4
    # A word that matches the TOC rule alone in a stretch is a coincidence: keep a TOC word only where its
    # neighbor within 8 words is one too.
    for addr in list(toc_words):
        if not any(addr + d in toc_words for d in range(-32, 33, 4) if d):
            del toc_words[addr]
            n = sbx_index[addr]
            covered[n * 4:n * 4 + 4] = bytes([CHANGED]) * 4
    # Byte-level pass over small gaps (strings packed at other offsets).
    fill_byte_gaps(sbx, itc, sw, iw, s2i, covered)
    # Objects the compiler placed elsewhere (constant pools): the address map's pairs (the two games' code
    # forming the addresses), then a unique copy of the bytes anywhere in ITC's data.
    found = find_moved(sbx, itc, sw, iw, sbx_index, covered, a.address_map)
    say(f'moved objects found: {found[0]} bytes through the address map, {found[1]} by content')

    runs = []  # (sbx_start, itc_start, length) of copied bytes
    total = len(covered)
    for x in range(len(sw)):
        for b in range(4):
            if covered[x * 4 + b] == COPY:
                sa = sw[x][0] + b
                ia = BYTE_SOURCES.get((x, b), (iw[pos[x]][0] + b) if x in pos else None)
                if runs and runs[-1][0] + runs[-1][2] == sa and runs[-1][1] + runs[-1][2] == ia:
                    runs[-1][2] += 1
                else:
                    runs.append([sa, ia, 1])
    with open(os.path.join(a.out, 'data_runs.tsv'), 'w') as o:
        o.write('sbx_start\tsbx_end\titc_start\tdelta\tbytes\n')
        for sa, ia, ln in runs:
            o.write(f'{sa:08X}\t{sa + ln:08X}\t{ia:08X}\t{ia - sa:+X}\t{ln}\n')

    # What's left: changed values at a known position, and bytes with no counterpart.
    missing = []
    for n in range(total):
        if covered[n] in (CHANGED, ABSENT):
            addr = sw[n // 4][0] + n % 4
            how = 'changed' if covered[n] == CHANGED else 'absent'
            if missing and missing[-1][1] == addr and missing[-1][2] == how:
                missing[-1][1] += 1
            else:
                missing.append([addr, addr + 1, how])
    with open(os.path.join(a.out, 'data_missing.tsv'), 'w') as o:
        o.write('sbx_start\tsbx_end\tbytes\thow\tsection\tnonzero\tpreview\n')
        for s, e, how in missing:
            blob = sbx.bytes[s - BASE:e - BASE]
            o.write(f'{s:08X}\t{e:08X}\t{e - s}\t{how}\t{sbx.section_of(s) or "header"}\t'
                    f'{sum(1 for c in blob if c)}\t{preview(blob)}\n')

    # Totals per section.
    names = {COPY: 'copied', POINTER: 'pointer from ITC', TOC: 'TOC id', ADDRESS: 'pointer, SBX address',
             CHANGED: 'changed', ABSENT: 'absent'}
    for name in ('header', '.rdata', '.data'):
        idx = [n for n in range(total) if (sbx.section_of(sw[n // 4][0]) or 'header') == name]
        c = collections.Counter(covered[n] for n in idx)
        nz = collections.Counter(covered[n] for n in idx if sbx.bytes[sw[n // 4][0] + n % 4 - BASE])
        say(f'{name}: {len(idx)} initialized bytes: ' + ', '.join(
            f'{names[k]} {c[k]} ({nz[k]} nonzero)' for k in names))
    for name in ('.data',):
        s, e = sbx.section(name)
        say(f'{name}: zero tail {e - sbx.initialized_end(name)} bytes '
            f'(ITC {itc.section(name)[1] - itc.initialized_end(name)})')
    for name in ('.XEXID', '.idata', '.XBLD'):
        s, e = sbx.section(name)
        t, f = itc.section(name)
        same = sbx.bytes[s - BASE:e - BASE] == itc.bytes[t - BASE:f - BASE]
        say(f'{name}: SBX {e - s} bytes, ITC {f - t}, {"same" if same else "different"}')

    # The translation table (addresses and lengths only; no bytes of either game).
    used_functions = {}
    with open(os.path.join(a.out, 'translation.tsv'), 'w') as o:
        o.write('# kind\tsbx\targ\n'
                '# copy SBX LEN ITC: bytes; code/data SBX ITC_AT: translate ITC\'s pointer word; '
                'toc SBX ITC_AT: translate ITC\'s TOC id; address SBX VALUE: SBX\'s own address; '
                'fill SBX LEN: not in ITC; function ITC SBX: the code map\n')
        for sec in ('.rdata', '.data'):
            s, e = sbx.section(sec)
            o.write(f'section\t{BASE if sec == ".rdata" else s:08X}\t{e - (BASE if sec == ".rdata" else s)}\t{sec}\n')
        for sa, ia, ln in runs:
            o.write(f'copy\t{sa:08X}\t{ln}\t{ia:08X}\n')
        for addr, (kind, ia, iv) in sorted(pointer_from_itc.items()):
            o.write(f'{kind}\t{addr:08X}\t{ia:08X}\n')
            if kind == 'code':
                used_functions[iv] = to_sbx_code_fast(iv)
        for addr, ia in sorted(toc_words.items()):
            o.write(f'toc\t{addr:08X}\t{ia:08X}\n')
        for n, (addr, w) in enumerate(sw):
            if covered[n * 4] == ADDRESS:
                o.write(f'address\t{addr:08X}\t{w:08X}\n')
        for s, e, how in missing:
            if sbx.bytes[s - BASE:e - BASE].strip(b'\0'):
                o.write(f'fill\t{s:08X}\t{e - s}\t{how}\n')
        for n, (addr, w) in enumerate(sw):  # same place, other value: ITC's word, for the 'itc' policy
            if all(c == CHANGED for c in covered[n * 4:n * 4 + 4]) and n in pos:
                o.write(f'other\t{addr:08X}\t{iw[pos[n]][0]:08X}\n')
        for iv, sv in sorted(used_functions.items()):
            o.write(f'function\t{iv:08X}\t{sv:08X}\n')

    # What native code reads.
    sizes = {}
    if a.inventory:
        for r in csv.DictReader(open(a.inventory), delimiter='\t', quoting=csv.QUOTE_NONE):
            sizes[int(r['address'], 16)] = int(r['size'])
    refs = native_refs(a.src)
    ref_stat = collections.Counter()
    with open(os.path.join(a.out, 'native_refs.tsv'), 'w') as o:
        o.write('address\tsection\tkind\tsize\tstatus\titc\tfiles\tsbx_preview\n')
        for addr in sorted(refs):
            sec = sbx.section_of(addr)
            files = ','.join(sorted(refs[addr]))[:200]
            if not sec or addr >= IMAGE_END:
                kind, status, ia, size = 'not image', 'n/a', '', 0
            elif sbx.code(addr):
                kind, size = 'code', 0
                i = inverse.get(addr)
                cls = None
                if i is not None:
                    ia = f'{i:08X}'
                    status = 'function ' + compare_function(sbx, itc, addr, sb[addr], i, ib[i], fmap)[0] \
                        if addr in sb and i in ib else 'function matched'
                else:
                    ia = ''
                    status = 'function unmatched' if addr in sb else 'code (not a function start)'
            elif sec in ('.rdata', '.data') or addr < BASE + 0x1000:
                kind = 'data'
                size = sizes.get(addr, 4)
                n0 = sbx_index.get(addr & ~3)
                if n0 is None:  # zero tail
                    status, ia = 'zero', ''
                else:
                    lo = n0 * 4 + (addr & 3)
                    span = covered[lo:lo + size]
                    zero = [not sbx.bytes[sw[(lo + k) // 4][0] + (lo + k) % 4 - BASE]
                            for k in range(len(span)) if (lo + k) // 4 < len(sw)]
                    fine = [c in (1, 2, 3, 4) or z for c, z in zip(span, zero)]
                    if all(c in (1, 2) or z for c, z in zip(span, zero)):
                        status = 'same'
                    elif all(fine):
                        status = 'translated'
                    elif any(fine):
                        status = 'partly'
                    else:
                        status = 'different or absent'
                    ia = f'{iw[pos[n0]][0] + (addr & 3):08X}' if n0 in pos else ''
            else:
                kind, status, ia, size = sec, 'other section', '', 0
            ref_stat[(kind, status)] += 1
            pv = preview(sbx.bytes[addr - BASE:addr - BASE + min(size or 16, 32)]) if kind == 'data' else ''
            o.write(f'{addr:08X}\t{sec}\t{kind}\t{size}\t{status}\t{ia}\t{files}\t{pv}\n')
    say(f'native references: {len(refs)} addresses')
    for k in sorted(ref_stat):
        say(f'  {k[0]} {k[1]}: {ref_stat[k]}')
    with open(os.path.join(a.out, 'summary.txt'), 'w') as o:
        o.write('\n'.join(summary) + '\n')


BYTE_SOURCES = {}
TOC_PAIRS = {}


def fill_byte_gaps(sbx, itc, sw, iw, s2i, covered):
    """Byte-aligns SBX's missing stretches between two aligned words (strings packed at other offsets)."""
    n = 0
    total = len(sw)
    while n < total:
        if n in s2i or n == 0:
            n += 1
            continue
        s = n
        while n < total and n not in s2i:
            n += 1
        if s - 1 not in s2i or n not in s2i:
            continue
        ia = iw[s2i[s - 1]][0] + 4
        ib_ = iw[s2i[n]][0]
        sa, sb_ = sw[s][0], sw[n - 1][0] + 4
        if ib_ <= ia or sb_ - sa != (n - s) * 4 or (sb_ - sa) * (ib_ - ia) > 4_000_000:
            continue
        A = sbx.bytes[sa - BASE:sb_ - BASE]
        B = itc.bytes[ia - BASE:ib_ - BASE]
        sm = difflib.SequenceMatcher(None, A, B, autojunk=False)
        for x, y, ln in sm.get_matching_blocks():
            if ln < 4:
                continue
            for k in range(ln):
                off = s * 4 + x + k
                if covered[off] in (0, 5):
                    covered[off] = 1
                    BYTE_SOURCES[(off // 4, off % 4)] = ia + y + k


def find_moved(sbx, itc, sw, iw, sbx_index, covered, address_map):
    def index(addr):
        n = sbx_index.get(addr & ~3)
        return None if n is None else n * 4 + (addr & 3)

    def take(sa, ia, limit):
        k = 0
        while k < limit:
            j = index(sa + k)
            if j is None or covered[j] not in (0, 5) or sbx.bytes[sa + k - BASE] != itc.bytes[ia + k - BASE]:
                break
            k += 1
        if k >= 4:
            for m in range(k):
                j = index(sa + m)
                covered[j] = 1
                BYTE_SOURCES[(j // 4, j % 4)] = ia + m
        return k if k >= 4 else 0
    by_map = by_content = 0
    if address_map and os.path.exists(address_map):
        for r in csv.DictReader(open(address_map), delimiter='\t', quoting=csv.QUOTE_NONE):
            sa, ia = int(r['sbx'], 16), int(r['itc'], 16)
            j = index(sa)
            if j is not None and covered[j] in (0, 5):
                by_map += take(sa, ia, 0x1000)
    # Content: each uncovered stretch of 8 bytes or more found exactly once in ITC's data.
    blob = b''.join(itc.bytes[s - BASE:itc.initialized_end(n) - BASE] for n, s, e in itc.sections
                    if n in ('.rdata', '.data'))
    base_of = []
    off = 0
    for n, s, e in itc.sections:
        if n in ('.rdata', '.data'):
            base_of.append((off, s))
            off += itc.initialized_end(n) - s
    total = len(covered)
    j = 0
    while j < total:
        if covered[j] not in (0, 5):
            j += 1
            continue
        k = j
        while k < total and covered[k] in (0, 5) and (k == j or sw[k // 4][0] + k % 4 == sw[(k - 1) // 4][0] + (k - 1) % 4 + 1):
            k += 1
        want = bytes(sbx.bytes[sw[m // 4][0] + m % 4 - BASE] for m in range(j, k))
        if k - j >= 8 and sum(1 for c in want if c) >= 4 and blob.count(want) == 1:
            at = blob.find(want)
            o, s = max((o, s) for o, s in base_of if o <= at)
            ia = s + at - o
            for m in range(j, k):
                covered[m] = 1
                BYTE_SOURCES[(m // 4, m % 4)] = ia + (m - j)
            by_content += k - j
        j = k
    return by_map, by_content


def load_toc_map(path):
    """ITC's TOC id -> SBX's, from the archive's range map (REMAP/itc_build_map.xml)."""
    ranges = []
    if path and os.path.exists(path):
        for m in re.finditer(r'<Range First="(\d+)" Last="(\d+)" Offset="(-?\d+)"', open(path).read()):
            first, last, off = map(int, m.groups())
            ranges.append((first + off, last + off, off))

    def to_sbx(v):
        for lo, hi, off in ranges:
            if lo <= v <= hi:
                return v - off
        return None
    return to_sbx


def nearest_translate(itc_to_sbx, iv):
    """A data address inside an aligned object: the same offset from the nearest aligned word below it."""
    base = iv & ~3
    for back in range(0, 256, 4):
        t = itc_to_sbx.get(base - back)
        if t is not None:
            return t + back + (iv & 3)
    return None


def preview(blob):
    s = ''.join(chr(c) if 32 <= c < 127 else '.' for c in blob[:40])
    return s.replace('\t', ' ')


if __name__ == '__main__':
    main()
