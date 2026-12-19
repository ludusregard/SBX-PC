"""Writes the ITC install table (assets/REMAP/itc_image_map.tsv): what the
launcher needs to build Shutokou Battle X's image data, byte for byte, from
Import Tuner Challenge's executable at install.

  py itc_install_table.py SBX_IMAGE ITC_IMAGE SBX_XEX TRANSLATION OUT
        [--tables TABLES.xml] [--toc-map itc_build_map.xml] [--gaps gaps.tsv]
        [--report REPORT.tsv]

SBX_IMAGE and ITC_IMAGE are flat images from the launcher's loader (base
0x82000000). SBX_XEX is SBX's default.xex (only its header is read: the entry
point and the import records). TRANSLATION is image_compare.py's
translation.tsv (the copy runs, pointer and TOC id translations, SBX addresses
and the function map).

On top of the translation, every byte it leaves different from SBX's gets an
ITC counterpart, in this order:
  1. an exact copy from elsewhere in ITC's data (8 bytes or more, 4 of them
     nonzero), or any counterpart below whose byte is the same;
  2. the same table's same offset (TABLES.xml tables with both builds'
     addresses);
  3. the same place: the comparison's word pairs (translation.tsv's 'other'
     rows), then between the surrounding copied runs (the runs kept in
     order, then the nearest copied neighbors), aligned with difflib;
and becomes a correction (ITC's item plus a delta); a byte with no
counterpart at all is carried as SBX's value and listed in the report.

The table is checked by building the image from it as the launcher does
(build()) and comparing every byte of the sections with SBX's image.
"""
import argparse
import bisect
import collections
import csv
import difflib
import os
import re
import struct
import sys

BASE = 0x82000000
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
MIN_MOVED = 8
FIELD_KEYS = (0x00020401, 0x00020104)  # image_map.h's kImageFieldKeys


def be32(b, a):
    return struct.unpack_from('>I', b, a - BASE)[0]


def pe_sections(img):
    e = struct.unpack_from('<I', img, 0x3C)[0]
    n = struct.unpack_from('<H', img, e + 6)[0]
    o = e + 24 + struct.unpack_from('<H', img, e + 20)[0]
    out = []
    for _ in range(n):
        name = img[o:o + 8].rstrip(b'\0').decode()
        size, va = struct.unpack_from('<II', img, o + 8)
        out.append((name, BASE + va, size, struct.unpack_from('<I', img, o + 36)[0]))
        o += 40
    return out


def initialized_size(img, start, size):
    blob = img[start - BASE:start - BASE + size]
    return (len(blob.rstrip(b'\0')) + 3) // 4 * 4


def xex_header(path):
    """Image size, image digest, entry point, stack size, the import records ((library, records) in
    order) and the header fields the game reads."""
    f = open(path, 'rb').read()
    keys = {}
    for k in range(struct.unpack_from('>I', f, 20)[0]):
        key, value = struct.unpack_from('>II', f, 24 + k * 8)
        keys[key] = value
    security = struct.unpack_from('>I', f, 16)[0]
    image_size = struct.unpack_from('>I', f, security + 4)[0]
    digest = f[security + 0x114:security + 0x128].hex()
    fields = {}
    for key in FIELD_KEYS:
        if key in keys:
            v = keys[key]
            size = key & 0xFF
            fields[key] = struct.pack('>I', v) if size <= 1 else \
                f[v:v + (struct.unpack_from('>I', f, v)[0] if size == 0xFF else size * 4)]
    o = keys[0x103FF]
    _, strings, count = struct.unpack_from('>III', f, o)
    names = [n.decode() for n in f[o + 12:o + 12 + strings].split(b'\0')]
    q = o + 12 + strings
    imports = []
    for _ in range(count):
        size = struct.unpack_from('>I', f, q)[0]
        records = struct.unpack_from('>%dI' % struct.unpack_from('>H', f, q + 38)[0], f, q + 40)
        imports.append((names[f[q + 37]], records))  # the name index is the low byte
        q += size
    return image_size, digest, keys[0x10100], keys.get(0x20200, 0), imports, fields


