#!/usr/bin/env bash
# Open the launcher in the test install build.sh lays out
# (out/install/<preset>: sbx, and the engine with its files in SBX/).
# Set up the game from a disc image there; then Play starts the engine.
#
#   ./run.sh [options]                      launcher options, e.g. ./run.sh --verify
#   SBX_PRESET=linux-amd64-debug ./run.sh   another build
#
# Settings live in SBX/sbx.toml (the F4 menu's Save button writes it); each
# build deletes it, and this makes a new one with the launcher defaults.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
preset="${SBX_PRESET:-linux-amd64-relwithdebinfo}"
root="$here/out/install/${preset}"
# build.sh's choice on a drive that ignores case.
if [ ! -f "$root/sbx" ] && [ -f "$HOME/sbx_pc_install/${preset}/sbx" ]; then
    root="$HOME/sbx_pc_install/${preset}"
fi
if [ ! -x "$root/sbx" ]; then
    echo "$root/sbx not found: run build.sh first"
    exit 1
fi

settings="$root/SBX/sbx.toml"
if [ ! -f "$settings" ]; then
    cat > "$settings" <<'TOML'
# Shutoko Battle X settings, loaded at every start.
# Written by the Save button in the F4 menu; safe to edit by hand while the
# game is closed. One setting per line: name = value (strings in quotes).
# Launch options (--name=value) and SBX_<NAME> variables win over this file.

# Made by run.sh from the launcher defaults
fullscreen = true
mnk_mode = true
skip_cutscenes = true
new_music_roll = 1
TOML
fi

exec "$root/sbx" "$@"
