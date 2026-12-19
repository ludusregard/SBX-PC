"""Checks native ports for calls that pass fewer arguments than the original.

    python tools/derex/check_passthrough.py [--out FILE]

Run from sbx_pc/. For each recompiled function sub_X, every call it makes (bl to sub_T, or bctrl
through vtable slot S) is listed with the argument registers (r3-r10, f1-f8) that hold a value
there: written since the previous call, or one of sub_X's own inputs not yet overwritten (passed
through; an input is a register sub_X reads first, or one its original callers set before calling
it). For a direct call only the registers sub_T reads count.

Then each native port of sub_X (its REX_FUNC adapter, and any function whose comment names sub_X)
is searched for the same call: g.Call(sub_T, ...), Call(g, sub_T, ...), g.CallVirtual(obj, S, ...),
a register-passing wrapper F(g) of sub_T (a function taking only the Guest whose declaration names
sub_T), or sub_T(ctx, base). A native call passes its explicit arguments in r3 onward plus any
ctx register set since the previous call. Calls passing fewer registers than the original are
listed: `set` = the original wrote the missing register for this call (likely a real argument),
`through` = the original passed its own input through untouched.

Branches aren't followed (the code's order is used), so a register set on one path counts as set.
"""

import argparse
import glob
import os
import re
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_constants import strip_comments  # noqa: E402

INT_ARGS = [f'r{i}' for i in range(3, 11)]
FLOAT_ARGS = [f'f{i}' for i in range(1, 9)]
ARGS = INT_ARGS + FLOAT_ARGS
VOLATILE = set(ARGS) | {'r0', 'r11', 'r12', 'f0'} | {f'f{i}' for i in range(9, 14)}

RX_DEFINE = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-F]{8})\)')
RX_REG = re.compile(r'ctx\.([rf]\d+)\.')
RX_WRITE = re.compile(r'^\s*ctx\.([rf]\d+)\.\w+\s*=[^=]')
RX_SPILL = re.compile(r'^\s*REX_STORE_U64\(ctx\.r1\.u32 \+ \d+, ctx\.r(\d+)\.u64\);')
RX_CALL = re.compile(r'^\s*(?:__imp__)?(sub_[0-9A-F]{8})\(ctx, base\)')
RX_SLOT_LOAD = re.compile(r'^\s*ctx\.(r\d+)\.u64 = REX_LOAD_U32\(ctx\.(r\d+)\.u32 \+ (\d+)\);')
RX_MTCTR = re.compile(r'^\s*ctx\.ctr\.u64 = ctx\.(r\d+)\.u64;')
RX_ICALL = re.compile(r'REX_CALL_INDIRECT_FUNC\(ctx\.ctr\.u32\)')


def parse_original(gen_dir):
    """sub_X -> list of events: ('r', reg) read, ('w', reg) write, ('call', T), ('icall', slot)."""
    events = {}
    for path in sorted(glob.glob(os.path.join(gen_dir, 'sbx_recomp.*.cpp'))):
        cur = None
        slot_of = {}
        ctr_slot = None
        ctr_regs = set()
        base_of = {}
        for line in open(path, encoding='utf-8', errors='replace'):
            m = RX_DEFINE.match(line)
            if m:
                cur = events.setdefault(m.group(1), [])
                slot_of, ctr_slot, ctr_regs, base_of = {}, None, set(), {}
                continue
            if cur is None or line.lstrip().startswith('//'):
                continue
            m = RX_CALL.match(line)
            if m:
                cur.append(('call', m.group(1)))
                continue
            if RX_ICALL.search(line):
                cur.append(('icall', (ctr_slot, frozenset(ctr_regs))))
                continue
            m = RX_MTCTR.match(line)
            if m:
                ctr_slot = slot_of.get(m.group(1))
                ctr_regs = {m.group(1)}
                b = base_of.get(m.group(1))
                while b and b not in ctr_regs:
                    ctr_regs.add(b)
                    b = base_of.get(b)
                continue
            m = RX_SPILL.match(line)
            if m:
                cur.append(('s', 'r' + m.group(1)))  # a spill: not an input, but a use
                continue
            write = RX_WRITE.match(line)
            rhs = line[write.end() - 1:] if write else line
            for r in RX_REG.findall(rhs):
                if r in ARGS:
                    cur.append(('r', r))
            if write:
                reg = write.group(1)
                if reg in ARGS:
                    cur.append(('w', reg))
                m = RX_SLOT_LOAD.match(line)
                if m:
                    base_of[reg] = m.group(2)
                else:
                    base_of.pop(reg, None)
                if m and int(m.group(3)) % 4 == 0 and int(m.group(3)) < 4096:
                    slot_of[reg] = int(m.group(3)) // 4
                else:
                    slot_of.pop(reg, None)
    return events


