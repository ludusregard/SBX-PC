"""Writes the modders' docs for the executable's tables from TABLES.xml and native code.

    python tools/derex/tables_doc.py [--schema data/TABLES.xml] [--keys data/KEYS.xml] [--out ../docs/tables]

Run from sbx_pc/. Writes one page per area of TABLES.xml (its sections: docs/tables/<Area>.md) with each
table's address, rows or size, fields with their types and Doc attributes, the KEYS.xml labels its rows go
by, and the native code that reads it (every image address literal in src/, outside src/launcher/ and the
generated image constants, that falls inside the table or one of its constants; comments don't count), and
the same as JSON (docs/tables/tables.json) for tools such as sbxr_tools' explorer. Run it after TABLES.xml,
KEYS.xml or native code's addresses change. No values from the game: layouts and docs only.
"""

import argparse
import bisect
import json
import os
import re
import sys
import xml.etree.ElementTree as ElementTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import table_files  # noqa: E402

# TABLES.xml's section comments, in order, and their pages. The tables before the first one are Main's.
AREAS = [
    (None, 'Main', 'Cars, HUD, editors, rivals, courses, menus and text files'),
    ('Cars, physics, race and renderer.', 'CarsPhysicsRaceRenderer', 'Cars, physics, race and renderer'),
    ('Menus, UI and text.', 'MenusUiText', 'Menus, UI and text'),
    ('Audio, movies, online and system.', 'AudioMoviesOnlineSystem', 'Audio, movies, online and system'),
    ('Unnamed remainder (generated)', 'Unnamed', 'Unnamed remainder (generated)'),
]
RX_LITERAL = re.compile(r'\b0x(8[23][0-9A-Fa-f]{6})u?\b')
RX_NAMED = re.compile(r'\b(k\w+)\s*=\s*0x(8[23][0-9A-Fa-f]{6})u?\b')
SKIP = ('src/launcher/', 'src/system/image_constants.cpp', 'src/graphics/compiled_shaders.h')
# The growable tables' refs (src/game/table_refs.cpp): `TableRef<Row> kName{"Table", ...}`.
REFS = 'src/game/table_refs.cpp'
RX_REF = re.compile(r'\bTableRef<[^>]*>\s+(k\w+)\s*\{\s*"(\w+)"')


def without_comments(text):
    text = re.sub(r'/\*.*?\*/', lambda m: re.sub(r'[^\n]', ' ', m.group()), text, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', text)


def ref_readers(src):
    """{table: {file: set(ref names)}}: where native code reads a growable table through its ref."""
    refs_path = os.path.join(src, os.path.relpath(REFS, 'src'))
    if not os.path.exists(refs_path):
        return {}
    refs = RX_REF.findall(open(refs_path, encoding='utf-8').read())
    if not refs:
        return {}
    rx = re.compile(r'\b(' + '|'.join(name for name, _ in refs) + r')\b')
    table_of = dict(refs)
    out = {}
    for folder, _, files in os.walk(src):
        for name in sorted(files):
            if not name.endswith(('.cpp', '.h', '.inc')):
                continue
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, os.path.dirname(src)).replace(os.sep, '/')
            if rel.startswith(SKIP) or rel.startswith('src/game/table_refs.'):
                continue
            for m in rx.finditer(without_comments(open(path, encoding='utf-8', errors='replace').read())):
                out.setdefault(table_of[m.group(1)], {}).setdefault(rel, set()).add('tables::' + m.group(1))
    return out


def code_addresses(src):
    """{address: {file: set(C++ names)}} for every image address literal native code has."""
    out = {}
    for folder, _, files in os.walk(src):
        for name in sorted(files):
            if not name.endswith(('.cpp', '.h', '.inc')):
                continue
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, os.path.dirname(src)).replace(os.sep, '/')
            if rel.startswith(SKIP):
                continue
            text = without_comments(open(path, encoding='utf-8', errors='replace').read())
            named = {int(a, 16): k for k, a in RX_NAMED.findall(text)}
            for m in RX_LITERAL.finditer(text):
                a = int(m.group(1), 16)
                names = out.setdefault(a, {}).setdefault(rel, set())
                if a in named:
                    names.add(named[a])
    return out


def read_layout(path):
    """[(area index, group comment, table element)] in file order."""
    root = ElementTree.parse(path, ElementTree.XMLParser(target=ElementTree.TreeBuilder(insert_comments=True)))
    out, area, group = [], 0, ''
    headers = {h: i for i, (h, _, _) in enumerate(AREAS) if h}
    for e in root.getroot():
        if e.tag is ElementTree.Comment:
            text = ' '.join((e.text or '').split())
            if text in headers:
                area, group = headers[text], ''
            else:
                group = text
        elif e.tag == 'Table':
            out.append((area, group, e))
    return out


def kind_of(t):
    return t.kind or ('rows' if t.typed else 'raw')


