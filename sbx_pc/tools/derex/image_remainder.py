"""Writes TABLES.xml's generated section: a raw table for every part of the image no other source writes.

    python tools/derex/image_remainder.py --image SBX.image [--schema data/TABLES.xml]
                                          [--constants src/system/image_constants.cpp] [--gap 16]

Run from sbx_pc/, after image_constants.py. With sbx_image_source = tables the engine builds the
image from zero fill, the layout and address constants (image_constants.cpp) and the table files.
This makes that exact: every non-zero byte of the image's data sections that the layout, an
address constant or a named table doesn't write becomes part of a raw table, Unnamed_<address>
(addresses and sizes only; the launcher dumps their values from the player's disc like any
table's). Non-zero runs with up to --gap unwritten zero bytes between them are one table; each
table is widened to whole words over unwritten zeros.

The tables go in a final section of TABLES.xml, after the line
    <!-- Unnamed remainder (generated) -->
which this replaces each run (the rest of the file is kept). Naming more data (a new table in the
named sections, then image_constants.py) and running this again shrinks the remainder.

A table that comes out again at the same address and size keeps its other builds' entries
(<Build Id="itc" ...>, tools/xex_tables/itc_tables.py); a new or changed one has none until
itc_tables.py --write runs again (the count is printed).
"""

import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import image_coverage  # noqa: E402
import image_data  # noqa: E402
import table_files  # noqa: E402

MARKER = '  <!-- Unnamed remainder (generated) -->'
NOTE = ('  <!-- Every non-zero byte of the image no other table, address constant or the layout writes, as raw\n'
        '       tables (tools/derex/image_remainder.py; don\'t edit by hand: name the data above and rerun it). -->')
END = '</Tables>'


def written_bytes(schema, constants_path):
    """Every address the layout, the address constants and the named tables write."""
    layout, constants = image_coverage.read_constants(constants_path)
    written = set(layout) | set(constants)
    for t in schema:
        if not table_files.is_unnamed(t):
            for a, n in t.written_spans():
                written.update(range(a, a + n))
    return written


def remainder(img, written, gap):
    """[(address, size)]: the runs of unwritten bytes holding the non-zero bytes no source writes."""
    out = []
    for s in img.sections:
        if image_data.is_code(s.start):
            continue
        runs = []
        run = None  # [start, end of the last non-zero byte]
        for a in range(s.start, s.start + s.stored):
            if a in written or (not img.byte(a) and run and a - run[1] >= gap):
                run = None
            elif img.byte(a):
                if run:
                    run[1] = a + 1
                else:
                    run = [a, a + 1]
                    runs.append(run)
        # Whole words, over unwritten zeros that no other run holds.
        for i, run in enumerate(runs):
            low = runs[i - 1][1] if i else s.start
            high = runs[i + 1][0] if i + 1 < len(runs) else s.end
            while run[0] % 4 and run[0] - 1 >= low and run[0] - 1 not in written:
                run[0] -= 1
            while run[1] % 4 and run[1] < high and run[1] not in written:
                run[1] += 1
        out += [(a, e - a) for a, e in runs]
    return out


OTHER_BUILDS = re.compile(r'<Table Name="(%s[0-9A-F]{8})" Size="(\d+)"><Build Id="sbx" Address="[0-9A-F]{8}"/>(.*)</Table>'
                          % table_files.UNNAMED)


def write_section(path, runs):
    """Writes the section; returns how many new or changed tables have no other builds' entries yet."""
    text = open(path, encoding='utf-8', newline='').read()
    newline = '\r\n' if '\r\n' in text else '\n'
    text = text.replace('\r\n', '\n')
    head = text[:text.index(MARKER)] if MARKER in text else text[:text.rindex(END)]
    old = {(m.group(1), int(m.group(2))): m.group(3) for m in OTHER_BUILDS.finditer(text)}
    any_others = any(old.values())
    lines = [MARKER, NOTE]
    without = 0
    for a, n in runs:
        name = f'{table_files.UNNAMED}{a:08X}'
        others = old.get((name, n), '')
        without += any_others and (name, n) not in old
        lines.append(f'  <Table Name="{name}" Size="{n}"><Build Id="sbx" Address="{a:08X}"/>{others}</Table>')
    body = head.rstrip('\n') + '\n\n' + '\n'.join(lines) + '\n' + END + '\n'
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(body.replace('\n', newline))
    return without


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--image', required=True, help='an image map (ASSETS/IMAGE/SBX.image)')
    parser.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'))
    parser.add_argument('--constants', default=os.path.join('src', 'system', 'image_constants.cpp'))
    parser.add_argument('--gap', type=int, default=16, help='zero bytes a table may span between non-zero runs')
    args = parser.parse_args()
    if not os.path.isdir('src'):
        sys.exit('run from sbx_pc/')
    img = image_data.read_image_map(args.image)
    schema = table_files.read_schema(args.schema)
    runs = remainder(img, written_bytes(schema, args.constants), args.gap)
    without = write_section(args.schema, runs)
    nonzero = sum(1 for a, n in runs for x in range(a, a + n) if img.byte(x))
    print(f'{args.schema}: {len(runs)} unnamed tables, {sum(n for _, n in runs)} bytes ({nonzero} non-zero)')
    if without:
        print(f'  {without} new or changed unnamed tables, no itc build yet: run tools/xex_tables/itc_tables.py --write')


if __name__ == '__main__':
    main()