def inputs_of(name, events, memo, active):
    if name in memo:
        return memo[name]
    if name in active or name not in events:
        return set()
    active.add(name)
    written, read = set(), set()
    for kind, what in events[name]:
        if kind == 'w':
            written.add(what)
        elif kind == 'r':
            if what not in written:
                read.add(what)
        elif kind == 's':
            pass
        elif kind == 'call':
            read |= {r for r in inputs_of(what, events, memo, active) if r not in written}
            written |= set(ARGS)
        else:
            written |= set(ARGS)
    active.discard(name)
    memo[name] = read
    return read


def call_sites(name, events, inputs, caller_set):
    """[(kind, target, {reg: 'set'|'through'})] for each call in sub_X, in order."""
    own = inputs.get(name, set()) | caller_set.get(name, set())
    written_ever, recent, read_ever = set(), set(), set()
    sites = []
    for kind, what in events[name]:
        if kind == 'w':
            written_ever.add(what)
            recent.add(what)
        elif kind in ('r', 's'):
            read_ever.add(what)
            # A value read again before the call was a temporary (a store's value, an
            # address); an argument is written last and left for the callee.
            recent.discard(what)
        elif kind in ('call', 'icall'):
            held = {r: 'set' for r in recent}
            # Passed through: an input the function neither changed nor used itself (one it
            # copied or read was its own argument, not the callee's).
            for r in own:
                if r not in written_ever and r not in read_ever:
                    held.setdefault(r, 'through')
            if kind == 'call':
                wanted = inputs.get(what, set())
                held = {r: v for r, v in held.items() if r in wanted}
            else:
                what, chain = what
                held.pop('r3', None)  # the object
                for r in chain:
                    if held.get(r) == 'set':
                        held.pop(r)
            sites.append((kind, what, held))
            written_ever |= set(ARGS)
            recent = set()
    return sites


def callers_set(events, every=False):
    """sub_T -> registers some (every, with `every`) original caller wrote just before calling it."""
    out = {} if every else defaultdict(set)
    for name, evs in events.items():
        recent = set()
        for kind, what in evs:
            if kind == 'w':
                recent.add(what)
            elif kind == 'call':
                if every:
                    out[what] = (out[what] & recent) if what in out else (recent & set(ARGS))
                else:
                    out[what] |= recent & set(ARGS)
                recent = set()
            elif kind == 'icall':
                recent = set()
    return out


# --- The native side ---

RX_SUB = re.compile(r'sub_[0-9A-F]{8}')
RX_ADAPTER = re.compile(r'(?:REX|GUEST)_FUNC\((sub_[0-9A-F]{8})\)\s*\{')
RX_DEF_HEAD = re.compile(r'^(?:[\w:<>,*&~\s]+?)\b(\w+)\s*\(([^;{}]*)\)\s*(?:const\s*)?(?:noexcept\s*)?\{',
                         re.M)
RX_NATIVE = re.compile(
    r'(?:\bg\.Call|\bCall\(\s*g\s*,)\s*\(?\s*(?:__imp__)?(sub_[0-9A-F]{8})\b'
    r'|\.CallVirtual\(|(?:^|[^\w.])(?:__imp__)?(sub_[0-9A-F]{8})\(ctx, base\)'
    r'|\b(\w+)\((?:g|guest)\)')
RX_CTX_SET = re.compile(r'\bctx\.([rf]\d+)\.\w+\s*=[^=]')
KEYWORDS = {'if', 'for', 'while', 'switch', 'return', 'sizeof', 'catch'}


