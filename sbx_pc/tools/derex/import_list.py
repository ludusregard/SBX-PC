#!/usr/bin/env python3
"""Writes src/debug/import_list.inc: one SBX_IMPORT(name) line per kernel or XAM
import the generated code declares (generated/default/sbx_funcs.h), for the
measure build's import hooks (src/debug/import_hooks.cpp, --log_imports).

Run from sbx_pc/ after codegen: python tools/derex/import_list.py
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2]
FUNCS = ROOT / 'generated' / 'default' / 'sbx_funcs.h'
OUT = ROOT / 'src' / 'debug' / 'import_list.inc'

names = []
for match in re.finditer(r'DECLARE_REX_FUNC\(__imp__([A-Za-z_0-9]+)\)', FUNCS.read_text()):
    name = match.group(1)
    if not name.startswith('sub_') and name not in names:
        names.append(name)

lines = ['// Written by tools/derex/import_list.py from generated/default/sbx_funcs.h;',
         '// every import the generated code declares. Not edited by hand.']
lines += [f'SBX_IMPORT({name})' for name in names]
OUT.write_bytes(('\r\n'.join(lines) + '\r\n').encode())
print(f'{len(names)} imports -> {OUT.relative_to(ROOT)}')
