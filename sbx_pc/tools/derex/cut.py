"""The cut (docs: C0 design section 7): turns a copy of the tree into the tree without ReXGlue.

    python sbx_pc/tools/derex/cut.py --tree ROOT [--report DIR] [--image FILE]

ROOT is a scratch copy of the repository (the folder holding sbx_pc/ and docs/); cut.py rewrites it
in place and refuses the tree it is itself in. Nothing is built. Steps, in order (each logged):

  1. Build options: `#if`s on SBX_OWN_MAIN and SBX_KERNEL_IMPORTS resolved as defined, SBX_MEASURE as
     not (its hooks are on the generated code).
  2. Settings: every `--native_*` flag (group "Overrides") and `sbx_*` swap setting is fixed at its
     cut value (on; sbx_image_map "on"); the diagnostics that need ReXGlue (DIAGNOSTICS below) at
     theirs. Each condition that tests them is folded: `if (!On()) { __imp__...; return; }` goes,
     `if (On()) {...} else {...}` keeps its first branch, `!On() || x` becomes `x`; inside the
     fallback macros too, so they become the flag-free prologue (a parameter that only carried a
     fixed setting goes, with its arguments). A file's On()/NativeX() helpers
     count as their flags. Code after a `return` the folding made unconditional goes. The
     settings' definitions and declarations go, and their names go to the retired table
     (base/retired_settings.inc): accepted and ignored with a warning for one release.
  3. `reach: unused with ...` markers (reach.py): what they mark is removed (a function, a
     declaration, a line, a namespace, a file with its CMake line); a marked call to an original
     becomes a stop. Markers on a constant or a namespace wait for the rest of their file, so their
     users go first. A `target unused` marker only goes (the address it sits on is still handed on).
  4. Every `__imp__sub_X` call left (edge cases nobody ported, D4) becomes
     `guest::NoNativeFunction(ctx, "sub_X")`: logs and stops.
  5. Files that exist only for ReXGlue are removed (REMOVED_FILES, at step 1). The SDK halves of
     SBX's own files go: REPLACED_FILES take cut_files/'s copy (only while the file is the one the
     copy was written from), the edits in PATCHES are made (each anchored: an anchor that no
     longer matches is reported, not guessed), each SDK import holder still called becomes
     guest::kernel::Unanswered, SBX_KERNEL_IMPORT loses its group, and the settings that kept the
     SDK's F4 tab move to SBX's (SETTING_PLACES).
  6. src/guest/context.h (SBX's register context and memory macros, from cut_files/) and
     src/guest/functions.h (generated: a declaration for every function SBX defines) take the place
     of generated/; REX_ macros are renamed GUEST_ (REX_FUNC -> GUEST_FUNC, ...).
  7. CMakeLists.txt: generated/ sources, the SDK, its patches and the build options out; the
     call table without the originals; the third-party libraries SBX still needs from SBX's own
     thirdparty/ (THIRDPARTY).
  8. Checks: no `rex/` or `generated/` include, no `__imp__sub_`, no `sub_X` that SBX doesn't
     define (each listed with where), no removed setting named, nothing of the SDK named outside
     the renderer, no REX_ macro anywhere.

--stop-after STEP writes the tree as it stands after STEP and stops (a patch of step 5 is written
against the tree after step 4).

The report (--report, default ROOT/cut_report) holds cut.log (every edit), manual.md (what cut.py
can't do: each item with file and line) and retired_settings.txt.
"""
import argparse
import collections
import os
import re
import shutil
import sys
import time

T0 = time.time()
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cut_source as cs  # noqa: E402

# Build options: the only build after the cut.
BUILD_SYMBOLS = {'SBX_OWN_MAIN': True, 'SBX_KERNEL_IMPORTS': True, 'SBX_MEASURE': False}

# Diagnostics: those whose checks need ReXGlue (the SDK's tables, the recompiled library) are fixed
# at the value given and removed; the rest stay settings.
DIAGNOSTICS = {
    'check_call_table': (False, "compares SBX's call table with the SDK's function table"),
    'log_imports': (False, 'the measure build: hooks on the generated code\'s imports'),
    'log_originals': (False, 'the measure build: counts calls into recompiled originals'),
    'log_recompiled': (False, 'the measure build: a hook in every generated function'),
    'device_compare': (False, 'compares the device API with the recompiled D3D library'),
    'native_renderer_check_draw_writes': (False, "checks the recompiled library's draw against the device"),
    'native_renderer_library_packets': (False, 'lets the recompiled library write the draw packets'),
    'device_draws_from_api': (True, 'with no library, the draws come from the device API (D7: check)'),
    # Lead's call (2026-12-07): the XMV movie fallback goes at the cut.
    'play_movies_with_ffmpeg': (True, 'off ran the recompiled XMV player'),
}

# Run-time switches that read a fixed setting once into state of their own (so the folding can't see
# through them): their value at the cut. 'ns::Name' matches a call qualified with ns (or made inside
# the file that defines it); 'Name' any call.
EXTRA_HELPERS = {
    'input::Enabled': True,          # input/pads.cpp: g_enabled = sbx_input
    'driver::On': True,              # audio/output_driver.cpp: sbx_audio_output, read once
    'XAudioUnneeded': True,          # game/car_voices.cpp: the cars, cues and voice chat SBX's
    'ThreadsAnswered': True,         # guest/kernel/imports.cpp: sbx_kernel_threads (+ sync, TLS)
    'HandlesAnswered': True,         # guest/kernel/imports.cpp: sbx_kernel_handles (+ threads, files)
    'MemoryWanted': True,            # guest/kernel/imports.cpp: sbx_memory and what it needs
    'threads::On': True,             # guest/kernel/threads.cpp: Answers(kThreads), always after the cut
}

# Functions returning a pointer that is never null after the cut: true in a condition
# (`if (T* x = F())`, `F() != nullptr`), never replaced in an expression.
NONNULL_HELPERS = {
    'SbxMemory',                     # guest/memory.h: SBX's memory, made before the game starts
}

# Settings named like flags that aren't fallbacks: kept.
KEEP_SETTINGS = set()

# Files that are ReXGlue's glue only: removed (their names out of CMakeLists.txt too).
REMOVED_FILES = [
    'sbx_pc/src/main.cpp',                 # ReXGlue's app entry (SBX_OWN_MAIN's app/main.cpp stays)
    'sbx_pc/src/sbx_app.h',                # ReXApp
    'sbx_pc/src/app/runtime_stand_ins.cpp',  # what the generated code asked of ReXGlue's runtime
    'sbx_pc/src/base/log_sdk.cpp',         # the SDK's log lines into SBX's
    'sbx_pc/src/base/log_sdk.h',
    'sbx_pc/src/debug/measure.cpp',        # the measure build (hooks on generated code)
    'sbx_pc/src/debug/measure.h',
    'sbx_pc/src/debug/import_hooks.cpp',
    'sbx_pc/src/debug/import_list.inc',
    'sbx_pc/src/debug/entry_hook.h',
    # The SDK halves of SBX's own files (C12): what is left of them is SBX's alone or nothing.
    'sbx_pc/src/game/memory_sdk_space.h',      # the SDK's guest memory as a page_ops Space
    'sbx_pc/src/guest/kernel/handle_link.cpp',  # whether the SDK's table holds a handle (never)
    'sbx_pc/src/guest/kernel/handle_link.h',    # (its object types: title.h's, called directly)
    'sbx_pc/src/audio/native_audio.cpp',       # the output in the SDK's runtime (audio/output.h is
    'sbx_pc/src/audio/native_audio.h',         # the only path; car_voices.cpp calls it directly)
    'sbx_pc/src/renderer/sdk_gpu.cpp',         # the shader translator and the SDK's GPU side (R1)
    'sbx_pc/src/renderer/app_window.cpp',      # the hidden SDK window (window.cpp sets the title)
    'sbx_pc/src/renderer/app_window.h',
]

# Files whose SDK half runs through them (C12): replaced whole by cut_files/'s copy, written from
# the file at the source hash given (sha256 of its LF text, first 16 digits). A file that changed
# since is left as the folding made it and listed in manual.md: compare the change with the
# replacement, carry it over, and give the new hash here (cut.py's log names it).
REPLACED_FILES = {
    'sbx_pc/src/guest/kernel/imports.h': '03190f83acd0387b',
    'sbx_pc/src/guest/kernel/imports.cpp': '2ed1be322244eda2',
    'sbx_pc/src/guest/kernel/memory_link.h': '1d584c2f3f95e3f0',
    'sbx_pc/src/guest/kernel/memory_link.cpp': '2114e771ae8a1066',
    'sbx_pc/src/guest/kernel/thread_link.h': 'c29000ca23a023e7',
    'sbx_pc/src/guest/kernel/thread_link.cpp': '7a5497975f0f4577',
    'sbx_pc/src/guest/kernel/system_imports.cpp': '9032a892d96edab6',
    'sbx_pc/src/game/memory_system.cpp': '84700014198275a3',
    'sbx_pc/src/system/image_map.h': '8e28b5f4d4e9ef8e',
    'sbx_pc/src/system/image_map.cpp': '592d3d758b5138e1',
    'sbx_pc/src/system/call_table.h': '239e3b058e2ea2bd',
    'sbx_pc/src/system/call_table.cpp': 'f41d3817e74ec09b',
}

# Settings that were the SDK's cvars and kept its F4 tab: their place after the cut (a
# suggestion). (group, subgroup) -> (group, subgroup).
SETTING_PLACES = {
    ('ReXGlue', 'Log'): ('Logging', 'Log'),
    ('ReXGlue', 'Input'): ('Game', 'Input'),
    ('ReXGlue', 'Input/Keybinds/Controller'): ('Game', 'Input/Keybinds/Controller'),
    ('ReXGlue', 'Kernel'): ('Game', 'Console'),
}

