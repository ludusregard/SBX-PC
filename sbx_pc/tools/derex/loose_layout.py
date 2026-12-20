"""The loose "dev layout": every archive id at a named path, as the files were before packaging.

    python tools/derex/loose_layout.py map   [--labels DIR] [--keys FILE] --out layout.tsv
    python tools/derex/loose_layout.py stats [--labels DIR] [--keys FILE]
    python tools/derex/loose_layout.py ship  --labels DIR [--keys FILE] [--out data/LOOSE_LAYOUT.tsv]
    python tools/derex/loose_layout.py tocs  --layout layout.tsv --out ROOT [--all]

Run from sbx_pc/. Paths are relative to an archive's loose folder (docs/loose_layout.md): BUILD
ids under DATA/BUILD/ (the launcher's unpacked tree) or PATCH_DATA/BUILD/, BUILD_CRS ids under
DATA/BUILD_CRS/ or PATCH_DATA/BUILD_CRS/.

`map` places each id by the layouts the code reads (docs/game_data.md: car blocks, sets a, b and c
and their part slots, wheels, traffic, audio, the course table) and, with --labels (sbxr_tools'
labels/sbx folder: BUILD.scan.toml and BUILD_CRS.scan.toml, written by `sbxr scan`), skips the
empty entries and places the course archive by its labels. Only ids, types, sizes and the labels'
words are read: no file names or text found in the files. Without --labels every id of BUILD is
placed by rule (empty ones too) and BUILD_CRS goes to COURSES/UNSORTED/.

`ship` writes the layout the launcher unpacks by (data/LOOSE_LAYOUT.tsv, shipped beside
TABLES.xml): id, group, path for every id with data (ids and paths only). The launcher
(`sbx --unpack-data`, launcher/loose_data.h) writes the files, their TOCs and LOOSE.tsv itself.

`tocs` writes the TOCs the patch loader reads for a layout under ROOT (BUILD/, BUILD_CRS/): the
master (BUILD.xml, BUILD_CRS.xml), one TOC per top folder (CARS/CARS.xml...) and one per car,
traffic car, wheel, tire and course place (CARS/Z33/Z33.xml), <File Id Path> lines for the ids
that have data (--all: every id), as the launcher writes them. For laying out a PATCH_DATA or a
package folder by hand. An existing TOC there keeps its content: the <File> and <Toc> lines it
lacks are added before </TOC>, nothing is removed (CARS/CARS.xml's texture library stays).

Groups (the layout's second column) say what owns an id: `language` ids (the text tables and the
fonts) are unpacked too (the stock language's), and ADDON_DATA/LANGUAGE serves over them; `disc` ids
(the movies) stay where the disc has them.
"""

import argparse
import collections
import os
import re
import sys
import xml.etree.ElementTree as ElementTree

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD_COUNT = 23009
CRS_COUNT = 1359
TOTAL = BUILD_COUNT + CRS_COUNT

# Car model sets (docs/game_data.md, "Car models: sets a, b and c"): first body XPR2, stride, folder.
# a is the front end's (the garage and the dealer stands load model set 0), b the race's (races and the
# parking area load model set 1), c the cockpit view's: the set-up records in game/type67_modes.cpp,
# game/race_scene.cpp and game/location_screen.cpp.
SETS = (('a', 890, 226, 'GARAGE'), ('b', 11060, 197, 'RACE'), ('c', 19925, 55, 'COCKPIT'))
BLOCKS = 45
# Part slots by offset from the node file ("Part slots"): first, last, kind.
SLOTS = {
    'a': [(1, 13, 'fb'), (14, 104, 'cool'), (105, 117, 'rb'), (118, 130, 'ss'), (131, 143, 'rs'),
          (144, 151, 'bn'), (152, 154, 'door_L'), (155, 157, 'door_R'), (158, 169, 'mirror_L'),
          (170, 181, 'mirror_R'), (182, 185, 'hl'), (186, 189, 'tl'), (190, 190, 'cabin'),
          (191, 196, 'fender'), (197, 211, 'engine'), (212, 216, 'muffler'), (217, 217, 'meters'),
          (218, 218, 'roll_cage'), (219, 219, 'interior'), (220, 220, 'gauges'), (221, 221, 'seats'),
          (222, 222, 'steering'), (223, 223, 'neon')],
    'b': [(1, 13, 'fb'), (14, 104, 'cool'), (105, 117, 'rb'), (118, 130, 'ss'), (131, 143, 'rs'),
          (144, 151, 'bn'), (152, 154, 'door'), (155, 166, 'mirror'), (167, 170, 'hl'), (171, 174, 'tl'),
          (175, 175, 'cabin'), (176, 181, 'fender'), (182, 186, 'muffler'), (187, 187, 'shadow'),
          (188, 188, 'meters'), (189, 189, 'roll_cage'), (190, 190, 'interior'), (191, 191, 'gauges'),
          (192, 192, 'seats'), (193, 193, 'steering'), (194, 194, 'neon')],
    'c': [(1, 13, 'bn'), (14, 16, 'door'), (17, 28, 'mirror'), (29, 32, 'hl'), (33, 33, 'cabin'),
          (34, 46, 'fender'), (47, 47, 'meters'), (48, 48, 'roll_cage'), (49, 49, 'interior'),
          (50, 50, 'gauges'), (51, 51, 'seats'), (52, 52, 'steering')],
}
SINGLE = {'cabin', 'meters', 'roll_cage', 'interior', 'gauges', 'seats', 'steering', 'neon', 'shadow'}

