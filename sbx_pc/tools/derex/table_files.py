"""TABLES.xml and the dumped table files in Python, as src/launcher/table_dump.cpp reads and writes them.

    python tools/derex/table_files.py dump --image SBX.image [--schema data/TABLES.xml] --out DIR
    python tools/derex/table_files.py check --image SBX.image --tables DIR [--schema data/TABLES.xml]
    python tools/derex/table_files.py diff (--stock DIR | --image SBX.image) --edited DIR --out DIR

Run from sbx_pc/. `dump` writes every table's file from an image map (the format the launcher writes;
the launcher's own dump is the reference: numbers may be spelled differently, the values are the
same). `check` reads each file back the way the engine does and compares the bytes it writes with
the image: the round trip a new table schema has to pass. `diff` writes a mod's table patches: what each file
in --edited changes from the stock dump (--stock, or dumped from --image), only the changed rows, fields,
constants, strings or bytes (the launcher's sbx --diff-tables; the format: src/launcher/table_dump.h,
"Patches"); it checks each patch applied over the stock file gives the edited values back.

For other tools: read_schema(path) -> [Table]; load_tables(schema, texts) -> {address: byte} for every
byte the files write (references resolved after laying out the strings tables), plus errors;
is_unnamed(table): one of image_remainder.py's generated tables; read_keys(path) -> Keys (KEYS.xml's labels,
row_label(table, row)); diff_table(t, stock, edited, keys) -> patch text ('' unchanged);
apply_patch(t, stock, patch, keys) -> the whole file.
"""

import argparse
import os
import re
import struct
import sys
import xml.etree.ElementTree as ElementTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import image_data  # noqa: E402

BUILD = 'sbx'
SIZES = {'u8': 1, 's8': 1, 'u16': 2, 's16': 2, 'u32': 4, 's32': 4, 'f32': 4, 'ptr': 4, 'u64': 8, 'f64': 8}
TEXT = ('ascii', 'utf16')


class Field:
    def __init__(self, e, constant):
        self.name = e.get('Name')
        self.type = e.get('Type')
        self.count = int(e.get('Count', '1'))
        self.hex = e.get('Format') == 'hex'
        self.size = int(e.get('Size', '0'))
        self.offset = int(e.get('Offset', '0'))
        self.address = int(e.get('Address'), 16) if constant else 0
        if self.type not in SIZES and self.type not in TEXT:
            raise ValueError(f'field {self.name}: type {self.type}')

    @property
    def text(self):
        return self.type in TEXT

    @property
    def bytes(self):
        return self.size if self.text else SIZES[self.type] * self.count


class Table:
    def __init__(self, e, endian):
        self.name = e.get('Name')
        self.kind = e.get('Kind', '')
        self.size = int(e.get('Size', '0'))
        self.count = int(e.get('Count', '0'))
        self.stride = int(e.get('Stride', '0'))
        self.little = e.get('Endian', endian) == 'little'
        self.encoding = e.get('Encoding', 'ascii')
        self.align = int(e.get('Align', '2' if self.encoding == 'utf16' else '1'))
        build = next((b for b in e.iter('Build') if b.get('Id') == BUILD), None)
        self.address = int(build.get('Address'), 16) if build is not None and build.get('Address') else 0
        self.fields = [Field(f, self.kind == 'constants')
                       for f in e.iter('Constant' if self.kind == 'constants' else 'Field')]
        self.doc = e.get('Doc', '')
        for f, fe in zip(self.fields, e.iter('Constant' if self.kind == 'constants' else 'Field')):
            f.doc = fe.get('Doc', '')
        # The key field (rows tables): a patch row can name its row by its stock value; else ignored.
        self.key = e.get('Key', '')
        if self.kind or self.key not in [f.name for f in self.fields]:
            self.key = ''
        # Growable tables (table_dump.h, "Growable tables"): patches may add rows (a strings table's Count
        # is its stock strings); added rows go to the engine's extension blocks, not the image.
        self.grow = e.get('Grow') == 'extend'
        # Engine tables (table_dump.h, "Engine tables"): SBX's own data, not the image's (no address).
        self.engine = e.get('Source') == 'engine'
        self.split = int(e.get('Split', '0'))
        self.fallback_past = e.get('Fallback') == 'none'
        self.fallback = 0 if self.fallback_past else int(e.get('Fallback', '0'))
        if self.kind == 'strings' and not self.grow:
            self.count = 0
        if self.kind == 'constants':
            at = 0
            for f in self.fields:
                f.offset = at
                at += f.bytes
            self.address = min(f.address for f in self.fields) if build is not None else 0

    @property
    def typed(self):
        return bool(self.fields)

    @property
    def nbytes(self):
        if self.kind == 'constants':
            return sum(f.bytes for f in self.fields)
        return self.count * self.stride if self.typed else self.size

    def spans(self):
        if not self.address:
            return []
        if self.kind == 'constants':
            return [(f.address, f.bytes) for f in self.fields]
        return [(self.address, self.nbytes)]

    def written_spans(self):
        """The bytes reading a file writes (a rows table: its fields only)."""
        if self.kind or not self.typed:
            return self.spans()
        out = []
        for row in range(self.count):
            for f in sorted(self.fields, key=lambda f: f.offset):
                out.append((self.address + row * self.stride + f.offset, f.bytes))
        return out