# The third-party libraries SBX still needs once the SDK is out (CMake: cmake/thirdparty.cmake,
# from sbx_pc/thirdparty/). Listed in the report; the submodules are added by hand.
THIRDPARTY = [
    ('SDL3', 'thirdparty/SDL', 'window, events, audio device, message boxes (static, the SDK\'s options)'),
    ('ImGui', 'thirdparty/imgui', 'the F4 overlay and the launcher, with its SDL3, Vulkan and DX12 back ends'),
    ('Vulkan-Headers', 'thirdparty/Vulkan-Headers', 'the Vulkan back end (loaded at run time)'),
    ('xxHash', 'thirdparty/xxHash', 'base/hash.h (header only)'),
]
DROPPED_THIRDPARTY = ['fmt (std::format)', 'spdlog (SBX\'s log)', 'simde (no recompiled code)',
                      'tomlplusplus (settings_file.cpp\'s own reader: check)', 'glslang and the shader '
                      'translator (D5: all shaders SBX\'s GLSL)', 'libmspack, tiny-aes-c, aes_128 (the SDK\'s '
                      'XEX loader: the launcher extracts the image)']


class Report:
    def __init__(self):
        self.log = []
        self.manual = []   # (section, text)

    def step(self, title):
        import time
        sys.stderr.write('%7.1fs %s\n' % (time.time() - T0, title))
        self.log.append('')
        self.log.append('== ' + title)

    def note(self, text):
        self.log.append(text)

    def todo(self, section, text):
        self.manual.append((section, text))
        self.log.append('MANUAL: ' + text)


# ---------------------------------------------------------------- the tree

def source_hash(text):
    """A file's identity for REPLACED_FILES: sha256 of its LF text, the first 16 hex digits."""
    import hashlib
    return hashlib.sha256(text.encode('utf-8')).hexdigest()[:16]


