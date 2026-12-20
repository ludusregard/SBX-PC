"""SBX's call table: guest address -> the native C++ function, generated from the native code.

    python tools/derex/call_table.py --out-dir DIR [--src src] [--functions ../docs/functions.md]
                                     [--stamp FILE]
    python tools/derex/call_table.py --list [--src src]          # the addresses, one a line
    python tools/derex/call_table.py --declarations src/guest/functions.h [--src src]

Run from sbx_pc/ (the build runs it: CMakeLists.txt, into the build folder). It reads every .cpp,
.h and .inc under src/ except src/launcher/ and src/guest/functions.h, and finds each function
SBX defines for a guest address:
  - `GUEST_FUNC(sub_XXXXXXXX) {` written out (`extern "C"` or not);
  - a macro whose body defines `GUEST_FUNC(sub_##param)` (or invokes such a macro with one of its
    own parameters), at each invocation: the argument in that parameter's place. Macros are
    looked up in the file's own #defines, then the headers'.
Comments and string literals are left out. A declaration (`GUEST_FUNC(sub_X);`) isn't a definition.

--out-dir writes call_table_entries.cpp: kEntries, sorted by address: {address, &sub_X, name}, the
name docs/functions.md's when it has one. It's written only when its text changes, so an unchanged
table doesn't rebuild; --stamp names a file written on every run (the build's output, the table
its byproduct).

--declarations FILE writes src/guest/functions.h: a declaration for every function the table
holds, for code that calls one by its address name. Run it after adding a function.
"""
import argparse
import os
import re
import sys

RX_DIRECT = re.compile(r'\bGUEST_FUNC\(\s*sub_([0-9A-F]{8})\s*\)\s*\{')
RX_DEFINE = re.compile(r'^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)\(([^)]*)\)(.*)$', re.M)
RX_PASTED = re.compile(r'\bGUEST_FUNC\(\s*(?:sub_\s*##\s*)?(\w+)\s*\)')
RX_DIRECT_IN_MACRO = re.compile(r'\bGUEST_FUNC\(\s*sub_([0-9A-F]{8})\s*\)')
RX_INVOKE = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
RX_ADDRESS = re.compile(r'^(?:sub_|0x)?(82[0-9A-F]{6})$')

DECLARATIONS = os.path.join('guest', 'functions.h')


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


def functions_md_names(path):
    """{address: name} from docs/functions.md's function tables."""
    names = {}
    if not os.path.exists(path):
        return names
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'^\| `sub_([0-9A-F]{8})` \| `([^`]*)`', line)
        if m:
            names.setdefault(int(m.group(1), 16), m.group(2))
    return names


def source_files(src_dir):
    for root, dirs, files in os.walk(src_dir):
        dirs[:] = sorted(d for d in dirs if d != 'launcher')
        for f in sorted(files):
            path = os.path.join(root, f)
            if f.endswith(('.cpp', '.h', '.inc')) and \
                    os.path.relpath(path, src_dir) != DECLARATIONS:
                yield path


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
    """{name: (parameter indices that become a GUEST_FUNC(sub_##p), fixed addresses)}.

    A macro defines a function for a parameter when its body pastes it into GUEST_FUNC(sub_##p), or
    hands it to another such macro in a defining place; repeated until nothing changes."""
    out = {}
    for name, (params, body) in macros.items():
        idx = {params.index(p) for p in RX_PASTED.findall(body) if p in params}
        fixed = {int(a, 16) for a in RX_DIRECT_IN_MACRO.findall(body)}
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
    # Only files that name GUEST_FUNC or a header's defining macro can define a function.
    texts = {}
    header_macros = {}
    for path, raw in raws.items():
        if path.endswith('.h') and 'GUEST_FUNC' in raw:
            texts[path] = join_continuations(strip_comments(raw))
            header_macros.update(read_macros(texts[path]))
    header_definers = list(defining_macros(header_macros))
    for path, raw in raws.items():
        if path not in texts and ('GUEST_FUNC' in raw or any(name in raw for name in header_definers)):
            texts[path] = join_continuations(strip_comments(raw))
    found = {}
    for path, text in texts.items():
        rel = os.path.relpath(path, os.path.dirname(src_dir)).replace(os.sep, '/')
        macros = dict(header_macros)
        macros.update(read_macros(text))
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


def c_string(text):
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


def entries_text(found, names):
    lines = ['// Generated by sbx_pc/tools/derex/call_table.py from sbx_pc/src at build time: don\'t edit.\n'
             '// Read by src/system/call_table.cpp.\n\n',
             '#include "system/call_table.h"\n\n', 'extern "C" {\n']
    for a in sorted(found):
        lines.append('PPCFunc sub_%08X;\n' % a)
    lines.append('}\n\nnamespace sbx::call_table {\n\n')
    lines.append('extern const Entry kEntries[] = {\n')
    for a in sorted(found):
        lines.append('    {0x%08X, sub_%08X, %s},\n' % (a, a, c_string(names.get(a, ''))))
    if not found:
        lines.append('    {0, nullptr, ""},\n')
    lines.append('};\nextern const size_t kEntryCount = %d;\n\n}  // namespace sbx::call_table\n' % len(found))
    return ''.join(lines)


def declarations_text(found):
    lines = ['// Generated by sbx_pc/tools/derex/call_table.py: every function SBX defines for a guest',
             '// address (the call table\'s entries). Regenerate with',
             '// `python tools/derex/call_table.py --declarations src/guest/functions.h` after adding one.',
             '',
             '#pragma once',
             '',
             '#include "guest/context.h"',
             '',
             'extern "C" {']
    lines += ['GUEST_FUNC(sub_%08X);' % a for a in sorted(found)]
    lines += ['}', '']
    return '\n'.join(lines)


def write_if_changed(path, text, crlf=False):
    if crlf:
        text = text.replace('\n', '\r\n')
    if os.path.exists(path) and open(path, encoding='utf-8', newline='').read() == text:
        return False
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(text)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--src', default='src')
    ap.add_argument('--functions', default=os.path.join('..', 'docs', 'functions.md'))
    ap.add_argument('--out-dir', help='write call_table_entries.cpp here')
    ap.add_argument('--stamp', help='a file written on every run (the build\'s output; the table is a byproduct)')
    ap.add_argument('--list', action='store_true', help='print the addresses and where each is defined')
    ap.add_argument('--declarations', metavar='FILE', help='write the declarations header (src/guest/functions.h)')
    args = ap.parse_args()
    if not (args.out_dir or args.list or args.declarations):
        ap.error('--out-dir, --list or --declarations')

    found = scan(args.src)
    if args.list:
        for a in sorted(found):
            print('%08X\t%s:%d' % (a, found[a][0], found[a][1]))
    if args.declarations:
        # The repository's sources keep Windows line ends.
        crlf = not os.path.exists(args.declarations) or \
            b'\r\n' in open(args.declarations, 'rb').read(4096)
        changed = write_if_changed(args.declarations, declarations_text(found), crlf)
        print('call_table.py: %s: %d functions%s' % (args.declarations, len(found), '' if changed else ' (unchanged)'))
    if args.out_dir:
        changed = write_if_changed(os.path.join(args.out_dir, 'call_table_entries.cpp'),
                                   entries_text(found, functions_md_names(args.functions)))
        print('call_table.py: %d native functions%s' % (len(found), '' if changed else ' (unchanged)'))
    if args.stamp:
        with open(args.stamp, 'w', encoding='utf-8') as f:
            f.write('%d\n' % len(found))
    return 0


if __name__ == '__main__':
    sys.exit(main())
