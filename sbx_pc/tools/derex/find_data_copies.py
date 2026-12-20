"""Finds native code that holds a copy of image data: C++ number arrays whose values are also in the image.

    python tools/derex/find_data_copies.py --image SBX.image [--schema data/TABLES.xml] [--src src]
                                           [--all] [--min 3]

Run from sbx_pc/. Reads every `constexpr`/`const` array in src/ (not src/launcher/ nor the generated
image_constants.cpp), takes its number literals in order (nested braces flattened; each innermost
brace group of 3 or more numbers on its own too) and looks for the same values in the image's .rdata
and .data, big-endian, as the array's type (float: f32; double: f64; integers: s32/u32, s16/u16,
s8/u8; structs: each literal as a 4-byte word or f32), packed or one per row (a stride of up to 256
bytes). Prints each match with the TABLES.xml table that covers it (or the unnamed remainder).

A match is a hint, not a verdict: small numbers (runs of 0, 1, 2, -1) match anywhere and are left out
unless --all, and a match one per row needs 4 or more values, 3 different, one past 16 or a fraction.
A real copy has the same values with the same meaning, and the original reads them from that address
(check its readers in generated/): values the original builds from instructions (immediates, jump
tables, tables built on its stack) or reads from pooled float constants other code shares match too,
and have no table to read. Arrays of image addresses (0x82xxxxxx) match the address constants and are
marked [addresses]. Takes a few minutes.
"""

import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import image_data  # noqa: E402
import table_files  # noqa: E402

SKIP_FILES = ('image_constants.cpp',)
SKIP_DIRS = ('launcher',)
MAX_STRIDE = 256
MAX_GROUPS = 32  # innermost groups tried on their own, at most

DECL = re.compile(r'(?:static\s+)?(?:inline\s+)?(?:constexpr|const)\s+(?:static\s+)?([A-Za-z_][\w:<>, ]*?)\s+'
                  r'(k\w+)\s*((?:\[[^\]]*\])+)\s*=\s*\{')
NUMBER = re.compile(r'(?<![\w.])(-?\s*(?:0[xX][0-9a-fA-F]+|\d+\.\d*(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?|'
                    r'\d+[eE][-+]?\d+|\d+))([uUlLfF]*)(?![\w.])')
IDENT = re.compile(r'\b[A-Za-z_]\w*\b')
INT_TYPES = {'int8_t': 1, 'uint8_t': 1, 'char': 1, 'int16_t': 2, 'uint16_t': 2, 'int32_t': 4, 'uint32_t': 4,
             'int': 4, 'unsigned': 4, 'i32_be': 4, 'u32_be': 4, 'u16_be': 2, 'i16_be': 2}


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', lambda m: re.sub(r'[^\n]', ' ', m.group()), text, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', text)


def braces(text, start):
    """The text of the brace group opening at text[start] and where it ends."""
    depth = 0
    for i in range(start, len(text)):
        if text[i] == '{':
            depth += 1
        elif text[i] == '}':
            depth -= 1
            if depth == 0:
                return text[start:i + 1], i + 1
    return text[start:], len(text)


def numbers(body):
    """The number literals of an initializer: (value, is_float) in order."""
    out = []
    for m in NUMBER.finditer(body):
        lit, suffix = re.sub(r'\s', '', m.group(1)), m.group(2)
        if re.search(r'[.eE]', lit) and not lit.lower().startswith(('0x', '-0x')) or 'f' in suffix.lower():
            out.append((float(lit), True))
        else:
            out.append((int(lit, 0), False))
    return out


def groups(body):
    """The innermost brace groups' bodies."""
    return re.findall(r'\{([^{}]*)\}', body)


def arrays(src):
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for name in sorted(files):
            if not name.endswith(('.cpp', '.h')) or name in SKIP_FILES:
                continue
            path = os.path.join(root, name)
            text = strip_comments(open(path, encoding='utf-8', errors='replace').read())
            for m in DECL.finditer(text):
                body, _ = braces(text, m.end() - 1)
                line = text.count('\n', 0, m.start()) + 1
                yield os.path.relpath(path, os.path.dirname(src)), line, m.group(1).strip(), m.group(2), body