class Tree:
    def __init__(self, root):
        self.root = root
        self.files = {}   # rel path -> text (LF)
        self.crlf = {}
        self.removed = set()
        self.source_hash = {}  # rel path -> source_hash() of the file as cut.py found it
        src = os.path.join(root, 'sbx_pc', 'src')
        for dirpath, dirs, names in os.walk(src):
            dirs.sort()
            for name in sorted(names):
                if not name.endswith(('.cpp', '.h', '.inc')):
                    continue
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, root).replace(os.sep, '/')
                raw = open(path, 'rb').read().decode('utf-8')
                self.crlf[rel] = '\r\n' in raw
                self.files[rel] = raw.replace('\r\n', '\n')
                self.source_hash[rel] = source_hash(self.files[rel])
        self.changed = set()

    def set(self, rel, text):
        if self.files.get(rel) != text:
            self.files[rel] = text
            self.changed.add(rel)

    def add(self, rel, text, crlf=True):
        self.files[rel] = text
        self.crlf[rel] = crlf
        self.changed.add(rel)

    def remove(self, rel):
        if rel in self.files:
            del self.files[rel]
            self.removed.add(rel)

    def write(self):
        for rel in sorted(self.changed):
            if rel not in self.files:
                continue
            path = os.path.join(self.root, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            text = self.files[rel]
            if self.crlf.get(rel, True):
                text = text.replace('\n', '\r\n')
            with open(path, 'wb') as f:
                f.write(text.encode('utf-8'))
        for rel in sorted(self.removed):
            path = os.path.join(self.root, rel)
            if os.path.exists(path):
                os.remove(path)

    def code_files(self):
        return [r for r in sorted(self.files) if not r.startswith('sbx_pc/src/launcher/')]


# ---------------------------------------------------------------- settings

RX_SETTING = re.compile(r'\bSBX_SETTING_(BOOL|INT|FLOAT|DOUBLE|STRING|DECLARE)\s*\(')


def setting_statements(text, m):
    """[(kind, args, start, end)] of the SBX_SETTING_* statements in a file (end after the ';')."""
    out = []
    pp = cs.preprocessor_lines(text)
    for mm in RX_SETTING.finditer(m):
        if text.count('\n', 0, mm.start()) in pp:
            continue
        open_paren = mm.end() - 1
        close = cs.match_close(m, open_paren)
        if close < 0:
            continue
        args = split_args(text[open_paren + 1:close - 1], m[open_paren + 1:close - 1])
        end = cs.skip_space(m, close)
        if end < len(m) and m[end] == ';':
            end += 1
        out.append((mm.group(1), args, mm.start(), end))
    return out


def split_args(real, masked):
    args, depth, cur = [], 0, 0
    for k, ch in enumerate(masked):
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif ch == ',' and depth == 0:
            args.append(real[cur:k].strip())
            cur = k + 1
    args.append(real[cur:].strip())
    return args


def unquote(s):
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', s)
    return ''.join(parts) if parts else s


def read_settings(tree):
    """{name: {'type', 'default', 'group', 'subgroup', 'file'}} of every defined setting."""
    out = {}
    for rel in tree.code_files():
        text = tree.files[rel]
        if 'SBX_SETTING_' not in text:
            continue
        for kind, args, start, end in setting_statements(text, cs.mask(text)):
            if kind == 'DECLARE' or len(args) < 4:
                continue
            out[args[0]] = {'type': kind, 'default': args[1], 'group': unquote(args[2]),
                            'subgroup': unquote(args[3]), 'file': rel}
    return out


def cut_values(settings, report):
    """{name: value at the cut} of the settings that go; value True/False or a string."""
    values = {}
    for name, s in sorted(settings.items()):
        if name in KEEP_SETTINGS:
            continue
        if s['group'] == 'Overrides' and name.startswith('native_') and s['type'] == 'BOOL':
            values[name] = True
        elif s['group'] == 'Overrides' and name.startswith('sbx_'):
            values[name] = True if s['type'] == 'BOOL' else 'on'
        elif name in DIAGNOSTICS:
            values[name] = DIAGNOSTICS[name][0]
    for name in DIAGNOSTICS:
        if name not in settings:
            # Defined in a file step 1 removed (the measure build's): retired all the same.
            values[name] = DIAGNOSTICS[name][0]
            settings[name] = {'type': 'BOOL', 'default': '?', 'group': '-', 'subgroup': '-',
                              'file': '(a removed file)'}
            report.note('diagnostic %s: its file was removed; retired' % name)
    return values


# ---------------------------------------------------------------- helpers (On(), NativeX())

RX_HELPER = re.compile(r'(?:^|\n)[ \t]*(?:(?:static|inline|constexpr|\[\[nodiscard\]\])\s+)*bool\s+'
                       r'([A-Za-z_]\w*)\s*\(\s*(?:void\s*)?\)\s*(?:noexcept\s*)?\{\s*'
                       r'(?:return\s+([^;{}]+);|static\s+const\s+bool\s+(\w+)\s*=\s*([^;{}]+);\s*return\s+\3\s*;)\s*\}')


class HelperDef:
    def __init__(self, mm):
        self.name = mm.group(1)
        g = 2 if mm.group(2) is not None else 4
        self.expr = (mm.start(g), mm.end(g))
        self.start, self.end = mm.start(), mm.end()
        self.name_at = mm.start(1)


def find_helpers(m):
    return [HelperDef(mm) for mm in RX_HELPER.finditer(m)]


def namespaces_at(m, pos):
    """The names of the namespaces around pos (outermost first; '' for an anonymous one)."""
    out = []
    for mm in re.finditer(r'\bnamespace\s+([\w:]*)\s*\{', m[:pos]):
        close = cs.match_close(m, mm.end() - 1)
        if close < 0 or close > pos:
            out.extend(mm.group(1).split('::') if mm.group(1) else [''])
    return out


class Helpers:
    """Functions returning only a test of fixed settings: {name: [(file, namespaces, value, span)]}."""

    def __init__(self):
        self.defs = collections.defaultdict(list)
        self.defined_in = {}
        self.aliases, self.opened, self.usings = {}, {}, {}

    def scan_namespaces(self, tree):
        """Each file's namespace aliases and the named namespace paths it opens."""
        self.aliases, self.opened, self.usings = {}, {}, {}
        for rel in tree.code_files():
            m = cs.mask(tree.files[rel])
            self.aliases[rel] = {a: b.split('::')[-1] for a, b in
                                 re.findall(r'\bnamespace\s+(\w+)\s*=\s*([\w:]+)\s*;', m)}
            opened = set()
            for mm in re.finditer(r'\bnamespace\s+([\w:]+)\s*\{', m):
                path = tuple(x for x in namespaces_at(m, mm.end()) if x)
                opened.add(path)
            self.opened[rel] = opened
            # using game::memory::On;
            self.usings[rel] = {n: q for q, n in re.findall(r'\busing\s+(?:::)?(?:\w+::)*(\w+)::(\w+)\s*;', m)}

    def locate_extra(self, tree):
        """Which file defines each EXTRA_HELPERS function (for its unqualified calls)."""
        for key in EXTRA_HELPERS:
            kp = key.split('::')
            rx = re.compile(r'\bbool\s+%s\s*\(\s*\)\s*(?:noexcept\s*)?\{' % re.escape(kp[-1]))
            for rel in tree.code_files():
                text = tree.files[rel]
                if kp[-1] not in text:
                    continue
                m = cs.mask(text)
                for mm in rx.finditer(m):
                    if len(kp) == 1 or kp[-2] in namespaces_at(m, mm.start()):
                        self.defined_in[key] = rel

    def scan(self, tree, atom_value_for):
        self.defs.clear()
        for _ in range(5):
            changed = False
            for rel in tree.code_files():
                text = tree.files[rel]
                if 'bool' not in text:
                    continue
                m = cs.mask(text)
                for hd in find_helpers(m):
                    name = hd.name
                    expr_real = text[hd.expr[0]:hd.expr[1]]
                    expr_mask = m[hd.expr[0]:hd.expr[1]]
                    r = cs.evaluate(cs.parse_condition(expr_real, expr_mask), atom_value_for(rel))
                    value = r.value if r.kind == 'const' else None
                    key = (rel, hd.name_at)
                    entries = self.defs[name]
                    found = [e for e in entries if e[0] == rel and e[3] == key]
                    if found:
                        if found[0][2] != value:
                            entries.remove(found[0])
                            entries.append((rel, namespaces_at(m, hd.start), value, key))
                            changed = True
                        continue
                    entries.append((rel, namespaces_at(m, hd.start), value, key))
                    changed = True
            if not changed:
                break

    def value(self, call, rel, in_condition=True):
        """The value of `[ns::]Name()` called from file rel, or None."""
        parts = call.split('::')
        if parts[-1] in NONNULL_HELPERS:
            return True if in_condition else None
        for key, v in EXTRA_HELPERS.items():
            kp = key.split('::')
            if kp[-1] != parts[-1]:
                continue
            if len(kp) == 1 or (len(parts) > 1 and parts[-2] == kp[-2]) or \
                    (len(parts) == 1 and self.defined_in.get(key) == rel):
                return v
        name = parts[-1]
        quals = [p for p in parts[:-1] if p]
        if not quals and name in self.usings.get(rel, {}):
            quals = [self.usings[rel][name]]
        entries = self.defs.get(name, [])
        if not entries:
            return None
        if quals:
            q = quals[-1]
            # A namespace alias in the calling file (namespace rs = game::race_setup).
            q = self.aliases.get(rel, {}).get(q, q)
            cands = [e for e in entries if q in e[1]]
            own = [e for e in cands if e[0] == rel]
            cands = own or cands
            if not cands:
                cands = entries
        else:
            own = [e for e in entries if e[0] == rel]
            if own:
                cands = own
            else:
                # Defined in a namespace the calling file opens (declared in a header).
                opened = self.opened.get(rel, set())
                cands = [e for e in entries if tuple(n for n in e[1] if n) in opened and '' not in e[1]]
                if not cands:
                    cands = entries
        values = {e[2] for e in cands}
        if len(values) == 1:
            return values.pop()
        return None


def make_atom_value(values, helpers, rel, macro_params=None):
    def atom_value(atom):
        a = atom.strip()
        mm = re.fullmatch(r'SBX_GET\(\s*(\w+)\s*\)', a)
        if mm:
            name = mm.group(1)
            if macro_params and name in macro_params:
                return macro_params[name]
            v = values.get(name)
            return v if isinstance(v, bool) else None
        mm = re.fullmatch(r'SBX_GET\(\s*(\w+)\s*\)\s*(==|!=)\s*"([^"]*)"', a)
        if mm and isinstance(values.get(mm.group(1)), str):
            same = values[mm.group(1)] == mm.group(3)
            return same if mm.group(2) == '==' else not same
        mm = re.fullmatch(r'((?:\w+::)*\w+)\s*\(\s*\)', a)
        if mm and helpers is not None:
            return helpers.value(mm.group(1), rel)
        mm = re.fullmatch(r'((?:\w+::)*\w+)\s*\(\s*\)\s*(==|!=)\s*nullptr', a)
        if mm and helpers is not None:
            v = helpers.value(mm.group(1), rel)
            if v is not None:
                return v if mm.group(2) == '!=' else not v
        return None
    return atom_value


# ---------------------------------------------------------------- macros

RX_DEFINE_START = re.compile(r'^([ \t]*#[ \t]*define[ \t]+)([A-Za-z_]\w*)(\([^)]*\))?', re.M)


def macro_spans(text):
    """[(start, end, name, params)] of multi-line #defines (end after the last line's newline)."""
    out = []
    lines = text.split('\n')
    offsets = []
    at = 0
    for line in lines:
        offsets.append(at)
        at += len(line) + 1
    i = 0
    while i < len(lines):
        mm = RX_DEFINE_START.match(lines[i])
        if mm:
            j = i
            while lines[j].rstrip().endswith('\\') and j + 1 < len(lines):
                j += 1
            params = [p.strip() for p in mm.group(3)[1:-1].split(',')] if mm.group(3) else []
            end = offsets[j] + len(lines[j])
            out.append((offsets[i], end, mm.group(2), params))
            i = j + 1
            continue
        i += 1
    return out


def macro_body_to_code(block):
    """Splits a #define block into (head line text, body lines without the backslashes, column)."""
    lines = block.split('\n')
    col = 0
    for line in lines[:-1]:
        stripped = line.rstrip()
        if stripped.endswith('\\'):
            col = max(col, len(stripped) - 1)
    body = [line.rstrip()[:-1].rstrip() if line.rstrip().endswith('\\') else line for line in lines]
    return body, col


def code_to_macro_body(lines, col):
    lines = list(lines)
    while len(lines) > 1 and not lines[-1].strip():
        lines.pop()
    width = max([col] + [len(x) + 1 for x in lines[:-1]])
    out = []
    for k, line in enumerate(lines):
        if k < len(lines) - 1:
            out.append(line.ljust(width) + '\\')
        else:
            out.append(line)
    return '\n'.join(out)


def macro_invocation_args(tree, name, index):
    """The arguments given at parameter `index` in every invocation of macro `name`."""
    out = []
    rx = re.compile(r'\b%s\s*\(' % re.escape(name))
    for rel in tree.code_files():
        text = tree.files[rel]
        if name not in text:
            continue
        m = cs.mask(text)
        for mm in rx.finditer(m):
            line_s = cs.line_start(text, mm.start())
            if re.match(r'[ \t]*#[ \t]*define', text[line_s:mm.start()]):
                continue
            close = cs.match_close(m, mm.end() - 1)
            if close < 0:
                continue
            args = split_args(text[mm.end():close - 1], m[mm.end():close - 1])
            if index < len(args):
                out.append(args[index])
    return out


def fold_macros(tree, rel, values, helpers, report):
    text = tree.files[rel]
    spans = macro_spans(text)
    if not spans:
        return 0
    count = 0
    for start, end, name, params in reversed(spans):
        block = text[start:end]
        if 'if' not in block and 'SBX_GET' not in block:
            continue
        body, col = macro_body_to_code(block)
        head = body[0]
        code = '\n'.join(body[1:]) if len(body) > 1 else ''
        if not code.strip():
            continue
        # A parameter tested with SBX_GET(param): fixed when every invocation passes the same
        # fixed setting.
        macro_params = {}
        for k, p in enumerate(params):
            if re.search(r'SBX_GET\(\s*%s\s*\)' % re.escape(p), code):
                args = macro_invocation_args(tree, name, k)
                vals = {values.get(a) for a in args}
                if args and len(vals) == 1 and isinstance(next(iter(vals)), bool):
                    macro_params[p] = next(iter(vals))
        atom_value = make_atom_value(values, helpers, rel, macro_params)
        log = []
        new_code, n = cs.fold_conditions(code, atom_value, log, '%s (#define %s)' % (rel, name), in_macro=True)
        if n:
            new_block = code_to_macro_body([head] + new_code.split('\n'), col)
            text = text[:start] + new_block + text[end:]
            count += n
            for line in log:
                report.note(line)
    tree.set(rel, text)
    return count


def drop_fixed_macro_params(tree, values, report):
    """A macro parameter that every invocation passes a fixed setting's name and that the folded
    body no longer names goes, with its argument at each invocation."""
    defs = []
    for rel in tree.code_files():
        text = tree.files[rel]
        for start, end, name, params in macro_spans(text):
            if params:
                defs.append((rel, name, params))
    for rel, name, params in defs:
        text = tree.files[rel]
        spans = [sp for sp in macro_spans(text) if sp[2] == name]
        if len(spans) != 1:
            continue
        start, end = spans[0][:2]
        head_end = text.index(')', start) + 1
        body = cs.mask(text[head_end:end])
        drop = [k for k, p in enumerate(params)
                if not re.search(r'\b%s\b' % re.escape(p), body)
                and (lambda args: args and all(a in values for a in args))(macro_invocation_args(tree, name, k))]
        if not drop:
            continue
        kept = [p for k, p in enumerate(params) if k not in drop]
        head = text[start:head_end]
        new_head = head[:head.index('(')] + '(' + ', '.join(kept) + ')'
        tree.set(rel, text[:start] + new_head + text[head_end:])
        report.note('%s: #define %s: parameter(s) %s dropped (a fixed setting, unused after folding)'
                    % (rel, name, ', '.join(params[k] for k in drop)))
        rx = re.compile(r'\b%s\s*\(' % re.escape(name))
        for orel in tree.code_files():
            otext = tree.files[orel]
            if name not in otext:
                continue
            m = cs.mask(otext)
            edits = []
            for mm in rx.finditer(m):
                if re.match(r'[ \t]*#[ \t]*define', otext[cs.line_start(otext, mm.start()):mm.start()]):
                    continue
                close = cs.match_close(m, mm.end() - 1)
                if close < 0:
                    continue
                # The argument spans at depth 0.
                cuts, depth, cur = [], 0, mm.end()
                for k in range(mm.end(), close - 1):
                    ch = m[k]
                    if ch in '([{':
                        depth += 1
                    elif ch in ')]}':
                        depth -= 1
                    elif ch == ',' and depth == 0:
                        cuts.append((cur, k))
                        cur = k + 1
                cuts.append((cur, close - 1))
                if len(cuts) != len(params):
                    continue
                args = [otext[a:b].strip() for k, (a, b) in enumerate(cuts) if k not in drop]
                edits.append((mm.end(), close - 1, ', '.join(args)))
            for a, b, rep in sorted(edits, reverse=True):
                otext = otext[:a] + rep + otext[b:]
            tree.set(orel, otext)


# ---------------------------------------------------------------- folding

def fold_file(tree, rel, values, helpers, report):
    text = tree.files[rel]
    log = []
    text, n = cs.fold_conditions(text, make_atom_value(values, helpers, rel), log, rel)
    if n:
        text, k = cs.remove_after_return(text, log, rel)
    for line in log:
        report.note(line)
    tree.set(rel, text)
    return n


def substitute_values(tree, rel, values, helpers, report):
    """SBX_GET(fixed) and fixed helper calls left in expressions -> their literal."""
    text = tree.files[rel]
    m = cs.mask(text)
    pp = cs.preprocessor_lines(text)
    edits = []
    for mm in re.finditer(r'\bSBX_GET\(\s*(\w+)\s*\)', m):
        name = mm.group(1)
        if name in values:
            v = values[name]
            lit = ('true' if v else 'false') if isinstance(v, bool) else 'std::string("%s")' % v
            edits.append((mm.start(), mm.end(), lit))
    for mm in re.finditer(r'(?<![\w.>])((?:\w+::)*)([A-Z]\w*|On)\s*\(\s*\)', m):
        call = mm.group(1) + mm.group(2)
        # Not its own definition or a declaration.
        before = m[cs.line_start(m, mm.start()):mm.start()]
        if re.search(r'\bbool\s*$', before):
            continue
        if text.count('\n', 0, mm.start()) in pp:
            continue
        v = helpers.value(call, rel, False) if (helpers.defs.get(mm.group(2)) or
                                                any(k.split('::')[-1] == mm.group(2) for k in EXTRA_HELPERS)) else None
        if v is not None:
            edits.append((mm.start(), mm.end(), 'true' if v else 'false'))
    for a, b, rep in sorted(edits, reverse=True):
        report.note('%s:%d: %s -> %s' % (rel, text.count('\n', 0, a) + 1, text[a:b], rep))
        text = text[:a] + rep + text[b:]
    tree.set(rel, text)
    return len(edits)


def remove_setting_statements(tree, values, report):
    """Removes the definitions and declarations of the fixed settings (with a comment on the line)."""
    removed = collections.Counter()
    for rel in tree.code_files():
        text = tree.files[rel]
        if 'SBX_SETTING_' not in text:
            continue
        m = cs.mask(text)
        edits = []
        for kind, args, start, end in setting_statements(text, m):
            name = args[1] if kind == 'DECLARE' else args[0]
            if name not in values:
                continue
            wl = cs.whole_lines(text, start, end)
            if wl is None:
                # A trailing comment on the last line goes with it.
                le = cs.line_end(text, end)
                if text[end:le].strip().startswith('//') and not text[cs.line_start(text, start):start].strip():
                    wl = (cs.line_start(text, start), min(le + 1, len(text)))
            if wl:
                edits.append((wl[0], wl[1]))
            else:
                edits.append((start, end))
            removed[name] += 1
        for a, b in sorted(edits, reverse=True):
            text = text[:a] + text[b:]
        tree.set(rel, text)
    report.note('setting statements removed: %d (%d settings)' % (sum(removed.values()), len(removed)))


def remove_fixed_helpers(tree, helpers, report):
    """Removes helper definitions (and their header declarations) nothing calls any more."""
    names = {n for n, entries in helpers.defs.items() if any(e[2] is not None for e in entries)}
    all_text = {rel: cs.mask(tree.files[rel]) for rel in tree.code_files()}
    for name in sorted(names):
        rx_call = re.compile(r'(?<![\w.>])(?:\w+::)*%s\b' % re.escape(name))
        for rel, ns, value, key in list(helpers.defs[name]):
            if value is None or rel not in tree.files:
                continue
            text = tree.files[rel]
            m = cs.mask(text)
            # Find the definition again (offsets moved).
            defs = [hd for hd in find_helpers(m) if hd.name == name]
            for d in reversed(defs):
                uses_here = [u for u in rx_call.finditer(m) if not (d.start <= u.start() < d.end)
                             and not re.search(r'\bbool\s*$', m[cs.line_start(m, u.start()):u.start()])]
                in_anon_or_static = '' in namespaces_at(m, d.start) or 'static' in m[d.start:d.name_at]
                uses_else = 0
                if not in_anon_or_static:
                    for orel, om in all_text.items():
                        if orel == rel:
                            continue
                        for u in rx_call.finditer(om):
                            if re.search(r'\bbool\s*$', om[cs.line_start(om, u.start()):u.start()]):
                                continue
                            uses_else += 1
                if uses_here or uses_else:
                    continue
                start = d.start + (1 if m[d.start] == '\n' else 0)
                wl = cs.whole_lines(text, start, d.end)
                a, b = wl if wl else (start, d.end)
                a = cs.attached_comment_start(text, a)
                report.note('%s:%d: helper %s() removed (nothing calls it)' % (rel, text.count('\n', 0, a) + 1, name))
                text = text[:a] + text[b:]
                m = cs.mask(text)
            tree.set(rel, text)
            all_text[rel] = cs.mask(text)
        # Declarations `bool Name();` in headers with no definition left.
        still_defined = any(RX_HELPER_NAME(name).search(all_text[r]) for r in all_text)
        if still_defined:
            continue
        rx_decl = re.compile(r'^[ \t]*(?:\[\[nodiscard\]\]\s*)?bool\s+%s\s*\(\s*\)\s*;[^\n]*\n' % re.escape(name), re.M)
        for rel in tree.code_files():
            text = tree.files[rel]
            if not rel.endswith('.h') or name not in text:
                continue
            m = cs.mask(text)
            if any(rx_call.finditer(m)) and not rx_decl.search(m):
                continue
            uses = sum(1 for orel, om in all_text.items() for u in rx_call.finditer(om)
                       if not re.search(r'\bbool\s*$', om[cs.line_start(om, u.start()):u.start()]))
            if uses:
                continue
            for d in reversed(list(rx_decl.finditer(m))):
                a = cs.attached_comment_start(text, d.start())
                report.note('%s:%d: declaration of %s() removed' % (rel, text.count('\n', 0, a) + 1, name))
                text = text[:a] + text[d.end():]
            tree.set(rel, text)
            all_text[rel] = cs.mask(text)


def RX_HELPER_NAME(name):
    return re.compile(r'\bbool\s+%s\s*\(\s*(?:void\s*)?\)\s*(?:noexcept\s*)?\{' % re.escape(name))


# ---------------------------------------------------------------- markers

RX_MARK = re.compile(r'reach:\s*(file\s+|target\s+)?unused with\s+([a-z0-9_]+(?:\s*,\s*[a-z0-9_]+)*)')


def apply_markers(tree, values, report):
    """Removes what each `reach: unused with` marker marks when all its settings are fixed on.

    A file marker removes the file (its CMake line goes at step 7). A `target` marker only goes: the
    address it sits on is still handed on. Markers on a constant or a namespace come last in their
    file, once what named them has gone with the other markers."""
    for rel in list(tree.code_files()):
        text = tree.files[rel]
        if 'reach:' not in text:
            continue
        for _ in range(500):
            m = cs.mask(text)
            hit = None
            deferred = None
            for mm in re.finditer(r'reach:', text):
                # Only in comments: the mask blanked them.
                if m[mm.start()] != ' ':
                    continue
                rest = text[mm.start():cs.line_end(text, mm.start())]
                mk = RX_MARK.match(rest)
                if not mk:
                    continue
                names = [s.strip() for s in mk.group(2).split(',')]
                if not all(values.get(n) is True for n in names):
                    continue
                kind = (mk.group(1) or '').strip()
                if kind or marked_kind(text, m, mm.start()) == 'other':
                    hit = (mm.start(), kind)
                    break
                if deferred is None:
                    deferred = (mm.start(), kind)
            if hit is None:
                hit = deferred
            if hit is None:
                break
            pos, kind = hit
            if kind == 'file':
                lineno = text.count('\n', 0, pos) + 1
                tree.remove(rel)
                report.note('%s:%d: `reach: file unused` marker: file removed' % (rel, lineno))
                text = None
                break
            if kind == 'target':
                text = remove_target_marker(text, pos, rel, report)
                continue
            text = remove_marked(text, pos, False, rel, report)
        if text is not None:
            if text != tree.files[rel]:
                # What went leaves one blank line, not a run of them.
                text = re.sub(r'\n{3,}', '\n\n', text)
            tree.set(rel, text)


def marked_kind(text, m, pos):
    """'namespace', 'constant' or 'other': what the marker at pos marks (the namespace or constant
    markers wait for the rest of their file)."""
    a, b, kind = comment_extent(text, pos)
    if kind == 'line':
        code = cs.skip_space(m, b)
        stmt = m[code:code + 200]
        if stmt.lstrip().startswith('namespace'):
            return 'namespace'
    else:
        stmt = m[cs.line_start(text, pos):pos]
    if RX_MARKED_CONSTANT.match(stmt):
        return 'constant'
    return 'other'


RX_MARKED_CONSTANT = re.compile(r'\s*(?:static\s+)?(?:inline\s+)?(?:constexpr|const)\s+[\w:<>]+\s+(\w+)\s*=')


def remove_target_marker(text, pos, rel, report):
    """A `reach: target unused` marker: the address stays (still handed on); the marker goes."""
    lineno = text.count('\n', 0, pos) + 1
    a, b, kind = comment_extent(text, pos)
    report.note('%s:%d: `reach: target unused` marker removed; the address it marks stays' % (rel, lineno))
    if kind == 'line':
        return text[:a] + text[b:]
    return drop_trailing_comment(text, pos)


RX_NS_DECL = re.compile(r'(?:^|[;}])\s*(?:template\s*<[^>]*>\s*)?(?:'
                        r'(?:struct|class|union|enum(?:\s+class)?)\s+(\w+)'
                        r'|using\s+(\w+)\s*='
                        r'|(?:static\s+|inline\s+)*(?:constexpr|const)\s+[\w:<>]+\s+(\w+)\s*[=\[{]'
                        r'|[\w:<>]+[\s*&]+(\w+)\s*\()')


def namespace_names(m, open_pos, close_pos):
    """Names the namespace block m[open_pos:close_pos] declares at its top level (types, aliases,
    constants, functions); using-declarations of other names don't count."""
    top = []
    depth = 0
    for ch in m[open_pos + 1:close_pos - 1]:
        if ch == '{':
            depth += 1
            top.append('{' if depth == 1 else ' ')
        elif ch == '}':
            depth -= 1
            top.append('}' if depth == 0 else ' ')
        else:
            top.append(ch if depth == 0 else ' ')
    top = ';' + ''.join(top)
    names = set()
    for dm in RX_NS_DECL.finditer(top):
        name = next(g for g in dm.groups() if g)
        if name not in ('operator', 'if', 'for', 'while', 'switch', 'return'):
            names.add(name)
    return names


def remove_marked_namespace(text, m, a, code, rel, lineno, report):
    """A marker on a namespace: the namespace goes with its comment when nothing outside it names
    what it declares (the markers on its users went first); otherwise it stays and is listed."""
    brace = m.find('{', code)
    close = cs.match_close(m, brace)
    if brace < 0 or close < 0:
        report.todo('markers', '%s:%d: marker on a namespace cut.py can\'t delimit' % (rel, lineno))
        return blank_marker(text, a + text[a:].index('reach:'))
    names = namespace_names(m, brace, close)
    outside = m[:a] + m[close:]
    used = sorted(n for n in names if re.search(r'\b%s\b' % re.escape(n), outside))
    if used:
        report.todo('markers', '%s:%d: marked namespace still named after the cut (%s): kept'
                    % (rel, lineno, ', '.join(used)))
        return text[:a] + text[comment_extent(text, a)[1]:]
    start = cs.attached_comment_start(text, a)
    le = cs.line_end(text, close)
    # The namespace's closing comment (`}  // namespace`) goes with it.
    end = min(le + 1, len(text))
    report.note('%s:%d: marked namespace removed (%d lines; %d names)'
                % (rel, lineno, text[start:end].count('\n'), len(names)))
    return text[:start] + text[end:]


def comment_extent(text, pos):
    """(start, end after newline) of the comment holding pos: its // lines or its /* */."""
    ls = cs.line_start(text, pos)
    line = text[ls:cs.line_end(text, pos)]
    if line.lstrip().startswith('//'):
        a = ls
        b = cs.line_end(text, pos)
        # The marker's `(only from` list may go on over the next // lines.
        while True:
            nxt = b + 1
            if nxt >= len(text):
                break
            nl = text[nxt:cs.line_end(text, nxt)]
            seg = text[a:b]
            if nl.lstrip().startswith('//') and '(only from' in seg and ')' not in seg.split('(only from', 1)[1]:
                b = cs.line_end(text, nxt)
                continue
            break
        return a, min(b + 1, len(text)), 'line'
    return None, None, 'trailing'


def remove_marked(text, pos, whole_file, rel, report):
    lineno = text.count('\n', 0, pos) + 1
    if whole_file:
        report.todo('markers', '%s:%d: `reach: file unused` marker: the file is unused after the cut; '
                    'remove it and its CMake line by hand' % (rel, lineno))
        return text[:pos] + 'reach-done:' + text[pos + 6:]
    m = cs.mask(text)
    ls = cs.line_start(text, pos)
    # In a #define (/* */ on a continued line): the comment goes; the macro's original call after it
    # becomes a stop with the others (step 4).
    if text[ls:pos].rstrip().endswith('/*'):
        a = text.rfind('/*', 0, pos)
        b = text.find('*/', pos) + 2
        le = cs.line_end(text, b)
        rest = text[b:le].strip()
        if not text[ls:a].strip() and rest in ('\\', ''):
            report.note('%s:%d: marker in a macro removed; its original call becomes a stop' % (rel, lineno))
            return text[:ls] + text[le + 1:]
        report.note('%s:%d: marker in a macro blanked' % (rel, lineno))
        return text[:a] + ' ' * (b - a) + text[b:]
    a, b, kind = comment_extent(text, pos)
    if kind == 'line':
        # The next line of code: a statement, a declaration or a block it opens.
        code = cs.skip_space(m, b)
        # Skip further comment lines (the mask blanked them).
        e = cs.stmt_end(m, code)
        opens = None
        # A function or namespace: up to its block's end.
        brace = m.find('{', code)
        semi = m.find(';', code)
        if brace >= 0 and (semi < 0 or brace < semi):
            close = cs.match_close(m, brace)
            opens = close
        end = opens if opens is not None else e
        if end is None or end < 0:
            report.todo('markers', '%s:%d: marker before code cut.py can\'t delimit' % (rel, lineno))
            return blank_marker(text, pos)
        stmt = text[code:end]
        if re.match(r'\s*__imp__sub_[0-9A-F]{8}\(ctx, base\);', stmt):
            addr = re.match(r'\s*__imp__(sub_[0-9A-F]{8})', stmt).group(1)
            new = text[:a] + text[b:code] + '::guest::NoNativeFunction(ctx, "%s");' % addr + text[end:]
            report.note('%s:%d: marked original call -> stop' % (rel, lineno))
            return new
        if stmt.lstrip().startswith('namespace'):
            return remove_marked_namespace(text, m, a, code, rel, lineno, report)
        dm = re.match(r'\s*(?:static\s+)?(?:inline\s+)?(?:constexpr|const)\s+[\w:<>]+\s+(\w+)\s*=', stmt)
        if dm and not opens:
            others = m[:code] + m[end:]
            if re.search(r'\b%s\b' % re.escape(dm.group(1)), others):
                report.todo('markers', '%s:%d: marked %s is still named in the file: kept (check the marker)'
                            % (rel, lineno, dm.group(1)))
                return text[:a] + text[b:]
        wl = cs.whole_lines(text, code, end)
        a2 = cs.attached_comment_start(text, a)
        z = wl[1] if wl else end
        report.note('%s:%d: marked %s removed (%d lines)' % (rel, lineno, 'block' if opens else 'statement',
                                                            text[a2:z].count('\n')))
        return text[:a2] + text[z:]
    # A trailing marker: its line.
    line_s = ls
    code_part = m[line_s:pos]
    if re.match(r'\s*__imp__sub_[0-9A-F]{8}\(ctx, base\);', text[line_s:pos]):
        addr = re.search(r'__imp__(sub_[0-9A-F]{8})', text[line_s:pos]).group(1)
        indent = text[line_s:line_s + len(text[line_s:pos]) - len(text[line_s:pos].lstrip())]
        le = cs.line_end(text, pos)
        report.note('%s:%d: marked original call -> stop' % (rel, lineno))
        return text[:line_s] + indent + '::guest::NoNativeFunction(ctx, "%s");' % addr + text[le:]
    if re.search(r'\b__imp__sub_[0-9A-F]{8}\b', code_part):
        # A call to an original handed on (g.Call(__imp__sub_X, ...)): the marker goes, step 4
        # makes the call a stop.
        report.note('%s:%d: marker on an original call removed; the call becomes a stop' % (rel, lineno))
        return drop_trailing_comment(text, pos)
    dm = re.match(r'\s*(?:static\s+)?(?:inline\s+)?(?:constexpr|const)\s+[\w:<>]+\s+(\w+)\s*=', code_part)
    if dm:
        e = cs.stmt_end(m, cs.skip_space(m, line_s))
        others = m[:line_s] + m[max(e, line_s):]
        if re.search(r'\b%s\b' % re.escape(dm.group(1)), others):
            report.todo('markers', '%s:%d: marked %s is still named in the file: kept (check the marker)'
                        % (rel, lineno, dm.group(1)))
            return drop_trailing_comment(text, pos)
    if code_part.rstrip().endswith('{'):
        # A function whose line carries the marker: the whole function.
        brace = line_s + code_part.rstrip().rfind('{')
        close = cs.match_close(m, brace)
        start = cs.attached_comment_start(text, line_s)
        wl = cs.whole_lines(text, line_s, close)
        z = wl[1] if wl else close
        report.note('%s:%d: marked function removed (%d lines)' % (rel, lineno, text[start:z].count('\n')))
        return text[:start] + text[z:]
    e = cs.stmt_end(m, cs.skip_space(m, line_s))
    # The mask: the marker's own comment after the statement doesn't count.
    wl = cs.whole_lines(m, cs.skip_space(m, line_s), e) if e > 0 else None
    if wl:
        report.note('%s:%d: marked statement removed' % (rel, lineno))
        return text[:wl[0]] + text[wl[1]:]
    report.todo('markers', '%s:%d: trailing marker on code cut.py can\'t delimit' % (rel, lineno))
    return blank_marker(text, pos)


def drop_trailing_comment(text, pos):
    """Removes the // comment holding pos (a trailing marker) and the spaces before it."""
    a = text.rfind('//', cs.line_start(text, pos), pos + 1)
    if a < 0:
        return blank_marker(text, pos)
    le = cs.line_end(text, pos)
    return text[:a].rstrip(' \t') + text[le:]


def blank_marker(text, pos):
    return text[:pos] + 'reach-cut:' + text[pos + 6:]


# ---------------------------------------------------------------- originals left

RX_IMP_CALL = re.compile(r'\b__imp__(sub_[0-9A-F]{8})\s*\(\s*ctx\s*,\s*base\s*\)')
RX_IMP_VALUE_CALL = re.compile(r'\b([A-Za-z_]\w*)(\s*(?:\.|->)\s*Call\s*\()\s*__imp__(\w+)\s*[,)]')
RX_IMP_PASTE = re.compile(r'\b__imp__(sub_)?\s*##\s*(\w+)\s*\(\s*ctx\s*,\s*base\s*\)')


def sbx_import_names(tree):
    """The kernel imports SBX answers (SBX_KERNEL_IMPORT and __imp__ definitions)."""
    out = set()
    for rel in tree.code_files():
        text = tree.files[rel]
        for mm in re.finditer(r'\bSBX_KERNEL_IMPORT\(\s*(\w+)', text):
            out.add(mm.group(1))
        for mm in re.finditer(r'extern "C" void __imp__(\w+)\(', text):
            if not mm.group(1).startswith('sub_'):
                out.add(mm.group(1))
    return out


def stop_originals(tree, report):
    """Every call to a recompiled original left becomes a logged stop (and every call to an import
    SBX doesn't answer)."""
    total = 0
    sbx_imports = sbx_import_names(tree)
    for rel in tree.code_files():
        text = tree.files[rel]
        if '__imp__' not in text:
            continue
        m = cs.mask(text)
        edits = []
        for mm in RX_IMP_CALL.finditer(m):
            edits.append((mm.start(), mm.end(), '::guest::NoNativeFunction(ctx, "%s")' % mm.group(1)))
            report.note('%s:%d: __imp__%s -> stop' % (rel, text.count('\n', 0, mm.start()) + 1, mm.group(1)))
        for mm in RX_IMP_PASTE.finditer(m):
            name = ('"sub_" #%s' if mm.group(1) else '#%s') % mm.group(2)
            edits.append((mm.start(), mm.end(), '::guest::NoNativeFunction(ctx, %s)' % name))
            report.note('%s:%d: __imp__%s##%s (macro) -> stop' % (rel, text.count('\n', 0, mm.start()) + 1,
                                                               mm.group(1) or '', mm.group(2)))
        for mm in RX_IMP_VALUE_CALL.finditer(m):
            name = mm.group(3)
            if not name.startswith('sub_') and name in sbx_imports:
                continue
            close = cs.match_close(m, mm.end(2) - 1)
            if close < 0:
                continue
            obj = mm.group(1)
            rep = '::guest::NoNativeFunction(%s, "%s")' % (obj + ('->ctx' if mm.group(2).startswith('->') else '.ctx'),
                                                           name)
            edits.append((mm.start(), close, rep))
            report.note('%s:%d: %s%s(__imp__%s, ...) -> stop' % (rel, text.count('\n', 0, mm.start()) + 1, obj,
                                                               mm.group(2).split('(')[0].strip(), name))
        for a, b, rep in sorted(edits, reverse=True):
            text = text[:a] + rep + text[b:]
        total += len(edits)
        tree.set(rel, text)
    report.note('original calls made stops: %d' % total)
    return total


# ---------------------------------------------------------------- tidying

RX_SDK_IMPORT_VAR = re.compile(r'^[ \t]*static constinit (?:::)?(?:guest::kernel::)?SdkImport (\w+)\{[^}\n]*\};[ \t]*\\?[ \t]*\n',
                               re.M)
RX_LAST_RETURN = re.compile(r'^[ \t]*return;[ \t]*\\?[ \t]*\n(?=[ \t]*\}[ \t]*\\?[ \t]*\n)', re.M)


def realign_macros(tree, report):
    """Puts each #define's backslashes back in one column (the most common one) where edits moved
    them."""
    for rel in tree.code_files():
        text = tree.files[rel]
        if '#define' not in text:
            continue
        changed = False
        for start, end, name, params in reversed(macro_spans(text)):
            lines = text[start:end].split('\n')
            cols = collections.Counter(len(l.rstrip()) - 1 for l in lines[:-1] if l.rstrip().endswith('\\'))
            if len(cols) < 2:
                continue
            col = cols.most_common(1)[0][0]
            out = []
            for l in lines:
                st = l.rstrip()
                if st.endswith('\\'):
                    body = st[:-1].rstrip()
                    st = body.ljust(col) + '\\' if len(body) < col else body + ' \\'
                out.append(st)
            new = '\n'.join(out)
            if new != text[start:end]:
                text = text[:start] + new + text[end:]
                changed = True
        if changed:
            tree.set(rel, text)
            report.note('%s: macro backslashes realigned' % rel)


def tidy(tree, report):
    """What the folding leaves behind: SdkImport holders nothing reads, a `return;` that ends a
    function."""
    for rel in tree.code_files():
        text = tree.files[rel]
        if 'return;' not in text and 'SdkImport' not in text:
            continue
        m = cs.mask(text)
        edits = []
        for mm in RX_SDK_IMPORT_VAR.finditer(m):
            name = mm.group(1)
            spans = [sp for sp in macro_spans(text) if sp[0] <= mm.start() < sp[1]]
            a, b = (spans[0][0], spans[0][1]) if spans else cs.enclosing_block(m, mm.start())
            scope = m[a:mm.start()] + m[mm.end():b]
            if not re.search(r'\b%s\b' % re.escape(name), scope):
                edits.append((mm.start(), mm.end()))
        for mm in RX_LAST_RETURN.finditer(m):
            # Only when the brace after it closes a function body.
            close = m.find('}', mm.end())
            bo, bc = cs.enclosing_block(m, mm.start())
            if bc - 1 != close:
                continue
            b = cs.back_space(m, bo)
            for word in ('noexcept', 'override', 'const', 'noexcept'):
                if b >= len(word) - 1 and m[b - len(word) + 1:b + 1] == word:
                    b = cs.back_space(m, b - len(word) + 1)
            if b < 0 or m[b] != ')':
                continue
            # The '(' it closes, and what is before it: not if/for/while/switch/catch.
            depth, po = 0, -1
            for k in range(b, -1, -1):
                if m[k] == ')':
                    depth += 1
                elif m[k] == '(':
                    depth -= 1
                    if depth == 0:
                        po = k
                        break
            before = m[max(0, po - 12):po].rstrip()
            if po < 0 or re.search(r'\b(if|for|while|switch|catch|constexpr)$', before):
                continue
            edits.append((mm.start(), mm.end()))
        for a, b in sorted(edits, reverse=True):
            text = text[:a] + text[b:]
        if edits:
            report.note('%s: %d leftovers tidied' % (rel, len(edits)))
        tree.set(rel, text)


# ---------------------------------------------------------------- patches

def load_patches():
    path = os.path.join(HERE, 'cut_patches.py')
    scope = {}
    exec(compile(open(path, encoding='utf-8').read(), path, 'exec'), scope)  # noqa: S102 - our own file
    return scope['PATCHES']


def apply_patches(tree, report):
    for rel, old, new, why in load_patches():
        if rel not in tree.files:
            report.todo('patches', '%s: not in the tree (patch: %s)' % (rel, why))
            continue
        text = tree.files[rel]
        n = text.count(old)
        if n != 1:
            report.todo('patches', '%s: anchor %s (%s): %s' % (
                rel, 'not found' if n == 0 else 'found %d times' % n, why, ' '.join(old.split())[:100]))
            continue
        tree.set(rel, text.replace(old, new))
        report.note('%s: patched (%s)' % (rel, why))


# ---------------------------------------------------------------- the SDK halves (C12)

def install_replacements(tree, report):
    """REPLACED_FILES: cut_files/'s copy in place of each file, when the file is still the one the
    copy was written from."""
    base = os.path.join(HERE, 'cut_files')
    for rel, expected in REPLACED_FILES.items():
        path = os.path.join(base, rel)
        if not os.path.exists(path):
            report.todo('replacements', '%s: no replacement in cut_files/' % rel)
            continue
        if rel not in tree.source_hash:
            report.todo('replacements', '%s: not in the tree (its replacement not installed)' % rel)
            continue
        found = tree.source_hash[rel]
        if found != expected:
            report.todo('replacements', '%s changed since its replacement was written (source %s, the '
                        'replacement is for %s): carry the change into cut_files/%s and give the new '
                        'hash in REPLACED_FILES; the file is left as the folding made it' % (
                            rel, found, expected, rel))
            continue
        text = open(path, 'rb').read().decode('utf-8').replace('\r\n', '\n')
        tree.set(rel, text)
        report.note('%s: replaced by cut_files/ (source %s)' % (rel, found))


RX_SDK_IMPORT_CALL = re.compile(
    r'^(?P<ind>[ \t]*)static constinit (?:::)?(?:guest::kernel::)?SdkImport (?P<var>\w+)\{(?P<name>[^}\n]*)\};'
    r'[ \t]*\n(?P=ind)(?P=var)\.Get\(\)\(ctx, base\);[ \t]*\n', re.M)


def stop_sdk_imports(tree, report):
    """An SDK import holder still called (an object or a thread SBX doesn't hold: it already stopped
    in the build with SBX's own main()) becomes guest::kernel::Unanswered, which logs and stops; a
    `return;` right after it, ending its block, goes."""
    total = 0
    for rel in tree.code_files():
        text = tree.files[rel]
        if 'SdkImport' not in text:
            continue
        m = cs.mask(text)
        edits = []
        for mm in RX_SDK_IMPORT_CALL.finditer(text):
            if m[mm.start('var'):mm.end('var')] != mm.group('var'):
                continue  # in a comment
            ind = mm.group('ind')
            end = mm.end()
            after = re.match(r'%sreturn;[ \t]*\n(?=[ \t]*\}[ \t]*\n)' % re.escape(ind), text[end:])
            if after and len(text[end + after.end():].split('}', 1)[0]) < len(ind):
                end += after.end()
            qual = '' if re.search(r'^namespace guest::kernel\b', m, re.M) else '::guest::kernel::'
            edits.append((mm.start(), end, '%s%sUnanswered(%s, ctx);\n' % (ind, qual, mm.group('name'))))
            report.note('%s:%d: SDK import %s -> Unanswered' % (rel, text.count('\n', 0, mm.start()) + 1,
                                                                mm.group('name')))
        for a, b, rep in sorted(edits, reverse=True):
            text = text[:a] + rep + text[b:]
        total += len(edits)
        tree.set(rel, text)
    report.note('SDK import holders made stops: %d' % total)


RX_IMPORT_GROUP = re.compile(r'\bSBX_KERNEL_IMPORT\(\s*(\w+)\s*,\s*(?:::)?(?:guest::kernel::)?Group::k\w+\s*,\s*')


def drop_import_groups(tree, report):
    """SBX_KERNEL_IMPORT(name, group, answer) -> SBX_KERNEL_IMPORT(name, answer): every group is
    SBX's after the cut. A call that now fits in 100 columns goes on one line; `using
    guest::kernel::Group;` goes where Group is no longer named."""
    total = 0
    for rel in tree.code_files():
        text = tree.files[rel]
        if 'SBX_KERNEL_IMPORT' not in text or 'Group::' not in text:
            continue
        m = cs.mask(text)
        edits = []
        for mm in RX_IMPORT_GROUP.finditer(m):
            if text.count('\n', 0, mm.start()) in cs.preprocessor_lines(text):
                continue
            close = cs.match_close(m, m.index('(', mm.start()))
            if close < 0:
                continue
            answer = ' '.join(text[mm.end():close - 1].split())
            one = 'SBX_KERNEL_IMPORT(%s, %s)' % (mm.group(1), answer)
            col = mm.start() - cs.line_start(text, mm.start())
            if col + len(one) > 100:
                one = 'SBX_KERNEL_IMPORT(%s,\n%s%s)' % (mm.group(1), ' ' * (col + len('SBX_KERNEL_IMPORT(')), answer)
            edits.append((mm.start(), close, one))
        for a, b, rep in sorted(edits, reverse=True):
            text = text[:a] + rep + text[b:]
        if edits and not re.search(r'\bGroup\b', cs.mask(re.sub(r'^using guest::kernel::Group;\n', '', text,
                                                                     flags=re.M))):
            text = re.sub(r'^using guest::kernel::Group;\n\n?', '', text, flags=re.M)
        total += len(edits)
        tree.set(rel, text)
    report.note('SBX_KERNEL_IMPORT groups dropped: %d' % total)
    for rel in tree.code_files():
        mk = cs.mask(tree.files[rel])
        for mm in re.finditer(r'\b(?:Answers\s*\(|Group::k(?:Helpers|Sync|Tls|Threads|Handles|Memory)\b)', mk):
            report.todo('sdk', '%s:%d: an import group still named' % (rel, mk.count('\n', 0, mm.start()) + 1))


def move_settings(tree, report):
    """SETTING_PLACES: the settings that kept the SDK's F4 tab move to SBX's."""
    rx = re.compile(r'"ReXGlue"(\s*,\s*)"([^"\n]*)"')
    for rel in tree.code_files():
        text = tree.files[rel]
        if '"ReXGlue"' not in text:
            continue
        edits = []
        for mm in rx.finditer(text):
            to = SETTING_PLACES.get(('ReXGlue', mm.group(2)))
            if to is None:
                continue
            edits.append((mm.start(), mm.end(), '"%s"%s"%s"' % (to[0], mm.group(1), to[1])))
            report.note('%s:%d: settings place ReXGlue > %s -> %s > %s' % (
                rel, text.count('\n', 0, mm.start()) + 1, mm.group(2), to[0], to[1]))
        for a, b, rep in sorted(edits, reverse=True):
            text = text[:a] + rep + text[b:]
        tree.set(rel, text)
        for mm in re.finditer(r'"ReXGlue"', text):
            report.todo('sdk', '%s:%d: "ReXGlue" left as a settings place or tab' % (
                rel, text.count('\n', 0, mm.start()) + 1))


RX_SDK_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*<rex/[^>]+>[^\n]*\n', re.M)


def drop_unused_sdk_includes(tree, report):
    """Removes `#include <rex/...>` from files that no longer name anything of the SDK's (rex::, xe::)."""
    for rel in tree.code_files():
        text = tree.files[rel]
        if '<rex/' not in text:
            continue
        m = cs.mask(text)
        if re.search(r'\b(?:rex|xe)::', m):
            continue
        n = len(RX_SDK_INCLUDE.findall(text))
        text = RX_SDK_INCLUDE.sub('', text)
        # A blank line left doubled.
        text = re.sub(r'\n\n\n+', '\n\n', text)
        tree.set(rel, text)
        report.note('%s: %d SDK include(s) removed (nothing of the SDK named)' % (rel, n))


# ---------------------------------------------------------------- the guest context

RENAMES = [
    ('REX_FUNC_PROLOGUE', 'GUEST_FUNC_PROLOGUE'),
    ('REX_FUNC', 'GUEST_FUNC'),
    ('REX_EXTERN', 'GUEST_EXTERN'),
    ('REX_CALL_INDIRECT_FUNC', 'GUEST_CALL_INDIRECT'),
    ('REX_RAW_ADDR', 'GUEST_RAW_ADDR'),
    ('REX_PHYS_HOST_OFFSET', 'GUEST_PHYS_HOST_OFFSET'),
    ('REX_LOAD_U8', 'GUEST_LOAD_U8'), ('REX_LOAD_U16', 'GUEST_LOAD_U16'),
    ('REX_LOAD_U32', 'GUEST_LOAD_U32'), ('REX_LOAD_U64', 'GUEST_LOAD_U64'),
    ('REX_STORE_U8', 'GUEST_STORE_U8'), ('REX_STORE_U16', 'GUEST_STORE_U16'),
    ('REX_STORE_U32', 'GUEST_STORE_U32'), ('REX_STORE_U64', 'GUEST_STORE_U64'),
    ('REX_IMAGE_BASE', 'GUEST_IMAGE_BASE'), ('REX_IMAGE_SIZE', 'GUEST_IMAGE_SIZE'),
    ('REX_CODE_BASE', 'GUEST_CODE_BASE'), ('REX_CODE_SIZE', 'GUEST_CODE_SIZE'),
    ('REX_THUNK_RESERVE_SIZE', 'GUEST_THUNK_RESERVE_SIZE'),
]


def rename_macros(tree, report):
    counts = collections.Counter()
    rx = re.compile(r'\b(%s)\b' % '|'.join(re.escape(a) for a, _ in RENAMES))
    table = dict(RENAMES)
    for rel in tree.code_files():
        text = tree.files[rel]
        if 'REX_' not in text:
            continue
        out = []
        for line in text.split('\n'):
            new = rx.sub(lambda mm: (counts.update([mm.group(1)]), table[mm.group(1)])[1], line)
            grow = len(new) - len(line)
            if grow > 0 and new.endswith('\\'):
                # Keep a macro's backslashes in their column where the spaces allow.
                mm = re.search(r'( +)\\$', new)
                if mm and len(mm.group(1)) > 1:
                    cut_by = min(grow, len(mm.group(1)) - 1)
                    new = new[:mm.start(1)] + ' ' * (len(mm.group(1)) - cut_by) + '\\'
            out.append(new)
        tree.set(rel, '\n'.join(out))
    for rel in tree.code_files():
        text = tree.files[rel]
        new = re.sub(r'\bppc_trap\(', '::guest::Trap(', text)
        if new != text:
            counts['ppc_trap'] += text.count('ppc_trap(')
            tree.set(rel, new)
    report.note('renamed: ' + ', '.join('%s %d' % (k, v) for k, v in sorted(counts.items())))


def defined_functions(tree):
    """{name: (file, line)} of every function SBX defines for a guest address (call_table.py's scan)
    plus the import answers (__imp__<Name>) SBX defines."""
    import call_table
    src = os.path.join(tree.root, 'sbx_pc', 'src')
    found = call_table.scan(src)
    return {'sub_%08X' % a: v for a, v in found.items()}


def write_functions_header(tree, report):
    """src/guest/functions.h: a declaration for every function SBX defines (generated/'s place)."""
    names = defined_functions(tree)
    imports = set()
    for rel in tree.code_files():
        text = tree.files[rel]
        for mm in re.finditer(r'\bSBX_KERNEL_IMPORT\(\s*(\w+)', text):
            imports.add(mm.group(1))
        for mm in re.finditer(r'extern "C" void __imp__(\w+)\(', text):
            if not mm.group(1).startswith('sub_'):
                imports.add(mm.group(1))
    lines = ['// Generated by sbx_pc/tools/derex/cut.py at the cut: every function SBX defines for a guest',
             '// address (the call table\'s entries) and every kernel import SBX answers. Regenerate with',
             '// `python tools/derex/call_table.py --declarations src/guest/functions.h` after adding one.',
             '',
             '#pragma once',
             '',
             '#include "guest/context.h"',
             '',
             'extern "C" {']
    for name in sorted(names):
        lines.append('GUEST_FUNC(%s);' % name)
    for name in sorted(imports):
        lines.append('GUEST_FUNC(__imp__%s);' % name)
    lines.append('}')
    lines.append('')
    tree.add('sbx_pc/src/guest/functions.h', '\n'.join(lines))
    report.note('src/guest/functions.h: %d functions, %d imports' % (len(names), len(imports)))
    return names, imports


def install_cut_files(tree, report):
    base = os.path.join(HERE, 'cut_files')
    for dirpath, dirs, names in os.walk(base):
        for name in names:
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, base).replace(os.sep, '/')
            if rel in REPLACED_FILES:
                continue  # installed at step 5 (install_replacements)
            text = open(path, 'rb').read().decode('utf-8').replace('\r\n', '\n')
            tree.add(rel, text, crlf=rel.startswith('sbx_pc/src/'))
            report.note('%s: from cut_files/' % rel)


