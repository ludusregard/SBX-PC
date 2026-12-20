"""Checks native calls by address for missing arguments.

    python tools/derex/check_call_args.py [--out FILE]

Run from sbx_pc/. For each function, the argument registers (r3-r10) its original reads before
writing them are its inputs: found in the order of the old recompiled code (generated/default,
kept as data; branches aren't followed), a call counting as reading its callee's inputs; a
variadic function's spills don't count. Each g.Call(sub_X, ...) / Call(g, sub_X, ...) in src/
(not src/launcher/) that passes fewer words than sub_X reads is listed, with whether the lines
just before the call set the missing registers on ctx (`set before`: likely fine). A missing
argument means the callee reads whatever its caller left in the register; in a GUEST_FUNC adapter
that is often on purpose (the adapter's own caller's argument, passed through).
"""

import argparse
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_constants import strip_comments  # noqa: E402

RX_DEFINE = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-F]{8})\)')
RX_REG = re.compile(r'ctx\.r(\d+)\.')
RX_WRITE = re.compile(r'^\s*ctx\.r(\d+)\.\w+\s*=[^=]')
# A variadic function's prologue spills r4-r10 to its caller's parameter area: not a read.
RX_SPILL = re.compile(r'^\s*REX_STORE_U64\(ctx\.r1\.u32 \+ \d+, ctx\.r(\d+)\.u64\);')
RX_CALL = re.compile(r'^\s*(?:__imp__)?(sub_[0-9A-F]{8})\(ctx, base\)')
RX_NATIVE_CALL = re.compile(r'(?:\bg\.Call|\bCall\(\s*g\s*,)\s*\(?\s*(?:__imp__)?(sub_[0-9A-F]{8})\b')
ARGUMENTS = range(3, 11)


def parse_events(gen_dir):
    events = {}
    for path in sorted(glob.glob(os.path.join(gen_dir, 'sbx_recomp.*.cpp'))):
        cur = None
        for line in open(path, encoding='utf-8', errors='replace'):
            m = RX_DEFINE.match(line)
            if m:
                cur = events.setdefault(m.group(1), [])
                continue
            if cur is None or line.lstrip().startswith('//'):
                continue
            m = RX_CALL.match(line)
            if m:
                cur.append(('call', m.group(1)))
                continue
            if RX_SPILL.match(line):
                continue
            write = RX_WRITE.match(line)
            rhs = line[write.end() - 1:] if write else line
            for r in RX_REG.findall(rhs):
                if int(r) in ARGUMENTS:
                    cur.append(('r', int(r)))
            if write and int(write.group(1)) in ARGUMENTS:
                cur.append(('w', int(write.group(1))))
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
        else:
            for r in inputs_of(what, events, memo, active):
                if r not in written:
                    read.add(r)
            # Argument registers are volatile: after a call none is an input.
            written.update(ARGUMENTS)
    active.discard(name)
    memo[name] = read
    return read


def count_arguments(text, start):
    """Top-level comma count of the call whose '(' is at text[start]; None if unbalanced."""
    depth, count, i, empty = 0, 0, start, True
    while i < len(text):
        ch = text[i]
        if ch == '<' and depth >= 1 and re.match(r'<[\w:\s,*&]*>', text[i:]):
            i = text.index('>', i) + 1  # template arguments (shifts and compares stay)
            empty = False
            continue
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
            if depth == 0:
                return count + (0 if empty else 1)
        elif ch == ',' and depth == 1:
            count += 1
        elif not ch.isspace() and depth >= 1 and i > start:
            empty = False
        i += 1
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--out', help='report file (default: stdout)')
    args = parser.parse_args()
    root = os.getcwd()
    events = parse_events(os.path.join(root, 'generated', 'default'))
    memo = {}
    rows = []
    calls = 0
    for path in sorted(glob.glob(os.path.join(root, 'src', '**', '*.*'), recursive=True)):
        rel = os.path.relpath(path, root).replace('\\', '/')
        if not rel.endswith(('.cpp', '.h')) or rel.startswith('src/launcher/'):
            continue
        text = strip_comments(open(path, encoding='utf-8', errors='replace').read())
        for m in RX_NATIVE_CALL.finditer(text):
            name = m.group(1)
            open_paren = text.rfind('(', 0, m.start(1))
            n = count_arguments(text, open_paren)
            if n is None:
                continue
            calls += 1
            passed = n - 1  # the function itself
            wanted = sorted(r for r in inputs_of(name, events, memo, set()) if r >= 3 + passed)
            if not wanted:
                continue
            line = text.count('\n', 0, m.start()) + 1
            before = text[max(0, text.rfind('\n', 0, m.start() - 1) - 600):m.start()]
            set_before = all(re.search(rf'ctx\.r{r}\.\w+\s*=', before) for r in wanted)
            rows.append((rel, line, name, passed, ' '.join(f'r{r}' for r in wanted),
                         'set before' if set_before else ''))
    out = open(args.out, 'w', newline='\n') if args.out else sys.stdout
    out.write(f'# {calls} calls, {len(rows)} passing fewer words than the callee reads\n')
    out.write('file\tline\tcallee\tpassed\tread too\tnote\n')
    for row in rows:
        out.write('\t'.join(str(x) for x in row) + '\n')
    if args.out:
        out.close()


if __name__ == '__main__':
    main()
