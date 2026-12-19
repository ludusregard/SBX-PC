"""List every use of the ReXGlue SDK in sbx_pc/ (sources, CMake, tools, scripts), by subsystem.

    python tools/derex/inventory.py [--tree sbx_pc] [--tsv out.tsv] [--markdown]

Run from sbx_pc/ (or pass --tree). Scans src/ and tests/ (C++), CMakeLists.txt and cmake/,
tools/ and the scripts in sbx_pc/ for:
  - SDK headers (#include <rex/...>) and the generated headers (generated/default/...);
  - qualified SDK names (rex::...), REX_* / REXLOG_* / REXCVAR_* / REXCPU_* macros, PPCContext,
    PPCRegister, PPCFunc, PPCImageConfig;
  - kernel imports called by native code (__imp__<Name>), recompiled originals named by native code
    (__imp__sub_X), recompiled functions named (sub_X: overrides and calls), and the overrides
    themselves (REX_FUNC(sub_X));
  - CMake calls and variables of the SDK (rexglue_*, REXSDK_*, REXGLUE_*, rex::runtime, rexruntime);
  - tools and scripts that read generated/ or the SDK.
Each hit is counted per file and grouped by subsystem (see SUBSYSTEMS). --tsv writes every
(subsystem, item, file, count) row; --markdown prints the tables used in the C0 inventory.
"""
import argparse
import collections
import os
import re
import sys

CPP_EXT = ('.cpp', '.h', '.hpp', '.inc', '.cc')

# Subsystem of an SDK name or header, by prefix (first match wins).
SUBSYSTEMS = [
    ('app shell and window', ('rex/rex_app.h', 'rex/runtime.h', 'rex/ui/', 'rex::ReXApp', 'rex::ui',
                              'rex::Runtime', 'rex::RuntimeConfig', 'rex::PathConfig',
                              'REX_DEFINE_APP', 'rex/platform/env.h', 'rex::filesystem')),
    ('logging and settings', ('rex/logging', 'rex/cvar.h', 'REXLOG_', 'REXCVAR_', 'rex::cvar',
                              'rex::GetLogger', 'rex::AddSink', 'rex::RemoveSink', 'rex::log',
                              'REXCPU_')),
    ('kernel objects and threads', ('rex/system/kernel_state.h', 'rex/system/xthread.h', 'rex::system',
                                    'rex/thread.h', 'rex::thread', 'rex/chrono', 'rex::chrono',
                                    'rex::X_STATUS')),
    ('function dispatcher', ('rex/system/function_dispatcher.h', 'rex::runtime::FunctionDispatcher',
                             'rex::runtime::ResolveIndirectFunction')),
    ('guest memory', ('rex/system/xmemory.h', 'rex::memory', 'REX_LOAD_', 'REX_STORE_', 'REX_RAW_ADDR',
                      'REX_PHYS_HOST_OFFSET', 'REX_MM_')),
    ('audio', ('rex/audio/', 'rex::audio', 'REX_AUDIO_')),
    ('input', ('rex/input/', 'rex::input')),
    ('graphics definitions and shader translator', ('rex/graphics/', 'rex::graphics', 'rex/string/buffer.h',
                                                    'rex::string::StringBuffer', 'rex/ui/vulkan')),
    ('strings', ('rex/string/', 'rex::string')),
    ('PPC context and guest calls', ('PPCContext', 'PPCRegister', 'PPCFunc', 'PPCImageConfig', 'REX_FUNC',
                                     'REX_CALL_', 'REX_EXTERN', 'DEFINE_REX_FUNC', 'DECLARE_REX_FUNC',
                                     'ppc_', 'rex::ppc', 'generated/', 'rex/ppc')),
]


def subsystem_of(item):
    # The more specific Vulkan header goes with graphics, not the UI.
    if item.startswith('rex/ui/vulkan'):
        return 'graphics definitions and shader translator'
    for name, prefixes in SUBSYSTEMS:
        if any(item.startswith(p) for p in prefixes):
            return name
    return 'other SDK'


