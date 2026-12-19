"""sbx_pc/CMakeLists.txt at the cut (cut.py step 7).

Each edit finds its block by text that names it; a block not found is reported for a hand edit,
never guessed. What goes: the SDK's patch loops, the build options SBX_MEASURE, SBX_KERNEL_IMPORTS
and SBX_OWN_MAIN (their ON branches kept), generated/rexglue.cmake and rexglue_setup_target (in
their place cmake/thirdparty.cmake and cmake/sbx_target.cmake from cut_files/), the shader
translator built from the SDK's sources (decision D5), every ${REXSDK_DIR} path, librexruntime's
copy, the Linux --wrap=main, and the call table's recompiled originals.
"""
import re


def find_block(text, start_rx, opener='if', closer='endif'):
    """(start, end) of the if()/foreach()/function() block whose first line matches start_rx."""
    m = re.search(start_rx, text, re.M)
    if not m:
        return None
    start = text.rfind('\n', 0, m.start()) + 1
    depth = 0
    rx = re.compile(r'^\s*(%s|%s)\s*\(' % (opener, closer), re.M)
    for t in rx.finditer(text, start):
        if t.group(1) == opener:
            depth += 1
        else:
            depth -= 1
            if depth == 0:
                end = text.find('\n', t.end())
                return start, (len(text) if end < 0 else end + 1)
    return None


def comment_above(text, start):
    """Start of the # comment lines directly above `start`."""
    k = start
    while k > 0:
        ps = text.rfind('\n', 0, k - 1) + 1
        if text[ps:k - 1].lstrip().startswith('#'):
            k = ps
            continue
        break
    return k