def id_ranges(path, crs_entries):
    """ITC's archive ids -> SBX's: (ITC first, ITC last, offset), SBX = ITC - offset. BUILD's ranges come
    from its TOC map; BUILD_CRS's ids follow BUILD's on both discs, in the same order, so they
    continue BUILD's last range."""
    text = open(path).read()
    ranges = []
    for m in re.finditer(r'<Range First="(\d+)" Last="(\d+)" Offset="(-?\d+)"', text):
        first, last, off = map(int, m.groups())
        ranges.append([first + off, last + off, off])
    sbx_entries = int(re.search(r'SbxEntries="(\d+)"', text).group(1))
    last = max(ranges, key=lambda r: r[1])
    assert last[1] - last[2] == sbx_entries - 1
    last[1] += crs_entries
    return [tuple(r) for r in ranges]


def to_sbx_id_of(ranges):
    def to_sbx(v):
        for lo, hi, off in ranges:
            if lo <= v <= hi:
                return v - off
        return None
    return to_sbx


# ---------------------------------------------------------------- the table

def read_table(path):
    return [line.rstrip('\r\n').split('\t') for line in open(path, newline='')
            if line.strip() and not line.startswith('#')]


def build(itc, rows):
    """The SBX-layout image from ITC's image and the table, as the launcher builds it.
    Returns {section start: bytearray} and the per-byte row kind."""
    sections = {}
    for r in rows:
        if r[0] == 'section':
            sections[int(r[2], 16)] = bytearray(int(r[3], 16))
    starts = sorted(sections)

    def place(at, data, kind, kinds):
        s = starts[bisect.bisect_right(starts, at) - 1]
        buf = sections[s]
        assert at - s + len(data) <= len(buf), hex(at)
        buf[at - s:at - s + len(data)] = data
        for k in range(len(data)):
            assert at + k not in kinds, f'{at + k:08X} written twice'
            kinds[at + k] = kind

    functions = {int(r[1], 16): int(r[2], 16) for r in rows if r[0] == 'function'}
    copies = sorted((int(r[3], 16), int(r[1], 16), int(r[2])) for r in rows if r[0] == 'copy')
    copy_starts = [c[0] for c in copies]

    def data_exact(v):
        j = bisect.bisect_right(copy_starts, v) - 1
        if j >= 0 and v < copies[j][0] + copies[j][2]:
            return copies[j][1] + (v - copies[j][0])
        return None

    def data(v):
        for back in range(0, 256, 4):
            t = data_exact(v - back)
            if t is not None:
                return t + back
        return None

    toc = to_sbx_id_of([(int(r[1]), int(r[2]), int(r[3])) for r in rows if r[0] == 'ids'])

    kinds = {}
    for r in rows:
        kind = r[0]
        if kind in ('copy', 'match'):
            at, n, src = int(r[1], 16), int(r[2]), int(r[3], 16)
            place(at, itc[src - BASE:src - BASE + n], kind, kinds)
        elif kind in ('code', 'data', 'toc'):
            at, src = int(r[1], 16), int(r[2], 16)
            v = be32(itc, src)
            t = functions.get(v) if kind == 'code' else data(v) if kind == 'data' else toc(v)
            assert t is not None, f'{kind} {at:08X}: ITC value {v:08X} has no translation'
            place(at, struct.pack('>I', t), kind, kinds)
        elif kind == 'address':
            place(int(r[1], 16), struct.pack('>I', int(r[2], 16)), kind, kinds)
        elif kind == 'fix':
            at, src, width = int(r[1], 16), int(r[2], 16), int(r[3])
            deltas = [int(d) for d in r[4].split(',')]
            out = bytearray()
            mask = (1 << (8 * width)) - 1
            for k, d in enumerate(deltas):
                v = int.from_bytes(itc[src - BASE + k * width:src - BASE + (k + 1) * width], 'big')
                out += ((v + d) & mask).to_bytes(width, 'big')
            place(at, out, kind, kinds)
        elif kind == 'carry':
            place(int(r[1], 16), bytes.fromhex(r[2]), kind, kinds)
    return sections, kinds


