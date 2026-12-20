#!/usr/bin/env python3
"""Checks the Status column of docs/functions.md against the GUEST_FUNC adapters
in sbx_pc/src (call_table.py's scan: the call table's entries). Reports only.

usage: check_function_statuses.py [repo root]   (default: this repo)

For each table row, every sub_XXXXXXXX in its first column is checked:
  error    Native, but an adapter (GUEST_FUNC(sub_X) or a macro defining one)
           exists
  error    Overridden or Wrapped, but no adapter exists
  error    no status, but an adapter exists
Then lists adapters in src/ that no row's first column names.
Exits 1 if there are errors.
"""

import os
import re
import sys

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else
                       os.path.join(os.path.dirname(__file__), "..", ".."))
DOC = os.path.join(ROOT, "docs", "functions.md")
SRC = os.path.join(ROOT, "sbx_pc", "src")
SUB = re.compile(r"sub_[0-9A-F]{8}")

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "derex"))
import call_table  # noqa: E402


def adapters():
    """sub_X -> the file defining its adapter."""
    return {"sub_%08X" % a: rel for a, (rel, _) in call_table.scan(SRC).items()}


def rows():
    """(line number, [subs in the first column], status)."""
    with open(DOC, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            if not line.startswith("| `sub_"):
                continue
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            if len(cells) < 3:
                continue
            yield number, SUB.findall(cells[0]), cells[2]


def main():
    found = adapters()
    named = set()
    errors = 0
    for number, subs, status in rows():
        # "Wrapped (replaces the existing row ...)": the word before any note.
        word = status.split(" ")[0] if status else ""
        for sub in subs:
            named.add(sub)
            adapter = found.get(sub)
            where = f"functions.md:{number} {sub} ({status or 'no status'})"
            if word == "Native" and adapter:
                print(f"error  {where}: an adapter exists in {adapter}")
                errors += 1
            elif word in ("Overridden", "Wrapped") and not adapter:
                print(f"error  {where}: no adapter in src/")
                errors += 1
            elif not word and adapter:
                print(f"error  {where}: an adapter exists in {adapter}")
                errors += 1
    unnamed = sorted(set(found) - named)
    for sub in unnamed:
        print(f"no row {sub}: adapter in {found[sub]}")
    print(f"{errors} errors, {len(unnamed)} adapters without a row ({len(found)} adapters in src/)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
