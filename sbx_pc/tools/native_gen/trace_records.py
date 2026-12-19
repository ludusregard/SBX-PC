"""Traces a straight-line record function (one that fills command list slots)
over its asm, registers tracked as constants or symbols, loops run.

  python trace_records.py ADDR [--image IMG]

Prints, in order, each call (with its argument registers), each store into
a slot a call returned (slot k: the k-th call's result), and each frame word
written. Symbols: argN (the function's arguments), ret(k) (call k's result),
mem(addr) / fmem(addr) (a word or float read from memory), obj(expr+off) (a
word read through a symbol). Reference material for writing the native
version (gen_state_chunks.py turns GraphicsService slot 1's trace into C++
tables)."""
import sys, os, re, struct, subprocess
D = os.path.dirname(os.path.abspath(__file__))

class Sym:
    def __init__(self, kind, *a): self.kind, self.a = kind, a
    def __repr__(self):
        return f'{self.kind}({",".join(hex(x) if isinstance(x, int) else repr(x) for x in self.a)})'
    def __eq__(self, o): return isinstance(o, Sym) and (self.kind, self.a) == (o.kind, o.a)
    def __hash__(self): return hash((self.kind, self.a))

def add(a, b):
    if isinstance(a, int) and isinstance(b, int): return (a + b) & 0xFFFFFFFF
    if isinstance(a, Sym) and a.kind == 'plus' and isinstance(b, int): return Sym('plus', a.a[0], (a.a[1] + b) & 0xFFFFFFFF)
    if isinstance(a, Sym) and isinstance(b, int): return a if b == 0 else Sym('plus', a, b)
    return Sym('add', a, b)

def split(v):
    """(base symbol or None, offset)"""
    if isinstance(v, int): return None, v
    if v.kind == 'plus': return v.a[0], v.a[1]
    return v, 0

def load_image(path):
    return open(path, 'rb').read()

def run(addr, image):
    asm = subprocess.run([sys.executable, os.path.join(D, 'asm.py'), addr], capture_output=True, text=True).stdout
    body = asm.split('DEFINE_REX_FUNC(sub_%s)' % addr.upper(), 1)[1].split('\nDEFINE_REX_FUNC(', 1)[0]
    lines = [l.strip() for l in body.splitlines() if l.strip() and not l.strip().startswith(('}', '{'))]
    labels = {}
    code = []
    for l in lines:
        if l.startswith('loc_'):
            labels[int(l[4:-1], 16)] = len(code)
        else:
            code.append(l)
    def img_word(a):
        o = a - 0x82000000
        return struct.unpack('>I', image[o:o + 4])[0]
    R = {f'r{i}': Sym('arg', i) for i in range(3, 11)}
    R['r1'] = Sym('sp', 0)
    F = {}
    frame = {}
    events = []
    calls = [0]
    cr = {}
    ctr = [None]
    pc = 0
    steps = 0
    def reg(x):
        return R.get(x, Sym('undef', x))
    def store(base, off, size, val):
        b, o = split(add(base, off))
        if b == Sym('sp', 0):
            frame[o] = val
            events.append(('frame', o, size, val))
        else:
            events.append(('store', b, o, size, val))
    def load(base, off):
        a = add(base, off)
        b, o = split(a)
        if b == Sym('sp', 0):
            return frame.get(o, Sym('stack', o))
        if b is None:
            if o < 0x82074000: return img_word(o)
            return Sym('mem', o)
        return Sym('obj', b, o)
    while pc < len(code):
        steps += 1
        if steps > 200000: raise SystemExit('runaway')
        l = code[pc]; pc += 1
        op, _, rest = l.partition(' ')
        args = [x.strip() for x in rest.split(',')] if rest else []
        m = lambda s: re.match(r'(-?\d+)\((r\d+)\)', s).groups()
        if op == 'li': R[args[0]] = int(args[1]) & 0xFFFFFFFF
        elif op == 'lis': R[args[0]] = (int(args[1]) << 16) & 0xFFFFFFFF
        elif op == 'addi': R[args[0]] = add(reg(args[1]), int(args[2]) & 0xFFFFFFFF)
        elif op == 'ori': R[args[0]] = reg(args[1]) | int(args[2]) if isinstance(reg(args[1]), int) else Sym('or', reg(args[1]), int(args[2]))
        elif op == 'mr': R[args[0]] = reg(args[1])
        elif op == 'fmr': F[args[0]] = F.get(args[1], Sym('undef', args[1]))
        elif op == 'stwu':
            o, b = m(args[1]); R['r1'] = Sym('sp', 0)
        elif op in ('stw', 'sth', 'stb'):
            o, b = m(args[1]); store(reg(b), int(o) & 0xFFFFFFFF, {'stw': 4, 'sth': 2, 'stb': 1}[op], reg(args[0]))
        elif op == 'stfs':
            o, b = m(args[1]); store(reg(b), int(o) & 0xFFFFFFFF, 4, ('float', F.get(args[0])))
        elif op == 'lwz':
            o, b = m(args[1]); v = load(reg(b), int(o) & 0xFFFFFFFF)
            if isinstance(v, tuple): v = Sym('floatbits', v[1])
            R[args[0]] = v
        elif op == 'lfs':
            o, b = m(args[1]); a = add(reg(b), int(o) & 0xFFFFFFFF); bb, oo = split(a)
            if bb is None and oo < 0x82074000:
                F[args[0]] = struct.unpack('>f', struct.pack('>I', img_word(oo)))[0]
            elif bb is None:
                F[args[0]] = Sym('fmem', oo)
            else:
                F[args[0]] = Sym('fload', bb, oo)
        elif op == 'mtctr': ctr[0] = reg(args[0])
        elif op == 'bctrl':
            k = calls[0]; calls[0] += 1
            events.append(('vcall', k, ctr[0], {r: reg(r) for r in ('r3', 'r4', 'r5', 'r6', 'r7')}, F.get('f1')))
            R['r3'] = Sym('ret', k)
            for r in ('r0', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11', 'r12'): R[r] = Sym('clobber', r, k)
        elif op == 'bl':
            t = int(args[0], 16); k = calls[0]; calls[0] += 1
            events.append(('call', k, t, {r: reg(r) for r in ('r3', 'r4', 'r5', 'r6', 'r7')}, F.get('f1')))
            R['r3'] = Sym('ret', k)
            for r in ('r0', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11', 'r12'): R[r] = Sym('clobber', r, k)
        elif op in ('cmplwi', 'cmpwi'):
            crf = args[0] if len(args) == 3 else 'cr0'
            a = reg(args[-2]); b = int(args[-1])
            if not isinstance(a, int): raise SystemExit(f'compare of a symbol: {l}')
            cr[crf] = (a, b)
        elif op in ('blt', 'bge', 'bne', 'beq', 'bgt', 'ble'):
            crf = args[0] if len(args) == 2 else 'cr0'
            a, b = cr[crf]
            taken = {'blt': a < b, 'bge': a >= b, 'bne': a != b, 'beq': a == b, 'bgt': a > b, 'ble': a <= b}[op]
            if taken: pc = labels[int(args[-1], 16)]
        elif op == 'addic.':
            R[args[0]] = add(reg(args[1]), int(args[2]) & 0xFFFFFFFF); cr['cr0'] = (R[args[0]], 0)
        elif op == 'blr': break
        else:
            raise SystemExit(f'unknown: {l}')
    return events

if __name__ == '__main__':
    addr = sys.argv[1].upper()
    img = sys.argv[sys.argv.index('--image') + 1] if '--image' in sys.argv else '/tmp/xt/img2'
    for e in run(addr, load_image(img)):
        print(e)