RX_INCLUDE = re.compile(r'#\s*include\s*[<"]((?:rex/|generated/)[^>"]+)[>"]')
RX_QUALIFIED = re.compile(r'\brex::[A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*')
RX_MACRO = re.compile(r'\b(REX[A-Z0-9_]*|DEFINE_REX_FUNC|DECLARE_REX_FUNC|PPC(?:Context|Register|Func|ImageConfig)'
                      r'|ppc_(?:trap|setjmp|longjmp))\b')
RX_IMPORT = re.compile(r'\b__imp__([A-Z][A-Za-z0-9_]+)\b')
RX_ORIGINAL = re.compile(r'\b__imp__sub_([0-9A-F]{8})\b')
RX_SUB = re.compile(r'(?<!__imp__)\bsub_([0-9A-F]{8})\b')
RX_OVERRIDE = re.compile(r'REX_FUNC\(\s*sub_([0-9A-F]{8})\s*\)')
RX_CMAKE = re.compile(r'\b(rexglue_[a-z_]+|REXSDK_[A-Z_]+|REXGLUE_[A-Z_]+|rex::[a-z_]+|rexruntime|'
                      r'generated/[A-Za-z_./]+|sbx_xenos_shaders|SBX_SDK_[A-Z_]+|patches/rexglue-sdk)\b')
RX_SCRIPT = re.compile(r'(rexglue[-_a-z]*|rexruntime|REXSDK_DIR|generated/default|librexruntime|rex::[a-z]+)')

# Kernel import groups, by name.
IMPORT_GROUPS = [
    ('threads and sync', re.compile(r'^(Ke|Kf|Nt(Create|Set|Clear|Wait|Resume|Suspend|Duplicate)|Ex(Create|Terminate)Thread|'
                                    r'Ob|Rtl(Enter|Leave|Initialize|TryEnter)CriticalSection|KiApc)')),
    ('memory', re.compile(r'^(Mm|Nt(Allocate|Free|Query)VirtualMemory|Xam(Alloc|Free))')),
    ('files', re.compile(r'^(Nt(Create|Read|Write|Query|Set|Flush).*File|NtQueryFullAttributesFile|XamContent)')),
    ('graphics (Vd)', re.compile(r'^(Vd|XGetVideoMode)')),
    ('audio (XAudio, XMA)', re.compile(r'^(XAudio|XMA)')),
    ('input', re.compile(r'^XamInput')),
    ('network', re.compile(r'^NetDll_')),
    ('system services (Xam, XMsg, Xex)', re.compile(r'^(Xam|XMsg|XNotify|Xex|XGet|HalReturn)')),
    ('helpers (Rtl, time, text, debug)', re.compile(r'^(Rtl|Dbg|sprintf|_vsnprintf|vswprintf|ExGet|ExRegister|KeQuery)')),
]


def import_group(name):
    for group, rx in IMPORT_GROUPS:
        if rx.match(name):
            return group
    return 'other'


def walk(root, exts):
    for d, dirs, files in os.walk(root):
        dirs[:] = [x for x in dirs if x not in ('__pycache__', 'generated', 'build', 'out')]
        for f in sorted(files):
            if f.endswith(exts):
                yield os.path.join(d, f)