def shape(t):
    if t.kind == 'constants':
        return f'constants ({len(t.fields)})'
    if t.kind == 'strings':
        return f'strings in {t.size} bytes ({t.encoding}, align {t.align})' + \
            (f', {t.count} stock, growable' if t.grow else '')
    if t.typed:
        grows = ''
        if t.grow:
            grows = ', growable' + (f' (rows from {t.split} a second part)' if t.split else '')
        return f'{t.count} row{"s" if t.count != 1 else ""} x {t.stride} bytes{grows}'
    return f'raw, {t.size} bytes'


def field_type(f):
    if f.text:
        return f'{f.type}[{f.size}]'
    return f.type + (f' x {f.count}' if f.count > 1 else '') + (' (hex)' if f.hex else '')


def md(text):
    return text.replace('|', '\\|')


class Readers:
    def __init__(self, addresses):
        self.addresses = addresses
        self.sorted = sorted(addresses)

    def inside(self, start, size):
        """{file: set(names)} for the literals in [start, start + size)."""
        out = {}
        i = bisect.bisect_left(self.sorted, start)
        while i < len(self.sorted) and self.sorted[i] < start + size:
            for file, names in self.addresses[self.sorted[i]].items():
                out.setdefault(file, set()).update(names)
            i += 1
        return out


def readers_json(found):
    return [{'file': f, 'names': sorted(n)} for f, n in sorted(found.items())]


def readers_text(found):
    if not found:
        return 'no native code names its address (it may be reached through a pointer)'
    return ', '.join(f'`{f}`' + (f' ({", ".join(sorted(n))})' if n else '') for f, n in sorted(found.items()))