# The tables image_remainder.py generates for the bytes no other table names (raw, Unnamed_<address>).
UNNAMED = 'Unnamed_'


def is_unnamed(t):
    return t.name.startswith(UNNAMED)


def object_starts(schema):
    """Where each named table, row and constant starts: known starts of image data."""
    out = set()
    for t in schema:
        if is_unnamed(t) or not t.address:
            continue
        out.update(a for a, _ in t.spans())
        if t.typed and t.kind != 'constants':
            out.update(t.address + r * t.stride for r in range(t.count))
    return out


def constant_sizes(schema):
    """Each constant's address and bytes: what native code reads of a stray number or text."""
    return {f.address: f.bytes for t in schema if t.kind == 'constants' for f in t.fields}


def table_ends(schema):
    """Each named rows, raw or strings table's start and end: what an address inside it can read."""
    return sorted((t.address, t.address + t.nbytes) for t in schema
                  if not is_unnamed(t) and t.address and t.kind != 'constants')


def byte_words(schema):
    """The words of the named raw and strings tables: bytes and text, never an address (a real one
    would be a ptr field)."""
    out = set()
    for t in schema:
        if is_unnamed(t) or not t.address or t.typed:
            continue
        out.update(range(t.address + 3 & ~3, t.address + t.nbytes - 3, 4))
    return out


def pointer_words(schema):
    """The address of every ptr value the schema's tables hold."""
    out = []
    for t in schema:
        for f in t.fields:
            if f.type != 'ptr':
                continue
            rows = [f.address] if t.kind == 'constants' else \
                [t.address + r * t.stride + f.offset for r in range(t.count)] if t.address else []
            out += [a + 4 * i for a in rows for i in range(f.count)]
    return out


def read_schema(path):
    root = ElementTree.parse(path).getroot()
    endian = root.get('Endian', 'big')
    return [Table(t, endian) for t in root.iter('Table')]


# --- Values -----------------------------------------------------------------

def load(raw, little):
    return int.from_bytes(raw, 'little' if little else 'big')


def store(v, size, little):
    return (v & ((1 << (8 * size)) - 1)).to_bytes(size, 'little' if little else 'big')


def float_text(v, size):
    """The shortest text that reads back to the same bits, fixed or scientific (as std::to_chars)."""
    fmt = '>f' if size == 4 else '>d'
    x = struct.unpack(fmt, v.to_bytes(size, 'big'))[0]
    if x != x or x in (float('inf'), float('-inf')):
        return f'0x{v:0{size * 2}X}' if x != x else ('inf' if x > 0 else '-inf')
    if x == 0:
        return '-0' if v >> (8 * size - 1) else '0'
    for p in range(1, 18):
        text = f'{x:.{p - 1}e}'
        if struct.pack(fmt, float(text)) == v.to_bytes(size, 'big'):
            break
    sign = '-' if text.startswith('-') else ''
    mantissa, exponent = text.lstrip('-').split('e')
    digits, e = mantissa.replace('.', '').rstrip('0') or '0', int(exponent)
    n = len(digits)
    if e >= n - 1:
        fixed = digits + '0' * (e - n + 1)
    elif e >= 0:
        fixed = digits[:e + 1] + '.' + digits[e + 1:]
    else:
        fixed = '0.' + '0' * (-e - 1) + digits
    scientific = digits[0] + ('.' + digits[1:] if n > 1 else '') + f'e{"-" if e < 0 else "+"}{abs(e):02d}'
    return sign + (fixed if len(fixed) <= len(scientific) else scientific)


def value_text(v, f):
    size = SIZES[f.type]
    if f.type in ('f32', 'f64'):
        return float_text(v, size)
    if f.hex:
        return f'0x{v:0{size * 2}X}'
    if f.type[0] == 's' and v >= 1 << (8 * size - 1):
        v -= 1 << (8 * size)
    return str(v)


