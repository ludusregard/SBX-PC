"""SBX's call table: guest address -> the native C++ function, generated from the native code.

    python tools/derex/call_table.py --out-dir DIR [--src src] [--generated generated/default]
                                     [--functions ../docs/functions.md]
    python tools/derex/call_table.py --list [--src src]        # the addresses, one a line
    python tools/derex/call_table.py --compare [--src src]     # against reach.py's override scan

Run from sbx_pc/ (the build runs it: CMakeLists.txt, into the build folder). It reads every .cpp and
.h under src/ except src/launcher/ and finds each function SBX defines for a guest address:
  - `REX_FUNC(sub_XXXXXXXX)` written out;
  - a macro whose body defines `REX_FUNC(sub_##param)` (or invokes such a macro with one of its own
    parameters), at each invocation: the argument in that parameter's place. Macros are looked up in
    the file's own #defines, then the headers';
  - `REX_FUNC(name)` for a generated function with a name of its own (xstart): the address
    sbx_init.cpp gives that name.
Comments and string literals are left out (reach.py's strip_comments).

It writes:
  - call_table_entries.cpp: kEntries, sorted by address: {address, &sub_X, name}. The name is
    docs/functions.md's when it has one (a named function's own name otherwise). `sub_X` is the
    C++ symbol the linker picks: SBX's definition overrides the recompiled one, so the entry is
    SBX's function.
  - call_table_originals.cpp: kOriginals, every recompiled function (generated/default/
    sbx_init.cpp's list): {address, &__imp__sub_X}; and kGeneratedNamed, the generated code's
    functions with names of their own (xstart, the register save and restore helpers, the import
    thunks): {address, &name, "name"}, as ReXGlue's function table registers them. With both the
    function table is whole without ReXGlue's (SBX's memory, title.cpp). kOriginals also serves
    --check_call_table while ReXGlue is linked (it tells an override from the recompiled original
    at run time); both go at the cut.
With --no-originals (the build after the cut: no generated code) only call_table_entries.cpp is
written and generated/ isn't read. `REX_FUNC` and `GUEST_FUNC` (its name after the cut) are both read.
Both are written only when their text changes, so an unchanged table doesn't rebuild; --stamp names
a file written on every run (the build's output, the tables its byproducts).
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from reach import functions_md_names, scan_sources, read_settings, strip_comments  # noqa: E402

RX_DIRECT = re.compile(r'\b(?:REX|GUEST)_FUNC\(\s*sub_([0-9A-F]{8})\s*\)')
RX_DEFINE = re.compile(r'^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)\(([^)]*)\)(.*)$', re.M)
RX_PASTED = re.compile(r'\b(?:REX|GUEST)_FUNC\(\s*(?:sub_\s*##\s*)?(\w+)\s*\)')
RX_INVOKE = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
RX_ADDRESS = re.compile(r'^(?:sub_|0x)?(82[0-9A-F]{6})$')
RX_MAPPING = re.compile(r'\{\s*0x([0-9A-Fa-f]+),\s*(sub_[0-9A-F]{8})\s*\}')
RX_NAMED_MAPPING = re.compile(r'\{\s*0x([0-9A-Fa-f]+),\s*([A-Za-z_]\w*)\s*\}')
RX_NAMED_FUNC = re.compile(r'\b(?:REX|GUEST)_FUNC\(\s*([A-Za-z_]\w*)\s*\)')


def source_files(src_dir):
    for root, dirs, files in os.walk(src_dir):
        dirs[:] = sorted(d for d in dirs if d != 'launcher')
        for f in sorted(files):
            if f.endswith(('.cpp', '.h', '.inc')):
                yield os.path.join(root, f)


def join_continuations(text):
    """Folds `\\`-continued lines into one, keeping the line count (blank lines after)."""
    out = []
    lines = text.split('\n')
    i = 0
    while i < len(lines):
        line = lines[i]
        extra = 0
        while line.rstrip('\r').endswith('\\') and i + 1 < len(lines):
            line = line.rstrip('\r')[:-1] + ' ' + lines[i + 1]
            i += 1
            extra += 1
        out.append(line)
        out.extend([''] * extra)
        i += 1
    return '\n'.join(out)


def call_arguments(text, open_paren):
    """The top-level arguments of the call whose '(' is at open_paren, or None if it doesn't close."""
    depth = 0
    args, cur = [], []
    for k in range(open_paren, len(text)):
        ch = text[k]
        if ch in '([{':
            depth += 1
            if depth == 1:
                continue
        elif ch in ')]}':
            depth -= 1
            if depth == 0:
                args.append(''.join(cur).strip())
                return args
        elif ch == ',' and depth == 1:
            args.append(''.join(cur).strip())
            cur = []
            continue
        cur.append(ch)
    return None


