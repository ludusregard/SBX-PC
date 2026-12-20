"""Whether SBX's own sources rebuild the image exactly: the check for running without SBX.image.

    python tools/derex/image_coverage.py --image SBX.image --tables DIR
                                         [--schema data/TABLES.xml] [--inventory tools/derex/table_inventory.tsv]
                                         [--constants src/system/image_constants.cpp]
                                         [--out tools/derex/image_coverage.tsv]
                                         [--todo tools/derex/image_coverage_todo.tsv]

Run from sbx_pc/. --image is a real image map (ASSETS/IMAGE/SBX.image) and --tables the table files
dumped from it (the launcher's dump, or table_files.py dump). It builds the image the way the
engine does with sbx_image_source = tables (system/tables.cpp, BuildImage):
  1. the layout (image_constants.cpp): base, size, entry point, stack size, sections, import
     slots and header fields, each checked against the image map's; every section zero filled;
  2. each import slot's record;
  3. the address constants (image_constants.cpp);
  4. every table file, decoded per TABLES.xml (table_files.py), over the rest;
and compares it with the real image, byte for byte, over every data section the image map holds
(all of them: it holds no code).

Done (exit 0) when the built image equals the real one everywhere, every table's file reads back
to the image's bytes (the round trip) and no table file is missing. Then tables mode gives the
game exactly the image's data. The summary splits the data bytes by source: zero fill, layout,
address constants, named tables (the ones picked and laid out by hand) and the unnamed remainder
(image_remainder.py's raw tables, which only copy bytes): naming data moves bytes from the
remainder to named tables.

Writes --out: each unnamed table (address, size, non-zero bytes, a hint at what's there, and the
inventory row the game reaches it from: area, names, kind, files), largest first, then any byte
ranges that differ; --todo: the unnamed bytes added up by area and file. Prints a summary.
"""

import argparse
import collections
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import image_data  # noqa: E402
import table_files  # noqa: E402

RX_IMPORT = re.compile(r'\{"[^"]*", 0x([0-9A-F]{8}), 0x[0-9A-F]{8}, 0x([0-9A-F]{8})\}')
RX_RUN = re.compile(r'constexpr uint32_t k([0-9A-F]{8})\[\] = \{([^}]*)\};')

# Areas, from the files that name the data: the first area (in this order) any of a row's files
# matches.
AREAS = [
    ('audio', r'sound|xact|xaudio|xma|music|voice|cue|audio'),
    ('movies', r'movie'),
    ('online', r'online|network|xnet|lan_|eos|offline_answers'),
    ('text', r'second_set|text_encoding|strings_and_font|font|string'),
    ('cars', r'car_|vehicle|wheel|tire|physics|collision|rigid_body|tuning|parts|garage|dealer|'
             r'paint|vinyl|sticker|dial|stand_models|morph|model_animation|model\.h|accessories'),
    ('race', r'race|camera|course|track|ai_|rival|traffic|replay|battle|route|scenery'),
    ('renderer', r'src/renderer/|src/graphics/|material|shader|render|texture|xpr|d3d|gpu|video_output|scaler|'
                 r'post_effect|models|uv_maps|app_start_up|platform_objects|draw'),
    ('menus', r'type\d|kind\d|menu|screen|scene|list|panel|title|option|pause|front_end|logo|help|location|'
              r'ui_|cursor|dialog|game_modes|mode_tick|command_list|system_events|boot_mode'),
]


def area_of(files, names):
    """The area of an inventory row (system when none matches)."""
    files = [f.lower() for f in files.split(',') if f]
    for area, pattern in AREAS:
        if any(re.search(pattern, f) for f in files):
            return area
    return 'system'


def read_constants(path):
    text = open(path, encoding='utf-8').read()
    layout = {}
    for slot, record in RX_IMPORT.findall(text):
        for i, b in enumerate(struct.pack('>I', int(record, 16))):
            layout[int(slot, 16) + i] = b
    constants = {}
    for start, body in RX_RUN.findall(text):
        a = int(start, 16)
        for k, word in enumerate(w.strip() for w in body.split(',') if w.strip()):
            for i, b in enumerate(struct.pack('>I', int(word, 16))):
                constants[a + 4 * k + i] = b
    return layout, constants