# ---------------------------------------------------------------- CMake

def cut_cmake(root, tree, report):
    path = os.path.join(root, 'sbx_pc', 'CMakeLists.txt')
    raw = open(path, 'rb').read().decode('utf-8')
    crlf = '\r\n' in raw
    text = raw.replace('\r\n', '\n')
    import cut_cmake as cc
    text, notes, todos = cc.cut(text, sorted(r[len('sbx_pc/'):] for r in tree.removed))
    for n in notes:
        report.note('CMakeLists.txt: ' + n)
    for t in todos:
        report.todo('cmake', t)
    if crlf:
        text = text.replace('\n', '\r\n')
    with open(path, 'wb') as f:
        f.write(text.encode('utf-8'))
    path = os.path.join(root, 'sbx_pc', 'cmake', 'launcher.cmake')
    raw = open(path, 'rb').read().decode('utf-8')
    crlf = '\r\n' in raw
    text, notes, todos = cc.cut_launcher(raw.replace('\r\n', '\n'))
    for n in notes:
        report.note('cmake/launcher.cmake: ' + n)
    for t in todos:
        report.todo('cmake', t)
    with open(path, 'wb') as f:
        f.write((text.replace('\n', '\r\n') if crlf else text).encode('utf-8'))


# ---------------------------------------------------------------- retired settings