def cut(text, removed):
    notes, todos = [], []

    def drop_block(rx, why, opener='if', closer='endif', with_comment=True):
        nonlocal text
        b = find_block(text, rx, opener, closer)
        if b is None:
            todos.append('CMakeLists.txt: block not found (%s): %s' % (why, rx))
            return False
        a = comment_above(text, b[0]) if with_comment else b[0]
        text = text[:a] + text[b[1]:]
        notes.append('removed: ' + why)
        return True

    def replace(old_rx, new, why, flags=re.M | re.S, count=1):
        nonlocal text
        new_text, n = re.subn(old_rx, new, text, count=count, flags=flags)
        if n == 0:
            todos.append('CMakeLists.txt: not found (%s): %s' % (why, old_rx[:80]))
            return False
        text = new_text
        notes.append(why)
        return True

    replace(r'^# sbx - ReXGlue Recompiled Project\n#\n# SDK boilerplate lives in generated/rexglue\.cmake\.\n',
            '# sbx - SBX PC, the PC port of Shutoko Battle X\n', 'header comment')
    replace(r'^set\(REXGLUE_HOST_TARGET sbx_pc\)\n', '', 'REXGLUE_HOST_TARGET')
    # The two patch loops (both start with if(REXSDK_DIR) and glob the patches).
    while re.search(r'^if\(REXSDK_DIR\)\n\s*file\(GLOB SBX_SDK_PATCHES', text, re.M):
        if not drop_block(r'^if\(REXSDK_DIR\)\n\s*file\(GLOB SBX_SDK_PATCHES', 'the SDK patch loop'):
            break
    # The build options.
    for opt in ('SBX_MEASURE', 'SBX_KERNEL_IMPORTS'):
        replace(r'^option\(%s [^\n]*\n' % opt, '', 'option %s' % opt)
    replace(r'^# The cut\'s step 6: SBX\'s own main\(\)[^\n]*\n(?:#[^\n]*\n)*option\(SBX_OWN_MAIN [^\n]*\n', '',
            'option SBX_OWN_MAIN')
    drop_block(r'^if\(SBX_OWN_MAIN AND NOT SBX_KERNEL_IMPORTS\)', 'SBX_OWN_MAIN needs SBX_KERNEL_IMPORTS check',
               with_comment=False)
    drop_block(r'^if\(SBX_OWN_MAIN AND SBX_MEASURE\)', 'SBX_OWN_MAIN with SBX_MEASURE check', with_comment=False)
    # The SDK.
    replace(r'^# SBX\'s renderer needs the SDK\'s Vulkan headers[^\n]*\n(?:#[^\n]*\n)*set\(REXGLUE_USE_VULKAN[^\n]*\n'
            r'set\(REXGLUE_USE_D3D12[^\n]*\n\ninclude\(generated/rexglue\.cmake\)\n',
            '# The third-party libraries (sbx_pc/thirdparty/) and the engine\'s compile settings.\n'
            'include(cmake/thirdparty.cmake)\ninclude(cmake/sbx_target.cmake)\n',
            'generated/rexglue.cmake -> cmake/thirdparty.cmake, cmake/sbx_target.cmake')
    # Removed sources.
    for rel in removed:
        if rel.endswith('.cpp'):
            replace(r'^[ \t]+%s\n' % re.escape(rel), '', 'source %s' % rel, count=0)
    # SBX_OWN_MAIN's sources: always.
    replace(r'^# With SBX_OWN_MAIN the program starts[^\n]*\n(?:#[^\n]*\n)*if\(SBX_OWN_MAIN\)\n'
            r'\s*list\(REMOVE_ITEM SBX_SOURCES src/main\.cpp\)\n\s*list\(APPEND SBX_SOURCES\n'
            r'((?:[ \t]+src/[^\n]*\n)+)endif\(\)\n',
            lambda m: '# The program starts in src/app/main.cpp (SBX\'s own main()).\nlist(APPEND SBX_SOURCES\n' +
            ''.join(line.replace(')', '') + '\n' for line in m.group(1).rstrip('\n').split('\n')
                    if 'runtime_stand_ins' not in line) + ')\n',
            'SBX_OWN_MAIN sources always built')
    replace(r'^# No GPU plugin: the native renderer replaces the SDK\'s Xenos plugin\.\n'
            r'rexglue_setup_target\(sbx_pc\)\n',
            'sbx_setup_target(sbx_pc)\n', 'rexglue_setup_target -> sbx_setup_target')
    drop_block(r'^if\(SBX_OWN_MAIN\)\n\s*get_target_property\(SBX_ALL_SOURCES', 'SBX_OWN_MAIN source filter')
    drop_block(r'^if\(SBX_MEASURE\)\n', 'SBX_MEASURE block')
    # SBX_KERNEL_IMPORTS: its sources always, its define gone.
    b = find_block(text, r'^if\(SBX_KERNEL_IMPORTS\)\n')
    if b:
        block = text[b[0]:b[1]]
        sm = re.search(r'(target_sources\(sbx_pc PRIVATE\n(?:[ \t]+src/[^\n]*\n)*?[ \t]+src/[^\n]*\))', block)
        if sm:
            sources = '\n'.join(line[4:] if line.startswith('    ') else line for line in sm.group(1).split('\n'))
            a = comment_above(text, b[0])
            text = text[:a] + '# SBX\'s kernel (src/guest/kernel/): the imports the game calls.\n' + sources + \
                '\n' + text[b[1]:]
            notes.append('SBX_KERNEL_IMPORTS sources always built')
        else:
            todos.append('CMakeLists.txt: SBX_KERNEL_IMPORTS block without its sources')
    else:
        todos.append('CMakeLists.txt: SBX_KERNEL_IMPORTS block not found')
    replace(r'^if\(NOT WIN32 AND \(SBX_MEASURE OR SBX_KERNEL_IMPORTS\)\)\n', 'if(NOT WIN32)\n',
            'dl library on Linux always')
    # The call table: no originals.
    replace(r'\n\s*BYPRODUCTS \$\{SBX_CALL_TABLE_DIR\}/call_table_entries\.cpp \$\{SBX_CALL_TABLE_DIR\}/'
            r'call_table_originals\.cpp',
            '\n    BYPRODUCTS ${SBX_CALL_TABLE_DIR}/call_table_entries.cpp', 'call table byproducts')
    replace(r'\n(\s*)--generated \$\{CMAKE_CURRENT_SOURCE_DIR\}/generated/default\n',
            r'\n\1--no-originals\n', 'call_table.py --no-originals')
    replace(r'\n\s*\$\{CMAKE_CURRENT_SOURCE_DIR\}/generated/default/sbx_init\.cpp\n', '\n',
            'call table: no generated input')
    replace(r'\n\s*\$\{SBX_CALL_TABLE_DIR\}/call_table_originals\.cpp\)', ')', 'call table: entries only')
    # The SDK's main wrap and runtime library copy.
    drop_block(r'^if\(NOT WIN32 AND NOT SBX_OWN_MAIN\)', 'Linux --wrap=main')
    drop_block(r'^if\(UNIX AND NOT APPLE\)\n\s*foreach\(lib rexruntime TracyClient\)', 'librexruntime copy')
    # The shader translator (D5).
    replace(r'^# The SDK\'s Xenos shader translator[^\n]*\n(?:#[^\n]*\n)*set\(SBX_SDK_GRAPHICS[^\n]*\n'
            r'.*?target_link_libraries\(sbx_pc PRIVATE sbx_xenos_shaders\)\n\n', '',
            'the shader translator from the SDK\'s sources (D5)')
    # Third-party paths from the SDK.
    replace(r'^# Vulkan \(loaded at runtime\): headers only, the SDK\'s third-party copy;\n'
            r'# xxHash header-only for src/base/hash\.h\.\ntarget_include_directories\(sbx_pc PRIVATE\n'
            r'\s*\$\{REXSDK_DIR\}/thirdparty/vulkan-headers/include\n\s*\$\{REXSDK_DIR\}/thirdparty/xxHash\)\n',
            '# Vulkan (loaded at runtime) headers only; xxHash and simde header-only.\n'
            'target_link_libraries(sbx_pc PRIVATE sbx_vulkan_headers sbx_xxhash sbx_simde)\n',
            'Vulkan, xxHash from thirdparty/')
    text = text.replace('${REXSDK_DIR}/thirdparty/imgui/backends', '${SBX_IMGUI_DIR}/backends')
    replace(r'^# The overlay\'s ImGui back-ends[^\n]*\n(?:#[^\n]*\n)*', '# The overlay\'s ImGui back-ends '
            '(src/renderer/overlay.cpp and\n# src/renderer/vulkan/overlay_vulkan.cpp): SDL3 and Vulkan, from '
            'thirdparty/imgui;\n# Vulkan is loaded at runtime, so the Vulkan back-end takes its functions from\n'
            '# us (no prototypes).\n', 'ImGui back-ends comment')
    replace(r'^# SDL \(SDL3\.dll, shared with rexruntime\)[^\n]*\n(?:#[^\n]*\n)*'
            r'target_include_directories\(sbx_pc PRIVATE \$\{REXSDK_DIR\}/thirdparty/sdl3/include\)\n\n'
            r'# rex::runtime doesn\'t propagate imgui\'s include path[^\n]*\n(?:#[^\n]*\n)*'
            r'target_include_directories\(sbx_pc PRIVATE\n\s*\$<TARGET_PROPERTY:imgui::imgui,'
            r'INTERFACE_INCLUDE_DIRECTORIES>\)\n',
            '# SDL3 (window, events, the audio device) and ImGui (the overlay).\n'
            'target_link_libraries(sbx_pc PRIVATE SDL3::SDL3 sbx_imgui)\n', 'SDL3 and ImGui from thirdparty/')
    for left in sorted(set(re.findall(r'[^\n]*(?:REXSDK|REXGLUE|rexglue|rex::|SBX_OWN_MAIN|SBX_MEASURE|'
                                      r'SBX_KERNEL_IMPORTS|generated/)[^\n]*', text))):
        todos.append('CMakeLists.txt: still names the SDK or an option: %s' % left.strip())
    # Blank lines the removed blocks left doubled.
    text = re.sub(r'\n\n\n+', '\n\n', text)
    return text, notes, todos


def cut_launcher(text):
    """cmake/launcher.cmake: ImGui from thirdparty/ (SBX_IMGUI_DIR), not the SDK's copy."""
    notes, todos = [], []
    new = re.sub(r'if\(NOT DEFINED SBX_LAUNCHER_IMGUI_DIR AND DEFINED REXSDK_DIR\)\n\s*set\(SBX_LAUNCHER_IMGUI_DIR '
                 r'"\$\{REXSDK_DIR\}/thirdparty/imgui"\)\nendif\(\)',
                 'if(NOT DEFINED SBX_LAUNCHER_IMGUI_DIR)\n    set(SBX_LAUNCHER_IMGUI_DIR "${SBX_IMGUI_DIR}")\nendif()',
                 text)
    if new == text:
        todos.append('cmake/launcher.cmake: the SDK ImGui default not found')
    else:
        notes.append('launcher ImGui from thirdparty/')
    for left in sorted(set(re.findall(r'[^\n]*(?:REXSDK|rexglue|rex::)[^\n]*', new))):
        todos.append('cmake/launcher.cmake: still names the SDK: %s' % left.strip())
    return new, notes, todos
