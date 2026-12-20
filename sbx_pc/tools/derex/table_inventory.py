"""Inventory of the image data native code reads: every .rdata/.data address in src/ (not src/launcher/).

    python tools/derex/table_inventory.py [--image FILE] [--out FILE] [--schema FILE]

Run from sbx_pc/. Reads every `constexpr uint32_t kName = 0x82xxxxxx` in src/ (and any other
`kName = 0x82xxxxxx`), every other address literal (in arrays, structs, calls; not a switch's case or
a comparison, nor the compiled shaders' keys nor image_constants.cpp) and every address passed to At<T>() or Element<T>(), keeps those in .rdata or .data of the image (--image: the
decrypted executable, default ../assets/default.xex.decrypt, or an image map, SBX.image), and writes one row per address (default
tools/derex/table_inventory.tsv):

  address     the image address
  section     .rdata or .data
  kind        vtable (mostly code pointers), text (ASCII), pointers (data pointers), data
              (.rdata); initial values or zeroed (.data: zeroed is a runtime global)
  names       the C++ constants naming it (several files can name one address)
  type        the C++ type native code reads it as (At<T>, Element<T>, sizeof(T) next to it)
  element     that type's size: GUEST_SIZE(T, n) in src/, or the be<> types' own
  count       elements, where known: a k<Name>Count constant, an array type, or the bound of a
              loop over Element<T>(kName, i) in the same file
  count_from  where count comes from (constant, array, loop) or blank
  extent      bytes to the next address anything names (native code, the recompiled code's
              built addresses, a pointer word in the image) or the section end, capped at 64 KB:
              an upper bound on the table's size
  span        bytes to the next address native code names (or the section end, capped at 64 KB):
              looser than extent, which stops at a field the recompiled code addresses directly
  builders    recompiled functions that build the address (lis + addi/ori or a load's offset)
  files       the files that name it
  table       the TABLES.xml table holding the address (default data/TABLES.xml), if any

Prints a summary (rows and bytes by section and kind, how many have a type and a count) and checks
TABLES.xml: each table inside one .rdata/.data section, no two overlapping, fields inside the stride
and not overlapping, and its address named by native code. Rerun
after native code names new data. The recompiled code's addresses come from check_constants.py's
parse (cached in the temp folder).
"""

import argparse
import bisect
import collections
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))
import check_constants  # noqa: E402
import image_data  # noqa: E402
import xex_image  # noqa: E402

CAP = 0x10000
CODE = (0x82090000, 0x825C1400)

RX_CONST = re.compile(r'\bconstexpr\s+(?:guest::)?(?:uint32_t|u32)\s+(k\w+)\s*=\s*0x(8[23][0-9A-Fa-f]{6})u?\b')
# Any other kName = 0x8..., as in a declaration list (constexpr uint32_t kA = 0x..., kB = 0x...).
RX_ASSIGN = re.compile(r'\b(k\w+)\s*=\s*0x(8[23][0-9A-Fa-f]{6})u?\b')
# Any other address literal: in an array, a struct, a call. Not a switch's case nor a comparison's
# bound (values, not addresses), nor the compiled shaders' keys (the source text they stand for isn't read), nor the
# generated address constants (written into the image, not read).
RX_LITERAL = re.compile(r'\b0x(8[23][0-9A-Fa-f]{6})u?\b')
RX_NOT_ADDRESS = re.compile(r'(?:\bcase\s+|[<>]=?\s*)0x[0-9A-Fa-f]+')
NO_LITERALS = ('src/graphics/compiled_shaders.h', 'src/system/image_constants.cpp')
RX_NUM_CONST = re.compile(r'\bconstexpr\s+(?:const\s+)?(?:\w+::)?\w+\s+(k\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)u?\b')
RX_ACCESS = re.compile(r'\b(At|Element)<\s*([\w:]+(?:\s*\[\s*\w+\s*\])?)\s*>\(\s*(k\w+|0x8[23][0-9A-Fa-f]{6})\b')
RX_SIZEOF = re.compile(r'\b(k\w+)\s*\+\s*(?:uint32_t\()?sizeof\(\s*([\w:]+)\s*\)')
RX_GUEST_SIZE = re.compile(r'\bGUEST_SIZE\(\s*([\w:]+)\s*,\s*(0x[0-9A-Fa-f]+|\d+)\s*\)')
RX_FOR = re.compile(r'\bfor\s*\([^;]*;\s*(\w+)\s*<\s*([\w:()]+)\s*;')
RX_INDEX = re.compile(r'Element<[^>]+>\(\s*(\w+)\s*,\s*(?:uint32_t\()?\s*(\w+)')