def write_retired(tree, settings, values, report):
    lines = ['// Settings removed at the cut (tools/derex/cut.py): accepted and ignored with a warning for',
             '// one release (base/settings.cpp). Each: its name, its value at the cut.',
             '']
    for name in sorted(values):
        v = values[name]
        lit = ('true' if v else 'false') if isinstance(v, bool) else v
        lines.append('SBX_RETIRED_SETTING(%s, "%s")' % (name, lit))
    lines.append('')
    tree.add('sbx_pc/src/base/retired_settings.inc', '\n'.join(lines))
    report.note('retired settings: %d' % len(values))


# ---------------------------------------------------------------- checks

def final_checks(tree, values, defined, imports, report):
    rx_include = re.compile(r'#\s*include\s*[<"]((?:rex|generated)/[^>"]+)[>"]')
    for rel in tree.code_files():
        text = tree.files[rel]
        for mm in rx_include.finditer(text):
            report.todo('includes', '%s:%d: #include %s' % (rel, text.count('\n', 0, mm.start()) + 1, mm.group(1)))
    undefined = collections.defaultdict(list)
    imp_left = []
    named = []
    rx_name = re.compile(r'\b(%s)\b' % '|'.join(sorted(values, key=len, reverse=True))) if values else None
    for rel in tree.code_files():
        text = tree.files[rel]
        m = cs.mask(text)
        for mm in re.finditer(r'\b(__imp__)?(sub_[0-9A-F]{8})\b', m):
            line = text.count('\n', 0, mm.start()) + 1
            if mm.group(1):
                imp_left.append('%s:%d: __imp__%s' % (rel, line, mm.group(2)))
            elif mm.group(2) not in defined:
                undefined[mm.group(2)].append('%s:%d' % (rel, line))
        for mm in re.finditer(r'\b__imp__([A-Za-z_]\w*)\b', m):
            if mm.group(1).startswith('sub_'):
                continue
            if mm.group(1) not in imports:
                imp_left.append('%s:%d: __imp__%s (an import SBX doesn\'t define)' % (
                    rel, text.count('\n', 0, mm.start()) + 1, mm.group(1)))
        if rx_name and not rel.endswith('retired_settings.inc'):
            for mm in rx_name.finditer(m):
                line = text[cs.line_start(text, mm.start()):cs.line_end(text, mm.start())]
                kind = 'read' if re.search(r'SBX_(GET|SETTING\w*)\(\s*(\w+\s*,\s*)?%s\b' % mm.group(1), line) \
                    else 'a bare name (a macro argument left: tidy)'
                named.append('%s:%d: %s (%s)' % (rel, text.count('\n', 0, mm.start()) + 1, mm.group(1), kind))
    # What of the SDK SBX's code still names (C12): outside the renderer (R1's register header), none.
    rx_sdk = re.compile(r'\b(?:rex|xe)::|\b(?:SdkImport|SdkHolds\w*|NoteSdkAnswer|PrepareSdkWait|SdkFunction|'
                        r'SdkSpace|SdkFlags?|SetSdkFlag|GuestMemory)\b|\b(?:handle_link|native_audio)::|\bAppWindow_')
    for rel in tree.code_files():
        if rel.startswith('sbx_pc/src/renderer/') and rel not in ('sbx_pc/src/renderer/overlay.cpp',
                                                                  'sbx_pc/src/renderer/window.cpp'):
            continue
        m = cs.mask(tree.files[rel])
        for mm in rx_sdk.finditer(m):
            report.todo('sdk', '%s:%d: %s' % (rel, m.count('\n', 0, mm.start()) + 1, mm.group(0)))
    # The SDK's macros RENAMES doesn't cover (the renderer included).
    for rel in tree.code_files():
        m = cs.mask(tree.files[rel])
        for mm in re.finditer(r'\bREX_\w+', m):
            report.todo('sdk', '%s:%d: %s (an SDK macro)' % (rel, m.count('\n', 0, mm.start()) + 1, mm.group(0)))
    for item in imp_left:
        report.todo('originals', item)
    for name in sorted(undefined):
        report.todo('recompiled', '%s (no native function): %s' % (name, ', '.join(undefined[name][:6]) +
                                                                     (' ...' if len(undefined[name]) > 6 else '')))
    for item in named:
        report.todo('settings named', item)
    return undefined, imp_left


