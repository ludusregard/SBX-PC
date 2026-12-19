"""What still runs recompiled: a static call-target check over the tree.

    python tools/derex/reach.py --image <default.xex.decrypt> [--out DIR]
                                [--off FLAG] [--set NAME=VALUE] [--replaced AREA]

Run from sbx_pc/ after each merge (SBX_IMAGE can stand in for --image). It reads:
  - generated/default/sbx_recomp.*.cpp: each recompiled function's direct calls, kernel imports and
    the addresses it builds (lis + addi/ori, lis + a load's offset); sbx_init.cpp: their addresses.
    Parsed once and cached (--cache, default the temp folder);
  - src/ (not src/launcher/): the overrides (REX_FUNC(sub_X), and the line-start SBX_* macros that
    define them), and what native code names: sub_X, __imp__sub_X (directly or through a macro
    that runs the original of the address it's given) and 0x82xxxxxx literals; comments left out;
  - the image: .rdata and .data words, for code pointers in tables and vtables;
  - tools/derex/areas.tsv (library ranges; below 0x82290000 is game code) and known.tsv (facts the
    code doesn't show: data holding code pointers that nothing calls).

The model:
  - Roots: the image's entry point (the C runtime start-up the kernel runs) and what each native
    source file names. A native file counts as running whole (file granularity).
  - A name inside `if (<one setting test>) {...}` that is false with the settings (each
    SBX_SETTING_BOOL's default, --set, --off; a file's On()/NativeX() helper is its --native_
    flag) is skipped: listed in skipped.tsv. So are the flag-off fallbacks (`if (!On())`).
  - Markers (in a comment) for what the code doesn't show:
      `reach: unused with S1, S2 (only from sub_X, __imp__sub_Y)`: the names in its scope are
        used only with one of the settings S1, S2 off: skipped when all of them are true (listed in
        skipped.tsv, originals as 'unused (marker)'). Its scope: its line (on a line of its own,
        the next line of code); the block that line opens (a function, a namespace); in a #define
        (as /* */), the macro's original call at each use.
        `only from`, optional, names the functions whose call is the only way that code runs:
        sub_X called at all, or __imp__sub_Y (Y's original run). A block opened by REX_FUNC(sub_X)
        adds sub_X. If one of them is still reached the marker doesn't hold: its names count again
        (repeated until nothing changes) and reach.md lists it.
      `reach: file unused with S1, S2 (only from ...)`: the same for the whole file; `only from`
        adds every function the file overrides.
      `reach: target unused with S1, S2 (only from ...)`: on an address the code hands on or
        stores (a callback, a table): what it points at is used only with one of the settings off.
        The same for this check; the cut keeps the address and drops the marker.
      `reach: slots 0, 1, 15` on a line naming a vtable: only those slots are called through it
        (the object holds the class's vtable; its other slots aren't followed).
  - An overridden function is native: reaching it stops there, unless --off names its flag. Its
    original still runs where native code names __imp__sub_X outside a false test: a wrapper
    (hooks, subtick, renderer, online, audio, debug) or a port handing an input it doesn't cover
    back to its own original (an edge case). Both are listed in originals.tsv.
  - Edges from a recompiled function: its direct calls; each address it builds that is a function
    (a function pointer handed on or stored); each address it builds or reads in .rdata/.data: the
    data object there (up to the next address anything names) is scanned for code pointers and
    pointers to other data objects (vtables, handler tables, init tables); two words of printable
    text end an object early.
  - Not modelled: computed call targets the guest didn't build from a constant, exception dispatch
    through .pdata, which settings a player changes at run time (use --set).
  - --replaced AREA plans ahead: that area's functions count as replaced by SBX code.

Output (--out DIR, default the current folder): reach.md (summary), reachable.tsv (each recompiled
function still reachable: area, lines, name, how it's reached, the native files and other roots
reaching it, one path back to a root), entries.tsv (each area's entry points still reached and from
where), originals.tsv (every __imp__sub_X native code names, classified), skipped.tsv (recompiled
functions named only on a path a setting turns off), imports.tsv (kernel imports reachable
recompiled code still calls), unreached.tsv (recompiled functions nothing reaches: they drop at the
cut).
"""
import argparse
import collections
import glob
import hashlib
import os
import pickle
import re
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import xex_image  # noqa: E402

GAME_END = 0x82290000
MAX_OBJECT = 0x4000

# ---------------------------------------------------------------- generated code

RX_DEFINE = re.compile(r'^DEFINE_REX_FUNC\(([A-Za-z_][A-Za-z0-9_]*)\)')
RX_MAPPING = re.compile(r'\{\s*0x([0-9A-Fa-f]+),\s*([A-Za-z_][A-Za-z0-9_]*)\s*\}')
RX_CALL = re.compile(r'^\s*(sub_[0-9A-F]{8}|__(?:save|rest)[a-z]+_\d+|__imp__sub_[0-9A-F]{8})\(ctx, base\)')
RX_IMPORT_CALL = re.compile(r'^\s*__imp__([A-Za-z_][A-Za-z0-9_]*)\(ctx, base\)')
RX_BL = re.compile(r'^\s*// bl 0x([0-9a-f]+)')
RX_LIS = re.compile(r'^\s*// lis (r\d+),(-?\d+)')
RX_ADDI = re.compile(r'^\s*// (addi|addic|ori) (r\d+),(r\d+),(-?\d+)')
RX_MEM = re.compile(r'^\s*// (lwz|lwzu|lhz|lha|lbz|lfs|lfd|ld|lvx|lvlx|lvrx|lwa|stw|stwu|sth|stb|stfs|stfd|std) '
                    r'([rfv]\d+),(-?\d+)\((r\d+)\)')
RX_INDIRECT = re.compile(r'REX_CALL_INDIRECT_FUNC')