BASIC = {'uint8_t': 1, 'int8_t': 1, 'u8': 1, 'char': 1, 'u16_be': 2, 'i16_be': 2, 'u32_be': 4,
         'i32_be': 4, 'f32_be': 4, 'uint32_t': 4, 'int32_t': 4, 'float': 4, 'uint16_t': 2,
         'int16_t': 2, 'u64_be': 8, 'uint64_t': 8, 'double': 8}


def number(text):
    return int(text, 0)


def short(type_name):
    return type_name.split('::')[-1].strip()


def source_files(src):
    for path in sorted(glob.glob(os.path.join(src, '**', '*.*'), recursive=True)):
        rel = os.path.relpath(path, os.path.dirname(src)).replace('\\', '/')
        if rel.endswith(('.cpp', '.h', '.inc')) and not rel.startswith('src/launcher/'):
            yield rel, check_constants.strip_comments(open(path, encoding='utf-8', errors='replace').read())


def classify(img, section, address, extent):
    raw = img.data[address - img.base:address - img.base + extent]
    if section == '.data':
        return 'initial values' if any(raw) else 'zeroed'
    words = [img.word(address + k) for k in range(0, extent - extent % 4, 4)]
    code = sum(1 for w in words if CODE[0] <= w < CODE[1])
    data = sum(1 for w in words if any(s.start <= w < s.end for s in img.sections
                                       if s.name in ('.rdata', '.data')))
    if words and code * 2 >= len(words):
        return 'vtable'
    if words and data * 2 >= len(words):
        return 'pointers'
    end = raw.find(b'\0')
    if end >= 3 and all(32 <= b < 127 for b in raw[:end]):
        return 'text'
    return 'data'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--image', default=os.path.join('..', 'assets', 'default.xex.decrypt'))
    parser.add_argument('--out', default=os.path.join('tools', 'derex', 'table_inventory.tsv'))
    parser.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'))
    args = parser.parse_args()
    root = os.getcwd()
    src = os.path.join(root, 'src')
    gen = os.path.join(root, 'generated', 'default')
    if not os.path.isdir(src):
        sys.exit('run from sbx_pc/')
    with open(args.image, 'rb') as f:
        image_map = f.read(8) == b'SBXIMAGE'
    img = image_data.read_image_map(args.image) if image_map else xex_image.load(args.image)
    data = [s for s in img.sections if s.name in ('.rdata', '.data')]

    def section_of(v):
        return next((s for s in data if s.start <= v < s.end), None)

    files = dict(source_files(src))
    sizes = dict(BASIC)
    for text in files.values():
        for name, n in RX_GUEST_SIZE.findall(text):
            sizes[short(name)] = number(n)

    # name -> value per file, and names defined in headers (seen by includers).
    # Every definition too: one name can name several addresses in a file (in different structs).
    defined = {}
    definitions = {}
    header_names = collections.defaultdict(set)
    numbers = {}
    for rel, text in files.items():
        defined[rel] = {}
        definitions[rel] = []
        for m in RX_CONST.finditer(text):
            defined[rel][m.group(1)] = int(m.group(2), 16)
            definitions[rel].append((m.group(1), int(m.group(2), 16)))
        for m in RX_ASSIGN.finditer(text if rel not in NO_LITERALS else ''):
            if (m.group(1), int(m.group(2), 16)) not in definitions[rel]:
                defined[rel].setdefault(m.group(1), int(m.group(2), 16))
                definitions[rel].append((m.group(1), int(m.group(2), 16)))
            if rel.endswith('.h'):
                header_names[m.group(1)].add(int(m.group(2), 16))
        numbers[rel] = {k: number(v) for k, v in RX_NUM_CONST.findall(text)}

    def resolve(rel, name):
        if name.startswith('0x'):
            return int(name, 16)
        if name in defined[rel]:
            return defined[rel][name]
        values = header_names.get(name)
        return next(iter(values)) if values and len(values) == 1 else None

    rows = {}

    def row(v):
        return rows.setdefault(v, {'names': set(), 'files': set(), 'types': collections.Counter(),
                                   'count': None, 'count_from': ''})

    for rel, text in files.items():
        for name, v in definitions[rel]:
            if section_of(v):
                r = row(v)
                r['names'].add(name)
                r['files'].add(rel)
        lines = text.split('\n')
        if rel not in NO_LITERALS:
            for line in lines:
                for m in RX_LITERAL.finditer(RX_NOT_ADDRESS.sub('', line)):
                    v = int(m.group(1), 16)
                    if section_of(v):
                        row(v)['files'].add(rel)
        for n, line in enumerate(lines):
            for how, type_name, name in RX_ACCESS.findall(line):
                v = resolve(rel, name)
                if v is None or not section_of(v):
                    continue
                r = row(v)
                r['files'].add(rel)
                if not name.startswith('0x'):
                    r['names'].add(name)
                array = re.match(r'([\w:]+)\s*\[\s*(\w+)\s*\]', type_name)
                if array:
                    count = array.group(2)
                    count = number(count) if count[0].isdigit() else numbers[rel].get(count)
                    r['types'][short(array.group(1))] += 1
                    if count and r['count'] is None:
                        r['count'], r['count_from'] = count, 'array'
                    continue
                r['types'][short(type_name)] += 1
                if how != 'Element' or r['count'] is not None:
                    continue
                index = RX_INDEX.search(line[line.find('Element<'):])
                if not index:
                    continue
                for back in range(n, max(-1, n - 20), -1):
                    loop = RX_FOR.search(lines[back])
                    if loop and loop.group(1) == index.group(2):
                        bound = loop.group(2)
                        if bound.isdigit():
                            r['count'], r['count_from'] = int(bound), f'loop {rel}:{back + 1}'
                        elif bound in numbers[rel]:
                            r['count'], r['count_from'] = numbers[rel][bound], f'loop {rel}:{back + 1}'
                        break
            for name, type_name in RX_SIZEOF.findall(line):
                v = resolve(rel, name)
                if v is not None and section_of(v):
                    row(v)['types'][short(type_name)] += 1
        # k<Name>Count / k<Name>Entries constants next to a table's name.
        for name, v in defined[rel].items():
            if v not in rows or rows[v]['count'] is not None:
                continue
            stem = re.sub(r'(Table|Entries|List|Ids|s)$', '', name)
            for suffix in ('Count', 'Entries', 'Size'):
                for candidate in (name + suffix, stem + suffix):
                    if candidate in numbers[rel] and candidate != name and numbers[rel][candidate] < 0x10000:
                        rows[v]['count'], rows[v]['count_from'] = numbers[rel][candidate], f'constant {candidate}'

    built, _, _ = check_constants.load_generated(gen)
    builders = collections.Counter()
    marks = set(rows)
    for addrs in built.values():
        for a in addrs:
            if section_of(a):
                builders[a] += 1
                marks.add(a)
    for s in data:
        for o in range(s.start, s.end - 3, 4):
            w = img.word(o)
            if section_of(w):
                marks.add(w)
    marks = sorted(marks)
    named = sorted(rows)

    out = []
    for v in sorted(rows):
        r = rows[v]
        s = section_of(v)
        i = bisect.bisect_right(marks, v)
        extent = min(marks[i] if i < len(marks) else s.end, s.end, v + CAP) - v
        j = bisect.bisect_right(named, v)
        span = min(named[j] if j < len(named) else s.end, s.end, v + CAP) - v
        type_name = r['types'].most_common(1)[0][0] if r['types'] else ''
        element = sizes.get(type_name)
        out.append({
            'address': f'{v:08X}', 'section': s.name, 'kind': classify(img, s.name, v, extent),
            'names': ','.join(sorted(r['names'])), 'type': type_name,
            'element': element or '', 'count': r['count'] or '', 'count_from': r['count_from'],
            'extent': extent, 'span': span, 'builders': builders[v], 'files': ','.join(sorted(r['files'])),
        })
    tables = read_schema(args.schema) if os.path.exists(args.schema) else []
    for o in out:
        v = int(o['address'], 16)
        o['table'] = next((t['name'] for t in tables if t['address'] <= v < t['address'] + t['bytes']), '')
    if not out:
        sys.exit(f'{args.image}: no .rdata/.data section holds an address native code names')
    columns = list(out[0].keys())
    with open(args.out, 'w', newline='\n', encoding='utf-8') as f:
        f.write('\t'.join(columns) + '\n')
        for o in out:
            f.write('\t'.join(str(o[c]) for c in columns) + '\n')

    print(f'{len(out)} image data addresses named by native code ({args.out})')
    by = collections.Counter((o['section'], o['kind']) for o in out)
    for (section, kind), n in sorted(by.items()):
        size = sum(o['extent'] for o in out if (o['section'], o['kind']) == (section, kind))
        print(f'  {section:7} {kind:15} {n:5}   {size:9} bytes (extents)')
    print(f'  with a C++ type: {sum(1 for o in out if o["type"])}, '
          f'with an element size: {sum(1 for o in out if o["element"])}, '
          f'with a count: {sum(1 for o in out if o["count"])}')
    candidates = [o for o in out if o['kind'] in ('data', 'text', 'initial values') and o['count']]
    print(f'  data with a count (table candidates): {len(candidates)}')
    if tables:
        check_schema(tables, data, set(rows), args.schema)