def hint(img, a, n):
    """What the bytes look like: text, utf16, floats, ints, bytes or code pointers."""
    raw = bytes(img.data[a - img.base:a - img.base + n])
    nonzero = [b for b in raw if b]
    if not nonzero:
        return 'zeros'
    printable = sum(1 for b in nonzero if 32 <= b < 127)
    if printable >= 0.9 * len(nonzero) and len(nonzero) >= 3:
        return 'text'
    if n >= 4 and all(raw[i] == 0 for i in range(0, n - 1, 2)) and \
            sum(1 for i in range(1, n, 2) if 32 <= raw[i] < 127) >= 0.8 * (n // 2):
        return 'utf16'
    words = [struct.unpack_from('>I', raw, i)[0] for i in range((4 - a % 4) % 4, n - 3, 4)]
    words = [w for w in words if w]
    if not words:
        return 'bytes'
    floats = sum(1 for w in words if 0x30000000 <= (w & 0x7FFFFFFF) <= 0x4C000000)
    small = sum(1 for w in words if w < 0x10000 or w > 0xFFFF0000)
    if floats >= 0.6 * len(words):
        return 'floats'
    if small >= 0.6 * len(words):
        return 'ints'
    if floats + small >= 0.6 * len(words):
        return 'floats+ints'
    return 'bytes'


RX_SCALAR = re.compile(r'const uint32_t (kImageBase|kImageSize|kEntryPoint|kStackSize) = 0x([0-9A-F]+);')
RX_SECTION = re.compile(r'\{"([^"]*)", 0x([0-9A-F]{8}), 0x([0-9A-F]+), (true|false)\}')
RX_FIELD = re.compile(r'constexpr uint8_t kField\d+\[\] = \{([^}]*)\};')
RX_FIELD_KEY = re.compile(r'\{0x([0-9A-F]{8}), kField\d+,')


def layout_problems(path, img):
    """Where image_constants.cpp's layout differs from the image map's."""
    text = open(path, encoding='utf-8').read()
    problems = []
    scalars = {k: int(v, 16) for k, v in RX_SCALAR.findall(text)}
    for name, value in (('kImageBase', img.base), ('kImageSize', img.image_size), ('kEntryPoint', img.entry),
                        ('kStackSize', img.stack_size)):
        if scalars.get(name) != value:
            problems.append(f'{name}: {scalars.get(name)} in the constants, {value:#x} in the image')
    sections = [(n, int(a, 16), int(z, 16), w == 'true') for n, a, z, w in RX_SECTION.findall(text)]
    if sections != [(x.name, x.start, x.size, x.writable) for x in img.sections]:
        problems.append('the sections differ')
    imports = [(int(slot, 16), int(record, 16)) for slot, record in RX_IMPORT.findall(text)]
    if imports != [(slot, record) for _, slot, _, record in img.imports]:
        problems.append('the import slots differ')
    fields = list(zip((int(k, 16) for k in RX_FIELD_KEY.findall(text)),
                      (bytes(int(b, 16) for b in body.split(',') if b.strip()) for body in RX_FIELD.findall(text))))
    if fields != [(key, value) for key, value in img.fields]:
        problems.append('the header fields differ')
    return problems


def ranges(addresses):
    """Sorted addresses as [(start, end)] runs."""
    out = []
    for a in sorted(addresses):
        if out and out[-1][1] == a:
            out[-1][1] = a + 1
        else:
            out.append([a, a + 1])
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--image', required=True)
    parser.add_argument('--tables', required=True, help='the dumped table files (ASSETS/TABLES/SBX)')
    parser.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'))
    parser.add_argument('--inventory', default=os.path.join('tools', 'derex', 'table_inventory.tsv'))
    parser.add_argument('--constants', default=os.path.join('src', 'system', 'image_constants.cpp'))
    parser.add_argument('--out', default=os.path.join('tools', 'derex', 'image_coverage.tsv'))
    parser.add_argument('--todo', default=os.path.join('tools', 'derex', 'image_coverage_todo.tsv'))
    parser.add_argument('--list', type=int, default=15, help='the largest unnamed tables to print')
    args = parser.parse_args()
    if not os.path.isdir('src'):
        sys.exit('run from sbx_pc/')

    img = image_data.read_image_map(args.image)
    schema = table_files.read_schema(args.schema)
    texts = table_files.read_texts(schema, args.tables)
    tables, errors = table_files.load_tables(schema, texts)
    missing = [t.name for t in schema if t.address and t.name not in texts]
    layout, constants = read_constants(args.constants)
    problems = layout_problems(args.constants, img)

    # Which source writes each byte; later sources win, as in the engine.
    unnamed = set()
    for t in schema:
        if table_files.is_unnamed(t):
            for a, n in t.written_spans():
                unnamed.update(range(a, a + n))
    source, value = {}, {}
    for name, written in (('layout', layout), ('constants', constants), ('tables', tables)):
        for a, b in written.items():
            source[a] = 'unnamed' if name == 'tables' and a in unnamed else name
            value[a] = b

    # Every byte of every data section, the built image against the real one.
    counts, nonzero = collections.Counter(), collections.Counter()
    differ = []
    total = 0
    for s in img.sections:
        if image_data.is_code(s.start):
            continue
        total += s.size
        for a in range(s.start, s.end):
            real = img.byte(a)
            name = source.get(a, 'zero fill')
            built = value.get(a, 0)
            counts[name] += 1
            nonzero[name] += real != 0
            if built != real:
                differ.append(a)
    outside = [a for a in source if not img.section_of(a)]

    # Each table's round trip (table_files.py check).
    bad_tables = []
    for t in schema:
        if t.name in texts and t.name not in errors and any(
                tables.get(x) != img.byte(x) for a, n in t.written_spans() for x in range(a, a + n)):
            bad_tables.append(t.name)

    # The unnamed tables, with what the game reaches them from: what to name next.
    inventory = image_data.read_inventory(args.inventory)
    reach = image_data.Reach(img, inventory, image_data.function_starts(os.getcwd()),
                             table_files.pointer_words(schema), table_files.object_starts(schema),
                             table_files.byte_words(schema), table_files.constant_sizes(schema),
                             table_files.table_ends(schema))
    rows = []
    for t in schema:
        if not table_files.is_unnamed(t) or not t.address:
            continue
        a, n = t.address, t.nbytes
        origin = next((reach.origin[x] for x in range(a, a + n) if x in reach.origin), None)
        row = reach.inventory.get(origin, {})
        rows.append({
            'address': f'{a:08X}', 'size': n, 'nonzero': sum(1 for x in range(a, a + n) if img.byte(x)),
            'hint': hint(img, a, n), 'area': area_of(reach.files_of(origin), '') if origin else '',
            'from': f'{origin:08X}' if origin else '', 'names': reach.name_of(origin) if origin else '',
            'kind': f'{row.get("section", "")} {row.get("kind", "")}'.strip(),
            'files': reach.files_of(origin) if origin else '',
        })
    rows.sort(key=lambda r: -r['nonzero'])
    columns = ['address', 'size', 'nonzero', 'hint', 'area', 'from', 'names', 'kind', 'files']
    with open(args.out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\t'.join(columns) + '\n')
        for r in rows:
            f.write('\t'.join(str(r[c]) for c in columns) + '\n')
        for start, end in ranges(differ):
            f.write(f'{start:08X}\t{end - start}\tdiffers\t{hint(img, start, end - start)}\t\t\t\t\t\n')
    write_todo(args.todo, rows)

    named_tables = sum(1 for t in schema if not table_files.is_unnamed(t))
    reached = sum(n for _, n, _, _ in reach.merged_extents())
    reached_named = sum(1 for a, n, _, _ in reach.merged_extents() for x in range(a, a + n)
                        if source.get(x) in ('layout', 'constants', 'tables') or not img.byte(x))
    print(f'Data sections: {total} bytes ({sum(nonzero.values())} non-zero), {len(schema)} tables '
          f'({named_tables} named, {len(schema) - named_tables} unnamed)')
    for name, what in (('zero fill', 'zero fill'), ('layout', 'layout (import slots)'),
                       ('constants', 'address constants'), ('tables', 'named tables'),
                       ('unnamed', 'unnamed remainder')):
        print(f'  {what:22} {counts[name]:9} bytes  {nonzero[name]:8} non-zero')
    print(f'The bytes the game reads (inventory extents and what they point at): {reached}, '
          f'{reached_named} of them zero or from the layout, constants and named tables')
    for p in problems:
        print(f'  layout: {p}')
    if outside:
        print(f'  {len(outside)} bytes written outside the data sections')
    for name in missing:
        print(f'  table file missing: {name}')
    for name, error in sorted(errors.items()):
        print(f'  table {name}: {error}')
    for name in bad_tables:
        print(f'  table {name}: its file doesn\'t read back to the image\'s bytes')
    for start, end in ranges(differ)[:args.list]:
        print(f'  differs: {start:08X} {end - start} bytes')
    print(f'Largest unnamed tables ({args.out}, {args.todo}):')
    for r in rows[:args.list]:
        print(f'  {r["address"]} {r["nonzero"]:6} of {r["size"]:6}  {r["hint"]:11} {r["area"]:9} {r["names"][:40]}')
    done = not (differ or problems or outside or missing or errors or bad_tables)
    print('Exact: the built image equals the image in every data section.' if done else
          f'Not exact: {len(differ)} bytes differ, {len(missing) + len(errors) + len(bad_tables)} tables '
          f'missing or failing, {len(problems)} layout problems.')
    return 0 if done else 1


def write_todo(path, rows):
    """The unnamed bytes by area and file (the first file of the inventory row each is reached from)."""
    totals = collections.defaultdict(lambda: [0, 0, collections.Counter()])
    for r in rows:
        file = r['files'].split(',')[0] if r['files'] else '(no native reader found)'
        key = (r['area'] or 'unreached', file)
        totals[key][0] += r['nonzero']
        totals[key][1] += 1
        totals[key][2][r['hint']] += r['nonzero']
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('area\tfile\tnonzero\ttables\thints\n')
        for (area, file), (n, k, hints) in sorted(totals.items(), key=lambda kv: (kv[0][0], -kv[1][0])):
            text = ','.join(f'{h} {c}' for h, c in hints.most_common())
            f.write(f'{area}\t{file}\t{n}\t{k}\t{text}\n')


if __name__ == '__main__':
    sys.exit(main())