# Wheels ("Wheels"): wheel i is 586 + 3i (textures), 587 + 3i (set a), 588 + 3i (set b).
AFTERMARKET = (['AD%02d' % i for i in range(9)] + ['EN%02d' % i for i in range(6)] +
               ['TA%02d' % i for i in range(10)] + ['VR%02d' % i for i in range(8)] +
               ['GL%02d' % i for i in range(6)] + ['VE00', 'VE01', 'TE00', 'GA00', 'GA01', 'TDR00', 'TDR01'] +
               ['GG%02d' % i for i in range(3)] + ['AX00'] + ['ZIG%02d' % i for i in range(5)] +
               ['JP00', 'WAL00'] + ['TOM%02d' % i for i in range(4)] + ['GRP%02d' % i for i in range(3)])
TRAFFIC = ['LORRY', 'TRACK01', 'TRACK02', 'BUS', 'AD', 'CEFIRO', 'MARCH', 'QUON', 'FORESTER', 'LEGACY',
           'ESTIMA', 'MK100', 'MK110', 'TOWN', 'TRAILER', 'VITZ']
TRAFFIC_PARTS = ['textures.xpr', 'model.node', 'body.part', 'windows.part', 'plates.part', 'interior.part',
                 'headlights.part', 'tail_lights.part']

# Parameter and data tables (BUILD 72-96; "Parameter tables", "84-96: the data tables").
TABLE_FILES = {72: 'car_specs', 73: 'wheels', 74: 'aero_front_bumpers', 75: 'aero_side_skirts',
               76: 'aero_rear_bumpers', 77: 'aero_rear_spoilers', 78: 'aero_bonnets', 79: 'aero_bonnets_light',
               80: 'aero_mirrors', 81: 'aero_over_fenders', 82: 'aero_body_kits', 83: 'parameters_83',
               94: 'rivals'}

# Menu screens named by the code that opens them (docs/functions.md).
SCREENS = {22551: 'user_info', 22552: 'options', 22554: 'car_dealer', 22557: 'title', 22562: 'location_21',
           22572: 'location_30', 22591: 'logos', 22604: 'meters'}

# Audio ("Audio" in docs/audio.md).
AUDIO_FIXED = {22884: 'TXR_XACT.xgs', 22885: 'SB_SYSTEM_SE.xsb', 22886: 'SB_SYSTEM_SE.xwb',
               22887: 'CAR_SE.xwb', 22987: 'MUSIC/BGM_SYSTEM.xsb', 23005: 'MUSIC/BGM_SYSTEM.xwb'}

EXT = {'xpr': 'xpr', 'node': 'node', 'part': 'part', 'xmd': 'xmd', 'xfn': 'xfn', 'string': 'string',
       'xpu': 'xpu', 'xgs': 'xgs', 'xsb': 'xsb', 'xwb': 'xwb', 'wmv': 'wmv', 'tga': 'tga', 'dat': 'dat',
       'bin': 'bin'}


class Entry:
    __slots__ = ('id', 'group', 'path', 'type', 'size', 'source')

    def __init__(self, i, group, path, type_='', size=-1, source='rule'):
        self.id, self.group, self.path, self.type, self.size, self.source = i, group, path, type_, size, source


