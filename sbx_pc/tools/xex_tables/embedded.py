"""Finds tables copied out of the xex into the C++ source: every brace list of
8 or more numbers in src/ is encoded the ways the image could hold it
(big-endian 32-bit ints and floats, 16-bit, bytes) and searched for in the
image's .rdata and .data. Those copies have to come from the launcher's
table dump instead.

  py embedded.py IMAGE
"""
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import xex_image  # noqa: E402

SRC = os.path.join(os.path.dirname(os.path.dirname(HERE)), 'src')
LIST = re.compile(r'\{([^{}]*)\}', re.S)
NUM = re.compile(r'^-?(0x[0-9A-Fa-f]+|\d+\.\d*(?:[eE][-+]?\d+)?|\d+)[uUlLfF]*$')


def encodings(vals):
    out = []
    if all(isinstance(v, int) for v in vals):
        for fmt, lo, hi in (('>I', -2**31, 2**32), ('>H', -2**15, 2**16), ('>B', -128, 256)):
            if all(lo <= v < hi for v in vals):
                out.append((fmt[1], b''.join(struct.pack(fmt, v & ((1 << (8 * struct.calcsize(fmt))) - 1)) for v in vals)))
    out.append(('f', b''.join(struct.pack('>f', float(v)) for v in vals)))
    return out


def main():
    img = xex_image.load(sys.argv[1])
    secs = [s for s in img.sections if s.name in ('.rdata', '.data')]
    blobs = [(s, img.data[s.start - img.base:s.start - img.base + s.size]) for s in secs]
    found = 0
    for root, _, files in os.walk(SRC):
        for f in sorted(files):
            if not f.endswith(('.cpp', '.h')):
                continue
            path = os.path.join(root, f)
            text = re.sub(r'//[^\n]*', '', open(path, encoding='utf-8', errors='replace').read())
            for m in LIST.finditer(text):
                items = [x.strip() for x in m.group(1).split(',') if x.strip()]
                if len(items) < 8 or not all(NUM.match(x) for x in items):
                    continue
                vals = []
                for x in items:
                    x = re.sub(r'[uUlLfF]+$', '', x) if not x.lower().startswith('0x') else re.sub(r'[uUlL]+$', '', x)
                    vals.append(float(x) if ('.' in x and not x.lower().startswith('0x')) else int(x, 0))
                if all(v == 0 for v in vals):
                    continue
                for kind, enc in encodings(vals):
                    hit = next(((s, b.find(enc)) for s, b in blobs if b.find(enc) >= 0), None)
                    if hit:
                        line = text.count('\n', 0, m.start()) + 1
                        print(f'{os.path.relpath(path, SRC)}:{line}\t{len(vals)} x {kind}\t'
                              f'{hit[0].name} 0x{hit[0].start + hit[1]:08X}')
                        found += 1
                        break
    print(f'{found} copies of image data in src/')


if __name__ == '__main__':
    main()