# ---------------------------------------------------------------- counterparts

def moved_copies(sbx, itc, residual, free_runs, itc_ranges):
    """Residual bytes found as an exact copy elsewhere in ITC's data."""
    index = collections.defaultdict(list)
    for lo, hi in itc_ranges:
        for p in range(lo, hi - MIN_MOVED):
            g = itc[p - BASE:p - BASE + MIN_MOVED]
            if sum(1 for c in g if c) >= 4:
                index[g].append(p)
    found = {}
    for a, b in free_runs:
        if not any(x in residual for x in range(a, b)):
            continue
        p = a
        while p <= b - MIN_MOVED:
            best = (0, None)
            cands = index.get(sbx[p - BASE:p - BASE + MIN_MOVED], ())
            for q in cands[:200]:
                n = MIN_MOVED
                while p + n < b and sbx[p + n - BASE] == itc[q + n - BASE]:
                    n += 1
                if n > best[0]:
                    best = (n, q)
            n, q = best
            if n and sum(1 for c in sbx[p - BASE:p - BASE + n] if c) >= 4 and \
                    any(x in residual for x in range(p, p + n)):
                for k in range(n):
                    found[p + k] = q + k
                p += n
            else:
                p += 1
    return found


def align_into(pairs, sbx, itc, a0, a1, b0, b1, to_sbx_id=None):
    """Pairs SBX [a0, a1) with ITC [b0, b1): same length positionally, else difflib's equal and replaced
    blocks (replaced ones positionally, up to the shorter side). Word-aligned stretches are aligned as
    words first, ITC's archive ids read as SBX's."""
    if a1 <= a0 or b1 <= b0:
        return
    if a1 - a0 == b1 - b0:
        for k in range(a1 - a0):
            pairs.setdefault(a0 + k, b0 + k)
        return
    if (a1 - a0) * (b1 - b0) > 20_000_000:
        return
    if to_sbx_id and a0 % 4 == 0 and b0 % 4 == 0 and (a1 - a0) % 4 == 0 and (b1 - b0) % 4 == 0:
        sw = [be32(sbx, x) for x in range(a0, a1, 4)]
        iw = []
        for y in range(b0, b1, 4):
            v = be32(itc, y)
            t = to_sbx_id(v)
            iw.append(t if t is not None else v)
        sm = difflib.SequenceMatcher(None, sw, iw, autojunk=False)
        for op, i1, i2, j1, j2 in sm.get_opcodes():
            if op == 'equal' or (op == 'replace' and i2 - i1 == j2 - j1):
                for k in range(4 * (i2 - i1)):
                    pairs.setdefault(a0 + 4 * i1 + k, b0 + 4 * j1 + k)
            elif op == 'replace':
                align_into(pairs, sbx, itc, a0 + 4 * i1, a0 + 4 * i2, b0 + 4 * j1, b0 + 4 * j2)
        return
    sm = difflib.SequenceMatcher(None, sbx[a0 - BASE:a1 - BASE], itc[b0 - BASE:b1 - BASE], autojunk=False)
    for op, i1, i2, j1, j2 in sm.get_opcodes():
        if op in ('equal', 'replace'):
            for k in range(min(i2 - i1, j2 - j1)):
                pairs.setdefault(a0 + i1 + k, b0 + j1 + k)


def ordered_chain(runs):
    """The copy runs (8 bytes or more) kept in order on both sides, longest total."""
    runs = sorted(r for r in runs if r[2] >= 8)
    ranks = {v: i for i, v in enumerate(sorted({r[1] for r in runs}))}
    size = len(ranks) + 1
    tree = [(0, -1)] * (size + 1)
    best, prev = [0] * len(runs), [-1] * len(runs)
    for k, (_, ia, n) in enumerate(runs):
        i, top = ranks[ia], (0, -1)
        while i > 0:
            if tree[i][0] > top[0]:
                top = tree[i]
            i -= i & -i
        best[k], prev[k] = top[0] + n, top[1]
        i = ranks[ia] + 1
        while i <= size:
            if best[k] > tree[i][0]:
                tree[i] = (best[k], k)
            i += i & -i
    k = max(range(len(runs)), key=lambda j: best[j])
    chain = []
    while k >= 0:
        chain.append(runs[k])
        k = prev[k]
    return chain[::-1]