def scan(tree):
    rows = collections.Counter()      # (subsystem, item, file) -> count
    imports = collections.Counter()   # (import, file)
    originals = collections.Counter()  # file -> count of __imp__sub_X
    subs = collections.Counter()       # file -> sub_X mentions (not __imp__)
    overrides = collections.Counter()  # file -> REX_FUNC(sub_X) count
    cmake = collections.Counter()      # (item, file)
    scripts = collections.Counter()    # (item, file)

    def rel(p):
        return os.path.relpath(p, tree).replace(os.sep, '/')

    for top in ('src', 'tests'):
        base = os.path.join(tree, top)
        if not os.path.isdir(base):
            continue
        for path in walk(base, CPP_EXT):
            f = rel(path)
            text = open(path, encoding='utf-8', errors='replace').read()
            for m in RX_INCLUDE.finditer(text):
                rows[(subsystem_of(m.group(1)), '#include ' + m.group(1), f)] += 1
            for line in text.splitlines():
                s = line.lstrip()
                if s.startswith('#include'):
                    continue
                for m in RX_QUALIFIED.finditer(line):
                    rows[(subsystem_of(m.group(0)), m.group(0), f)] += 1
                for m in RX_MACRO.finditer(line):
                    name = m.group(1)
                    # REX_FUNC(sub_X) overrides are counted on their own below.
                    rows[(subsystem_of(name), name, f)] += 1
                for m in RX_IMPORT.finditer(line):
                    imports[(m.group(1), f)] += 1
                originals[f] += len(RX_ORIGINAL.findall(line))
                subs[f] += len(RX_SUB.findall(line))
                overrides[f] += len(RX_OVERRIDE.findall(line))

    cmake_files = [os.path.join(tree, 'CMakeLists.txt')] + list(walk(os.path.join(tree, 'cmake'), ('.cmake',)))
    for path in cmake_files:
        if not os.path.exists(path):
            continue
        f = rel(path)
        for line in open(path, encoding='utf-8', errors='replace'):
            if line.lstrip().startswith('#'):
                continue
            for m in RX_CMAKE.finditer(line):
                cmake[(m.group(1), f)] += 1

    script_files = [p for p in walk(os.path.join(tree, 'tools'), ('.py', '.sh', '.bat', '.md', '.cpp'))
                    if '/derex/' not in p.replace(os.sep, '/')]
    script_files += [os.path.join(tree, n) for n in os.listdir(tree)
                     if n.endswith(('.sh', '.bat', '.py', '.json', '.toml'))]
    for path in script_files:
        f = rel(path)
        for line in open(path, encoding='utf-8', errors='replace'):
            for m in RX_SCRIPT.finditer(line):
                scripts[(m.group(1), f)] += 1
    return rows, imports, originals, subs, overrides, cmake, scripts


def files_summary(counter_by_file, limit=8):
    items = sorted(counter_by_file.items(), key=lambda kv: (-kv[1], kv[0]))
    shown = ', '.join(f'`{f}` {n}' for f, n in items[:limit])
    if len(items) > limit:
        shown += f', +{len(items) - limit} files'
    return shown