# Reviewed rows (native function, original or callee, call): not a missing argument.
REVIEWED = {
    ('RunEffect', 'sub_820A84C8', 'slot 5'): 'slots 3-7 are called in a loop with the camera (r4)',
    ('LightSpriteUpdate', 'sub_8211EA80', 'slot 3'): 'r10 a field read for the test; Reset reads r3 only',
    ('sub_822B8AF8', 'sub_822B8AF8', 'slot 1'): 'r10 the string compare\'s cursor',
    ('BootNextMode', '', 'sub_820A4630'): 'a tail call through the movie player (r3 only)',
    ('UpdateSignInWatch', '', 'sub_8258D630'): 'wcscmp sets r10 on its first branch',
    ('sub_820D8DD8', 'sub_820D8DD8', 'sub_820D8DD8'): 'the original, on another path of the same adapter',
    ('DrawPackets_IndexedDraw', '', 'sub_825A3ED0'): 'the original, on another path of the same hook',
    ('PerFrameLogic_RedrawMenuUiMovies', '', 'sub_8217DD48'): 'r3-r5 set from the recorded call',
    ('CallFloat', '', 'FloatResult'): 'reads the previous call\'s float result',
    ('CallF', '', 'FloatResult'): 'reads the previous call\'s float result',
    ('Sin', '', 'FloatResult'): 'reads the previous call\'s float result',
    ('Cos', '', 'FloatResult'): 'reads the previous call\'s float result',
    ('DamperFactor', '', 'FloatResult'): 'reads the previous call\'s float result',
    ('PerformanceFrequency', '', 'PerformanceFrequency'): 'the kernel call\'s own result',
    ('PostJob', 'sub_82095F10', 'slot 1'): 'r9/r10 left over; the job gets owner and wait (r4, r5)',
    ('FrameDriverAddListener', 'sub_820931E0', 'slot 2'): 'Clone takes no argument',
    ('RecordFadeScissor', 'sub_8209CF88', 'slot 8'): 'a getter; the registers are left over',
    ('PlayerState', 'sub_820A4678', 'slot 6'): 'GetState takes no argument',
    ('MoviesState', 'sub_820A4678', 'slot 6'): 'GetState takes no argument',
    ('AddTalkers', 'sub_8214DFA8', 'slot 10'): 'RegisterRemoteTalker gets r4-r7; r10 left over',
    ('SubmitVoice', 'sub_8214E2B0', 'slot 21'): 'SubmitIncomingChatData gets r4-r6; r7-r9 left over',
    ('OverlayViewModelPoint', 'sub_821268E0', 'slot 12'): 'r4/r5 passed; r9 left over',
}


def balanced(text, start):
    """Index just past the bracket group that opens at text[start]."""
    depth = 0
    for i in range(start, len(text)):
        if text[i] in '([{':
            depth += 1
        elif text[i] in ')]}':
            depth -= 1
            if depth == 0:
                return i + 1
    return len(text)


def split_args(text):
    """Top-level arguments of the call text '(...)'."""
    inner = text[1:-1]
    out, depth, cur = [], 0, ''
    for ch in inner:
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur)
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur)
    return [a.strip() for a in out]


def native_functions(src_dir):
    """[(rel, name, line, subs named, body_text, body_offset, raw)] for every function body."""
    out = []
    for path in sorted(glob.glob(os.path.join(src_dir, '**', '*.*'), recursive=True)):
        rel = os.path.relpath(path, os.path.dirname(src_dir)).replace('\\', '/')
        if not rel.endswith(('.cpp', '.h')) or rel.startswith('src/launcher/'):
            continue
        raw = open(path, encoding='utf-8', errors='replace').read()
        text = strip_comments(raw)
        raw_lines = raw.split('\n')
        heads = []
        for m in RX_ADAPTER.finditer(text):
            heads.append((m.end() - 1, m.group(1), [m.group(1)]))
        for m in RX_DEF_HEAD.finditer(text):
            if m.group(1) in KEYWORDS or m.group(1) in ('REX_FUNC', 'GUEST_FUNC'):
                continue
            heads.append((m.end() - 1, m.group(1), None))
        for brace, name, subs in heads:
            line = text.count('\n', 0, brace)
            if subs is None:
                # The comment block above the definition, and the definition's own lines.
                first = text.rfind('\n', 0, text.rfind(name + '(', 0, brace)) + 1
                k = text.count('\n', 0, first)
                block = [raw_lines[j] for j in range(k, line + 1)]
                j = k - 1
                while j >= 0 and raw_lines[j].lstrip().startswith(('//', 'template')):
                    block.append(raw_lines[j])
                    j -= 1
                subs = RX_SUB.findall('\n'.join(block))
            end = balanced(text, brace)
            out.append((rel, name, line + 1, subs, text[brace:end], brace, text))
    return out


RX_CTX_USE = re.compile(r'\bctx\.([rf]\d+)\.\w+(\s*=[^=])?')


def register_needs(functions):
    """F -> argument registers a function taking only the Guest reads before writing them: its
    callers' registers, which they must set."""
    out = {}
    for rel, name, line, subs, body, off, text in functions:
        head = text[text.rfind('\n', 0, text.rfind(name + '(', 0, off)) + 1:off]
        if name.startswith('sub_') or not re.search(r'\(\s*(?:guest::|game::)?Guest&\s*\w*\s*\)', head):
            continue
        written, read = set(), set()
        for m in RX_CTX_USE.finditer(body):
            reg = m.group(1)
            if reg not in ARGS:
                continue
            if m.group(2):
                written.add(reg)
            elif reg not in written:
                read.add(reg)
        if read:
            out[name] = read
    return out