def drop_shifted_copies(rows, sbx, itc, to_sbx_id, drop):
    """Drops the comparison's short copy runs (16 bytes or less) whose shift differs from the nearest
    copied bytes on both sides (within 64 bytes) when those two agree: the same bytes found an entry
    off (a table of ids where each ITC id is SBX's next one's). Also those holding archive ids where the shift of the
    nearest longer run or pointer on the left finds ITC's id for the same entry. Their bytes are
    then paired by place. `drop`: runs already chosen (id_tables). A run that a data pointer
    translates through is kept."""
    src = {}
    solid = {}  # SBX byte -> ITC byte, from pointer rows and copy runs longer than 16 bytes
    for r in rows:
        if r[0] == 'copy':
            for k in range(int(r[2])):
                src[int(r[1], 16) + k] = int(r[3], 16) + k
                if int(r[2]) > 16:
                    solid[int(r[1], 16) + k] = int(r[3], 16) + k
        elif r[0] in ('code', 'data', 'toc'):
            for k in range(4):
                src[int(r[1], 16) + k] = int(r[2], 16) + k
                solid[int(r[1], 16) + k] = int(r[2], 16) + k
    copies = sorted((int(r[3], 16), int(r[1], 16), int(r[2])) for r in rows if r[0] == 'copy')

    def translate(v, runs, starts):
        for back in range(0, 256, 4):
            j = bisect.bisect_right(starts, v - back) - 1
            if j >= 0 and v - back < runs[j][0] + runs[j][2]:
                return runs[j][1] + (v - back - runs[j][0]) + back, runs[j]
        return None, None

    drop = set(drop)
    for r in rows:
        if r[0] != 'copy' or int(r[2]) > 16:
            continue
        at, n, ia = int(r[1], 16), int(r[2]), int(r[3], 16)
        left = next(((x, src[x]) for x in range(at - 1, at - 65, -1) if x in src), None)
        right = next(((x, src[x]) for x in range(at + n, at + n + 64) if x in src), None)
        if left and right and left[1] - left[0] == right[1] - right[0] != ia - at:
            drop.add((ia, at, n))
            continue
        anchor = next(((x, solid[x]) for x in range(at - 1, at - 257, -1) if x in solid), None)
        if anchor and at % 4 == 0 and n % 4 == 0 and anchor[1] - anchor[0] != ia - at:
            shift = anchor[1] - anchor[0]
            if all(to_sbx_id(be32(itc, w + shift)) == be32(sbx, w) != be32(itc, w + shift)
                   for w in range(at, at + n, 4)):
                drop.add((ia, at, n))
    pointers = [be32(itc, int(r[2], 16)) for r in rows if r[0] == 'data']
    starts = [c[0] for c in copies]
    before = [translate(v, copies, starts) for v in pointers]
    while True:  # keep each run a pointer went through, until none changes
        kept = [c for c in copies if c not in drop]
        starts = [c[0] for c in kept]
        changed = [b[1] for v, b in zip(pointers, before) if translate(v, kept, starts)[0] != b[0]]
        if not changed:
            break
        drop -= set(changed)
    return [r for r in rows if not (r[0] == 'copy' and (int(r[3], 16), int(r[1], 16), int(r[2])) in drop)]