def parse_value(text, f):
    size = SIZES[f.type]
    if text.lower().startswith('0x'):
        v = int(text, 16)
        if v >> (8 * size):
            raise ValueError(text)
        return v
    if f.type in ('f32', 'f64'):
        return load(struct.pack('>f' if size == 4 else '>d', float(text)), False)
    v = int(text, 10)
    if not -(1 << (8 * size - 1)) <= v < (1 << (8 * size)):
        raise ValueError(text)
    return v & ((1 << (8 * size)) - 1)


def text_of(raw, utf16, little):
    out = []
    if not utf16:
        for b in raw:
            out.append('\\\\' if b == 0x5C else chr(b) if 0x20 <= b < 0x7F else f'\\x{b:02X}')
        return ''.join(out)
    units = [load(raw[i:i + 2], little) for i in range(0, len(raw) - 1, 2)]
    i = 0
    while i < len(units):
        c = units[i]
        n = units[i + 1] if i + 1 < len(units) else 0
        if 0xD800 <= c < 0xDC00 and 0xDC00 <= n < 0xE000:
            out.append(chr(0x10000 + ((c - 0xD800) << 10) + (n - 0xDC00)))
            i += 2
            continue
        if c == 0x5C:
            out.append('\\\\')
        elif c < 0x20 or c == 0x7F or 0xD800 <= c < 0xE000:
            out.append(f'\\u{c:04X}')
        else:
            out.append(chr(c))
        i += 1
    return ''.join(out)


RX_ESCAPE = re.compile(r'\\(\\|x[0-9A-Fa-f]{2}|u[0-9A-Fa-f]{4})')


def text_bytes(text, utf16, little):
    out = bytearray()
    i = 0
    while i < len(text):
        m = RX_ESCAPE.match(text, i)
        if m:
            e = m.group(1)
            v = 0x5C if e == '\\' else int(e[1:], 16)
            if (e[0] == 'x' and utf16) or (e[0] == 'u' and not utf16):
                raise ValueError(f'escape {m.group(0)}')
            out += store(v, 2, little) if utf16 else bytes([v])
            i = m.end()
            continue
        c = ord(text[i])
        if c == 0x5C:
            raise ValueError('a lone backslash')
        if not utf16:
            if not 0x20 <= c < 0x7F:
                raise ValueError(f'character {c:#x} in ascii text')
            out.append(c)
        elif c >= 0x10000:
            c -= 0x10000
            out += store(0xD800 + (c >> 10), 2, little) + store(0xDC00 + (c & 0x3FF), 2, little)
        else:
            out += store(c, 2, little)
        i += 1
    return bytes(out)


def fixed_text(raw, utf16, little):
    unit = 2 if utf16 else 1
    end = len(raw) // unit * unit
    while end >= unit and not any(raw[end - unit:end]):
        end -= unit
    return text_of(raw[:end], utf16, little)


def align_up(v, to):
    return (v + to - 1) // to * to


def string_offsets_from_bytes(t, raw):
    unit = 2 if t.encoding == 'utf16' else 1
    offsets, at = [], 0
    while at < len(raw):
        if not any(raw[at:]):
            break
        offsets.append(at)
        end = at
        while end + unit <= len(raw) and load(raw[end:end + unit], False):
            end += unit
        if end + unit > len(raw):
            raise ValueError(f'{t.name}: the string at +{at} runs past Size')
        at = align_up(end + unit, t.align)
    return offsets


def strings_of_file(t, root):
    utf16 = t.encoding == 'utf16'
    return [text_bytes(s.get('Value', ''), utf16, t.little) for s in root.iter('String')]


def string_offsets_from_file(t, root):
    unit = 2 if t.encoding == 'utf16' else 1
    offsets, at, end = [], 0, 0
    for n, raw in enumerate(strings_of_file(t, root)):
        if t.grow and n == t.count:
            break  # added strings: the extension block
        offsets.append(at)
        end = at + len(raw) + unit
        at = align_up(end, t.align)
    if end > t.size:
        raise ValueError(f'{t.name}: the strings need more than {t.size} bytes')
    return offsets


