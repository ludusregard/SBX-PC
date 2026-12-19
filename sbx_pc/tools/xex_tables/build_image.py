"""Builds SBX's data image (.rdata with the header page, and .data, at SBX's
addresses) from ITC's image through image_compare.py's translation table:
what the launcher would do at install for a player with only ITC's disc.

  py build_image.py ITC_IMAGE translation.tsv OUT [--toc-map itc_build_map.xml]
        [--check SBX_IMAGE] [--fill SBX_IMAGE]

Rows: copy (bytes from ITC), code/data (ITC's pointer word translated: code
through the table's function rows, data through the copy rows), toc (ITC's
TOC id through the archive's range map), address (an SBX address written as
is), other (same place, ITC's own value: written with --policy itc), fill
(not derivable from ITC). Everything else is zero.

--check compares the result with SBX's own image and counts the bytes per
row kind that come out right (a development check: SBX's image is only read
to measure; with --policy itc the 'other' bytes count as wrong by design).
--fill writes the fill rows' bytes from SBX's image (to show the
table plus those bytes rebuilds it exactly).
"""
import argparse
import bisect
import collections
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import image_compare as ic  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('itc')
    ap.add_argument('table')
    ap.add_argument('out')
    ap.add_argument('--toc-map', default=os.path.join(ic.RECOMP, '..', 'assets', 'REMAP', 'itc_build_map.xml'))
    ap.add_argument('--check')
    ap.add_argument('--fill')
    ap.add_argument('--policy', choices=('sbx', 'itc'), default='sbx',
                    help="itc: where ITC has the same layout with other values, write ITC's (its own tuning "
                         "and string ids); sbx: leave those for the fill")
    a = ap.parse_args()
    itc = open(a.itc, 'rb').read()
    rows = [line.rstrip('\n').split('\t') for line in open(a.table) if not line.startswith('#')]
    sections = [(int(r[1], 16), int(r[2])) for r in rows if r[0] == 'section']
    lo = min(s for s, _ in sections)
    hi = max(s + n for s, n in sections)
    out = bytearray(hi - lo)
    kind_at = {}
    functions = {int(r[1], 16): int(r[2], 16) for r in rows if r[0] == 'function'}
    copies = sorted((int(r[3], 16), int(r[1], 16), int(r[2])) for r in rows if r[0] == 'copy')
    copy_starts = [c[0] for c in copies]
    toc_to_sbx = ic.load_toc_map(a.toc_map)

    def itc_word(at):
        return struct.unpack_from('>I', itc, at - ic.BASE)[0]

    def data_to_sbx(v):
        j = bisect.bisect_right(copy_starts, v) - 1
        if j >= 0 and v < copies[j][0] + copies[j][2]:
            return copies[j][1] + (v - copies[j][0])
        for back in range(4, 256, 4):  # inside an object whose start was copied
            t = data_to_sbx_exact(v - back)
            if t is not None:
                return t + back
        return None

    def data_to_sbx_exact(v):
        j = bisect.bisect_right(copy_starts, v) - 1
        if j >= 0 and v < copies[j][0] + copies[j][2]:
            return copies[j][1] + (v - copies[j][0])
        return None

    def put(at, data, kind):
        out[at - lo:at - lo + len(data)] = data
        for k in range(len(data)):
            kind_at[at + k] = kind

    fill_src = open(a.fill, 'rb').read() if a.fill else None
    failed = collections.Counter()
    for r in rows:
        kind, at = r[0], int(r[1], 16) if len(r) > 1 and r[0] != 'section' else 0
        if kind == 'copy':
            n, src = int(r[2]), int(r[3], 16)
            put(at, itc[src - ic.BASE:src - ic.BASE + n], kind)
        elif kind in ('code', 'data', 'toc'):
            v = itc_word(int(r[2], 16))
            t = functions.get(v) if kind == 'code' else data_to_sbx(v) if kind == 'data' else toc_to_sbx(v)
            if t is None:
                failed[kind] += 1
                continue
            put(at, struct.pack('>I', t), kind)
        elif kind == 'address':
            put(at, struct.pack('>I', int(r[2], 16)), kind)
        elif kind == 'other' and a.policy == 'itc':
            src = int(r[2], 16)
            put(at, itc[src - ic.BASE:src - ic.BASE + 4], kind)
        elif kind == 'fill' and fill_src:
            n = int(r[2])
            put(at, fill_src[at - ic.BASE:at - ic.BASE + n], kind)
    open(a.out, 'wb').write(out)
    print(f'wrote {a.out}: {len(out)} bytes at {lo:08X}; untranslated rows {dict(failed)}')

    if a.check:
        sbx = open(a.check, 'rb').read()
        right = collections.Counter()
        wrong = collections.Counter()
        for s, n in sections:
            for at in range(s, s + n):
                want = sbx[at - ic.BASE]
                kind = kind_at.get(at, 'zero')
                if out[at - lo] == want:
                    right[kind] += 1
                else:
                    wrong[kind] += 1
        total = sum(right.values()) + sum(wrong.values())
        print(f'check against SBX: {sum(right.values())} of {total} bytes right '
              f'({100.0 * sum(right.values()) / total:.3f}%)')
        for k in sorted(set(right) | set(wrong)):
            print(f'  {k}: right {right[k]}, wrong {wrong[k]}')


if __name__ == '__main__':
    main()