def id_tables(rows, sbx, itc, sections, to_sbx_id):
    """Tables of archive ids: clusters of SBX words that are ids (no pointer row on them, 8 or more
    within 16 bytes of each other), each read at the shift, among the comparison's rows nearby, that
    finds ITC's id for the same entry for most of them. Returns the short copy runs (16 bytes or
    less, as (ITC, SBX, length)) on those words that the comparison found at another shift, and
    {SBX word: ITC word} for the words that shift finds."""
    pointer = set()
    shifts = []
    for r in rows:
        if r[0] in ('code', 'data', 'address'):
            pointer.update(int(r[1], 16) + k for k in range(4))
        if r[0] in ('copy', 'toc', 'other'):
            at = int(r[1], 16)
            shifts.append((at, int(r[3 if r[0] == 'copy' else 2], 16) - at))
    shifts.sort()
    shift_at = [s[0] for s in shifts]
    found = {}
    for _, s, n, _ in sections:
        words = [w for w in range(s, s + n, 4) if w not in pointer and 0x100 <= be32(sbx, w) <= 0xFFFF
                 and to_sbx_id(be32(sbx, w) + 2) is not None]
        clusters = []
        for w in words:
            if clusters and w - clusters[-1][-1] <= 16:
                clusters[-1].append(w)
            else:
                clusters.append([w])
        for c in clusters:
            if len(c) < 8:
                continue
            lo = bisect.bisect_left(shift_at, c[0] - 256)
            hi = bisect.bisect_right(shift_at, c[-1] + 256)
            best = (0, None)
            for d in {sh for _, sh in shifts[lo:hi]}:
                score = sum(1 for w in c if to_sbx_id(be32(itc, w + d)) == be32(sbx, w))
                if score > best[0]:
                    best = (score, d)
            score, d = best
            if d is None or score * 3 < len(c) * 2:
                continue
            for w in c:
                if to_sbx_id(be32(itc, w + d)) == be32(sbx, w):
                    found[w] = w + d
    drop = set()
    for r in rows:
        if r[0] == 'copy' and int(r[2]) <= 16:
            at, n, ia = int(r[1], 16), int(r[2]), int(r[3], 16)
            on = [w for w in range(at & ~3, at + n, 4) if w in found]
            if on and any(found[w] - w != ia - at for w in on):
                drop.add((ia, at, n))
    return drop, found


# ---------------------------------------------------------------- rows

