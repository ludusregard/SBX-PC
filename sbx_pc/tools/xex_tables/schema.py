"""Writes the first table schema (TABLES.xml) from the inventory and the ITC
address map: one raw table per image table native code reads that holds data
(constants and initial values; vtables and zeroed globals aren't data),
named after the C++ constant that points at it, with SBX's address and ITC's
where the map has it. Typed fields are added by hand as each table's reader
moves to the dumped file.

  py schema.py inventory.tsv itc_address_map.tsv > TABLES.xml
"""
import csv
import re
import sys


def name_of(row):
    names = [n for n in row['names'].split(',') if n]
    base = names[0][1:] if names else 'Table_' + row['address']
    return re.sub(r'\W', '_', base)


def main():
    inv = list(csv.DictReader(open(sys.argv[1]), delimiter='\t'))
    itc = {r['sbx']: r['itc'] for r in csv.DictReader(open(sys.argv[2]), delimiter='\t')}
    used = {}
    out = ['<?xml version="1.0" encoding="utf-8"?>',
           '<!-- The tables the launcher dumps from the player\'s executable (sbx_pc/tools/xex_tables).',
           '     Addresses only: no data from the game is in this file. -->',
           '<Tables Schema="1">']
    for r in inv:
        kind = r['kind'].split(',')[0]
        if kind not in ('constant', 'initial values'):
            continue
        name = name_of(r)
        if name in used:
            name = f'{name}_{r["address"]}'
        used[name] = 1
        builds = f'<Build Id="sbx" Address="{r["address"]}"/>'
        if r['address'] in itc:
            builds += f'<Build Id="itc" Address="{itc[r["address"]]}"/>'
        out.append(f'  <Table Name="{name}" Size="{r["size"]}">{builds}</Table>')
    out.append('</Tables>')
    sys.stdout.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
