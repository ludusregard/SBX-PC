"""The image data the game reads, for image_coverage.py and image_constants.py.

    import image_data
    img = image_data.read_image_map('SBX.image')         # the launcher's image map file
    reach = image_data.Reach(img, image_data.read_inventory(path), image_data.function_starts(sbx_pc))

Reach: every byte the game can read. It starts from each table_inventory.tsv row that isn't a
zeroed runtime global (its extent: the bytes to the next address anything names; a vtable's (by kind or
name), its run of code addresses; a TABLES.xml constant's, its size; inside another named table, at
most to its end) and follows the
address words found in what it reached into the image's data, transitively. A word is an address
when it passes address_word():
  - never a word of a named raw or strings table (byte_words): bytes and text;
  - a TABLES.xml ptr field's word (pointer_words), a function's start (`entries`), or a word the
    inventory names itself that looks like an address: always;
  - a known object's start (an inventory address or a schema table's) or a string's (4-aligned, 3
    or more characters after a NUL) with another address-looking word among the 16 around it:
    always;
  - else not among bytes that aren't table words (of the words within 64 bytes, strings left out, 3
    and at least 30% neither zero, a small number, one byte, two small halves, a float of everyday
    size nor an address: a byte stream);
  - a code address: 4-aligned, with 4 address-looking words among the 16 around it;
  - a data address (into .rdata/.data): 4-aligned or a string's start, and a known object's start,
    a string, among 4 address-looking words, or an address more than one word holds whose low byte
    isn't 0.
The checks keep byte streams, text and packed 16-bit values that look like addresses out. A real
address they miss becomes a ptr field in a table, which they then follow.
"""

import bisect
import collections
import csv
import os
import struct

# The game's code (.text): an address word into it is a function or a label.
CODE = (0x82090000, 0x825C1400)
CAP = 0x10000  # longest extent, as table_inventory.py
DATA_SECTIONS = ('.rdata', '.data')


class Section:
    def __init__(self, name, start, size, stored, writable):
        self.name, self.start, self.size, self.stored, self.writable = name, start, size, stored, writable

    @property
    def end(self):
        return self.start + self.size


class ImageMap:
    """SBX.image (src/launcher/image_map.h): the flat image plus the file's layout records."""

    def __init__(self):
        self.base = self.image_size = self.entry = self.stack_size = 0
        self.sections, self.imports, self.fields = [], [], []
        self.data = bytearray()

    def word(self, address):
        return struct.unpack_from('>I', self.data, address - self.base)[0]

    def byte(self, address):
        return self.data[address - self.base]

    def section_of(self, address):
        return next((s for s in self.sections if s.start <= address < s.end), None)

    def data_section_of(self, address):
        s = self.section_of(address)
        return s if s and s.name in DATA_SECTIONS else None


def read_image_map(path):
    raw = open(path, 'rb').read()
    if raw[:8] != b'SBXIMAGE':
        raise SystemExit(f'{path}: not an image map')
    img = ImageMap()
    img.base, img.image_size, img.entry, img.stack_size, sections, imports, fields = \
        struct.unpack_from('<7I', raw, 12)
    img.data = bytearray(img.image_size)
    at = 64
    for _ in range(sections):
        name = raw[at:at + 8].rstrip(b'\0').decode()
        start, size, stored, protect = struct.unpack_from('<4I', raw, at + 8)
        offset = struct.unpack_from('<Q', raw, at + 24)[0]
        img.data[start - img.base:start - img.base + stored] = raw[offset:offset + stored]
        img.sections.append(Section(name, start, size, stored, protect == 2))
        at += 48
    for _ in range(imports):
        library = raw[at:at + 16].rstrip(b'\0').decode()
        slot, thunk, record = struct.unpack_from('<3I', raw, at + 16)
        img.imports.append((library, slot, thunk, record))
        at += 32
    for _ in range(fields):
        key, size = struct.unpack_from('<2I', raw, at)
        img.fields.append((key, bytes(raw[at + 8:at + 8 + size])))
        at += 8 + (size + 3) // 4 * 4
    return img


def read_inventory(path):
    with open(path, encoding='utf-8') as f:
        return list(csv.DictReader(f, delimiter='\t'))