def parse_generated(gen_dir):
    """{name: {'lines', 'calls', 'imports', 'consts', 'loads', 'indirect'}} and {address: name}."""
    funcs = {}
    thunks = {}
    for path in sorted(glob.glob(os.path.join(gen_dir, 'sbx_recomp.*.cpp'))):
        cur = None
        his = {}
        last_bl = None
        for line in open(path, encoding='utf-8', errors='replace'):
            m = RX_DEFINE.match(line)
            if m:
                cur = {'lines': 0, 'calls': set(), 'imports': set(), 'consts': set(), 'loads': set(),
                       'indirect': 0}
                funcs[m.group(1)] = cur
                his = {}
                continue
            if cur is None:
                continue
            cur['lines'] += 1
            if '//' in line:
                m = RX_LIS.match(line)
                if m:
                    his[m.group(1)] = int(m.group(2)) << 16
                    continue
                m = RX_ADDI.match(line)
                if m:
                    op, rd, ra, imm = m.groups()
                    if ra in his:
                        imm = int(imm)
                        v = (his[ra] | (imm & 0xFFFF)) if op == 'ori' else his[ra] + imm
                        v &= 0xFFFFFFFF
                        cur['consts'].add(v)
                    his.pop(rd, None)
                    continue
                m = RX_MEM.match(line)
                if m:
                    op, rd, disp, ra = m.groups()
                    if ra in his and op[0] == 'l':
                        # A read of data at a fixed address (stores aren't followed).
                        cur['loads'].add((his[ra] + int(disp)) & 0xFFFFFFFF)
                    if op[0] == 'l' and rd.startswith('r'):
                        his.pop(rd, None)
                    continue
                m = RX_BL.match(line)
                if m:
                    last_bl = int(m.group(1), 16)
                    continue
                # Any other instruction writing a register we track: forget it (cheap, conservative).
                mm = re.match(r'^\s*// [a-z.]+ (r\d+),', line)
                if mm:
                    his.pop(mm.group(1), None)
                continue
            m = RX_CALL.match(line)
            if m:
                name = m.group(1)
                if name.startswith('__imp__sub_'):
                    name = name[len('__imp__'):]
                cur['calls'].add(name)
                continue
            m = RX_IMPORT_CALL.match(line)
            if m:
                cur['imports'].add(m.group(1))
                if last_bl is not None:
                    thunks[last_bl] = m.group(1)
                continue
            if RX_INDIRECT.search(line):
                cur['indirect'] += 1
    addr_of = {}
    init = os.path.join(gen_dir, 'sbx_init.cpp')
    for line in open(init, encoding='utf-8', errors='replace'):
        m = RX_MAPPING.search(line)
        if m and m.group(2) in funcs:
            addr_of[m.group(2)] = int(m.group(1), 16)
    for name in funcs:
        if name not in addr_of and name.startswith('sub_'):
            addr_of[name] = int(name[4:], 16)
    return funcs, addr_of, thunks


def load_generated(gen_dir, cache_dir):
    files = sorted(glob.glob(os.path.join(gen_dir, 'sbx_recomp.*.cpp'))) + [os.path.join(gen_dir, 'sbx_init.cpp')]
    h = hashlib.sha1()
    for f in files:
        st = os.stat(f)
        h.update(f'{os.path.basename(f)}:{st.st_size}:{int(st.st_mtime)}'.encode())
    h.update(open(__file__, 'rb').read())
    cache = os.path.join(cache_dir, f'derex_reach_{h.hexdigest()[:16]}.pkl')
    if os.path.exists(cache):
        return pickle.load(open(cache, 'rb'))
    data = parse_generated(gen_dir)
    pickle.dump(data, open(cache, 'wb'))
    return data

# ---------------------------------------------------------------- native sources

RX_OVERRIDE = re.compile(r'REX_FUNC\(\s*sub_([0-9A-F]{8})\s*\)')
RX_LINE_MACRO = re.compile(r'^\s*(SBX_[A-Z0-9_]+)\(([^;{]*)')
RX_SUB = re.compile(r'\b(__imp__)?sub_([0-9A-F]{8})\b')
RX_LITERAL = re.compile(r'\b0x(82[0-9A-Fa-f]{6})u?\b')
RX_FLAG_DEF = re.compile(r'SBX_SETTING_(?:BOOL\(|DECLARE\(\s*bool\s*,\s*)\s*(native_[a-z0-9_]+)')
RX_FLAG_USE = re.compile(r'SBX_GET\(\s*(native_[a-z0-9_]+)\s*\)')