def wrappers(src_dir, functions):
    """F -> sub_T for functions taking only the Guest that pass registers to sub_T."""
    out = {}
    decl = re.compile(r'\b(\w+)\(\s*(?:guest::|game::)?Guest&\s*\w*\s*\)\s*;?\s*(?://\s*(sub_[0-9A-F]{8}))?')
    for path in sorted(glob.glob(os.path.join(src_dir, '**', '*.h'), recursive=True)) + \
            sorted(glob.glob(os.path.join(src_dir, '**', '*.cpp'), recursive=True)):
        for ln in open(path, encoding='utf-8', errors='replace'):
            m = decl.search(ln)
            if m and m.group(2):
                out[m.group(1)] = m.group(2)
    # Bodies that are one register-passing call: void F(Guest& g) { g.Call(sub_T); } or sub_T(ctx, base)
    for rel, name, line, subs, body, off, text in functions:
        head = text[text.rfind('\n', 0, off):off]
        if not re.search(r'\(\s*(?:guest::|game::)?Guest&\s*\w*\s*\)', head):
            continue
        calls = re.findall(r'(?:g\.Call\(\s*(sub_[0-9A-F]{8})\s*\)|(sub_[0-9A-F]{8})\(g\.ctx, g\.base\)'
                           r'|(sub_[0-9A-F]{8})\(ctx, base\))', body)
        if len(calls) == 1:
            out.setdefault(name, next(c for c in calls[0] if c))
    return out


SLOT_NAMES = {}


def slot_constants(src_dir):
    """Bare constant name -> value, for names with one value across src/ (vtable slot names)."""
    values = defaultdict(set)
    rx = re.compile(r'\b(k\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)u?\s*[,;}]')
    scope = re.compile(r'\b(?:struct|class|enum(?:\s+class)?|namespace)\s+(\w+)[^{;()]*\{')
    for path in glob.glob(os.path.join(src_dir, '**', '*.*'), recursive=True):
        if path.endswith(('.h', '.cpp')):
            text = strip_comments(open(path, encoding='utf-8', errors='replace').read())
            for name, value in rx.findall(text):
                values[name].add(int(value, 0))
            for m in scope.finditer(text):
                block = text[m.end() - 1:balanced(text, m.end() - 1)]
                for name, value in rx.findall(block):
                    values[m.group(1) + '::' + name].add(int(value, 0))
    return {k: next(iter(v)) for k, v in values.items() if len(v) == 1}


def slot_value(arg, local=None):
    arg = arg.strip()
    try:
        return int(arg, 0)
    except ValueError:
        pass
    parts = arg.split('::')
    if local and parts[-1] in local:
        return local[parts[-1]]
    if len(parts) >= 2 and '::'.join(parts[-2:]) in SLOT_NAMES:
        return SLOT_NAMES['::'.join(parts[-2:])]
    return SLOT_NAMES.get(parts[-1])


