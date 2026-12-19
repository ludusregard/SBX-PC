"""Writes GraphicsService slot 1's (sub_82096900) default state chunks as
C++ tables, from trace_records.py's trace of its asm.

  python gen_state_chunks.py [--image IMG]

Prints two tables for framework.cpp: kDefaultStateSteps (each command list
slot the function takes, in order, with the words it writes, and its other
steps) and kDefaultStateSubmits (each chunk handed to the render queue with
its key). Reference output: framework.cpp's copy is edited by hand."""
import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trace_records as T

TAKE, OPEN, CLOSE, BYTES = 0x82572638, 0x82572568, 0x825725E8, 0x82572730
SHARED_VS, SHARED_PS = 0x8256F258, 0x8256F280
BIAS = 0x8296DD54
COMMANDS = {1: 'render states', 2: 'sampler states', 3: 'blend controls', 4: 'textures',
            7: 'shader constants', 8: 'vertex shader', 9: 'pixel shader', 10: 'vertex declaration',
            11: 'stream sources', 23: 'render targets', 24: 'depth stencil', 26: 'clear',
            29: 'targets put back', 30: 'viewport', 34: 'targets saved', 35: 'targets restored'}

def word(v):
    if isinstance(v, int): return v
    f = v[1] if isinstance(v, tuple) else v.a[0] if isinstance(v, T.Sym) and v.kind == 'floatbits' else None
    if isinstance(f, float): return struct.unpack('>I', struct.pack('>f', f))[0]
    raise SystemExit(f'not a constant word: {v}')

def main():
    img = sys.argv[sys.argv.index('--image') + 1] if '--image' in sys.argv else '/tmp/xt/img2'
    ev = T.run('82096900', T.load_image(img))
    steps = []      # (kind, data)
    by_ret = {}     # call index -> step index
    chunks = {}     # call index -> chunk number
    submits = []
    for e in ev:
        if e[0] == 'call':
            k, t = e[1], e[2]
            if t == TAKE:
                by_ret[k] = len(steps); steps.append(['slot', {}])
            elif t == BYTES:
                by_ret[k] = len(steps); steps.append(['bytes', {}, e[3]['r4']])
            elif t == OPEN: steps.append(['open'])
            elif t == CLOSE: steps.append(['close'])
            elif t in (SHARED_VS, SHARED_PS):
                by_ret[k] = ('shader', t)
        elif e[0] == 'vcall':
            slot = e[2].a[1] // 4 if isinstance(e[2], T.Sym) and e[2].kind == 'obj' else None
            if e[3]['r3'] == T.Sym('arg', 3) and slot in (5, 6):
                steps.append(['service', slot])
            elif isinstance(e[3]['r4'], T.Sym) and e[3]['r4'].kind == 'ret' and slot == 4:
                submits.append((e[3]['r4'].a[0], e[3]['r5']))
        elif e[0] == 'store' and isinstance(e[1], T.Sym) and e[1].kind == 'ret':
            st = steps[by_ret[e[1].a[0]]]
            st[1][(e[2], e[3])] = e[4]
    out = []
    remaining = [0]
    for index, st in enumerate(steps):
        if st[0] == 'slot':
            w = st[1]
            if set(w) == {(2, 2), (4, 4)} and w[(2, 2)] == 5:
                n = len(set(chunks.values()))
                for k, i in by_ret.items():
                    if i == index: chunks[k] = n
                out.append(f'    Chunk(),  // chunk {n}')
                continue
            if (8, 4) in w and isinstance(w[(8, 4)], T.Sym) and w[(8, 4)].kind == 'floatbits':
                remaining[0] -= 1; out.append(f'    SamplerBias({w[(0, 4)]}),'); continue
            if (0, 4) in w and isinstance(w[(0, 4)], T.Sym) and w[(0, 4)].kind == 'ret':
                sh = by_ret[w[(0, 4)].a[0]]; remaining[0] -= 1
                out.append('    SharedVertexShader(),' if sh[1] == SHARED_VS else '    SharedPixelShader(),'); continue
            words = [None] * 4
            for (o, sz), v in w.items():
                if sz == 4: words[o // 4] = word(v)
                elif sz == 2:
                    i = o // 4; cur = words[i] if words[i] is not None else 0
                    sh = 16 if o % 4 == 0 else 0
                    words[i] = (cur & ~(0xFFFF << sh)) | ((v & 0xFFFF) << sh)
            assert all(isinstance(x, int) or x is None for x in words), w
            if any(sz == 2 for (o, sz) in w) and not all(((o // 4) * 4, 4) in w or sz == 2 for (o, sz) in w):
                raise SystemExit(f'partial halfword slot {w}')
            n = max([i for i, x in enumerate(words) if x is not None], default=-1) + 1
            mask = sum(1 << i for i, x in enumerate(words) if x is not None)
            vals = ', '.join('0' if x is None else (hex(x) if x > 0xFFFF else str(x)) for x in words[:n])
            note = ''
            if remaining[0] > 0:
                remaining[0] -= 1
            elif n == 3 and mask == 7:
                remaining[0] = words[1]
                note = f'  // {COMMANDS.get(words[0], "command " + str(words[0]))}, {words[1]} items'
                if words[0] == 36: note = '  // command 36 (the chunk\'s end)'
            if mask == (1 << n) - 1:
                if not n: remaining[0] -= 1
                out.append(f'    Words({vals}),{note}' if n else '    Empty(),')
            else:
                out.append(f'    Words({{{vals}}}, {mask:#x}),{note}')
        elif st[0] == 'bytes':
            remaining[0] -= 1
            out.append(f'    Block(),  // {st[2]} bytes: ' + ', '.join(f'+{o}={hex(word(v))}' for (o, s), v in sorted(st[1].items())))
        elif st[0] == 'open': out.append('    OpenChunk(),')
        elif st[0] == 'close': out.append('    CloseChunk(),')
        elif st[0] == 'service': out.append('    RecordConstants(),' if st[1] == 5 else '    RecordSamplers(),')
    print('constexpr StateStep kDefaultStateSteps[] = {')
    print('\n'.join(out))
    print('};')
    print('constexpr ChunkSubmit kDefaultStateSubmits[] = {  // {chunk, key}')
    for c, key in submits:
        print(f'    {{{chunks[c]}, {key}}},')
    print('};')

main()
