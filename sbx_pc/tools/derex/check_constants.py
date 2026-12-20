"""Checks native code's image address constants against what the original code builds.

    python tools/derex/check_constants.py [--out FILE] [--all]

Run from sbx_pc/. Every `constexpr uint32_t kName = 0x82xxxxxx` (or 0x83xxxxxx) in src/ (not
src/launcher/) is looked up in the old recompiled code (generated/default/sbx_recomp.*.cpp, kept as
data), where each original function builds addresses with lis (+ addis) + addi/ori, or lis + a
load's or store's offset. A constant is:
  here       built by the original of a function its own file defines (GUEST_FUNC(sub_X), directly
             or through a macro: call_table.py's scan)
  elsewhere  built by some other function
  function   a function's start (sbx_init.cpp's table)
  return     a return address (ctx.lr = 0x...)
  pointed    a word in the image (--image) holds it
  missing    none of these: check it. Built addresses one hex digit away (nearest first) are listed
             as candidates.
A constant built only through other arithmetic (a computed index, a table's base plus a register)
shows as missing too. The report (default: stdout) lists missing ones; --all lists every constant.
The generated code is parsed once and cached in the temp folder.

    python tools/derex/check_constants.py --grow [--schema data/TABLES.xml]

The growable tables' check: every image address written in src/ (not src/launcher/, not the
generated src/system/image_constants.cpp, comments left out) that falls inside a growable table's
rows (Grow="extend" in TABLES.xml) outside src/game/table_refs.cpp is listed, and the exit code is
1. Native code reads those tables through their refs (game/table_refs.h), so rows mods add are
found; a literal address there would read the stock rows only. Needs no generated code.
"""

import argparse
import glob
import hashlib
import os
import pickle
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import call_table  # noqa: E402

RX_DEFINE = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-F]{8})\)')
RX_MAPPING = re.compile(r'\{\s*0x([0-9A-Fa-f]+),\s*([A-Za-z_][A-Za-z0-9_]*)\s*\}')
RX_LIS = re.compile(r'^\s*// lis (r\d+),(-?\d+)')
RX_ADDI = re.compile(r'^\s*// (addi|addic|addis|ori) (r\d+),(r\d+),(-?\d+)')
RX_MEM = re.compile(r'^\s*// ([a-z]+) ([rfv]\d+),(-?\d+)\((r\d+)\)')
RX_WRITES = re.compile(r'^\s*// [a-z.]+ (r\d+),')
RX_LR = re.compile(r'ctx\.lr = 0x([0-9A-Fa-f]{8});')
RX_CONST = re.compile(r'\bconstexpr\s+(?:guest::)?(?:uint32_t|u32)\s+(k\w+)\s*=\s*0x(8[23][0-9A-Fa-f]{6})u?\b')


def parse_generated(gen_dir):
    """({function: set of built addresses}, set of return addresses, set of function starts)."""
    built = {}
    returns = set()
    for path in sorted(glob.glob(os.path.join(gen_dir, 'sbx_recomp.*.cpp'))):
        cur = None
        his = {}
        for line in open(path, encoding='utf-8', errors='replace'):
            m = RX_DEFINE.match(line)
            if m:
                cur = built.setdefault(m.group(1), set())
                his = {}
                continue
            if cur is None:
                continue
            if '//' not in line:
                m = RX_LR.search(line)
                if m:
                    returns.add(int(m.group(1), 16))
                continue
            m = RX_LIS.match(line)
            if m:
                his[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
                continue
            m = RX_ADDI.match(line)
            if m:
                op, rd, ra, imm = m.groups()
                value = None
                if ra in his:
                    imm = int(imm)
                    if op == 'ori':
                        value = his[ra] | (imm & 0xFFFF)
                    elif op == 'addis':
                        value = (his[ra] + (imm << 16)) & 0xFFFFFFFF
                    else:
                        value = (his[ra] + imm) & 0xFFFFFFFF
                    if op != 'addis':
                        cur.add(value)
                if value is not None:
                    his[rd] = value
                else:
                    his.pop(rd, None)
                continue
            m = RX_MEM.match(line)
            if m:
                op, rd, disp, ra = m.groups()
                if ra in his:
                    cur.add((his[ra] + int(disp)) & 0xFFFFFFFF)
                if op[0] == 'l' and rd.startswith('r'):
                    his.pop(rd, None)
                continue
            m = RX_WRITES.match(line)
            if m:
                his.pop(m.group(1), None)
    starts = set()
    for line in open(os.path.join(gen_dir, 'sbx_init.cpp'), encoding='utf-8', errors='replace'):
        m = RX_MAPPING.search(line)
        if m:
            starts.add(int(m.group(1), 16))
    for name in built:
        starts.add(int(name[4:], 16))
    return built, returns, starts


def load_generated(gen_dir):
    files = sorted(glob.glob(os.path.join(gen_dir, 'sbx_recomp.*.cpp')))
    files.append(os.path.join(gen_dir, 'sbx_init.cpp'))
    h = hashlib.sha1(open(__file__, 'rb').read())
    for f in files:
        st = os.stat(f)
        h.update(f'{os.path.basename(f)}:{st.st_size}:{int(st.st_mtime)}'.encode())
    cache = os.path.join(tempfile.gettempdir(), f'derex_constants_{h.hexdigest()[:16]}.pkl')
    if os.path.exists(cache):
        with open(cache, 'rb') as f:
            return pickle.load(f)
    data = parse_generated(gen_dir)
    with open(cache, 'wb') as f:
        pickle.dump(data, f)
    return data


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)


