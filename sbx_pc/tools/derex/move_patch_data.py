"""Moves a PATCH_DATA folder from the old layout to the loose layout's (docs/loose_layout.md).

    python tools/derex/move_patch_data.py <PATCH_DATA folder> [--dry-run]

Old: PATCH_DATA/BUILD/TXR/BUILD/... and PATCH_DATA/BUILD/TXR/BUILD_CRS/...
New: PATCH_DATA/BUILD/...           and PATCH_DATA/BUILD_CRS/...

Every file keeps its path below the archive folder, so the TOCs (BUILD.xml, BUILD_CRS.xml and the ones
they name) need no change. The engine reads the old layout while PATCH_DATA/BUILD/TXR exists, so run
this once and then commit the moves (git sees them as renames). Nothing is overwritten: a file already
at its new path stops the move.
"""
import os
import sys


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    dry = '--dry-run' in sys.argv
    if len(args) != 1:
        print(__doc__)
        return 2
    root = args[0]
    txr = os.path.join(root, 'BUILD', 'TXR')
    if not os.path.isdir(txr):
        print('%s has no BUILD/TXR folder: already the new layout' % root)
        return 0
    moves = []
    for archive in ('BUILD', 'BUILD_CRS'):
        old = os.path.join(txr, archive)
        if not os.path.isdir(old):
            continue
        new = os.path.join(root, archive)
        for dirpath, _dirs, files in os.walk(old):
            for name in files:
                src = os.path.join(dirpath, name)
                moves.append((src, os.path.join(new, os.path.relpath(src, old))))
    others = [os.path.join(txr, n) for n in os.listdir(txr) if n not in ('BUILD', 'BUILD_CRS')]
    if others:
        print('BUILD/TXR has more than BUILD and BUILD_CRS (%s): move those by hand first' % ', '.join(others))
        return 1
    clash = [dst for _src, dst in moves if os.path.exists(dst)]
    if clash:
        print('these new paths are taken already:\n  ' + '\n  '.join(clash))
        return 1
    for src, dst in moves:
        print('%s -> %s' % (os.path.relpath(src, root), os.path.relpath(dst, root)))
        if not dry:
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            os.rename(src, dst)
    if not dry:
        for dirpath, _dirs, _files in sorted(os.walk(txr), key=lambda w: -len(w[0])):
            if not os.listdir(dirpath):
                os.rmdir(dirpath)
    print('%d files %s' % (len(moves), 'would move' if dry else 'moved'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