class Links:
    """Table references for ptr values (TableLinks in table_dump.cpp)."""

    RX = re.compile(r'^([A-Za-z_]\w*)(?:\[(\d+)\])?(?:\+(\d+))?$')

    def __init__(self):
        self.places = []  # (table, address, size, string offsets)

    def add(self, t, offsets=()):
        # Unnamed tables change as data is named: never a reference's target.
        if t.address and t.kind != 'constants' and not is_unnamed(t):
            self.places.append((t, t.address, t.nbytes, list(offsets)))

    def resolve(self, text):
        if text[0].isdigit():
            v = int(text, 0)
            if v >> 32:
                raise ValueError(text)
            return v
        m = self.RX.match(text)
        place = next((p for p in self.places if m and p[0].name == m.group(1)), None)
        if place is None:
            raise ValueError(f'no table for {text}')
        t, address, size, strings = place
        at = address
        if m.group(2) is not None:
            n = int(m.group(2))
            if t.kind == 'strings':
                at += strings[n]
            elif t.typed and n < t.count:
                at += n * t.stride
            else:
                raise ValueError(text)
        at += int(m.group(3) or 0)
        if at > address + size:
            raise ValueError(f'{text} is past the table')
        return at

    def name(self, v):
        if v == 0:
            return '0'
        for t, address, size, strings in self.places:
            if address <= v < address + size:
                k = v - address
                if t.kind == 'strings':
                    if k in strings:
                        return f'{t.name}[{strings.index(k)}]'
                elif t.typed:
                    row, k = divmod(k, t.stride)
                    return f'{t.name}[{row}]' + (f'+{k}' if k else '')
                return t.name + (f'+{k}' if k else '')
        return f'0x{v:08X}'


def field_text(t, f, raw, links):
    if f.text:
        return fixed_text(raw[:f.size], f.type == 'utf16', t.little)
    size = SIZES[f.type]
    out = []
    for i in range(f.count):
        v = load(raw[i * size:(i + 1) * size], t.little)
        out.append(links.name(v) if f.type == 'ptr' else value_text(v, f))
    return ' '.join(out)


def field_bytes(t, f, text, links):
    if f.text:
        raw = text_bytes(text, f.type == 'utf16', t.little)
        if len(raw) > f.size:
            raise ValueError(f'{f.name}: text longer than {f.size} bytes')
        return raw + bytes(f.size - len(raw))
    words = text.split()
    if len(words) != f.count:
        raise ValueError(f'{f.name}: {len(words)} values, the schema {f.count}')
    size = SIZES[f.type]
    return b''.join(store(links.resolve(w) if f.type == 'ptr' else parse_value(w, f), size, t.little)
                    for w in words)


# --- The files ----------------------------------------------------------------

def table_bytes(t, img):
    return b''.join(bytes(img.data[a - img.base:a - img.base + n]) for a, n in t.spans())


def links_from_image(schema, img):
    links = Links()
    for t in schema:
        links.add(t, string_offsets_from_bytes(t, table_bytes(t, img)) if t.kind == 'strings' else ())
    return links


def quoteattr(value):
    """An attribute value in double quotes, as launcher::xml::Attr writes it."""
    for c, code in (('&', '&amp;'), ('"', '&quot;'), ('<', '&lt;'), ('>', '&gt;')):
        value = value.replace(c, code)
    return f'"{value}"'


def label_comment(t, row, keys):
    label = keys.row_label(t.name, row) if keys else ''
    return f'  <!-- {row} {label} -->' if label else ''


def write_table(t, img, links, keys=None):
    """The table's file from the image (the launcher's WriteTable)."""
    raw = table_bytes(t, img)
    head = f'<Table Name={quoteattr(t.name)} Build="{BUILD}"'
    lines = ['<?xml version="1.0" encoding="utf-8"?>']
    if t.kind == 'constants':
        lines.append(head + ' Kind="constants">')
        for f in t.fields:
            lines.append(f'  <Constant Name="{f.name}" Address="{f.address:08X}" '
                         f'Value={quoteattr(field_text(t, f, raw[f.offset:], links))} />')
    elif t.kind == 'strings':
        lines.append(head + f' Address="{t.address:08X}" Kind="strings" Size="{t.size}">')
        utf16 = t.encoding == 'utf16'
        unit = 2 if utf16 else 1
        for at in string_offsets_from_bytes(t, raw):
            end = at
            while end + unit <= len(raw) and load(raw[end:end + unit], False):
                end += unit
            lines.append(f'  <String Value={quoteattr(text_of(raw[at:end], utf16, t.little))} />')
    elif not t.typed:
        lines.append(head + f' Address="{t.address:08X}" Size="{t.size}">')
        for at in range(0, t.size, 32):
            lines.append('  <Bytes>' + raw[at:at + 32].hex().upper() + '</Bytes>')
    else:
        lines.append(head + f' Address="{t.address:08X}" Count="{t.count}">')
        for row in range(t.count):
            r = raw[row * t.stride:(row + 1) * t.stride]
            attrs = ''.join(f' {f.name}={quoteattr(field_text(t, f, r[f.offset:], links))}' for f in t.fields)
            lines.append(f'  <Row{attrs} />' + label_comment(t, row, keys))
    lines.append('</Table>')
    return '\n'.join(lines) + '\n'