def read_keys(path):
    root = ElementTree.parse(path).getroot()
    out = {}
    for s in root.iter('Set'):
        out[s.get('Name')] = {int(k.get('Id')): k.get('Label') for k in s.iter('Key')}
    return out


def read_labels(folder):
    import tomllib
    out = {}
    for name, base in (('BUILD.scan.toml', 0), ('BUILD_CRS.scan.toml', BUILD_COUNT)):
        path = os.path.join(folder, name)
        if not os.path.exists(path):
            continue
        with open(path, 'rb') as f:
            data = tomllib.load(f)
        for k, v in data.items():
            i = int(v.get('id', int(k) + base))
            # The labels' words and the detected type only; never 'name', 'names', 'text' or 'strings'.
            out[i] = {'type': v.get('type', ''), 'size': v.get('size', 0), 'label': v.get('label', '')}
    return out


def car_entry(i, blocks):
    for set_, first, stride, folder in SETS:
        if not first <= i < first + stride * BLOCKS:
            continue
        block, off = divmod(i - first, stride)
        key = blocks.get(block, 'BLOCK%02d' % block)
        base = 'CARS/%s/%s/' % (key, folder)
        if off == 0:
            return Entry(i, 'cars', base + 'body.xpr', 'xpr')
        if off == 1:
            return Entry(i, 'cars', base + 'interior.xpr', 'xpr')
        if off == 2:
            return Entry(i, 'cars', base + 'model.node', 'node')
        slot = off - 2
        for lo, hi, kind in SLOTS[set_]:
            if lo <= slot <= hi:
                n = slot - lo
                if kind == 'cool':
                    name = 'cool_%02d_%d' % divmod(n, 7)
                elif kind in SINGLE and lo == hi:
                    name = kind
                else:
                    name = '%s_%02d' % (kind, n)
                return Entry(i, 'cars', base + 'PARTS/%s.part' % name, 'part')
        return Entry(i, 'cars', base + 'PARTS/slot_%03d.part' % slot, 'part')
    return None


def wheel_entry(i, blocks):
    if not 586 <= i < 886:
        return None
    w, k = divmod(i - 586, 3)
    name = ('textures.xpr', 'set_a.part', 'set_b.part')[k]
    type_ = ('xpr', 'part', 'part')[k]
    if w < 20:
        return Entry(i, 'cars', 'CARS/%s/WHEEL/%s' % (blocks.get(w, 'BLOCK%02d' % w), name), type_)
    if w < 36:
        return Entry(i, 'traffic', 'TRAFFIC/%s/WHEEL/%s' % (TRAFFIC[w - 20], name), type_)
    return Entry(i, 'wheels', 'WHEELS/%s/%s' % (AFTERMARKET[w - 36], name), type_)