def read_schema(path):
    """The schema's tables for the checks (table_files.py reads it): a constants table as one entry per
    constant."""
    import table_files
    tables = []
    for t in table_files.read_schema(path):
        if not t.address:
            continue
        if t.kind == 'constants':
            for f in t.fields:
                tables.append({'name': f'{t.name}.{f.name}', 'address': f.address, 'bytes': f.bytes,
                               'stride': f.bytes, 'fields': [(f.name, 0, f.bytes)]})
            continue
        fields = [(f.name, f.offset, f.bytes) for f in t.fields]
        tables.append({'name': t.name, 'address': t.address, 'bytes': t.nbytes, 'stride': t.stride, 'fields': fields})
    return tables


def check_schema(tables, sections, named, path):
    problems, notes = [], []
    for t in tables:
        a, end = t['address'], t['address'] + t['bytes']
        if not any(s.start <= a and end <= s.end for s in sections):
            problems.append(f'{t["name"]}: not inside one .rdata/.data section')
        if a not in named:
            notes.append(f'{t["name"]}: {a:08X} isn\'t named by native code (reached through another table?)')
        spans = sorted((o, o + n, name) for name, o, n in t['fields'])
        for (o1, e1, n1), (o2, e2, n2) in zip(spans, spans[1:]):
            if o2 < e1:
                problems.append(f'{t["name"]}: fields {n1} and {n2} overlap')
        if spans and spans[-1][1] > t['stride']:
            problems.append(f'{t["name"]}: a field runs past the stride')
    ordered = sorted(tables, key=lambda t: t['address'])
    last = None  # the table reaching furthest so far
    for t in ordered:
        if last and t['address'] < last['address'] + last['bytes']:
            problems.append(f'{last["name"]} and {t["name"]} overlap')
        if not last or t['address'] + t['bytes'] > last['address'] + last['bytes']:
            last = t
    import table_files
    names = collections.Counter(t.name for t in table_files.read_schema(path))
    problems += [f'{name}: {n} tables have this name' for name, n in sorted(names.items()) if n > 1]
    print(f'{path}: {len(tables)} tables, {sum(t["bytes"] for t in tables)} bytes, '
          f'{len(problems)} problems')
    for p in problems:
        print('  problem: ' + p)
    for n in notes:
        print('  note: ' + n)


if __name__ == '__main__':
    main()