def key_sets(keys):
    out = {}
    for name, labels, rows in keys.sets:
        for table, first, per in rows:
            out[table] = (name, first, per)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'))
    parser.add_argument('--keys', default=os.path.join('data', 'KEYS.xml'))
    parser.add_argument('--src', default='src')
    parser.add_argument('--out', default=os.path.join('..', 'docs', 'tables'))
    args = parser.parse_args()
    schema = {t.name: t for t in table_files.read_schema(args.schema)}
    keys = key_sets(table_files.read_keys(args.keys))
    readers = Readers(code_addresses(args.src))
    through_refs = ref_readers(args.src)
    builds = {}
    root = ElementTree.parse(args.schema).getroot()
    for e in root.iter('Table'):
        builds[e.get('Name')] = [b.get('Id') for b in e.iter('Build')]
    layout = read_layout(args.schema)

    data = {'schema': 'sbx_pc/data/TABLES.xml', 'keys': 'sbx_pc/data/KEYS.xml',
            'generated_by': 'sbx_pc/tools/derex/tables_doc.py', 'areas': []}
    pages = []
    for index, (_, page, title) in enumerate(AREAS):
        rows = [(g, e) for a, g, e in layout if a == index]
        area = {'name': title, 'page': page + '.md', 'tables': []}
        lines = [f'# Tables: {title}', '',
                 'Generated by `sbx_pc/tools/derex/tables_doc.py` from `sbx_pc/data/TABLES.xml` (layouts and Doc',
                 'attributes), `sbx_pc/data/KEYS.xml` (row labels) and the image addresses native code names; don\'t',
                 'edit by hand. The dumped files, their format and patches: `docs/game_data.md`, "Tables in the',
                 'executable", and `sbx_pc/src/launcher/table_dump.h`. Addresses are SBX\'s.', '']
        unnamed = page == 'Unnamed'
        if unnamed:
            lines += ['Raw tables for every part of the image no named table, address constant or the layout',
                      'writes (`tools/derex/image_remainder.py`). Naming data moves it out of them.', '',
                      '| Table | Address | Bytes | Read by |', '|---|---|---|---|']
        else:
            lines += ['| Table | Address | Shape | Doc |', '|---|---|---|---|']
            for _, e in rows:
                t = schema[e.get('Name')]
                address = f'`0x{t.address:08X}`' if t.address and t.kind != 'constants' else \
                    "SBX's" if t.engine else ''
                lines.append(f'| [`{t.name}`](#{t.name.lower()}) | {address} | {shape(t)} | {md(t.doc)} |')
        lines.append('')
        last_group = None
        for group, e in rows:
            t = schema[e.get('Name')]
            spans = t.spans()
            found = {}
            for a, n in spans:
                for f, names in readers.inside(a, n).items():
                    found.setdefault(f, set()).update(names)
            if t.grow or t.engine:
                # Read through its ref: the refs' file names only its stock address.
                found.pop(REFS, None)
                for f, names in through_refs.get(t.name, {}).items():
                    found.setdefault(f, set()).update(names)
            entry = {'name': t.name, 'kind': kind_of(t), 'address': f'{t.address:08X}' if t.address else None,
                     'bytes': t.nbytes, 'builds': builds.get(t.name, [])}
            if t.engine:
                entry['source'] = 'engine'
            if not unnamed:
                entry.update(group=group, doc=t.doc, endian='little' if t.little else 'big')
            if found or not unnamed:
                entry['readers'] = readers_json(found)
            if t.kind == 'strings':
                entry.update(size=t.size, encoding=t.encoding, align=t.align)
            elif t.typed and t.kind != 'constants':
                entry.update(count=t.count, stride=t.stride)
            elif not t.typed:
                entry.update(size=t.size)
            if t.key:
                entry['key'] = t.key
            if t.grow:
                entry['grow'] = {'split': t.split, 'fallback': 'none' if t.fallback_past else t.fallback}
            if t.name in keys:
                name, first, per = keys[t.name]
                entry['labels'] = {'set': name, 'first': first, 'per': per}
            if t.typed:
                entry['fields'] = []
                for f in t.fields:
                    fe = {'name': f.name, 'type': f.type, 'count': f.count, 'doc': f.doc}
                    if f.text:
                        fe['size'] = f.size
                    if f.hex:
                        fe['format'] = 'hex'
                    if t.kind == 'constants':
                        fe['address'] = f'{f.address:08X}'
                        fe['readers'] = readers_json(readers.inside(f.address, f.bytes))
                    else:
                        fe['offset'] = f.offset
                    entry['fields'].append(fe)
            area['tables'].append(entry)
            if unnamed:
                lines.insert(len(lines) - 1, f'| `{t.name}` | `0x{t.address:08X}` | {t.size} | {readers_text(found)} |')
                continue
            if group != last_group and group:
                lines += [f'## {md(group)}', '']
                last_group = group
            head = (f'`0x{t.address:08X}`, ' if t.address and t.kind != 'constants' else '') + shape(t) + '.'
            if t.engine:
                head = (shape(t) + ". SBX's own (`Source=\"engine\"`): not in the image; the stock values are in "
                        "SBX's code (`launcher/engine_tables.cpp`), the same for every disc.")
            lines += [f'### {t.name}', '', head]
            if t.doc:
                lines += ['', t.doc]
            if t.name in keys:
                name, first, per = keys[t.name]
                how = f'row = {first} + id' if first else 'row = id'
                how += f' x {per} + k' if per > 1 else ''
                lines += ['', f'Rows by KEYS.xml\'s `{name}` ids ({how}); the dumps label them.']
            if t.key:
                lines += ['', f'Key: `{t.key}` (a patch row can name its row by it).']
            if t.grow and t.kind == 'strings':
                lines += ['', f'Growable: patches can add strings past the {t.count} stock ones (an extension '
                              'block); references (`Name[N]`) reach them.']
            elif t.grow:
                past = 'what follows the stock rows, as the original' if t.fallback_past else f'row {t.fallback}'
                lines += ['', f'Growable: patches can add rows (an extension block; `game/table_refs.h`); an index '
                              f'past the rows reads {past}.']
            lines += ['', 'Read by: ' + readers_text(found) + '.', '']
            if t.kind == 'constants':
                lines += ['| Constant | Address | Type | Doc | Read by |', '|---|---|---|---|---|']
                for f in t.fields:
                    by = readers.inside(f.address, f.bytes)
                    lines.append(f'| `{f.name}` | `0x{f.address:08X}` | {field_type(f)} | {md(f.doc)} | '
                                 + ', '.join(f'`{os.path.basename(x)}`' for x in sorted(by)) + ' |')
                lines.append('')
            elif t.typed:
                lines += ['| Field | Offset | Type | Doc |', '|---|---|---|---|']
                for f in t.fields:
                    lines.append(f'| `{f.name}` | {f.offset} | {field_type(f)} | {md(f.doc)} |')
                lines.append('')
        data['areas'].append(area)
        pages.append((page + '.md', '\n'.join(lines).rstrip('\n') + '\n'))
    os.makedirs(args.out, exist_ok=True)
    for name, text in pages:
        with open(os.path.join(args.out, name), 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
    with open(os.path.join(args.out, 'tables.json'), 'w', encoding='utf-8', newline='\n') as f:
        # One table a line.
        dump = lambda v: json.dumps(v, ensure_ascii=False)
        f.write('{' + ', '.join(f'{dump(k)}: {dump(v)}' for k, v in data.items() if k != 'areas') + ',\n "areas": [\n')
        for n, area in enumerate(data['areas']):
            f.write(f'  {{"name": {dump(area["name"])}, "page": {dump(area["page"])}, "tables": [\n')
            f.write(',\n'.join('   ' + dump(t) for t in area['tables']))
            f.write('\n  ]}' + (',' if n + 1 < len(data['areas']) else '') + '\n')
        f.write(' ]\n}\n')
    count = sum(len(a['tables']) for a in data['areas'])
    print(f'{count} tables in {len(pages)} pages and tables.json in {args.out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