def group(assign, sbx, itc):
    """assign: SBX address -> ITC address or None. Rows: copy (same bytes), fix (deltas), carry."""
    rows = []
    addrs = sorted(assign)
    i = 0
    while i < len(addrs):
        a = addrs[i]
        src = assign[a]
        j = i + 1
        if src is None:
            while j < len(addrs) and addrs[j] == addrs[j - 1] + 1 and assign[addrs[j]] is None:
                j += 1
            rows.append(('carry', a, sbx[a - BASE:addrs[j - 1] + 1 - BASE].hex().upper()))
        else:
            while j < len(addrs) and addrs[j] == addrs[j - 1] + 1 and assign[addrs[j]] is not None \
                    and assign[addrs[j]] == assign[addrs[j - 1]] + 1:
                j += 1
            n = j - i
            s = sbx[a - BASE:a - BASE + n]
            t = itc[src - BASE:src - BASE + n]
            if s == t:
                rows.append(('match', a, n, src))
            else:
                # Words where the run is word-aligned, else bytes; zero runs at either end are dropped.
                width = 4 if a % 4 == 0 and n % 4 == 0 else 1
                mask = (1 << (8 * width)) - 1
                deltas = []
                for k in range(0, n, width):
                    d = (int.from_bytes(s[k:k + width], 'big') - int.from_bytes(t[k:k + width], 'big')) & mask
                    deltas.append(d - (mask + 1) if d > mask // 2 else d)
                rows.append(('fix', a, src, width, deltas))
        i = j
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('sbx_image')
    ap.add_argument('itc_image')
    ap.add_argument('sbx_xex')
    ap.add_argument('translation')
    ap.add_argument('out')
    ap.add_argument('--tables', help='TABLES.xml: tables paired by offset')
    ap.add_argument('--toc-map', default=os.path.join(REPO, 'assets', 'REMAP', 'itc_build_map.xml'))
    ap.add_argument('--crs-entries', type=int, default=1359, help="BUILD_CRS.TOC's entry count (both discs)")
    ap.add_argument('--gaps', help="image_gaps.py's gaps.tsv: reader areas for the report")
    ap.add_argument('--report', help='carried and corrected bytes, by place')
    a = ap.parse_args()
    sbx = open(a.sbx_image, 'rb').read()
    itc = open(a.itc_image, 'rb').read()
    ranges = id_ranges(a.toc_map, a.crs_entries)
    to_sbx_id = to_sbx_id_of(ranges)
    id_rows = [('ids', str(lo), str(hi), str(off)) for lo, hi, off in ranges]
    image_size, digest, entry, stack, imports, fields = xex_header(a.sbx_xex)

    # Sections: the data the engine maps. The PE header page goes with .rdata (it's mapped);
    # .idata and .XBLD aren't: the loader puts the title's resource over them.
    pe = {n: (s, size, ch) for n, s, size, ch in pe_sections(sbx)}
    sections = []
    s, size, _ = pe['.rdata']
    sections.append(('.rdata', BASE, s + size - BASE, False))
    s, size, _ = pe['.data']
    sections.append(('.data', s, size, True))
    s, size, _ = pe['.XEXID']
    sections.append(('.XEXID', s, size, True))
    itc_pe = {n: (s, size) for n, s, size, _ in pe_sections(itc)}

    trows = read_table(a.translation)
    id_drop, id_pairs = id_tables(trows, sbx, itc, sections, to_sbx_id)
    trows = drop_shifted_copies(trows, sbx, itc, to_sbx_id, id_drop)
    base_rows = [r for r in trows if r[0] in ('copy', 'code', 'data', 'toc', 'address', 'function')]
    built, kinds = build(itc, [('section', n, f'{s:08X}', f'{size:X}') for n, s, size, _ in sections] + id_rows +
                         base_rows)

    def built_byte(x):
        st = max(k for k in built if k <= x)
        return built[st][x - st]

    residual = set()
    free_runs = []
    for name, s, size, _ in sections:
        x = s
        while x < s + size:
            if x in kinds:
                x += 1
                continue
            y = x
            while y < s + size and y not in kinds:
                y += 1
            free_runs.append((x, y))
            for z in range(x, y):
                if sbx[z - BASE]:
                    residual.add(z)
            x = y
        for z in range(s, s + size):
            if z in kinds and built_byte(z) != sbx[z - BASE]:
                sys.exit(f'translation row wrong at {z:08X}')
    print(f'residual after the translation: {len(residual)} bytes')

    itc_ranges = [(BASE, itc_pe['.rdata'][0] + itc_pe['.rdata'][1]),
                  (itc_pe['.data'][0], itc_pe['.data'][0] + initialized_size(itc, *itc_pe['.data']))]
    moved = moved_copies(sbx, itc, residual, free_runs, itc_ranges)

    # Counterparts by table offset.
    table_pairs = {}
    table_of = []
    if a.tables:
        text = open(a.tables).read()
        for m in re.finditer(r'<Table Name="(\w+)"[^>]*?(?:Size="(\d+)"|Count="(\d+)" Stride="(\d+)")[^>]*>(.*?)</Table>',
                             text, re.S):
            name, size, count, stride, body = m.groups()
            size = int(size) if size else int(count) * int(stride)
            addr = dict(re.findall(r'<Build Id="(\w+)" Address="(\w+)"', body))
            if 'sbx' not in addr:
                continue
            sa = int(addr['sbx'], 16)
            table_of.append((sa, sa + size, name))
            if 'itc' in addr:
                ia = int(addr['itc'], 16)
                for k in range(size):
                    table_pairs[sa + k] = ia + k
    table_of.sort()

    # Counterparts by place: between the ordered copy runs, then between the nearest copied neighbors.
    runs = [(int(r[1], 16), int(r[3], 16), int(r[2])) for r in trows if r[0] == 'copy']
    chain = ordered_chain(runs)
    place_pairs = {}
    for r in trows:  # the comparison's word pairs: same place, other value
        if r[0] == 'other':
            for k in range(4):
                place_pairs[int(r[1], 16) + k] = int(r[2], 16) + k
    for (sa, ia, n), (sb, ib, _) in zip(chain, chain[1:]):
        if any(x in residual for x in range(sa + n, sb)):
            align_into(place_pairs, sbx, itc, sa + n, sb, ia + n, ib, to_sbx_id)
    src_of = {}
    for r in trows:
        if r[0] == 'copy':
            for k in range(int(r[2])):
                src_of[int(r[1], 16) + k] = int(r[3], 16) + k
        elif r[0] in ('code', 'data', 'toc'):
            for k in range(4):
                src_of[int(r[1], 16) + k] = int(r[2], 16) + k
    for x, b in free_runs:
        if not any(z in residual for z in range(x, b)):
            continue
        il, ir = src_of.get(x - 1), src_of.get(b)
        if il is not None and ir is not None and ir > il + 1:
            align_into(place_pairs, sbx, itc, x, b, il + 1, ir, to_sbx_id)

    # Archive ids: a residual word whose counterpart is ITC's id for the same entry. Kept only where
    # another such word is within 8 words (a lone match is a coincidence of small numbers).
    id_words = {}
    id_byte_pairs = {w + k: p + k for w, p in id_pairs.items() for k in range(4)}
    for w in sorted({x & ~3 for x in residual}):
        if any(w + k in kinds for k in range(4)):
            continue
        for pairs in (id_byte_pairs, table_pairs, place_pairs):
            p = pairs.get(w)
            if p is not None and all(pairs.get(w + k) == p + k for k in range(4)):
                v = be32(itc, p)
                if v != be32(sbx, w) and to_sbx_id(v) == be32(sbx, w):
                    id_words[w] = p
                break
    id_words = {w: p for w, p in id_words.items() if any(w + d in id_words for d in range(-32, 33, 4) if d)}
    assign = {}
    how = collections.Counter()
    for x in sorted(residual):
        if x & ~3 in id_words:
            how['archive id'] += 1
            continue
        want = sbx[x - BASE]
        cands = [moved.get(x), table_pairs.get(x), place_pairs.get(x)]
        exact = next((c for c in cands if c is not None and itc[c - BASE] == want), None)
        if exact is not None:
            assign[x] = exact
            how['copied'] += 1
        elif table_pairs.get(x) is not None:
            assign[x] = table_pairs[x]
            how['corrected (same table)'] += 1
        elif place_pairs.get(x) is not None:
            assign[x] = place_pairs[x]
            how['corrected (same place)'] += 1
        else:
            assign[x] = None
            how['carried'] += 1
    rows = group(assign, sbx, itc)

    # Write the table.
    with open(a.out, 'w', newline='\r\n') as o:
        o.write('# Import Tuner Challenge\'s executable to Shutokou Battle X\'s image data (the launcher\'s\n'
                '# install table, docs/launcher.md "Installing from Import Tuner Challenge"). Addresses are hex.\n'
                '# image BASE SIZE ENTRY STACK DIGEST: SBX\'s layout and image digest\n'
                '# section NAME START SIZE PROTECTION: what the image map holds (ro, rw)\n'
                '# copy SBX LEN ITC: ITC\'s bytes as they are (data pointers translate through these)\n'
                '# match SBX LEN ITC: ITC\'s bytes as they are, found for a byte the rows above leave\n'
                '# ids FIRST LAST OFFSET: ITC\'s archive ids FIRST to LAST (decimal) are SBX\'s id + OFFSET\n'
                '# code|data|toc SBX ITC: ITC\'s word there, translated (function rows; copy rows; ids rows)\n'
                '# address SBX VALUE: an SBX address with no ITC word to translate\n'
                '# fix SBX ITC WIDTH DELTAS: ITC\'s items (WIDTH bytes, big-endian) plus each delta\n'
                '# carry SBX BYTES: no counterpart in ITC: SBX\'s bytes\n'
                '# function ITC SBX: the function map the code rows use\n'
                '# import LIBRARY SLOT THUNK: SBX\'s import records (THUNK 0: a variable)\n'
                '# field KEY BYTES: a header field the game reads that SBX\'s executable has\n')
        o.write(f'image\t{BASE:08X}\t{image_size:X}\t{entry:08X}\t{stack:X}\t{digest}\n')
        for name, s, n, rw in sections:
            o.write(f'section\t{name}\t{s:08X}\t{n:X}\t{"rw" if rw else "ro"}\n')
        for r in id_rows:
            o.write('\t'.join(r) + '\n')
        out_rows = []
        for w, p in id_words.items():
            out_rows.append((w, f'toc\t{w:08X}\t{p:08X}'))
        for r in base_rows:
            if r[0] == 'copy':
                out_rows.append((int(r[1], 16), f'copy\t{r[1]}\t{r[2]}\t{r[3]}'))
            elif r[0] in ('code', 'data', 'toc', 'address'):
                out_rows.append((int(r[1], 16), '\t'.join(r)))
        for r in rows:
            if r[0] == 'match':
                out_rows.append((r[1], f'match\t{r[1]:08X}\t{r[2]}\t{r[3]:08X}'))
            elif r[0] == 'fix':
                out_rows.append((r[1], f'fix\t{r[1]:08X}\t{r[2]:08X}\t{r[3]}\t{",".join(map(str, r[4]))}'))
            else:
                out_rows.append((r[1], f'carry\t{r[1]:08X}\t{r[2]}'))
        for _, line in sorted(out_rows, key=lambda t: t[0]):
            o.write(line + '\n')
        for r in base_rows:
            if r[0] == 'function':
                o.write('\t'.join(r) + '\n')
        for key, value in fields.items():
            o.write(f'field\t{key:08X}\t{value.hex().upper()}\n')
        for library, records in imports:
            k = 0
            while k < len(records):
                slot = records[k]
                thunk = 0
                if k + 1 < len(records) and be32(sbx, records[k + 1]) >> 24 == 1:
                    thunk = records[k + 1]
                    k += 1
                o.write(f'import\t{library}\t{slot:08X}\t{thunk:08X}\n')
                k += 1

    # Check: build from the table as the launcher does.
    table = read_table(a.out)
    built, kinds = build(itc, table)
    wrong = 0
    by_kind = collections.Counter()
    for name, s, n, _ in sections:
        buf = built[s]
        for x in range(s, s + n):
            if buf[x - s] != sbx[x - BASE]:
                wrong += 1
            by_kind[kinds.get(x, 'zero')] += 1
    total = sum(n for _, _, n, _ in sections)
    print(f'check: {total - wrong} of {total} section bytes are SBX\'s ({wrong} wrong)')
    print('bytes by row kind: ' + ', '.join(f'{k} {v}' for k, v in sorted(by_kind.items())))
    print('residual bytes: ' + ', '.join(f'{k} {v}' for k, v in sorted(how.items())))
    nonzero = collections.Counter()
    for x, k in kinds.items():
        if sbx[x - BASE]:
            nonzero[k] += 1
    print('nonzero bytes by row kind: ' + ', '.join(f'{k} {v}' for k, v in sorted(nonzero.items())))

    if a.report:
        areas = []
        if a.gaps:
            for r in csv.DictReader(open(a.gaps), delimiter='\t', quoting=csv.QUOTE_NONE):
                areas.append((int(r['sbx_start'], 16), int(r['sbx_end'], 16), r['reader_area'] or '-', r['use']))
        areas.sort()
        astarts = [t[0] for t in areas]
        tstarts = [t[0] for t in table_of]

        def where(x):
            j = bisect.bisect_right(astarts, x) - 1
            area = areas[j][2:] if j >= 0 and x < areas[j][1] else ('-', '-')
            j = bisect.bisect_right(tstarts, x) - 1
            table = table_of[j][2] if j >= 0 and x < table_of[j][1] else ''
            return area[0], area[1], table

        with open(a.report, 'w', newline='\n') as o:
            o.write('kind\tsbx_start\tbytes\tnonzero\treader_area\tuse\ttable\n')
            for r in rows:
                if r[0] == 'match':
                    continue
                at = r[1]
                n = len(r[2]) // 2 if r[0] == 'carry' else len(r[4]) * r[3]
                nz = sum(1 for c in sbx[at - BASE:at - BASE + n] if c)
                o.write(f'{r[0]}\t{at:08X}\t{n}\t{nz}\t' + '\t'.join(where(at)) + '\n')
    return 0 if wrong == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