def markdown(rows, imports, originals, subs, overrides, cmake, scripts):
    out = []
    by_sub = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
    for (sub, item, f), n in rows.items():
        by_sub[sub][item][f] += n
    out.append('### Sources: SDK names, headers and macros by subsystem\n')
    out.append('| Subsystem | Uses | Files | Item | Count | Files using it |')
    out.append('|---|---|---|---|---|---|')
    for sub in sorted(by_sub, key=lambda s: -sum(sum(c.values()) for c in by_sub[s].values())):
        items = by_sub[sub]
        total = sum(sum(c.values()) for c in items.values())
        nfiles = len({f for c in items.values() for f in c})
        first = True
        for item in sorted(items, key=lambda i: -sum(items[i].values())):
            c = items[item]
            out.append(f'| {sub if first else ""} | {total if first else ""} | {nfiles if first else ""} | '
                       f'`{item}` | {sum(c.values())} | {files_summary(c, 5)} |')
            first = False
    out.append('')

    out.append('### Kernel imports called by native code (`__imp__<Name>`)\n')
    out.append('| Group | Import | Count | Files |')
    out.append('|---|---|---|---|')
    by_imp = collections.defaultdict(collections.Counter)
    for (name, f), n in imports.items():
        by_imp[name][f] += n
    for name in sorted(by_imp, key=lambda x: (import_group(x), x)):
        out.append(f'| {import_group(name)} | `{name}` | {sum(by_imp[name].values())} | {files_summary(by_imp[name], 4)} |')
    out.append('')

    out.append('### Guest call machinery per file (overrides, originals named, recompiled names)\n')
    out.append('| File | `REX_FUNC(sub_X)` overrides | `__imp__sub_X` named | `sub_X` named |')
    out.append('|---|---|---|---|')
    files = sorted(set(overrides) | set(originals) | set(subs), key=lambda f: -(overrides[f] + originals[f] + subs[f]))
    tot = [0, 0, 0]
    for f in files:
        if overrides[f] + originals[f] + subs[f] == 0:
            continue
        tot[0] += overrides[f]; tot[1] += originals[f]; tot[2] += subs[f]
    out.append(f'| all {sum(1 for f in files if overrides[f] + originals[f] + subs[f])} files | {tot[0]} | {tot[1]} | {tot[2]} |')
    by_dir = collections.defaultdict(lambda: [0, 0, 0, 0])
    for f in files:
        if overrides[f] + originals[f] + subs[f] == 0:
            continue
        d = '/'.join(f.split('/')[:2])
        v = by_dir[d]
        v[0] += 1; v[1] += overrides[f]; v[2] += originals[f]; v[3] += subs[f]
    for d, v in sorted(by_dir.items(), key=lambda kv: -kv[1][3]):
        out.append(f'| `{d}/` ({v[0]} files) | {v[1]} | {v[2]} | {v[3]} |')
    out.append('')

    out.append('### CMake\n')
    out.append('| Item | Count | Files |')
    out.append('|---|---|---|')
    by_item = collections.defaultdict(collections.Counter)
    for (item, f), n in cmake.items():
        by_item[item][f] += n
    for item in sorted(by_item, key=lambda i: -sum(by_item[i].values())):
        out.append(f'| `{item}` | {sum(by_item[item].values())} | {files_summary(by_item[item], 4)} |')
    out.append('')

    out.append('### Tools and scripts\n')
    out.append('| File | Items |')
    out.append('|---|---|')
    by_file = collections.defaultdict(collections.Counter)
    for (item, f), n in scripts.items():
        by_file[f][item] += n
    for f in sorted(by_file):
        out.append(f'| `{f}` | ' + ', '.join(f'`{i}` {n}' for i, n in sorted(by_file[f].items(), key=lambda kv: -kv[1])) + ' |')
    out.append('')
    return '\n'.join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--tree', default='.', help='sbx_pc/ (default: the current folder)')
    ap.add_argument('--tsv', help='write every row here')
    ap.add_argument('--markdown', action='store_true', help='print the tables as markdown')
    a = ap.parse_args()
    tree = os.path.abspath(a.tree)
    if not os.path.isdir(os.path.join(tree, 'src')):
        sys.exit(f'{tree}: no src/ (run from sbx_pc/ or pass --tree)')
    result = scan(tree)
    rows, imports, originals, subs, overrides, cmake, scripts = result
    if a.tsv:
        with open(a.tsv, 'w') as out:
            out.write('kind\tsubsystem\titem\tfile\tcount\n')
            for (sub, item, f), n in sorted(rows.items()):
                out.write(f'source\t{sub}\t{item}\t{f}\t{n}\n')
            for (name, f), n in sorted(imports.items()):
                out.write(f'import\t{import_group(name)}\t{name}\t{f}\t{n}\n')
            for f in sorted(set(overrides) | set(originals) | set(subs)):
                for label, c in (('REX_FUNC(sub_X)', overrides), ('__imp__sub_X', originals), ('sub_X', subs)):
                    if c[f]:
                        out.write(f'guest-call\tPPC context and guest calls\t{label}\t{f}\t{c[f]}\n')
            for (item, f), n in sorted(cmake.items()):
                out.write(f'cmake\tbuild\t{item}\t{f}\t{n}\n')
            for (item, f), n in sorted(scripts.items()):
                out.write(f'script\ttools\t{item}\t{f}\t{n}\n')
    if a.markdown or not a.tsv:
        print(markdown(*result))


if __name__ == '__main__':
    main()