def build_rule(i, blocks):
    """Where a BUILD id goes by the code's layouts; the type is the expected one ('' unknown)."""
    e = car_entry(i, blocks) or wheel_entry(i, blocks)
    if e:
        return e
    if i == 0:
        return Entry(i, 'globals', 'GLOBALS/DEBUG/DEBFONT.xpr', 'xpr')
    if i in (1, 2) or 22654 <= i <= 22657:
        return Entry(i, 'language', 'GLOBALS/FONTS/%08d' % i, '')
    if 3 <= i <= 70 or 22800 <= i <= 22811:
        return Entry(i, 'globals', 'GLOBALS/SHADERS/%08d.xpu' % i, 'xpu')
    if 72 <= i <= 96:
        name = TABLE_FILES.get(i, 'data_%d' % i)
        return Entry(i, 'tables', 'GLOBALS/TABLES/%s.bin' % name, 'bin')
    if 145 <= i <= 580:
        return Entry(i, 'globals', 'GLOBALS/DECALS/decal_%03d.tga' % (i - 145), 'tga')
    if 581 <= i <= 585:
        n, k = divmod(i - 581, 2)
        if i == 585:
            return Entry(i, 'globals', 'GLOBALS/MISC/%08d' % i, '')
        return Entry(i, 'globals', 'TIRES/tire_%02d/%s' % (n, ('model.part', 'textures.xpr')[k]),
                     ('part', 'xpr')[k])
    if i == 886:
        return Entry(i, 'wheels', 'WHEELS/COMMON/brake_calipers.part', 'part')
    if 22400 <= i <= 22527:
        m, k = divmod(i - 22400, 8)
        return Entry(i, 'traffic', 'TRAFFIC/%s/%s' % (TRAFFIC[m], TRAFFIC_PARTS[k]), TRAFFIC_PARTS[k].split('.')[1])
    if 22528 <= i <= 22543:
        return Entry(i, 'traffic', 'TRAFFIC/%s/bundle.dat' % TRAFFIC[i - 22528], 'dat')
    if 22544 <= i <= 22636 or 22692 <= i <= 22694:
        name = SCREENS.get(i)
        return Entry(i, 'ui', 'UI/SCREENS/%08d%s' % (i, '_' + name if name else ''), 'xmd')
    if 22637 <= i <= 22653:
        return Entry(i, 'language', 'TEXT/%08d.string' % i, 'string')
    if 22695 <= i <= 22784:
        s, n = divmod(i - 22695, 45)
        return Entry(i, 'ui', 'UI/LOCATIONS/SET%d/%02d.xpr' % (s + 1, n), 'xpr')
    if 22812 <= i <= 22821:
        return Entry(i, 'disc', 'MOVIE/%08d.wmv' % i, 'wmv')
    if 22838 <= i <= 22883:
        return Entry(i, 'ui', 'UI/PEOPLE/%02d.xpr' % (i - 22838), 'xpr')
    if i in AUDIO_FIXED:
        return Entry(i, 'audio', 'AUDIO/' + AUDIO_FIXED[i], AUDIO_FIXED[i].rsplit('.', 1)[1])
    if 22888 <= i <= 22928:
        return Entry(i, 'audio', 'AUDIO/ENGINES/%02d_off.xwb' % (i - 22888), 'xwb')
    if 22929 <= i <= 22969:
        return Entry(i, 'audio', 'AUDIO/ENGINES/%02d_on.xwb' % (i - 22929), 'xwb')
    if 22970 <= i <= 22986:
        return Entry(i, 'audio', 'AUDIO/MUSIC/bgm_%02d.xsb' % (i - 22969), 'xsb')
    if 22988 <= i <= 23004:
        return Entry(i, 'audio', 'AUDIO/MUSIC/bgm_%02d.xwb' % (i - 22987), 'xwb')
    if i == 23006:
        return Entry(i, 'globals', 'GLOBALS/MODELS/omamori.dat', 'dat')
    if i == 22599:
        return Entry(i, 'globals', 'GLOBALS/GARAGE/camera.bin', 'bin')
    return Entry(i, 'globals', 'GLOBALS/MISC/%08d' % i, '', source='fallback')


CRS_PATTERNS = [
    (re.compile(r"race map: course header, pool (\d+)'s asset"), lambda m: 'RACE_MAP/header_pool%s' % m[1]),
    (re.compile(r'race map variant (\d+): (.*)'), lambda m: 'RACE_MAP/VARIANT_%s/' % m[1] + crs_item(m[2])),
    (re.compile(r"place (\d+) course: (?:course )?header, pool (\d+)'s asset"),
     lambda m: 'PLACE_%s/header_pool%s' % (m[1], m[2])),
    (re.compile(r'place (\d+) course: (.*)'), lambda m: 'PLACE_%s/' % m[1] + crs_item(m[2])),
    (re.compile(r"front-end scenes? ([\d and]+): course header, pool (\d+)'s asset"),
     lambda m: 'FRONT_END/SCENE_%s/header_pool%s' % (m[1].replace(' and ', '_'), m[2])),
    (re.compile(r'course shader'), lambda m: 'SHADERS/'),
]


def crs_item(rest):
    m = re.match(r'area (\d+) model (\d+)', rest)
    if m:
        return 'AREA_%02d/model_%03d' % (int(m[1]), int(m[2]))
    m = re.match(r'area (\d+) light file', rest)
    if m:
        return 'AREA_%02d/lights' % int(m[1])
    m = re.match(r'set file (\d+)', rest)
    if m:
        return 'set_%s' % m[1]
    if rest.startswith('collision mesh'):
        return 'collision'
    if rest.startswith('route'):
        return 'route'
    return re.sub(r'[^A-Za-z0-9_]+', '_', rest)