def read_macros(text):
    """{name: (params, body)} of the function-like #defines in text (continuations joined)."""
    out = {}
    for m in RX_DEFINE.finditer(text):
        params = [p.strip() for p in m.group(2).split(',')] if m.group(2).strip() else []
        out[m.group(1)] = (params, m.group(3))
    return out


def defining_macros(macros):
    """{name: (parameter indices that become a REX_FUNC(sub_##p), fixed addresses)}.

    A macro defines a function for a parameter when its body pastes it into REX_FUNC(sub_##p), or
    hands it to another such macro in a defining place; repeated until nothing changes."""
    out = {}
    for name, (params, body) in macros.items():
        idx = {params.index(p) for p in RX_PASTED.findall(body) if p in params}
        fixed = {int(a, 16) for a in RX_DIRECT.findall(body)}
        if idx or fixed:
            out[name] = (idx, fixed)
    changed = True
    while changed:
        changed = False
        for name, (params, body) in macros.items():
            idx, fixed = out.get(name, (set(), set()))
            idx, fixed = set(idx), set(fixed)
            for m in RX_INVOKE.finditer(body):
                inner = m.group(1)
                if inner == name or inner not in out:
                    continue
                args = call_arguments(body, m.end() - 1)
                if args is None:
                    continue
                inner_idx, inner_fixed = out[inner]
                fixed |= inner_fixed
                for i in inner_idx:
                    if i < len(args):
                        a = args[i]
                        if a in params:
                            idx.add(params.index(a))
                        else:
                            mm = RX_ADDRESS.match(a)
                            if mm:
                                fixed.add(int(mm.group(1), 16))
            if (idx, fixed) != out.get(name, (set(), set())) and (idx or fixed):
                out[name] = (idx, fixed)
                changed = True
    return out


def scan(src_dir):
    """{address: (file, line)} of every function SBX defines for a guest address."""
    raws = {path: open(path, encoding='utf-8', errors='replace').read().replace('\r\n', '\n')
            for path in source_files(src_dir)}
    # Only files that name REX_FUNC or a header's defining macro can define a function.
    texts = {}
    header_macros = {}
    for path, raw in raws.items():
        if path.endswith('.h') and ('REX_FUNC' in raw or 'GUEST_FUNC' in raw):
            texts[path] = join_continuations(strip_comments(raw))
            header_macros.update(read_macros(texts[path]))
    header_definers = list(defining_macros(header_macros))
    for path, raw in raws.items():
        if path not in texts and ('REX_FUNC' in raw or 'GUEST_FUNC' in raw or any(name in raw for name in header_definers)):
            texts[path] = join_continuations(strip_comments(raw))
    found = {}
    for path, text in texts.items():
        rel = os.path.relpath(path, os.path.dirname(src_dir)).replace(os.sep, '/')
        own = read_macros(text)
        macros = dict(header_macros)
        macros.update(own)
        defining = defining_macros(macros)
        # Blank the #define lines: a macro's body isn't a definition until it's invoked.
        lines = ['' if re.match(r'^[ \t]*#', line) else line for line in text.split('\n')]
        body = '\n'.join(lines)
        offsets = []
        at = 0
        for line in lines:
            offsets.append(at)
            at += len(line) + 1

        def line_of(pos):
            lo, hi = 0, len(offsets) - 1
            while lo < hi:
                mid = (lo + hi + 1) // 2
                if offsets[mid] <= pos:
                    lo = mid
                else:
                    hi = mid - 1
            return lo + 1

        for m in RX_DIRECT.finditer(body):
            found.setdefault(int(m.group(1), 16), (rel, line_of(m.start())))
        for m in RX_INVOKE.finditer(body):
            name = m.group(1)
            if name not in defining:
                continue
            args = call_arguments(body, m.end() - 1)
            if args is None:
                continue
            idx, fixed = defining[name]
            for a in fixed:
                found.setdefault(a, (rel, line_of(m.start())))
            for i in idx:
                if i < len(args):
                    mm = RX_ADDRESS.match(args[i])
                    if mm:
                        found.setdefault(int(mm.group(1), 16), (rel, line_of(m.start())))
                    else:
                        sys.stderr.write('call_table.py: %s:%d: %s(...) argument %d isn\'t an address: %r\n'
                                         % (rel, line_of(m.start()), name, i + 1, args[i]))
    return found