def one_digit_away(value, candidates):
    out = []
    for shift in range(0, 28, 4):  # the top digit (8) stays
        for digit in range(16):
            other = (value & ~(0xF << shift)) | (digit << shift)
            if other != value and other in candidates:
                out.append(other)
    return sorted(out, key=lambda v: abs(v - value))


RX_ADDRESS = re.compile(r'\b0x(8[23][0-9A-Fa-f]{6})u?\b')
# Files a growable table's address may be written in: the refs, and the generated layout list.
GROW_ALLOWED = ('src/game/table_refs.cpp', 'src/system/image_constants.cpp')


def check_grow(root, schema_path):
    """Literal addresses inside growable tables' rows outside the refs: (file, line, address, table)."""
    import xml.etree.ElementTree as ElementTree
    spans = []
    for t in ElementTree.parse(schema_path).getroot().iter('Table'):
        if t.get('Grow') != 'extend':
            continue
        build = next((b for b in t.iter('Build') if b.get('Id') == 'sbx'), None)
        if build is None or not build.get('Address'):
            continue
        address = int(build.get('Address'), 16)
        size = int(t.get('Size', '0')) if t.get('Kind') == 'strings' else \
            int(t.get('Count', '0')) * int(t.get('Stride', '0'))
        spans.append((address, address + size, t.get('Name')))
    found = []
    src_dir = os.path.join(root, 'src')
    for path in sorted(glob.glob(os.path.join(src_dir, '**', '*.*'), recursive=True)):
        rel = os.path.relpath(path, root).replace('\\', '/')
        if not rel.endswith(('.cpp', '.h', '.inc')) or rel.startswith('src/launcher/') or rel in GROW_ALLOWED:
            continue
        text = strip_comments(open(path, encoding='utf-8', errors='replace').read())
        for m in RX_ADDRESS.finditer(text):
            value = int(m.group(1), 16)
            for start, end, name in spans:
                if start <= value < end:
                    found.append((rel, text.count('\n', 0, m.start()) + 1, value, name))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--out', help='report file (default: stdout)')
    parser.add_argument('--all', action='store_true', help='list every constant, not just missing')
    parser.add_argument('--image', default=os.path.join('..', 'assets', 'default.xex.decrypt'),
                        help='the decrypted image, for pointed-to values (skipped if absent)')
    parser.add_argument('--grow', action='store_true',
                        help='check for literal addresses inside the growable tables (exit 1 if any)')
    parser.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'), help='TABLES.xml, for --grow')
    args = parser.parse_args()
    root = os.getcwd()
    if args.grow:
        if not os.path.isdir(os.path.join(root, 'src')):
            sys.exit('run from sbx_pc/ (src/ needed)')
        found = check_grow(root, args.schema)
        for rel, line, value, name in found:
            print(f'{rel}:{line}: 0x{value:08X} is inside the growable table {name}: read it through its ref '
                  '(game/table_refs.h)')
        print(f'# {len(found)} literal addresses inside growable tables')
        sys.exit(1 if found else 0)
    gen_dir = os.path.join(root, 'generated', 'default')
    src_dir = os.path.join(root, 'src')
    if not os.path.isdir(gen_dir) or not os.path.isdir(src_dir):
        sys.exit('run from sbx_pc/ (generated/default and src/ needed)')
    built, returns, starts = load_generated(gen_dir)
    everywhere = set().union(*built.values())
    image = open(args.image, 'rb').read() if os.path.exists(args.image) else b''
    defined = {}  # file -> the functions it defines
    for address, (rel, _) in call_table.scan(src_dir).items():
        defined.setdefault(rel, set()).add('sub_%08X' % address)

    rows = []
    for path in sorted(glob.glob(os.path.join(src_dir, '**', '*.*'), recursive=True)):
        rel = os.path.relpath(path, root).replace('\\', '/')
        if not rel.endswith(('.cpp', '.h', '.inc')) or rel.startswith('src/launcher/'):
            continue
        text = strip_comments(open(path, encoding='utf-8', errors='replace').read())
        here = set()
        for name in defined.get(rel, ()):
            here |= built.get(name, set())
        for m in RX_CONST.finditer(text):
            name, value = m.group(1), int(m.group(2), 16)
            line = text.count('\n', 0, m.start()) + 1
            if value in here:
                kind = 'here'
            elif value in everywhere:
                kind = 'elsewhere'
            elif value in starts:
                kind = 'function'
            elif value in returns:
                kind = 'return'
            elif image and value.to_bytes(4, 'big') in image:
                kind = 'pointed'
            else:
                kind = 'missing'
            near = one_digit_away(value, everywhere | starts) if kind == 'missing' else []
            rows.append((rel, line, name, value, kind, near))

    counts = {}
    for row in rows:
        counts[row[4]] = counts.get(row[4], 0) + 1
    out = open(args.out, 'w', newline='\n') if args.out else sys.stdout
    out.write('# ' + ', '.join(f'{k} {counts[k]}' for k in sorted(counts)) + '\n')
    out.write('file\tline\tname\tvalue\tkind\tone digit away\n')
    for rel, line, name, value, kind, near in rows:
        if kind == 'missing' or args.all:
            out.write(f'{rel}\t{line}\t{name}\t0x{value:08X}\t{kind}\t'
                      + ' '.join(f'0x{v:08X}' for v in near[:4]) + '\n')
    if args.out:
        out.close()


if __name__ == '__main__':
    main()