def crs_entries(labels):
    out = []
    folder = 'UNSORTED/'
    for i in range(BUILD_COUNT, TOTAL):
        lab = labels.get(i)
        if lab is None:
            out.append(Entry(i, 'courses', 'COURSES/UNSORTED/%08d' % i, '', 0 if labels else -1, 'fallback'))
            continue
        ext = '.' + EXT.get(lab['type'], 'bin')
        path, source = None, 'label'
        for pat, fn in CRS_PATTERNS:
            m = pat.match(lab['label'])
            if m:
                path = fn(m)
                break
        if path is None:
            # Unlabeled: beside the last header's course (the front end's scenes have such runs).
            path, source = folder + 'extra_%08d' % i, 'near'
        elif path.endswith('/'):
            path += '%08d' % i
        if '/header_pool' in path:
            folder = path.rsplit('/', 1)[0] + '/'
        out.append(Entry(i, 'courses', 'COURSES/' + path + ext, lab['type'], lab['size'], source))
    return out


def build_layout(labels, keys):
    blocks = keys.get('model_block', {})
    out = []
    for i in range(BUILD_COUNT):
        e = build_rule(i, blocks)
        lab = labels.get(i) if labels else None
        if labels:
            if lab is None:
                e.size = 0  # an empty slot: no file, the path kept for one added later
            else:
                e.size = lab['size']
                e.type = lab['type']
                if not os.path.splitext(e.path)[1] or e.path.endswith('.dat') and lab['type'] != 'dat':
                    e.path = os.path.splitext(e.path)[0] + '.' + EXT.get(lab['type'], 'bin')
        elif not os.path.splitext(e.path)[1]:
            e.path += '.bin'
        if not os.path.splitext(e.path)[1]:
            e.path += '.bin'
        out.append(e)
    out.extend(crs_entries(labels or {}))
    return out


def archive_of(i):
    return 'BUILD_CRS' if i >= BUILD_COUNT else 'BUILD'


def check(layout):
    problems = []
    seen = {}
    for e in layout:
        key = (archive_of(e.id), e.path.lower())
        if key in seen:
            problems.append('id %d and %d share %s' % (seen[key], e.id, e.path))
        seen[key] = e.id
        if not e.path.isascii() or '..' in e.path.split('/'):
            problems.append('id %d: bad path %s' % (e.id, e.path))
    return problems


def write_layout(layout, path):
    with open(path, 'w', newline='\n') as f:
        f.write('# id\tarchive\tgroup\tpath\ttype\tsize\tsource\n')
        for e in layout:
            f.write('%d\t%s\t%s\t%s\t%s\t%d\t%s\n' % (e.id, archive_of(e.id), e.group, e.path, e.type, e.size, e.source))


def read_layout(path):
    out = []
    with open(path) as f:
        for line in f:
            if line.startswith('#') or not line.strip():
                continue
            i, _archive, group, p, type_, size, source = line.rstrip('\n').split('\t')
            out.append(Entry(int(i), group, p, type_, int(size), source))
    return out


def stats(layout, labels):
    has_data = [e for e in layout if e.size != 0]
    by_group = collections.Counter(e.group for e in has_data)
    by_source = collections.Counter(e.source for e in has_data)
    size = collections.Counter()
    for e in has_data:
        size[e.group] += max(e.size, 0)
    print('ids %d (BUILD %d, BUILD_CRS %d); with data %d' % (len(layout), BUILD_COUNT, CRS_COUNT, len(has_data)))
    print('by group (entries, MB unpacked):')
    for g, n in sorted(by_group.items(), key=lambda x: -x[1]):
        print('  %-9s %6d %9.1f' % (g, n, size[g] / 1e6))
    print('placed by: ' + ', '.join('%s %d' % kv for kv in by_source.most_common()))
    if labels:
        mismatch = [e for e in has_data if e.id < BUILD_COUNT and e.source == 'rule' and e.type and
                    labels.get(e.id, {}).get('type') not in (None, e.type)]
        print('rule type disagrees with the scan: %d' % len(mismatch))
    problems = check(layout)
    print('path problems: %d' % len(problems))
    for p in problems[:20]:
        print('  ' + p)