# ---------------------------------------------------------------- main

def stop_here(args, step, tree):
    """--stop-after: writes the tree as it stands after `step` and says so."""
    if args.stop_after != step:
        return False
    tree.write()
    print('cut.py: stopped after step %d (--stop-after); the tree is written as it stands' % step)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--tree', required=True, help='a scratch copy of the repository (rewritten in place)')
    ap.add_argument('--report', help='where the report goes (default TREE/cut_report)')
    ap.add_argument('--stop-after', type=int, choices=range(1, 9), metavar='STEP',
                    help='write the tree as it stands after step STEP (1-8) and stop: the text a '
                         'patch of step 5 is written against is the tree after step 4')
    args = ap.parse_args()
    root = os.path.abspath(args.tree)
    own_root = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
    if os.path.exists(own_root) and os.path.samefile(root, own_root):
        sys.exit('cut.py: %s is the tree cut.py is in; run it on a copy' % root)
    if not os.path.isdir(os.path.join(root, 'sbx_pc', 'src')):
        sys.exit('cut.py: %s has no sbx_pc/src' % root)
    report_dir = os.path.abspath(args.report or os.path.join(root, 'cut_report'))
    report = Report()
    tree = Tree(root)
    report.note('cut.py on %s: %d source files' % (root, len(tree.files)))
    before_counts = cs.collections_counter({rel: cs.mask(tree.files[rel]) for rel in tree.code_files()})

    report.step('1. Build options (%s)' % ', '.join('%s=%d' % kv for kv in BUILD_SYMBOLS.items()))
    for rel in tree.code_files():
        text = tree.files[rel]
        if not any(s in text for s in BUILD_SYMBOLS):
            continue
        new, n = cs.resolve_conditionals(text, BUILD_SYMBOLS)
        if n:
            tree.set(rel, new)
            report.note('%s: %d directives resolved' % (rel, n))
    for rel in REMOVED_FILES:
        tree.remove(rel)
        report.note('%s: removed' % rel)
    # Their #includes go too (what used them is the compile check's to show).
    gone = [r[len('sbx_pc/src/'):] for r in REMOVED_FILES if r.endswith(('.h', '.inc'))]
    rx_gone = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"(%s)"[^\n]*\n' % '|'.join(re.escape(g) for g in gone), re.M)
    for rel in tree.code_files():
        text = tree.files[rel]
        new = rx_gone.sub('', text)
        if new != text:
            tree.set(rel, new)
            report.note('%s: #include of a removed file dropped' % rel)

    if stop_here(args, 1, tree):
        return 0

    report.step('2. Settings')
    settings = read_settings(tree)
    values = cut_values(settings, report)
    for name in sorted(values):
        s = settings[name]
        report.note('%-40s %-6s -> %-5s (%s > %s, %s)' % (name, s['default'], values[name], s['group'],
                                                          s['subgroup'], s['file']))
    helpers = Helpers()
    helpers.locate_extra(tree)
    helpers.scan_namespaces(tree)
    for rnd in range(6):
        helpers.scan(tree, lambda rel: make_atom_value(values, None, rel))
        # Helpers made of helpers.
        helpers.scan(tree, lambda rel: make_atom_value(values, helpers, rel))
        n = 0
        for rel in tree.code_files():
            n += fold_macros(tree, rel, values, helpers, report)
            n += fold_file(tree, rel, values, helpers, report)
        for rel in tree.code_files():
            n += substitute_values(tree, rel, values, helpers, report)
        report.note('round %d: %d edits' % (rnd + 1, n))
        if not n:
            break
    drop_fixed_macro_params(tree, values, report)
    remove_setting_statements(tree, values, report)
    remove_fixed_helpers(tree, helpers, report)
    write_retired(tree, settings, values, report)

    if stop_here(args, 2, tree):
        return 0

    report.step('3. reach markers')
    apply_markers(tree, values, report)

    if stop_here(args, 3, tree):
        return 0

    report.step('4. Originals left')
    stop_originals(tree, report)
    if stop_here(args, 4, tree):
        return 0

    report.step('5. Patches')
    install_replacements(tree, report)
    apply_patches(tree, report)
    stop_sdk_imports(tree, report)
    drop_import_groups(tree, report)
    move_settings(tree, report)

    tidy(tree, report)

    report.step('5a. SDK includes nothing uses any more')
    drop_unused_sdk_includes(tree, report)

    report.step('5b. Functions the cut left uncalled')
    texts = {rel: tree.files[rel] for rel in tree.code_files()}
    for rel, name, lines, at in cs.remove_unused_functions(texts, before_counts):
        report.note('%s:%d: %s removed (%d lines): nothing calls it after the cut' % (rel, at, name, lines))
    for rel, t in texts.items():
        tree.set(rel, t)
    # What only the removed functions named.
    drop_unused_sdk_includes(tree, report)

    if stop_here(args, 5, tree):
        return 0

    report.step('6. Guest context')
    install_cut_files(tree, report)
    rename_macros(tree, report)
    realign_macros(tree, report)
    tree.write()
    defined, imports = write_functions_header(tree, report)
    tree.write()

    if stop_here(args, 6, tree):
        return 0

    report.step('7. CMake')
    cut_cmake(root, tree, report)

    if args.stop_after == 7:
        return 0

    report.step('8. Checks')
    tree = Tree(root)
    final_checks(tree, values, defined, imports, report)

    os.makedirs(report_dir, exist_ok=True)
    with open(os.path.join(report_dir, 'cut.log'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(report.log) + '\n')
    with open(os.path.join(report_dir, 'manual.md'), 'w', encoding='utf-8') as f:
        f.write('# What cut.py left to do by hand\n')
        by = collections.defaultdict(list)
        for section, text in report.manual:
            by[section].append(text)
        for section in by:
            f.write('\n## %s (%d)\n\n' % (section, len(by[section])))
            for t in by[section]:
                f.write('- %s\n' % t)
    with open(os.path.join(report_dir, 'retired_settings.txt'), 'w', encoding='utf-8') as f:
        for name in sorted(values):
            f.write('%s\t%s\t%s\n' % (name, values[name], settings[name]['file']))
    print('cut.py: %d source files in the cut tree, %d removed; %d manual items (report: %s)' % (
        len(tree.files), len(REMOVED_FILES), len(report.manual), report_dir))
    return 0


if __name__ == '__main__':
    sys.exit(main())