def call_table_entries(sbx_pc):
    """The call table's addresses, from the native code (call_table.py's scan)."""
    import subprocess
    import sys
    out = subprocess.run([sys.executable, os.path.join(sbx_pc, 'tools', 'derex', 'call_table.py'), '--list',
                          '--src', os.path.join(sbx_pc, 'src')], capture_output=True, text=True, check=True)
    return {int(line.split('\t')[0], 16) for line in out.stdout.splitlines() if line.strip()}


def function_starts(sbx_pc):
    """Every function's start: the call table's and the old recompiled code's (generated/, as data)."""
    import check_constants
    _, _, starts = check_constants.load_generated(os.path.join(sbx_pc, 'generated', 'default'))
    return call_table_entries(sbx_pc) | set(starts)


def is_code(v):
    return CODE[0] <= v < CODE[1]


class Reach:
    def __init__(self, img, inventory, entries, pointer_words=(), objects=(), byte_words=(), constants=None,
                 tables=()):
        """`entries`: function starts (call_table_entries, function_starts). `pointer_words`: addresses
        of words known to be addresses (TABLES.xml's ptr fields). `objects`: other known starts of
        image data (the schema's tables). `byte_words`: addresses of words known not to be addresses
        (TABLES.xml's raw and strings tables). `constants`: address -> bytes of TABLES.xml's constants
        (a stray number's or text's size, table_files.constant_sizes). `tables`: (start, end) of
        TABLES.xml's other named tables (table_files.table_ends): an address inside one reads to its end at
        most."""
        self.img, self.entries = img, entries
        self.pointer_words = set(pointer_words)
        self.byte_words = set(byte_words) - self.pointer_words
        self.constants = constants or {}
        self.tables = list(tables)
        self.table_starts = [t[0] for t in self.tables]
        self.data = [s for s in img.sections if s.name in DATA_SECTIONS]
        self.inventory = {int(r['address'], 16): r for r in inventory}
        self.objects = set(self.inventory) | set(objects)
        # Marks: every address the inventory names and every address-looking word's target (as
        # table_inventory.py's extents).
        marks = set(self.inventory)
        self.refs = collections.Counter()
        for s in self.data:
            for a in range(s.start, s.start + s.stored - 3, 4):
                v = img.word(a)
                if self._data_target(v):
                    marks.add(v)
                    self.refs[v] += 1
        self.marks = sorted(marks)
        self._valid = {}
        # address -> (origin key) for every reached byte; origin is the inventory address it came from.
        self.origin = {}
        self.extents = []  # (address, size, origin, how): inventory rows and pointer targets
        self._walk()

    def _data_target(self, v):
        return any(s.start <= v < s.end for s in self.data)

    def looks_like_address(self, v):
        return is_code(v) or self._data_target(v)

    def section_end(self, a):
        s = next(s for s in self.data if s.start <= a < s.end)
        return s.end

    def extent(self, a):
        i = bisect.bisect_right(self.marks, a)
        return min(self.marks[i] if i < len(self.marks) else self.section_end(a), self.section_end(a), a + CAP) - a

    def _neighbors(self, a):
        """Address-looking words within 32 bytes either side of `a` (16 words), `a`'s own included."""
        lo, hi = max(a - 32, self.img.base), min(a + 32, self.img.base + self.img.image_size)
        return sum(1 for x in range(lo, hi, 4) if self.looks_like_address(self.img.word(x)))

    def plausible_word(self, w):
        """Zero, a small number, a float of everyday size or an address: what words in tables are."""
        return (w < 0x10000 or w >= 0xFFFF0000 or self.looks_like_address(w)
                or 0x30000000 <= (w & 0x7FFFFFFF) <= 0x4C000000
                or sum(1 for k in range(0, 32, 8) if w >> k & 0xFF) <= 1     # one byte
                or (w >> 16 < 0x100 and w & 0xFFFF < 0x100))                  # two small halves

    def text_word(self, w):
        """Four bytes of a string: printable or NUL, at least two printable."""
        b = w.to_bytes(4, 'big')
        return all(32 <= x < 127 or x == 0 for x in b) and sum(1 for x in b if x) >= 2

    def _stream(self, a, lo, hi):
        """Among bytes that aren't table words: of the words within 64 bytes of `a` (inside the extent
        lo..hi, strings left out), 3 or more and at least 30% are none of plausible_word()'s."""
        words = [self.img.word(x) for x in range(max(lo, a - 64) + 3 & ~3, min(hi, a + 68) - 3, 4) if x != a]
        words = [w for w in words if not self.text_word(w)]
        odd = sum(1 for w in words if not self.plausible_word(w))
        return odd >= 3 and odd >= 0.3 * len(words)

    def text_start(self, v):
        raw = self.img.data[v - self.img.base:v - self.img.base + 64]
        end = raw.find(b'\0')
        return end >= 1 and all(32 <= b < 127 or b in (9, 10, 13) for b in raw[:end])

    def string_start(self, v):
        """A 4-aligned string of 3 or more characters after a NUL."""
        raw = self.img.data[v - self.img.base:v - self.img.base + 4]
        return v % 4 == 0 and self.img.byte(v - 1) == 0 and self.text_start(v) and all(raw[:3])

    def address_word(self, a, lo=None, hi=None):
        """The word at `a` (4-aligned, in the extent lo..hi) if it's an address, else None. The first
        extent a word is seen in decides."""
        if a in self._valid:
            return self._valid[a]
        v = self.img.word(a)
        ok = False
        if a in self.byte_words:
            pass
        elif a in self.pointer_words:
            ok = self.looks_like_address(v)
        elif (is_code(v) and v in self.entries) or (a in self.inventory and self.looks_like_address(v)):
            ok = v % 4 == 0
        elif self._data_target(v) and (v in self.objects or self.string_start(v)) and self._neighbors(a) >= 2:
            ok = True  # a known object's or a string's start beside another address
        elif self._stream(a, a if lo is None else lo, a + 4 if hi is None else hi):
            pass  # among bytes that aren't words: a byte stream or text
        elif is_code(v):
            ok = v % 4 == 0 and (v in self.entries or self._neighbors(a) >= 4)
        elif self._data_target(v):
            # Structures are 4-aligned; a string can start anywhere after a NUL.
            string = self.text_start(v) and (v % 4 == 0 or self.img.byte(v - 1) == 0)
            ok = (v % 4 == 0 or string) and (v in self.objects or string or self._neighbors(a) >= 4
                                             or (self.refs[v] >= 2 and v & 0xFF != 0))
        self._valid[a] = v if ok else None
        return self._valid[a]

    def vtable_size(self, a, extent):
        """A vtable's bytes: its run of code addresses (what follows isn't read through it)."""
        n = 0
        while n + 4 <= extent and is_code(self.img.word(a + n)):
            n += 4
        return max(n, 4)

    def size_from(self, a):
        """The bytes read from `a`: a constant's size; an inventory row's extent (a vtable's code
        addresses); else the extent."""
        if a in self.constants:
            return min(self.constants[a], self.extent(a))
        r = self.inventory.get(a)
        if r is None:
            n = self.extent(a)
        elif r['kind'] == 'vtable' or any(n.endswith('Vtable') for n in r['names'].split(',')):
            n = self.vtable_size(a, int(r['extent']))
        else:
            n = int(r['extent'])
        i = bisect.bisect_right(self.table_starts, a) - 1
        if i >= 0 and a < self.tables[i][1]:
            n = min(n, self.tables[i][1] - a)
        return n

    def _walk(self):
        todo = []
        for a, r in sorted(self.inventory.items()):
            if r['kind'] != 'zeroed':
                todo.append((a, self.size_from(a), a, 'inventory'))
        seen = set()
        while todo:
            a, n, origin, how = todo.pop()
            if a in seen:
                continue
            seen.add(a)
            self.extents.append((a, n, origin, how))
            for x in range(a, a + n):
                self.origin.setdefault(x, origin)
            for p in range((a + 3) & ~3, a + n - 3, 4):
                v = self.address_word(p, a, a + n)
                if v is not None and not is_code(v) and v not in seen:
                    todo.append((v, self.size_from(v), origin, 'pointer'))
        self.extents.sort()

    def merged_extents(self):
        """The reached extents without overlaps, each kept with the row it's reached from."""
        out = []
        end = 0
        for a, n, origin, how in sorted(self.extents, key=lambda e: (e[0], -e[1])):
            if a + n <= end:
                continue
            if a < end:
                n, a = a + n - end, end
            out.append((a, n, origin, how))
            end = a + n
        return out

    def name_of(self, origin):
        r = self.inventory.get(origin)
        return (r['names'] or f'{origin:08X}') if r else f'{origin:08X}'

    def files_of(self, origin):
        r = self.inventory.get(origin)
        return r['files'] if r else ''
