"""Maps SBX's image data addresses to ITC's: for every function pair in
docs/itc_to_sbx_functions.tsv, the data addresses each function builds
(lis + addi/ori, or lis + a load or store) are read in instruction order and
paired up; each SBX address takes the ITC address most pairs vote for.

  py itc_map.py SBX_IMAGE ITC_IMAGE [--out DIR] [--also inventory.tsv]

Addresses in --also that no function pair maps are filled in from their
mapped neighbors when the two on either side moved by the same amount
('neighbors'), else by a unique copy of their first 16 bytes in ITC's same
section ('content').

The images are flat dumps from the launcher's loader (base 0x82000000).
Writes DIR/itc_address_map.tsv: sbx, itc, votes, how many pairs disagreed.
"""
import argparse
import collections
import csv
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
DOCS = os.path.join(HERE, '..', '..', '..', 'docs')
BASE = 0x82000000
LOADS = {32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55}


def sections(img):
    e = struct.unpack_from('<I', img, 0x3C)[0]
    n = struct.unpack_from('<H', img, e + 6)[0]
    o = e + 24 + struct.unpack_from('<H', img, e + 20)[0]
    out = {}
    for _ in range(n):
        name = img[o:o + 8].rstrip(b'\0').decode()
        size, va = struct.unpack_from('<II', img, o + 8)
        out.setdefault(name, []).append((BASE + va, BASE + va + size))
        o += 40
    return out


def functions(img, secs):
    """start -> end, from .pdata (start, packed length in words)."""
    (ps, pe), = secs['.pdata']
    out = {}
    for at in range(ps - BASE, pe - BASE, 8):
        start, info = struct.unpack_from('>II', img, at)
        if start:
            out[start] = start + ((info >> 8) & 0x3FFFFF) * 4
    return out


def data_refs(img, start, end, is_data):
    """Data addresses the function builds, in order."""
    hi = {}
    refs = []
    for pc in range(start, end, 4):
        w = struct.unpack_from('>I', img, pc - BASE)[0]
        op, rd, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
        simm = imm - 0x10000 if imm & 0x8000 else imm
        if op == 15 and ra == 0:  # lis
            hi[rd] = (imm << 16) & 0xFFFFFFFF
            continue
        if op in (14, 24) and ra in hi:  # addi, ori
            v = (hi[ra] + simm) & 0xFFFFFFFF if op == 14 else hi[ra] | imm
            if is_data(v):
                refs.append(v)
            hi.pop(rd, None)
            continue
        if op in LOADS and ra in hi:
            v = (hi[ra] + simm) & 0xFFFFFFFF
            if is_data(v):
                refs.append(v)
            if op < 36 or 40 <= op < 44 or 48 <= op < 52:  # loads overwrite rd
                hi.pop(rd, None)
            continue
        if w >> 26 in (18, 16, 19):  # branches end what we can follow
            if (w >> 26) == 19 or (w & 1):
                hi.clear()
    return refs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('sbx')
    ap.add_argument('itc')
    ap.add_argument('--out', default=HERE)
    ap.add_argument('--also')
    a = ap.parse_args()
    imgs = {k: open(p, 'rb').read() for k, p in (('sbx', a.sbx), ('itc', a.itc))}
    secs = {k: sections(v) for k, v in imgs.items()}
    funcs = {k: functions(imgs[k], secs[k]) for k in imgs}

    def data_test(k):
        ranges = secs[k].get('.rdata', []) + secs[k].get('.data', [])
        return lambda v: any(s <= v < e for s, e in ranges)
    votes = collections.defaultdict(collections.Counter)
    pairs = 0
    for row in csv.DictReader(open(os.path.join(DOCS, 'itc_to_sbx_functions.tsv')), delimiter='\t'):
        i, s = int(row['src'], 16), int(row['dst'], 16)
        if i not in funcs['itc'] or s not in funcs['sbx']:
            continue
        ri = data_refs(imgs['itc'], i, funcs['itc'][i], data_test('itc'))
        rs = data_refs(imgs['sbx'], s, funcs['sbx'][s], data_test('sbx'))
        if not rs or len(ri) != len(rs):
            continue
        pairs += 1
        for x, y in zip(rs, ri):
            votes[x][y] += 1
    rows = {}
    for x in votes:
        (y, n), = votes[x].most_common(1)
        rows[x] = (y, 'code', n, sum(votes[x].values()) - n)
    if a.also:
        import bisect
        known = sorted(rows)
        sec_of = lambda k, v: next((r for r in secs[k].get('.rdata', []) + secs[k].get('.data', []) if r[0] <= v < r[1]), None)
        for r in csv.DictReader(open(a.also), delimiter='\t'):
            x = int(r['address'], 16)
            if x in rows:
                continue
            i = bisect.bisect_left(known, x)
            if 0 < i < len(known):
                lo, hi = known[i - 1], known[i]
                d_lo, d_hi = rows[lo][0] - lo, rows[hi][0] - hi
                if d_lo == d_hi and sec_of('sbx', lo) == sec_of('sbx', hi) == sec_of('sbx', x):
                    rows[x] = (x + d_lo, 'neighbors', 0, 0)
                    continue
            want = imgs['sbx'][x - BASE:x - BASE + 16]
            s_itc = sec_of('itc', x) or sec_of('itc', x + 0x10000)
            sec = secs['itc']['.rdata' if sec_of('sbx', x) in secs['sbx'].get('.rdata', []) else '.data'][0]
            blob = imgs['itc'][sec[0] - BASE:sec[1] - BASE]
            if any(want) and blob.count(want) == 1:
                rows[x] = (sec[0] + blob.find(want), 'content', 0, 0)
    with open(os.path.join(a.out, 'itc_address_map.tsv'), 'w', newline='\n') as o:
        o.write('sbx\titc\thow\tvotes\tother_votes\n')
        for x in sorted(rows):
            y, how, n, other = rows[x]
            o.write(f'{x:08X}\t{y:08X}\t{how}\t{n}\t{other}\n')
    print(f'{pairs} function pairs with matching reference counts; {len(rows)} SBX addresses mapped '
          f'({len(votes)} by code)')


if __name__ == '__main__':
    main()