def read_table(t, root, links):
    """The bytes a file writes: [(address, bytes)]."""
    if root.get('Name') != t.name:
        raise ValueError(f'not the table {t.name}')
    if t.kind == 'constants':
        by_name = {f.name: f for f in t.fields}
        out = []
        for c in root.iter('Constant'):
            f = by_name.get(c.get('Name'))
            if f is None:
                raise ValueError(f'no constant {c.get("Name")} in the schema')
            if c.get('Value') is not None and (c.get('Value') or f.text):
                out.append((f.address, field_bytes(t, f, c.get('Value'), links)))
        return out
    if t.kind == 'strings':
        offsets = string_offsets_from_file(t, root)
        block = bytearray(t.size)
        for at, raw in zip(offsets, strings_of_file(t, root)):  # a growable table's stock strings
            block[at:at + len(raw)] = raw
        return [(t.address, bytes(block))]
    if not t.typed:
        raw = bytes.fromhex(''.join((b.text or '').strip() for b in root.iter('Bytes')))
        if len(raw) != t.size:
            raise ValueError(f'has {len(raw)} bytes, the schema {t.size}')
        return [(t.address, raw)]
    rows = list(root.iter('Row'))
    if len(rows) < t.count or (not t.grow and len(rows) != t.count):
        raise ValueError(f'has {len(rows)} rows, the schema {t.count}')
    out = []
    for n, row in enumerate(rows[:t.count]):  # added rows go to the engine's extension blocks
        for f in t.fields:
            text = row.get(f.name)
            if text is None or (text == '' and not f.text):
                continue
            out.append((t.address + n * t.stride + f.offset, field_bytes(t, f, text, links)))
    return out


def load_tables(schema, texts):
    """{address: byte} for every byte the files write, and {table: error}."""
    roots, errors = {}, {}
    for t in schema:
        if texts.get(t.name):
            try:
                roots[t.name] = ElementTree.fromstring(texts[t.name])
            except ElementTree.ParseError as e:
                errors[t.name] = str(e)
    links = Links()
    for t in schema:
        offsets = ()
        if t.kind == 'strings' and t.name in roots:
            try:
                offsets = string_offsets_from_file(t, roots[t.name])
            except ValueError as e:
                errors[t.name] = str(e)
        links.add(t, offsets)
    written = {}
    for t in schema:
        if t.name not in roots or t.name in errors or t.engine:
            continue
        try:
            for address, raw in read_table(t, roots[t.name], links):
                for i, b in enumerate(raw):
                    written[address + i] = b
        except (ValueError, KeyError, IndexError) as e:
            errors[t.name] = str(e)
    return written, errors


def read_texts(schema, folder):
    texts = {}
    for t in schema:
        path = os.path.join(folder, t.name + '.xml')
        if os.path.exists(path):
            texts[t.name] = open(path, encoding='utf-8').read()
    return texts


# --- Keys and patches (src/launcher/table_dump.h, "Keys" and "Patches") -------

class Keys:
    """KEYS.xml: labels for stock ids and the tables whose rows go by them."""

    def __init__(self, path=None):
        self.sets = []  # (name, {id: label}, [(table, first, per)])
        if path and os.path.exists(path):
            root = ElementTree.parse(path).getroot()
            for s in root.iter('Set'):
                labels = {int(k.get('Id')): k.get('Label', '') for k in s.iter('Key')}
                rows = [(r.get('Table'), int(r.get('First', '0')), int(r.get('Per', '1'))) for r in s.iter('Rows')]
                self.sets.append((s.get('Name'), labels, rows))

    def row_label(self, table, row):
        for _, labels, rows in self.sets:
            for name, first, per in rows:
                if name != table or row < first or per == 0:
                    continue
                key, k = divmod(row - first, per)
                label = labels.get(key)
                if label is None:
                    return ''
                return label if per == 1 else f'{label} ({k})'
        return ''


def read_keys(path):
    return Keys(path)


def same_value(t, f, stock, edited):
    """Whether a field's two texts hold the same value; ValueError when `edited` doesn't read."""
    if stock == edited:
        return True
    if f.type == 'ptr':
        x, y = stock.split(), edited.split()
        if len(y) != f.count:
            raise ValueError(f'{f.name}: {len(y)} values, the schema {f.count}')
        if len(x) != len(y):
            return False
        for a, b in zip(x, y):
            if a == b:
                continue
            try:
                if parse_value(a, f) != parse_value(b, f):
                    return False
            except ValueError:
                return False
        return True
    after = field_bytes(t, f, edited, None)
    try:
        return field_bytes(t, f, stock, None) == after
    except ValueError:
        return False