def generated_functions(gen_dir):
    """[(address, name)] of every recompiled function, from sbx_init.cpp's mapping list."""
    path = os.path.join(gen_dir, 'sbx_init.cpp')
    out = []
    for m in RX_MAPPING.finditer(open(path, encoding='utf-8', errors='replace').read()):
        out.append((int(m.group(1), 16), m.group(2)))
    return sorted(set(out))


def generated_named(gen_dir):
    """[(address, name)] of the generated functions with names of their own (not sub_X): xstart,
    the register save and restore helpers and the import thunks, from sbx_init.cpp's list."""
    path = os.path.join(gen_dir, 'sbx_init.cpp')
    out = []
    for m in RX_NAMED_MAPPING.finditer(open(path, encoding='utf-8', errors='replace').read()):
        if not re.match(r'^sub_[0-9A-F]{8}$', m.group(2)):
            out.append((int(m.group(1), 16), m.group(2)))
    return sorted(set(out))


def scan_named(src_dir, named):
    """{address: (name, file, line)} of the named generated functions SBX defines
    (`REX_FUNC(name)` written out; `named` is generated_named()'s list). Import answers
    (__imp__ names) aren't native functions: left out."""
    by_name = {name: a for a, name in named if not name.startswith('__imp__')}
    found = {}
    for path in source_files(src_dir):
        raw = open(path, encoding='utf-8', errors='replace').read().replace('\r\n', '\n')
        if 'REX_FUNC' not in raw and 'GUEST_FUNC' not in raw:
            continue
        text = strip_comments(raw)
        rel = os.path.relpath(path, os.path.dirname(src_dir)).replace(os.sep, '/')
        for m in RX_NAMED_FUNC.finditer(text):
            name = m.group(1)
            if name in by_name:
                found.setdefault(by_name[name], (name, rel, text.count('\n', 0, m.start()) + 1))
    return found


def c_string(text):
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


HEADER = ('// Generated by sbx_pc/tools/derex/call_table.py from sbx_pc/src at build time: don\'t edit.\n'
          '// Read by src/system/call_table.cpp.\n\n')


def entries_text(found, names, named_found=None):
    named_found = named_found or {}
    symbols = {a: 'sub_%08X' % a for a in found}
    for a, (name, _, _) in named_found.items():
        symbols.setdefault(a, name)
    lines = [HEADER, '#include "system/call_table.h"\n\n', 'extern "C" {\n']
    for a in sorted(symbols):
        lines.append('PPCFunc %s;\n' % symbols[a])
    lines.append('}\n\nnamespace sbx::call_table {\n\n')
    lines.append('extern const Entry kEntries[] = {\n')
    for a in sorted(symbols):
        own = named_found[a][0] if a in named_found and a not in found else ''
        lines.append('    {0x%08X, %s, %s},\n' % (a, symbols[a], c_string(names.get(a, own))))
    if not symbols:
        lines.append('    {0, nullptr, ""},\n')
    lines.append('};\nextern const size_t kEntryCount = %d;\n\n}  // namespace sbx::call_table\n' % len(symbols))
    return ''.join(lines)