def toc_folders(layout, everything):
    """TOC file -> its lines: the master per archive, one per top folder, one per car folder."""
    tocs = collections.defaultdict(list)
    for e in layout:
        if e.group == 'disc' or (e.size == 0 and not everything):
            continue
        root = archive_of(e.id)
        parts = e.path.split('/')
        if parts[0] in ('CARS', 'TRAFFIC', 'WHEELS', 'TIRES', 'COURSES') and len(parts) > 2:
            folder = '/'.join(parts[:2])
        else:
            folder = parts[0]
        name = folder.split('/')[-1]
        toc = '%s/%s/%s.xml' % (root, folder, name)
        rel = e.path[len(folder) + 1:]
        tocs[toc].append('  <File Id="%d" Path="%s"/>' % (e.id, rel))
    # Link each TOC from its parent's (or the master).
    links = collections.defaultdict(set)
    pending = list(tocs)
    done = set()
    while pending:
        toc = pending.pop()
        if toc in done:
            continue
        done.add(toc)
        root, rest = toc.split('/', 1)
        if '/' not in rest:
            continue  # the master
        folder = rest.rsplit('/', 1)[0]
        if '/' in folder:
            parent, child = folder.split('/', 1)
            up = '%s/%s/%s.xml' % (root, parent, parent)
            links[up].add('  <Toc Path="%s/%s.xml"/>' % (child, child))
        else:
            up = '%s/%s.xml' % (root, root)
            links[up].add('  <Toc Path="%s/%s.xml"/>' % (folder, folder))
        pending.append(up)
    for toc, lines in links.items():
        tocs[toc] = sorted(lines) + tocs.get(toc, [])
    return tocs


HEADER = ('<?xml version="1.0" encoding="utf-8"?>\n'
          '<!-- A loose layout TOC (docs/loose_layout.md): archive ids by path, from this file\'s folder.\n'
          '     Made by tools/derex/loose_layout.py; lines added by hand are kept when it runs again. -->\n'
          '<TOC>\n')


def write_tocs(tocs, out):
    written = added = 0
    for toc, lines in sorted(tocs.items()):
        path = os.path.join(out, toc)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if os.path.exists(path):
            with open(path, newline='') as f:
                text = f.read()
            nl = '\r\n' if '\r\n' in text else '\n'
            missing = [l for l in lines if l.strip() not in text]
            if missing:
                at = text.rfind('</TOC>')
                text = text[:at] + nl.join(missing) + nl + text[at:]
                with open(path, 'w', newline='') as f:
                    f.write(text)
                added += len(missing)
        else:
            with open(path, 'w', newline='\n') as f:
                f.write(HEADER + '\n'.join(lines) + '\n</TOC>\n')
            written += 1
    print('TOCs: %d written, %d lines added to existing ones' % (written, added))


def ship(layout, out):
    """The launcher's layout: id, group, path for the ids with data that it unpacks."""
    rows = [e for e in layout if e.group != 'disc' and (e.size != 0 or e.group == 'language')]
    with open(out, 'w', newline='\n') as f:
        f.write('# The unpacked game data\'s layout (docs/loose_layout.md): archive id, group, path from its\n'
                '# loose folder (DATA/BUILD or, from id 23009, DATA/BUILD_CRS). Made by tools/derex/loose_layout.py ship.\n')
        for e in rows:
            f.write('%d\t%s\t%s\n' % (e.id, e.group, e.path))
    print('%d ids written to %s' % (len(rows), out))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    for name in ('map', 'stats', 'ship'):
        p = sub.add_parser(name)
        p.add_argument('--labels', help="sbxr_tools' labels/sbx folder", required=name == 'ship')
        p.add_argument('--keys', default=os.path.join(HERE, '..', '..', 'data', 'KEYS.xml'))
        if name == 'map':
            p.add_argument('--out', required=True)
        if name == 'ship':
            p.add_argument('--out', default=os.path.join(HERE, '..', '..', 'data', 'LOOSE_LAYOUT.tsv'))
    p = sub.add_parser('tocs')
    p.add_argument('--layout', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--all', action='store_true')
    a = ap.parse_args()

    if a.cmd in ('map', 'stats', 'ship'):
        labels = read_labels(a.labels) if a.labels else None
        layout = build_layout(labels, read_keys(a.keys))
        if a.cmd == 'ship':
            problems = check(layout)
            if problems:
                print('\n'.join(problems[:20]))
                return 1
            ship(layout, a.out)
            return 0
        if a.cmd == 'map':
            write_layout(layout, a.out)
            problems = check(layout)
            print('%d ids written to %s; %d path problems' % (len(layout), a.out, len(problems)))
            return 1 if problems else 0
        stats(layout, labels)
        return 0
    layout = read_layout(a.layout)
    write_tocs(toc_folders(layout, a.all), a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