def native_calls(body, wrapper_of):
    """[(kind, target, passed regs, offset)] in order."""
    out = []
    last = 0
    local = {n: int(v, 0) for n, v in
             re.findall(r'\bconstexpr\s+\w+\s+(k\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)u?\s*;', body)}
    for m in RX_NATIVE.finditer(body):
        start = m.start()
        sets = {r for r in RX_CTX_SET.findall(body[last:start])}
        if m.group(1):
            p = body.find('(', m.start())
            end = balanced(body, p)
            n = len(split_args(body[p:end])) - 1
            out.append(('call', m.group(1), set(INT_ARGS[:n]) | sets, start))
            last = end
        elif m.group(0).startswith('.CallVirtual'):
            p = m.end() - 1
            end = balanced(body, p)
            args = split_args(body[p:end])
            slot = slot_value(args[1], local) if len(args) > 1 else None
            n = len(args) - 1  # object + the rest, minus the slot
            out.append(('icall', slot, set(INT_ARGS[:n]) | sets, start))
            last = end
        elif m.group(2):
            out.append(('call', m.group(2), sets, start))
            last = m.end()
        elif m.group(3) in wrapper_of:
            out.append(('call', wrapper_of[m.group(3)], sets, start))
            last = m.end()
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--out', help='report file (default: stdout)')
    args = parser.parse_args()
    root = os.getcwd()
    events = parse_original(os.path.join(root, 'generated', 'default'))
    memo = {}
    inputs = {name: inputs_of(name, events, memo, set()) for name in events}
    caller_set = callers_set(events)
    caller_all = callers_set(events, every=True)
    SLOT_NAMES.update(slot_constants(os.path.join(root, 'src')))
    functions = native_functions(os.path.join(root, 'src'))
    wrapper_of = wrappers(os.path.join(root, 'src'), functions)
    needs = register_needs(functions)
    by_sub = defaultdict(list)
    for f in functions:
        for s in set(f[3]):
            by_sub[s].append(f)
    rows = []
    for sub, ports in sorted(by_sub.items()):
        if sub not in events:
            continue
        sites = call_sites(sub, events, inputs, caller_set)
        natives = []
        for rel, name, line, subs, body, off, text in ports:
            # An adapter passes its own inputs on: a REX_FUNC body's ctx registers are live.
            adapter = name == sub
            for kind, target, passed, o in native_calls(body, wrapper_of):
                if adapter:
                    passed = passed | (inputs[sub] | caller_set.get(sub, set()))
                natives.append((kind, target, passed, rel, line + body.count('\n', 0, o), name))
        for kind, target, held in sites:
            if not held or target is None:
                continue
            same = [n for n in natives if n[0] == kind and n[1] == target]
            if not same:
                continue
            best = max(same, key=lambda n: len(set(held) & n[2]))
            missing = sorted(set(held) - best[2], key=ARGS.index)
            if not missing:
                continue
            why = ' '.join(f'{r}({held[r]})' for r in missing)
            level = 'set' if any(held[r] == 'set' for r in missing) else 'through'
            what = target if kind == 'call' else f'slot {target}'
            rows.append((level, best[3], best[4], best[5], sub, what, why))
    # Registers a callee hands on untouched to an indirect call (a callback thunk).
    through = {}
    for name, evs in events.items():
        written = set()
        for kind, what in evs:
            if kind == 'w':
                written.add(what)
            elif kind == 'icall':
                through[name] = caller_all.get(name, set()) - written
                break
            elif kind == 'call':
                break
    # Every direct call anywhere: the callee's inputs against what the call passes.
    for rel, name, line, subs, body, off, text in functions:
        if name.isupper():
            continue  # a macro, not a function
        head = text[text.rfind('\n', 0, text.rfind(name + '(', 0, off)) + 1:off]
        adapter = name in events and subs == [name]
        if adapter:
            own = inputs.get(name, set()) | caller_set.get(name, set())
        elif re.search(r'PPCContext&|\(\s*(?:guest::|game::)?Guest&\s*\w*\s*\)', head):
            own = set(ARGS)  # a hook or a register-passing wrapper: its caller's registers
        else:
            own = set()
        first = True
        for m in re.finditer(r'\b(\w+)\((?:g|guest)\)', body):
            if m.group(1) in needs and m.group(1) not in wrapper_of and not own:
                prev = max(body.rfind('(g)', 0, m.start()), body.rfind('g.Call', 0, m.start()),
                           body.rfind('.CallVirtual(', 0, m.start()), 0)
                sets = set(RX_CTX_SET.findall(body[prev:m.start()]))
                missing = sorted(needs[m.group(1)] - sets, key=ARGS.index)
                if missing:
                    rows.append(('register', rel, line + body.count('\n', 0, m.start()), name, '',
                                 m.group(1), ' '.join(missing)))
        for kind, target, passed, o in native_calls(body, wrapper_of):
            if kind != 'call':
                first = False
                continue
            if first:
                passed = passed | own
            first = False
            # Only registers some original caller sets: a register no caller sets is read as
            # whatever was left there on the console too.
            wanted = (inputs.get(target, set()) | through.get(target, set())) & caller_all.get(target, set())
            missing = sorted(wanted - passed, key=ARGS.index)
            if missing:
                rows.append(('direct', rel, line + body.count('\n', 0, o), name, name if adapter else '',
                             target, ' '.join(missing)))
    rows = sorted(set(rows), key=lambda r: (['set', 'direct', 'register', 'through'].index(r[0]), r[1], r[2]))
    out = open(args.out, 'w', newline='\n') if args.out else sys.stdout
    open_rows = [r for r in rows if (r[3], r[4], r[5]) not in REVIEWED]
    out.write(f'# {len(rows)} native calls passing fewer registers than the original, '
              f'{len(open_rows)} not reviewed\n')
    out.write('level\tfile\tline\tnative\toriginal\tcall\tmissing\treviewed\n')
    for row in rows:
        out.write('\t'.join(str(x) for x in row) + '\t' + REVIEWED.get((row[3], row[4], row[5]), '') + '\n')
    if args.out:
        out.close()


if __name__ == '__main__':
    main()