def originals_text(generated, named=()):
    lines = [HEADER, '#include "system/call_table.h"\n\n', 'extern "C" {\n']
    for a, name in generated:
        lines.append('PPCFunc __imp__%s;\n' % name)
    for a, name in named:
        lines.append('PPCFunc %s;\n' % name)
    lines.append('}\n\nnamespace sbx::call_table {\n\n')
    lines.append('extern const Original kOriginals[] = {\n')
    for a, name in generated:
        lines.append('    {0x%08X, __imp__%s},\n' % (a, name))
    if not generated:
        lines.append('    {0, nullptr},\n')
    lines.append('};\nextern const size_t kOriginalCount = %d;\n\n' % len(generated))
    lines.append('extern const Entry kGeneratedNamed[] = {\n')
    for a, name in named:
        lines.append('    {0x%08X, %s, %s},\n' % (a, name, c_string(name)))
    if not named:
        lines.append('    {0, nullptr, ""},\n')
    lines.append('};\nextern const size_t kGeneratedNamedCount = %d;\n\n}  // namespace sbx::call_table\n'
                 % len(named))
    return ''.join(lines)


def write_if_changed(path, text):
    if os.path.exists(path) and open(path, encoding='utf-8', newline='').read() == text:
        return False
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--src', default='src')
    ap.add_argument('--generated', default='generated/default')
    ap.add_argument('--functions', default=os.path.join('..', 'docs', 'functions.md'))
    ap.add_argument('--out-dir')
    ap.add_argument('--no-originals', action='store_true',
                    help='after the cut: no generated code, so only call_table_entries.cpp is written')
    ap.add_argument('--stamp', help='a file touched on every run (the build\'s output; the tables are byproducts)')
    ap.add_argument('--list', action='store_true', help='print the addresses and where each is defined')
    ap.add_argument('--compare', action='store_true', help="compare with reach.py's override scan")
    args = ap.parse_args()

    found = scan(args.src)
    if args.list:
        for a in sorted(found):
            print('%08X\t%s:%d' % (a, found[a][0], found[a][1]))
        return 0
    if args.compare:
        overrides = scan_sources(args.src, read_settings(args.src))[0]
        mine, theirs = set(found), set(overrides)
        print('call_table.py: %d; reach.py: %d; both: %d' % (len(mine), len(theirs), len(mine & theirs)))
        for a in sorted(mine - theirs):
            print('only call_table.py\t%08X\t%s:%d' % (a, found[a][0], found[a][1]))
        for a in sorted(theirs - mine):
            print('only reach.py\t%08X\t%s' % (a, overrides[a]))
        return 0
    if not args.out_dir:
        ap.error('--out-dir, --list or --compare')

    if args.no_originals:
        generated, named, named_found = [], [], {}
    else:
        generated = generated_functions(args.generated)
        named = generated_named(args.generated)
        named_found = scan_named(args.src, named)
    names = functions_md_names(args.functions)
    known = {a for a, _ in generated}
    extra = sorted(a for a in found if a not in known)
    for a in extra if generated else []:
        sys.stderr.write('call_table.py: sub_%08X (%s:%d) has no recompiled function: SBX\'s own address\n'
                         % (a, found[a][0], found[a][1]))
    changed = write_if_changed(os.path.join(args.out_dir, 'call_table_entries.cpp'),
                               entries_text(found, names, named_found))
    if not args.no_originals:
        changed |= write_if_changed(os.path.join(args.out_dir, 'call_table_originals.cpp'),
                                    originals_text(generated, named))
    if args.stamp:
        with open(args.stamp, 'w', encoding='utf-8') as f:
            f.write('%d\n' % (len(found) + len(set(named_found) - set(found))))
    print('call_table.py: %d native functions, %d recompiled, %d generated with names of their own%s'
          % (len(found) + len(set(named_found) - set(found)), len(generated), len(named),
             '' if changed else ' (unchanged)'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