def strip_comments(text):
    """Blanks comments and string literals, keeping line breaks."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '/' and i + 1 < n and text[i + 1] == '/':
            j = text.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
        elif c == '/' and i + 1 < n and text[i + 1] == '*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(''.join('\n' if ch == '\n' else ' ' for ch in text[i:j]))
            i = j
        elif c == '"' and not (i > 0 and text[i - 1] == "'"):
            j = i + 1
            while j < n and text[j] != '"' and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            out.append('"' + ' ' * (j - i - 1) + ('"' if j < n and text[j] == '"' else ''))
            i = j + 1 if j < n and text[j] == '"' else j
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def read_settings(src_dir):
    """{setting: default} of every SBX_SETTING_BOOL."""
    out = {}
    rx = re.compile(r'SBX_SETTING_BOOL\(\s*([a-z0-9_]+)\s*,\s*(true|false)')
    for root, dirs, files in os.walk(src_dir):
        for f in files:
            if f.endswith(('.cpp', '.h')):
                for m in rx.finditer(open(os.path.join(root, f), encoding='utf-8', errors='replace').read()):
                    out[m.group(1)] = m.group(2) == 'true'
    return out


RX_IF = re.compile(r'\bif\s*\(')
RX_COND_FLAG = re.compile(r'^(!?)\s*(?:(?:\w+::)*(On|Native\w*)\(\)|SBX_GET\(\s*([a-z0-9_]+)\s*\))$')


def split_if(line, p):
    """(condition, rest of the line after it) for the `if (` at p."""
    depth = 0
    q0 = line.index('(', p)
    for q in range(q0, len(line)):
        if line[q] == '(':
            depth += 1
        elif line[q] == ')':
            depth -= 1
            if depth == 0:
                return line[q0 + 1:q].strip(), line[q + 1:]
    return line[q0 + 1:].strip(), ''


def condition_value(cond, file_flags, settings):
    """True or False when the condition is one setting test whose value is known, else None."""
    m = RX_COND_FLAG.match(cond.strip())
    if not m:
        return None
    neg, helper, name = m.groups()
    if helper:
        # A file's own On() or NativeX(): its --native_ flag (or a shared one it reads through a header).
        natives = [f for f in file_flags if f.startswith('native_')]
        value = all(settings.get(f, True) for f in natives)
    else:
        if name not in settings:
            return None
        value = settings[name]
    return (not value) if neg else value


RX_DEFINE_MACRO = re.compile(r'#define\s+([A-Z][A-Z0-9_]+)\(([^)]*)\)((?:[^\n]*\\\n)*[^\n]*)')
RX_MARK_UNUSED = re.compile(r'reach:\s*(file\s+)?(?:target\s+)?unused with\s+([a-z0-9_]+(?:\s*,\s*[a-z0-9_]+)*)'
                            r'(?:\s*\(only from\s+([^)]*)\))?')
RX_MARK_SLOTS = re.compile(r'reach:\s*slots\s+(\d+(?:\s*,\s*\d+)*)')


def parse_unused_mark(text):
    """(file level, [settings], [('f'|'o', address)]) of a `reach: unused with` marker, or None."""
    m = RX_MARK_UNUSED.search(re.sub(r'\\\s*\n', ' ', text))
    if not m:
        return None
    names = [s.strip() for s in m.group(2).split(',')]
    only = []
    for tok in re.findall(r'(__imp__)?sub_([0-9A-F]{8})', m.group(3) or ''):
        only.append(('o' if tok[0] else 'f', int(tok[1], 16)))
    return bool(m.group(1)), names, only


def marker_text(raw_lines, k):
    """Line k, with the comment lines after it while its `(only from` list is open."""
    text = raw_lines[k]
    j = k
    while '(only from' in text and ')' not in text.split('(only from', 1)[1] and j + 1 < len(raw_lines):
        j += 1
        text += ' ' + raw_lines[j].strip().lstrip('/').strip()
    return text


def mark_applies(names, settings):
    """A marker applies when every setting it names is true (one off runs its code)."""
    return all(settings.get(n, False) for n in names)


def original_macros(src_dir):
    """Macros that run the original of an address they're given: {name: (param index, condition)}.

    condition is the test of the `if` around the call in the macro ('' when none)."""
    out = {}
    for root, dirs, files in os.walk(src_dir):
        for f in files:
            if not f.endswith(('.cpp', '.h')):
                continue
            text = open(os.path.join(root, f), encoding='utf-8', errors='replace').read()
            for m in RX_DEFINE_MACRO.finditer(text):
                name, params, body = m.group(1), [p.strip() for p in m.group(2).split(',')], m.group(3)
                c = re.search(r'__imp__(?:sub_)?##\s*(\w+)', body)
                if not c or c.group(1) not in params:
                    continue
                pre = body[:c.start()]
                cond = ''
                for mi in RX_IF.finditer(pre):
                    cnd, rest = split_if(pre, mi.start())
                    # Inside that if's block when its braces aren't closed before the call.
                    if rest.lstrip().startswith('{') and rest.count('{') > rest.count('}'):
                        cond = cnd
                if cond:
                    # A test of the macro's own flag parameter is a fallback's.
                    pm = re.match(r'^!\s*SBX_GET\(\s*(\w+)\s*\)$', cond)
                    if pm and pm.group(1) in params:
                        cond = '!On()'
                out[name] = (params.index(c.group(1)), cond, parse_unused_mark(body))
    return out


def macro_argument(line, name, index):
    p = line.find(name + '(')
    if p < 0:
        return None
    depth, args, cur = 0, [], ''
    for ch in line[p + len(name):]:
        if ch == '(':
            depth += 1
            if depth == 1:
                continue
        elif ch == ')':
            depth -= 1
            if depth == 0:
                args.append(cur)
                break
        elif ch == ',' and depth == 1:
            args.append(cur)
            cur = ''
            continue
        cur += ch
    if index >= len(args):
        return None
    m = re.match(r'^\s*(?:sub_)?(82[0-9A-F]{6})\s*$', args[index])
    return int(m.group(1), 16) if m else None


def scan_sources(src_dir, settings, marks=None):
    """overrides {addr: file}, refs {file: set}, originals [...], skipped [...], flags {file: set}.

    A reference inside `if (<one setting test>) {...}` (or after it on the same line) whose test is
    false with the settings given is skipped (listed in skipped).

    With `marks` (a dict), the `reach:` markers that apply with these settings are read (the module's
    docstring): their names go to marks, not refs: 'claims' [{id, file, line, settings, only}],
    'refs' [(claim, file, (kind, addr))], 'originals' {index in originals: claim}, 'skipped'
    [(claim, addr, file, line)], 'slots' [(file, addr, (slot, ...), line)]. Without it markers are
    ignored."""
    overrides = {}
    refs = collections.defaultdict(set)
    originals = []
    skipped = []
    flags = collections.defaultdict(set)
    macros = original_macros(src_dir)
    if marks is not None:
        for key in ('claims', 'refs', 'skipped', 'slots'):
            marks.setdefault(key, [])
        marks.setdefault('originals', {})
    macro_claims = {}

    def new_claim(rel, line, names, only):
        if marks is None or not mark_applies(names, settings):
            return None
        marks['claims'].append({'id': len(marks['claims']), 'file': rel, 'line': line,
                                'settings': names, 'only': list(only)})
        return len(marks['claims']) - 1
    for root, dirs, files in os.walk(src_dir):
        dirs[:] = [d for d in dirs if d not in ('launcher',)]
        for f in sorted(files):
            if not f.endswith(('.cpp', '.h', '.inc')):
                continue
            path = os.path.join(root, f)
            rel = os.path.relpath(path, os.path.dirname(src_dir)).replace(os.sep, '/')
            raw = open(path, encoding='utf-8', errors='replace').read()
            for m in RX_FLAG_DEF.finditer(raw):
                flags[rel].add(m.group(1))
            for m in RX_FLAG_USE.finditer(raw):
                flags[rel].add(m.group(1))
            lines = strip_comments(raw).split('\n')
            own = set()
            for line in lines:
                if line.lstrip().startswith('#define'):
                    continue
                for m in RX_OVERRIDE.finditer(line):
                    own.add(int(m.group(1), 16))
                m = RX_LINE_MACRO.match(line)
                if m:
                    for a in re.findall(r'(?:sub_|0x)?([0-9A-F]{8})\b', m.group(2)):
                        if a.startswith('82'):
                            own.add(int(a, 16))
            for a in own:
                overrides.setdefault(a, rel)
            raw_lines = raw.split('\n')
            file_claim = None
            fm = re.search(r'reach:\s*file unused with[^\n]*', raw)
            if fm:
                file_line = raw[:fm.start()].count('\n') + 1
                _, names, only = parse_unused_mark(marker_text(raw_lines, file_line - 1))
                file_claim = new_claim(rel, file_line, names, only + [('f', a) for a in sorted(own)])
            depth = 0
            stack = []   # (depth inside the block, condition, value)
            claim_stack = []  # (depth the block closes at, claim)
            pending = None    # a marker on a line of its own: for the next line of code
            for k, line in enumerate(lines):
                s = line.lstrip()
                if s.startswith('#'):
                    continue
                line_claim = None
                if pending is not None and s:
                    fo = RX_OVERRIDE.search(line)
                    if fo and marks is not None:
                        marks['claims'][pending]['only'].append(('f', int(fo.group(1), 16)))
                    if line.count('{') > line.count('}'):
                        claim_stack.append((depth, pending))
                    else:
                        line_claim = pending
                    pending = None
                slot_addrs = set()
                rl = raw_lines[k] if k < len(raw_lines) else ''
                if 'reach:' in rl and 'file unused' not in rl:
                    pm = parse_unused_mark(marker_text(raw_lines, k))
                    if pm:
                        _, names, only = pm
                        fo = RX_OVERRIDE.search(line)
                        if fo:
                            only = only + [('f', int(fo.group(1), 16))]
                        cid = new_claim(rel, k + 1, names, only)
                        if cid is not None and not s:
                            pending = cid
                        elif cid is not None:
                            if line.count('{') > line.count('}'):
                                claim_stack.append((depth, cid))
                            else:
                                line_claim = cid
                    sm = RX_MARK_SLOTS.search(rl)
                    if sm and marks is not None:
                        slots = tuple(int(x) for x in re.findall(r'\d+', sm.group(1)))
                        for m3 in RX_LITERAL.finditer(line):
                            marks['slots'].append((rel, int(m3.group(1), 16), slots, k + 1))
                            slot_addrs.add(int(m3.group(1), 16))
                claim = line_claim if line_claim is not None else (
                    claim_stack[-1][1] if claim_stack else file_claim)
                active = [(c, v) for d, c, v in stack]
                inline_from = None
                inline = None
                m = RX_IF.search(line)
                if m:
                    cond, rest = split_if(line, m.start())
                    value = condition_value(cond, flags[rel], settings)
                    r = rest.strip()
                    if r.startswith('{'):
                        before = depth + line[:m.start()].count('{') - line[:m.start()].count('}')
                        stack.append((before + 1, cond, value))
                    elif r:
                        inline_from = len(line) - len(rest)
                        inline = (cond, value)
                is_macro_line = bool(RX_LINE_MACRO.match(line))
                mm = re.match(r'^\s*([A-Z][A-Z0-9_]+)\(', line)
                if mm and mm.group(1) in macros:
                    index, mcond, mmark = macros[mm.group(1)]
                    a = macro_argument(line, mm.group(1), index)
                    if a is not None:
                        conds = list(active) + ([(mcond, condition_value(mcond, flags[rel], settings))] if mcond else [])
                        dead = [c for c, v in conds if v is False]
                        port = rel.startswith(('src/game/', 'src/system/'))
                        kind = 'edge-case original' if port else 'wrapped original'
                        if dead:
                            kind = 'flag-off' if mcond and (mcond in dead) and ('On()' in mcond or 'native_' in mcond or 'Native' in mcond) else 'setting-off'
                        originals.append((a, rel, k + 1, kind + ' (macro ' + mm.group(1) + ')', '; '.join(c for c, v in conds)))
                        mclaim = claim
                        if mmark is not None and not mmark[0]:
                            key = mm.group(1)
                            if key not in macro_claims:
                                macro_claims[key] = new_claim(rel, k + 1, mmark[1], mmark[2])
                            if macro_claims[key] is not None:
                                mclaim = macro_claims[key]
                        if not dead:
                            if mclaim is not None:
                                marks['originals'][len(originals) - 1] = mclaim
                                marks['refs'].append((mclaim, rel, ('orig', a)))
                            else:
                                refs[rel].add(('orig', a))
                for m2 in list(RX_SUB.finditer(line)) + list(RX_LITERAL.finditer(line)):
                    if is_macro_line:
                        break
                    conds = list(active)
                    if inline is not None and m2.start() >= inline_from:
                        conds.append(inline)
                    if m2 is not None and m2.re is RX_SUB and line[:m2.start()].rstrip().endswith('REX_FUNC('):
                        continue
                    if m2.re is RX_SUB:
                        a = int(m2.group(2), 16)
                        orig = bool(m2.group(1))
                    else:
                        a = int(m2.group(1), 16)
                        orig = False
                        if a in slot_addrs:
                            continue  # A vtable whose called slots the marker lists.
                    dead = [(c, v) for c, v in conds if v is False]
                    if orig:
                        # A port (src/game, src/system) hands inputs it doesn't cover back to its own
                        # original; elsewhere (hooks, subtick, renderer, online, audio) an override is a
                        # wrapper that runs the original.
                        port = rel.startswith(('src/game/', 'src/system/'))
                        kind = ('edge-case original' if port else 'wrapped original') if a in own else 'other original'
                        if dead:
                            kind = 'flag-off' if any(RX_COND_FLAG.match(c) and ('native_' in c or 'On()' in c or 'Native' in c)
                                                     for c, v in dead) else 'setting-off'
                        originals.append((a, rel, k + 1, kind, '; '.join(c for c, v in conds)))
                        if not dead:
                            if claim is not None:
                                marks['originals'][len(originals) - 1] = claim
                                marks['refs'].append((claim, rel, ('orig', a)))
                            else:
                                refs[rel].add(('orig', a))
                        continue
                    if dead:
                        skipped.append((a, rel, k + 1, '; '.join(c for c, v in dead)))
                        continue
                    if claim is not None:
                        marks['refs'].append((claim, rel, ('ref', a)))
                        marks['skipped'].append((claim, a, rel, k + 1))
                        continue
                    refs[rel].add(('ref', a))
                depth += line.count('{') - line.count('}')
                while stack and stack[-1][0] > depth:
                    stack.pop()
                while claim_stack and depth <= claim_stack[-1][0]:
                    claim_stack.pop()
    return overrides, refs, originals, skipped, flags

# ---------------------------------------------------------------- the image


def load_areas(path):
    ranges = []
    for line in open(path):
        if line.startswith('start') or not line.strip():
            continue
        a, b, label = line.split('\t')[:3]
        ranges.append((int(a, 16), int(b, 16), label))
    return sorted(ranges)


def area_of(addr, ranges):
    if addr < GAME_END:
        return 'game'
    if 0x825C1400 <= addr < 0x825E2000:
        return 'movie'
    for a, b, label in ranges:
        if a <= addr <= b:
            return label
    return 'unlabeled'


def functions_md_names(path):
    names = {}
    if not os.path.exists(path):
        return names
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'^\| `sub_([0-9A-F]{8})` \| `([^`]*)`', line)
        if m:
            names.setdefault(int(m.group(1), 16), m.group(2))
    return names

# ---------------------------------------------------------------- the check


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--tree', default='.', help='sbx_pc/ (default: the current folder)')
    ap.add_argument('--image', default=os.environ.get('SBX_IMAGE'),
                    help='the decrypted xex or a flat image (default: $SBX_IMAGE)')
    ap.add_argument('--out', default='.', help='folder for reach.md and the TSVs')
    ap.add_argument('--off', action='append', default=[],
                    help='treat this --native_ flag as off: overrides in files using it run the original')
    ap.add_argument('--set', action='append', default=[],
                    help='the value of a setting tested around references (name=true|false; '
                         'default: each SBX_SETTING_BOOL default)')
    ap.add_argument('--replaced', action='append', default=[],
                    help='plan with an area (areas.tsv label, or game/game_engine) treated as replaced by '
                         'SBX code: its functions cut like overrides')
    ap.add_argument('--cache', default=tempfile.gettempdir(), help='where the parsed generated code is cached')
    a = ap.parse_args()
    tree = os.path.abspath(a.tree)
    if not a.image:
        sys.exit('pass --image (the decrypted xex) or set SBX_IMAGE')
    gen_dir = os.path.join(tree, 'generated', 'default')
    funcs, addr_of, thunks = load_generated(gen_dir, a.cache)
    name_at = {v: k for k, v in addr_of.items()}
    img = xex_image.load(a.image)
    areas = load_areas(os.path.join(HERE, 'areas.tsv'))
    names = functions_md_names(os.path.join(os.path.dirname(tree), 'docs', 'functions.md'))
    settings = read_settings(os.path.join(tree, 'src'))
    for item in a.set:
        k, _, v = item.partition('=')
        settings[k] = v.lower() in ('1', 'true', 'on', 'yes')
    not_called = set()
    known = os.path.join(HERE, 'known.tsv')
    if os.path.exists(known):
        for line in open(known):
            parts = line.rstrip('\n').split('\t')
            if len(parts) >= 2 and parts[0] == 'data':
                not_called.add(int(parts[1], 16))
    off = set(a.off)
    for f in off:
        settings[f] = False
    marks = {}
    overrides, refs, originals, skipped, file_flags = scan_sources(os.path.join(tree, 'src'), settings, marks)
    # The functions SBX defines come from call_table.py's scanner (the build's call table uses it):
    # it reads macros through headers and arguments, which the line scan above gets wrong in places.
    import call_table  # noqa: E402 (imports this module: loaded here, not at the top)
    overrides = {addr: f for addr, (f, line) in call_table.scan(os.path.join(tree, 'src')).items()}

    cut = {addr for addr, f in overrides.items()
           if addr in name_at and not (file_flags.get(f, set()) & off)}

    replaced = set(a.replaced)
    if replaced:
        cut |= {v for v in name_at if area_of(v, areas) in replaced}
    data_secs = [(s.start, s.end) for s in img.sections if s.name in ('.rdata', '.data')]

    def in_data(v):
        return any(lo <= v < hi for lo, hi in data_secs)

    def section_end(v):
        for lo, hi in data_secs:
            if lo <= v < hi:
                return hi
        return v

    # Labels: every data address anything names, which splits data into objects.
    labels = set()
    for fn in funcs.values():
        for v in fn['consts'] | fn['loads']:
            if in_data(v):
                labels.add(v)
    for rs in refs.values():
        for kind, v in rs:
            if in_data(v):
                labels.add(v)
    # Names behind markers split data the same way (the objects don't change with the settings).
    for cid, f, (kind, v) in marks['refs']:
        if in_data(v):
            labels.add(v)
    for f, v, slots, line in marks['slots']:
        if in_data(v):
            labels.add(v)
    data_words = {}
    for lo, hi in data_secs:
        for o in range(lo, hi - 3, 4):
            w = img.word(o)
            if w and (w in name_at or in_data(w)):
                data_words[o] = w
                if in_data(w):
                    labels.add(w)
    sorted_labels = sorted(labels)

    import bisect

    def object_of(v):
        """(start, end) of the data object holding v: from the nearest label at or before it."""
        i = bisect.bisect_right(sorted_labels, v) - 1
        start = sorted_labels[i] if i >= 0 else v
        if not in_data(start) or section_end(start) != section_end(v):
            start = v
        j = bisect.bisect_right(sorted_labels, v)
        end = sorted_labels[j] if j < len(sorted_labels) else section_end(v)
        end = min(end, section_end(v), start + MAX_OBJECT)
        return start, max(end, v + 4)

    object_cache = {}

    def object_edges(start):
        if start in object_cache:
            return object_cache[start]
        if start in not_called:
            object_cache[start] = []
            return []
        s, e = object_of(start)
        out = []
        text_run = 0
        for o in range(s & ~3, e, 4):
            # Two words of printable text end the object (a string or the debug directory follows).
            raw = img.word(o)
            text_run = text_run + 1 if all(0x20 <= (raw >> k) & 0xFF < 0x7F for k in (0, 8, 16, 24)) else 0
            if text_run >= 2:
                break
            w = data_words.get(o)
            if w is None:
                continue
            if w in name_at:
                out.append(('f', w))
            else:
                out.append(('d', object_of(w)[0]))
        object_cache[start] = out
        return out

    def edges(node):
        kind, v = node
        if kind == 'd':
            return object_edges(v)
        name = name_at.get(v)
        fn = funcs.get(name)
        if fn is None:
            return []
        out = []
        for c in fn['calls']:
            ca = addr_of.get(c)
            if ca is not None:
                out.append(('f', ca))
        for c in fn['consts']:
            if c in name_at:
                out.append(('f', c))
            elif in_data(c):
                out.append(('d', object_of(c)[0]))
        for c in fn['loads']:
            if in_data(c):
                out.append(('d', object_of(c)[0]))
        return sorted(set(out))  # sorted: the same paths every run

    def root_nodes(items):
        out = []
        for kind, v in items:
            if kind == 'orig':
                out.append(('o', v))      # the original itself, even when overridden
            elif v in name_at:
                out.append(('f', v))
            elif in_data(v):
                out.append(('d', object_of(v)[0]))
        return out

    base_groups = {'entry (the C runtime start-up)': [('f', img.entry)]}
    for f, items in sorted(refs.items()):
        base_groups[f] = root_nodes(sorted(items))
    # A vtable with `reach: slots`: the functions in the slots listed.
    for f, v, slots, line in marks['slots']:
        for slot in slots:
            w = img.word(v + 4 * slot)
            if w in name_at:
                base_groups.setdefault(f, []).append(('f', w))

    def groups_without(held):
        """The roots, with the names behind markers that don't hold (or don't apply) back in."""
        out = {g: list(ns) for g, ns in base_groups.items()}
        back = collections.defaultdict(set)
        for cid, f, item in marks['refs']:
            if cid not in held:
                back[f].add(item)
        for f, items in back.items():
            out.setdefault(f, [])
            out[f] = sorted(set(out[f]) | set(root_nodes(sorted(items))))
        return dict(sorted(out.items(), key=lambda kv: (kv[0] != 'entry (the C runtime start-up)', kv[0])))

    def bfs(starts):
        parent = {}
        queue = collections.deque()
        for n in starts:
            if n not in parent:
                parent[n] = None
                queue.append(n)
        while queue:
            n = queue.popleft()
            kind, v = n
            if kind == 'f' and v in cut:
                continue          # native: its file's names are roots of their own
            if kind == 'o':
                expand = edges(('f', v))
            else:
                expand = edges(n)
            for m in expand:
                if m not in parent:
                    parent[m] = n
                    queue.append(m)
        return parent

    def mark_reached(node, parents):
        kind, v = node
        if kind == 'o':
            return ('o', v) in parents or (v not in cut and ('f', v) in parents)
        return ('f', v) in parents or ('o', v) in parents

    # Markers hold until a function their code runs only from is reached; then their names count
    # again, until nothing changes.
    held = {c['id'] for c in marks['claims']}
    dropped = {}
    while True:
        groups = groups_without(held)
        all_parent = bfs([n for ns in groups.values() for n in ns])
        fails = {c['id']: [n for n in c['only'] if mark_reached(n, all_parent)] for c in marks['claims']
                 if c['id'] in held}
        fails = {cid: ns for cid, ns in fails.items() if ns}
        if not fails:
            break
        for cid, ns in fails.items():
            held.discard(cid)
            dropped[cid] = ns
    for i, cid in marks['originals'].items():
        if cid in held:
            v, f, line, kind, cond = originals[i]
            c = marks['claims'][cid]
            originals[i] = (v, f, line, 'unused (marker)', 'reach: unused with ' + ', '.join(c['settings']))
    reached_by = collections.defaultdict(set)
    # Which functions need an original named by native code to be reached.
    orig_kind = {}
    for v, f, line, kind, cond in originals:
        base_kind = kind.split(' (macro')[0]
        if base_kind in ('edge-case original', 'wrapped original', 'other original'):
            orig_kind.setdefault((f, v), base_kind)
    no_orig = bfs([n for g, ns in groups.items() for n in ns if n[0] != 'o'])
    no_own = bfs([n for g, ns in groups.items() for n in ns
                  if n[0] != 'o' or orig_kind.get((g, n[1])) != 'edge-case original'])

    def ran(v, parents):
        return ('o', v) in parents or (v not in cut and ('f', v) in parents)

    def via(v):
        if ran(v, no_orig):
            return 'direct'
        if ran(v, no_own):
            return 'original run by a wrapper'
        return 'edge-case original'

    for g, starts in groups.items():
        p = bfs(starts)
        for n in p:
            kind, v = n
            if kind in ('f', 'o'):
                if kind == 'o' or v not in cut:
                    reached_by[v].add(g)

    def path_to(n, limit=8):
        chain = []
        while n is not None and len(chain) < limit:
            kind, v = n
            chain.append(('%08X' % v) if kind != 'd' else ('[%08X]' % v))
            n = all_parent.get(n)
        return ' <- '.join(chain)

    reach = {}
    for v in reached_by:
        node = ('o', v) if ('o', v) in all_parent else ('f', v)
        reach[v] = node
    os.makedirs(a.out, exist_ok=True)

    def nm(v):
        return names.get(v, '') or ('' if name_at.get(v, '').startswith('sub_') else name_at.get(v, ''))

    def area(v):
        n = name_at.get(v, '')
        if n.startswith(('__save', '__rest')):
            return 'abi_helpers'
        return area_of(v, areas)

    def lines_of(v):
        return funcs.get(name_at.get(v), {}).get('lines', 0)

    with open(os.path.join(a.out, 'reachable.tsv'), 'w') as out:
        out.write('addr\tarea\tlines\tname\tvia\tnative_roots\tother_roots\tpath\n')
        for v in sorted(reach):
            gs = reached_by[v]
            nat = sorted(g for g in gs if g.startswith('src/'))
            oth = sorted(g for g in gs if not g.startswith('src/'))
            out.write(f'{v:08X}\t{area(v)}\t{lines_of(v)}\t{nm(v)}\t{via(v)}\t{",".join(nat)}\t{",".join(oth)}\t'
                      f'{path_to(reach[v])}\n')

    unreached = sorted(v for v in name_at if v not in reach and v not in cut)
    with open(os.path.join(a.out, 'unreached.tsv'), 'w') as out:
        out.write('addr\tarea\tlines\tname\n')
        for v in unreached:
            out.write(f'{v:08X}\t{area(v)}\t{lines_of(v)}\t{nm(v)}\n')

    with open(os.path.join(a.out, 'originals.tsv'), 'w') as out:
        out.write('addr\tkind\tfile\tline\tcondition\tname\n')
        for v, f, line, kind, cond in sorted(originals, key=lambda r: (r[3], r[1], r[2])):
            out.write(f'{v:08X}\t{kind}\t{f}\t{line}\t{cond}\t{nm(v)}\n')

    with open(os.path.join(a.out, 'skipped.tsv'), 'w') as out:
        out.write('addr\tfile\tline\tcondition (false with these settings)\trecompiled\tname\n')
        marked = [(v, f, line, 'reach: unused with ' + ', '.join(marks['claims'][cid]['settings']))
                  for cid, v, f, line in marks['skipped'] if cid in held]
        marked_set = set(marked)
        for v, f, line, cond in sorted(skipped + marked, key=lambda r: (r[3], r[1], r[2])):
            if v in name_at or ((v, f, line, cond) in marked_set and in_data(v)):
                out.write(f'{v:08X}\t{f}\t{line}\t{cond}\t{"no" if v in cut else "yes"}\t{nm(v)}\n')

    # Entry points of each area still reached: called or pointed to from native code, from data a
    # native file names, or from another area's recompiled code.
    entered = collections.defaultdict(set)
    for g, starts in groups.items():
        for n in starts:
            kind, v = n
            if kind in ('f', 'o') and v in reach:
                entered[v].add(g)
            elif kind == 'd':
                for m in object_edges(v):
                    if m[0] == 'f' and m[1] in reach:
                        entered[m[1]].add(g + ' (data)')
    for v in reach:
        av = area(v)
        for m in edges(('f', v)):
            w = m[1]
            targets = [w] if m[0] == 'f' else [x[1] for x in object_edges(w) if x[0] == 'f']
            for t in targets:
                if t in reach and t not in cut and area(t) != av and av != 'abi_helpers':
                    entered[t].add('area ' + av)
    with open(os.path.join(a.out, 'entries.tsv'), 'w') as out:
        out.write('area\taddr\tlines\tname\tentered_from\n')
        for v in sorted(entered, key=lambda x: (area(x), x)):
            if area(v) == 'abi_helpers':
                continue
            out.write(f'{area(v)}\t{v:08X}\t{lines_of(v)}\t{nm(v)}\t{",".join(sorted(entered[v]))}\n')

    imp = collections.defaultdict(lambda: collections.Counter())
    for v in reach:
        fn = funcs.get(name_at.get(v), {})
        for i in fn.get('imports', ()):
            imp[i][area(v)] += 1
    with open(os.path.join(a.out, 'imports.tsv'), 'w') as out:
        out.write('import\tcallers\tby_area\n')
        for i in sorted(imp, key=lambda k: -sum(imp[k].values())):
            out.write(f'{i}\t{sum(imp[i].values())}\t' + ', '.join(f'{k} {n}' for k, n in imp[i].most_common()) + '\n')

    # Summary.
    order = ['abi_helpers', 'game', 'game_engine', 'crt', 'xapi', 'static_init', 'd3d', 'texture', 'd3dx', 'xaudio', 'xact',
             'xnet', 'xhv', 'movie', 'unlabeled']
    tot = collections.defaultdict(lambda: [0, 0])
    rch = collections.defaultdict(lambda: [0, 0])
    unr = collections.defaultdict(lambda: [0, 0])
    nat = collections.defaultdict(int)
    for v in name_at:
        ar = area(v)
        tot[ar][0] += 1
        tot[ar][1] += lines_of(v)
        if v in reach:
            rch[ar][0] += 1
            rch[ar][1] += lines_of(v)
        elif v in cut:
            nat[ar] += 1
        else:
            unr[ar][0] += 1
            unr[ar][1] += lines_of(v)
    via_area = collections.defaultdict(collections.Counter)
    via_lines = collections.defaultdict(collections.Counter)
    for v in reach:
        via_area[via(v)][area(v)] += 1
        via_lines[via(v)][area(v)] += lines_of(v)
    by_root_area = collections.defaultdict(collections.Counter)
    only_entry = collections.Counter()
    for v in reach:
        ar = area(v)
        for g in reached_by[v]:
            by_root_area[g][ar] += 1
        if all(not g.startswith('src/') for g in reached_by[v]):
            only_entry[ar] += 1

    md = []
    md.append('# Reach check (generated by tools/derex/reach.py)\n')
    md.append(f'Recompiled functions: {len(name_at)}; overridden (native, cut): {len(cut)}; '
              f'still reachable recompiled: {len(reach)} '
              f'({sum(lines_of(v) for v in reach)} generated lines); unreached: {len(unreached)}.')
    if off:
        md.append(f'Flags treated as off: {", ".join(sorted(off))}.')
    if replaced:
        md.append(f'Areas treated as replaced (planning): {", ".join(sorted(replaced))}.')
    if a.set:
        md.append(f'Settings given: {", ".join(a.set)}.')
    md.append('')
    md.append('| Area | Functions | Overridden | Reachable | Reachable lines | Only from the entry | Unreached | Unreached lines |')
    md.append('|---|---|---|---|---|---|---|---|')
    for ar in order + sorted(set(tot) - set(order)):
        if ar not in tot:
            continue
        md.append(f'| {ar} | {tot[ar][0]} | {nat[ar]} | {rch[ar][0]} | {rch[ar][1]} | {only_entry[ar]} | '
                  f'{unr[ar][0]} | {unr[ar][1]} |')
    md.append('')
    md.append('## How they are reached\n')
    md.append('direct: from the entry or a name in native code (not an original); original run by a wrapper: '
              'only through an `__imp__sub_X` that a wrapper (hooks, subtick, renderer, online, audio) or other '
              'code runs; edge-case original: only through a port (src/game, src/system) handing inputs it does '
              'not cover back to its own original.\n')
    md.append('| Via | Functions | Lines | By area (functions) |')
    md.append('|---|---|---|---|')
    for k in ('direct', 'original run by a wrapper', 'edge-case original'):
        c = via_area[k]
        md.append(f'| {k} | {sum(c.values())} | {sum(via_lines[k].values())} | ' +
                  ', '.join(f'{x} {n}' for x, n in c.most_common()) + ' |')
    md.append('')
    ent = collections.Counter(area(v) for v in entered if area(v) != 'abi_helpers')
    ent_native = collections.Counter(area(v) for v in entered if area(v) != 'abi_helpers'
                                     and any(not x.startswith('area ') for x in entered[v]))
    md.append('## Entry points per area (entries.tsv)\n')
    md.append('Reachable functions of an area entered from native code (directly or through data it names), '
              'the entry, or another area.\n')
    md.append('| Area | Entry points | From native code or the entry |')
    md.append('|---|---|---|')
    for ar in order:
        if ent[ar]:
            md.append(f'| {ar} | {ent[ar]} | {ent_native[ar]} |')
    md.append('')
    md.append('## Roots that reach the most recompiled functions\n')
    md.append('| Root | Reachable recompiled functions | By area |')
    md.append('|---|---|---|')
    for g in sorted(by_root_area, key=lambda k: -sum(by_root_area[k].values()))[:60]:
        c = by_root_area[g]
        md.append(f'| `{g}` | {sum(c.values())} | ' + ', '.join(f'{k} {n}' for k, n in c.most_common()) + ' |')
    md.append('')
    kinds = collections.Counter(o[3].split(' (macro')[0] for o in originals)
    md.append('## Originals named by native code (`__imp__sub_X`)\n')
    md.append(', '.join(f'{k}: {n}' for k, n in kinds.most_common()) + ' (originals.tsv).')
    md.append('')
    sk = collections.Counter(r[3] for r in skipped if r[0] in name_at and r[0] not in cut)
    md.append('## Names behind a setting that is false (skipped.tsv)\n')
    md.append('Recompiled functions native code names only inside a block that runs with a setting at its other '
              'value: ' + (', '.join(f'`{c}` {n}' for c, n in sk.most_common()) or 'none') + '.')
    md.append('')
    md.append('## Markers (`reach: unused with`, `reach: slots`)\n')
    n_names = sum(1 for cid, f, item in marks['refs'] if cid in held)
    md.append(f'{len(held)} of {len(marks["claims"])} `unused` markers that apply with these settings hold '
              f'({n_names} names left out); {len(marks["slots"])} vtables followed only at the slots listed.' +
              (' Markers that don\'t hold (a function their code runs only from is reached):' if dropped else ''))
    for cid in sorted(dropped):
        c = marks['claims'][cid]
        md.append(f'- `{c["file"]}:{c["line"]}`: ' + ', '.join(
            ('__imp__' if k == 'o' else '') + f'sub_{v:08X}' for k, v in dropped[cid]) + ' reached.')
    md.append('')
    md.append('## Kernel imports still called by reachable recompiled code\n')
    md.append(f'{len(imp)} imports (imports.tsv).')
    md.append('')
    open(os.path.join(a.out, 'reach.md'), 'w').write('\n'.join(md) + '\n')
    print('\n'.join(md[:20 + len(order)]))


if __name__ == '__main__':
    main()