def raw_of(root):
    return bytes.fromhex(''.join(''.join((b.text or '').split()) for b in root.iter('Bytes')))


def patch_text(t, lines):
    if not lines:
        return ''
    return '\n'.join(['<?xml version="1.0" encoding="utf-8"?>', f'<Table Name={quoteattr(t.name)} Mode="patch">']
                     + lines + ['</Table>']) + '\n'


def diff_table(t, stock, edited, keys=None):
    """The patch that turns `stock` (a dumped file's text) into `edited`, or '' when nothing changed
    (the launcher's DiffTable). ValueError when `edited` doesn't fit the table."""
    a, b = ElementTree.fromstring(stock.encode('utf-8')), ElementTree.fromstring(edited.encode('utf-8'))
    if b.get('Name') != t.name:
        raise ValueError(f'not the table {t.name}')
    if b.get('Mode') is not None:
        raise ValueError(f'a patch (Mode="{b.get("Mode")}"), not a dumped file')
    by_name = {f.name: f for f in t.fields}
    lines = []
    if t.kind == 'constants':
        before = {c.get('Name'): c.get('Value', '') for c in a.iter('Constant')}
        for c in b.iter('Constant'):
            f = by_name.get(c.get('Name'))
            if f is None:
                raise ValueError(f'no constant {c.get("Name")} in the schema')
            value = c.get('Value')
            try:
                if value is not None and not same_value(t, f, before.get(f.name, ''), value):
                    lines.append(f'  <Constant Name={quoteattr(f.name)} Value={quoteattr(value)} />')
            except ValueError as e:
                raise ValueError(f'constant {e}')
    elif t.kind == 'strings':
        string_offsets_from_file(t, b)
        x, y = list(a.iter('String')), list(b.iter('String'))
        if len(y) < len(x):
            raise ValueError(f'{len(y)} strings, the stock file {len(x)} (a patch can\'t remove strings: empty them '
                             'instead)')
        utf16 = t.encoding == 'utf16'
        for i, s in enumerate(y):
            value = s.get('Value', '')
            if i >= len(x) or text_bytes(x[i].get('Value', ''), utf16, t.little) != text_bytes(value, utf16, t.little):
                lines.append(f'  <String Index="{i}" Value={quoteattr(value)} />')
    elif not t.typed:
        try:
            x, y = raw_of(a), raw_of(b)
        except ValueError:
            x = y = b''
        if len(x) != t.size or len(y) != t.size:
            raise ValueError(f'the <Bytes> lines don\'t read as {t.size} bytes')
        at = 0
        while at < t.size:
            if x[at] == y[at]:
                at += 1
                continue
            end, last = at + 1, at + 1
            while end < t.size and end < last + 8:
                if x[end] != y[end]:
                    last = end + 1
                end += 1
            lines.append(f'  <Bytes Offset="{at}">{y[at:last].hex().upper()}</Bytes>')
            at = last
    else:
        x, y = list(a.iter('Row')), list(b.iter('Row'))
        if len(x) < t.count or len(y) < len(x) or (not t.grow and len(y) != t.count):
            raise ValueError(f'has {len(y)} rows, the schema {t.count}')
        uses = {}
        if t.key:
            for r in x:
                k = r.get(t.key, '')
                uses[k] = uses.get(k, 0) + 1
        for row, (before, after) in enumerate(zip(x, y)):
            changed = []
            for name, value in after.attrib.items():
                if name == 'From':
                    continue
                f = by_name.get(name)
                if f is None:
                    raise ValueError(f'row {row}: no field {name} in the schema')
                try:
                    if not same_value(t, f, before.get(name, ''), value):
                        changed.append((name, value))
                except ValueError as e:
                    raise ValueError(f'row {row}, {e}')
            if not changed:
                continue
            key = before.get(t.key) if t.key else None
            ident = ('Key', key) if key is not None and uses.get(key) == 1 else ('Index', str(row))
            attrs = ''.join(f' {n}={quoteattr(v)}' for n, v in [ident] + changed)
            lines.append(f'  <Row{attrs} />' + label_comment(t, row, keys))
        # A growable table's rows past the stock file's: added rows, every field given.
        for row in range(len(x), len(y)):
            for name in y[row].attrib:
                if name != 'From' and name not in by_name:
                    raise ValueError(f'row {row}: no field {name} in the schema')
            attrs = ''.join(f' {n}={quoteattr(v)}' for n, v in [('Index', str(row)), ('Add', 'true')]
                            + list(y[row].attrib.items()))
            lines.append(f'  <Row{attrs} />')
    return patch_text(t, lines)