def encodings(type_name, values):
    """(label, element size, [bytes per value]) to search for."""
    base = type_name.split('::')[-1]
    if base in ('float', 'f32_be'):
        return [('f32', 4, [struct.pack('>f', v) for v, _ in values])]
    if base == 'double':
        return [('f64', 8, [struct.pack('>d', v) for v, _ in values]),
                ('f32', 4, [struct.pack('>f', v) for v, _ in values])]
    if all(not f for _, f in values):
        ints = [v for v, _ in values]
        out = []
        for size, fmt in ((4, 'I'), (2, 'H'), (1, 'B')):
            if base in INT_TYPES and INT_TYPES[base] < size and size != 4:
                continue
            lo, hi = -(1 << (8 * size - 1)), (1 << (8 * size)) - 1
            if all(lo <= v <= hi for v in ints):
                out.append((f'{"s" if min(ints) < 0 else "u"}{8 * size}', size,
                            [struct.pack('>' + fmt, v & hi) for v in ints]))
        return out
    # Mixed (a struct's fields): floats as f32, integers as 32-bit words.
    return [('mixed', 4, [struct.pack('>f', v) if f else struct.pack('>I', v & 0xFFFFFFFF) for v, f in values])]


def trivial(values):
    small = {0, 1, 2, -1, 0.0, 1.0, -1.0}
    return all(v in small for v, _ in values) or len({v for v, _ in values}) < 2


def distinctive(values):
    """Values a strided match means something for: 4 or more, 3 different, one not small."""
    if len(values) < 4 or len({v for v, _ in values}) < 3:
        return False
    return any(abs(v) > 16 or (f and v != int(v)) for v, f in values)


def addresses(values):
    return all(not f and 0x82000000 <= v < 0x83000000 for v, f in values)


def occurrences(data, word, size, cache):
    """Offsets of a word in a section, aligned to its size (cached)."""
    key = (id(data), word)
    if key not in cache:
        found, at = [], data.find(word)
        while at >= 0:
            if at % size == 0:
                found.append(at)
            at = data.find(word, at + 1)
        cache[key] = (found, set(found))
    return cache[key]


def find(sections, words, size, cache):
    """Addresses where the words sit packed or one per row of a stride, inside a data section."""
    hits = []
    count = len(words)
    for base, data in sections:
        # Anchor on the rarest word; the next rarest picks the strides worth checking.
        order = sorted(range(count), key=lambda i: len(occurrences(data, words[i], size, cache)[0]))
        anchor, other = order[0], order[1]
        anchors = occurrences(data, words[anchor], size, cache)[0]
        others = occurrences(data, words[other], size, cache)[1]
        for at in anchors:
            for stride in range(size, MAX_STRIDE + 1, size):
                start = at - anchor * stride
                if start < 0 or start + (count - 1) * stride + size > len(data):
                    continue
                if start + other * stride not in others:
                    continue
                if all(data[start + i * stride:start + i * stride + size] == words[i] for i in range(count)):
                    hits.append((base + start, stride))
                    break
            if len(hits) >= 8:
                return hits
    return hits


def covering(schema, address):
    for t in schema:
        for a, n in t.spans():
            if a <= address < a + n:
                if t.kind == 'constants' or not t.typed:
                    return t.name
                row, offset = divmod(address - t.address, t.stride)
                field = next((f.name for f in t.fields if f.offset <= offset < f.offset + f.bytes), '?')
                return f'{t.name}[{row}].{field}'
    return '-'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--image', required=True, help='an image map (SBX.image)')
    parser.add_argument('--schema', default='data/TABLES.xml')
    parser.add_argument('--src', default='src')
    parser.add_argument('--all', action='store_true', help='also arrays of only small numbers')
    parser.add_argument('--min', type=int, default=3, help='fewest values an array needs')
    args = parser.parse_args()

    img = image_data.read_image_map(args.image)
    schema = table_files.read_schema(args.schema)
    sections = [(s.start, bytes(img.data[s.start - img.base:s.end - img.base]))
                for s in img.sections if s.name in image_data.DATA_SECTIONS]
    found = 0
    cache = {}
    for path, line, type_name, name, body in arrays(args.src):
        candidates = [('', numbers(body))]
        inner = groups(body)
        if 1 < len(inner) <= MAX_GROUPS:
            candidates += [(f'[{i}]', numbers(g)) for i, g in enumerate(inner)]
        for part, values in candidates:
            if len(values) < args.min or (trivial(values) and not args.all):
                continue
            kind = 'addresses' if addresses(values) else ''
            for label, size, words in encodings(type_name, values):
                hits = find(sections, words, size, cache)
                if not distinctive(values):
                    hits = [(a, stride) for a, stride in hits if stride == size]
                if not hits:
                    continue
                found += 1
                where = ', '.join(f'0x{a:08X}' + (f' (stride {s})' if s != size else '') +
                                  f' {covering(schema, a)}' for a, s in hits[:4])
                more = f' (+{len(hits) - 4})' if len(hits) > 4 else ''
                note = f' [{kind}]' if kind else ''
                print(f'{path}:{line}\t{name}{part}\t{len(values)} x {label}{note}\t{where}{more}')
                break
            else:
                continue
            if part == '':
                break
    print(f'{found} match(es)', file=sys.stderr)


if __name__ == '__main__':
    main()