def apply_patch(t, stock, patch, keys=None):
    """The whole file: `stock` with the patch's values (the launcher's ApplyTablePatch)."""
    a, p = ElementTree.fromstring(stock.encode('utf-8')), ElementTree.fromstring(patch.encode('utf-8'))
    if p.get('Name') != t.name or p.get('Mode') != 'patch':
        raise ValueError(f'not a patch of the table {t.name}')
    if a.get('Name') != t.name:
        raise ValueError(f'the stock file isn\'t the table {t.name}')
    head = '<Table' + ''.join(f' {n}={quoteattr(v)}' for n, v in a.attrib.items()) + '>'
    lines = []
    if t.kind == 'constants':
        constants = [dict(c.attrib) for c in a.iter('Constant')]
        for c in p.iter('Constant'):
            target = next((x for x in constants if x.get('Name') == c.get('Name')), None)
            if target is None:
                raise ValueError(f'no constant {c.get("Name")} in the stock file')
            if 'Value' in target:
                target['Value'] = c.get('Value', '')
        for c in constants:
            lines.append('  <Constant' + ''.join(f' {n}={quoteattr(v)}' for n, v in c.items()) + ' />')
    elif t.kind == 'strings':
        strings = [s.get('Value', '') for s in a.iter('String')]
        for s in p.iter('String'):
            i = int(s.get('Index', ''))
            if i > len(strings):
                raise ValueError(f'string {i} is past the end ({len(strings)})')
            if i == len(strings):
                strings.append('')
            strings[i] = s.get('Value', '')
        lines = [f'  <String Value={quoteattr(s)} />' for s in strings]
    elif not t.typed:
        raw = bytearray(raw_of(a))
        for b in p.iter('Bytes'):
            at, run = int(b.get('Offset', '')), bytes.fromhex(''.join((b.text or '').split()))
            if at + len(run) > len(raw):
                raise ValueError(f'the <Bytes> at {at} run past the table')
            raw[at:at + len(run)] = run
        lines = [f'  <Bytes>{raw[at:at + 32].hex().upper()}</Bytes>' for at in range(0, t.size, 32)]
    else:
        rows = [dict(r.attrib) for r in a.iter('Row')]
        if len(rows) < t.count or (not t.grow and len(rows) != t.count):
            raise ValueError(f'the stock file has {len(rows)} rows, the schema {t.count}')
        names = {f.name for f in t.fields}
        for r in p.iter('Row'):
            index, add, source = r.get('Index'), r.get('Add') == 'true', r.get('From')
            appends = int(index) == len(rows) if index is not None else add
            if appends or (index is not None and int(index) > len(rows) and t.grow):
                # An added row (growable tables only, in order): a copy of its From row first.
                if not t.grow:
                    raise ValueError(f'no row {len(rows)}: rows can be added only to a growable table')
                if not appends:
                    raise ValueError(f'row {index}: rows are added in order (the next is {len(rows)})')
                src = int(source) if source is not None else t.fallback
                if not 0 <= src < len(rows):
                    raise ValueError(f'row {len(rows)}: From="{source}" isn\'t a row of the table')
                rows.append({'From': str(src), **{n: v for n, v in rows[src].items() if n != 'From'}})
                row = len(rows) - 1
            elif add and index is not None and int(index) < t.count:
                raise ValueError(f'row {index} is a stock row (Add is for rows past {t.count - 1})')
            elif source is not None:
                raise ValueError('From is for an added row')
            elif index is not None:
                row = int(index)
            elif r.get('Key') is not None and t.key:
                hits = [i for i, x in enumerate(rows) if x.get(t.key) == r.get('Key')]
                if len(hits) > 1:
                    raise ValueError(f'two rows have the key {r.get("Key")}')
                row = hits[0] if hits else len(rows)
            else:
                row = len(rows)
            if not 0 <= row < len(rows):
                raise ValueError(f'a row the table doesn\'t have ({dict(r.attrib)})')
            for n, v in r.attrib.items():
                if n in ('Index', 'Key', 'Add', 'From'):
                    continue
                if n not in names:
                    raise ValueError(f'row {row}: no field {n} in the schema')
                rows[row][n] = v
        for row, r in enumerate(rows):
            lines.append('  <Row' + ''.join(f' {n}={quoteattr(v)}' for n, v in r.items()) + ' />' +
                         label_comment(t, row, keys))
    out = '\n'.join(['<?xml version="1.0" encoding="utf-8"?>', head] + lines + ['</Table>']) + '\n'
    if t.kind == 'strings':
        string_offsets_from_file(t, ElementTree.fromstring(out.encode('utf-8')))
    return out


def diff_folder(schema, keys, stock_texts, edited, out):
    """Each table file in `edited` against its stock text: the patches written to `out`. (written, unchanged,
    skipped)."""
    by_name = {t.name: t for t in schema}
    written, unchanged, skipped = [], [], []
    for name in sorted(os.listdir(edited)):
        path = os.path.join(edited, name)
        stem, ext = os.path.splitext(name)
        if not os.path.isfile(path) or ext != '.xml':
            continue
        t = by_name.get(stem)
        if t is None or stem not in stock_texts:
            skipped.append(name)
            continue
        text = open(path, encoding='utf-8').read()
        try:
            patch = diff_table(t, stock_texts[stem], text, keys)
            if patch:
                # The round trip: the patch over the stock file holds the edited values.
                if diff_table(t, apply_patch(t, stock_texts[stem], patch, keys), text, keys):
                    raise ValueError('the patch doesn\'t give the edited values back')
        except (ValueError, ElementTree.ParseError) as e:
            raise SystemExit(f'{path}: {e}')
        if not patch:
            unchanged.append(stem)
            continue
        os.makedirs(out, exist_ok=True)
        with open(os.path.join(out, stem + '.xml'), 'w', encoding='utf-8', newline='\n') as f:
            f.write(patch)
        written.append(stem)
    return written, unchanged, skipped


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('command', choices=('dump', 'check', 'diff'))
    parser.add_argument('--image', help='an image map (ASSETS/IMAGE/SBX.image)')
    parser.add_argument('--schema', default=os.path.join('data', 'TABLES.xml'))
    parser.add_argument('--keys', help='KEYS.xml (default: beside the schema)')
    parser.add_argument('--out', help='dump: the folder for the files; diff: the folder for the patches')
    parser.add_argument('--tables', help='check: the folder of dumped files')
    parser.add_argument('--stock', help='diff: the stock dump (else made from --image)')
    parser.add_argument('--edited', help='diff: the edited table files')
    parser.add_argument('--only', help='comma-separated table names')
    args = parser.parse_args()
    schema = read_schema(args.schema)
    keys = read_keys(args.keys or os.path.join(os.path.dirname(args.schema), 'KEYS.xml'))
    only = set(args.only.split(',')) if args.only else None
    if args.command != 'diff' or not args.stock:
        if not args.image:
            sys.exit(f'{args.command} needs --image')
        img = image_data.read_image_map(args.image)
    if args.command == 'diff':
        if not args.edited or not args.out:
            sys.exit('diff needs --edited and --out')
        if args.stock:
            stock = read_texts(schema, args.stock)
        else:
            links = links_from_image(schema, img)
            stock = {t.name: write_table(t, img, links, keys) for t in schema if t.address}
        written, unchanged, skipped = diff_folder(schema, keys, stock, args.edited, args.out)
        for name in skipped:
            print(f'  skipped (not a table): {name}')
        for name in written:
            print(f'  patch: {name}.xml')
        print(f'{len(written)} tables changed, {len(unchanged)} unchanged; patches in {args.out}')
        return 0
    if args.command == 'dump':
        if not args.out:
            sys.exit('dump needs --out')
        os.makedirs(args.out, exist_ok=True)
        links = links_from_image(schema, img)
        for t in schema:
            if t.address and (only is None or t.name in only):
                with open(os.path.join(args.out, t.name + '.xml'), 'w', encoding='utf-8', newline='\n') as f:
                    f.write(write_table(t, img, links, keys))
        print(f'{len(schema)} tables written to {args.out}')
        return 0
    if not args.tables:
        sys.exit('check needs --tables')
    texts = read_texts(schema, args.tables)
    written, errors = load_tables(schema, texts)
    bad = 0
    engine = sum(1 for t in schema if t.engine)
    for t in schema:
        if (only is not None and t.name not in only) or t.engine:
            continue
        if t.name not in texts:
            print(f'{t.name}: no file')
            bad += 1
            continue
        if t.name in errors:
            print(f'{t.name}: {errors[t.name]}')
            bad += 1
            continue
        differ = sum(1 for a, n in t.written_spans() for x in range(a, a + n)
                     if written.get(x) != img.byte(x))
        if differ:
            print(f'{t.name}: {differ} bytes differ from the image')
            bad += 1
    print(f'{len(schema) - engine - bad} of {len(schema) - engine} tables read back byte for byte'
          f' ({engine} engine tables not in the image)')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
