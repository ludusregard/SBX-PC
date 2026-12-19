#!/usr/bin/env bash
# Build the Linux sbx_pc binary:
#   ./build.sh [preset]   (default linux-amd64-relwithdebinfo)
#
# Runs on Linux or in WSL. On Windows, build.bat runs this in WSL
# after the Windows build, against the same checkout (generated/ is shared;
# codegen only rewrites files whose content changed).
#
# Output: out/build/<preset>/sbx_pc. Configure runs every time.
# Then the test install out/install/<preset> is laid out for the launcher
# (on a drive that ignores case, as a Windows drive in WSL, where the
# launcher sbx and the folder SBX can't both be: ~/sbx_pc_install/<preset>)
# (run.sh opens it): sbx at its root, the engine and its files in SBX/,
# SBX/PATCH_DATA, ADDON_DATA and ASSETS/REMAP linked to ../assets. Every
# build deletes the last runs' sbx.toml, logs and frame dumps there and in
# the build folder; the disc install (SBX/ASSETS, install.xml) is kept.
#   SBX_FRESH_INSTALL=1   also delete the disc install (set up again)
# Logged to out/build_linux.log (overwritten each run). On a failure
# the last lines and every "error" line are shown.
#
# First time: ./setup_linux.sh installs the compiler and libraries
# (Ubuntu 24.04).
set -u
cd "$(dirname "$0")"

PRESET="${1:-linux-amd64-relwithdebinfo}"
B="out/build/${PRESET}"
mkdir -p out
LOG="$PWD/out/build_linux.log"
echo "build.sh ${PRESET} - $(date)" > "$LOG"

failed() {
    echo
    echo "===== FAILED. Last 40 lines of ${LOG}:"
    tail -n 40 "$LOG"
    echo
    echo "===== Lines mentioning errors:"
    grep -n -i -e "error" -e "FAILED:" "$LOG" | tail -n 60
    echo
    echo "Full log: ${LOG}"
    exit 1
}

say() {
    echo "$1"
    echo "$1" >> "$LOG"
}

if [ ! -f generated/default/sources.cmake ]; then
    say "No generated code yet: run codegen first (codegen.bat on Windows)."
    failed
fi

# A Windows checkout seen from WSL is owned by another user, and git refuses
# to work in it. The build calls git (SDK patches, version), so allow it for
# this run only, without touching any git config.
export GIT_CONFIG_COUNT=1
export GIT_CONFIG_KEY_0=safe.directory
export GIT_CONFIG_VALUE_0='*'

# Compiler: the newest clang 20 or later. Ubuntu installs them as
# clang-<version>; a plain clang is used if it's new enough. The presets ask
# for "clang", so wrappers named clang and clang++ in out/linux-clang/ go
# first on PATH. CMake keeps the wrappers' path, which stays the same when
# the compiler behind them changes (a changed compiler path makes CMake
# drop the preset's settings).
CC_BIN=""
CXX_BIN=""
for v in 24 23 22 21 20; do
    if command -v "clang++-$v" > /dev/null && command -v "clang-$v" > /dev/null; then
        CC_BIN="$(command -v "clang-$v")"
        CXX_BIN="$(command -v "clang++-$v")"
        break
    fi
done
if [ -z "$CXX_BIN" ] && command -v clang++ > /dev/null && command -v clang > /dev/null; then
    major="$(clang++ -dumpversion | cut -d. -f1)"
    if [ "$major" -ge 20 ]; then
        CC_BIN="$(command -v clang)"
        CXX_BIN="$(command -v clang++)"
    fi
fi
if [ -z "$CXX_BIN" ]; then
    say "clang 20 or later not found: run ./setup_linux.sh first."
    failed
fi
WRAP="$PWD/out/linux-clang"
mkdir -p "$WRAP"
write_wrapper() {
    local text
    text="$(printf '#!/bin/sh\nexec "%s" "$@"' "$2")"
    if [ "$(cat "$WRAP/$1" 2> /dev/null)" != "$text" ]; then
        printf '%s\n' "$text" > "$WRAP/$1"
        chmod +x "$WRAP/$1"
    fi
}
write_wrapper clang "$CC_BIN"
write_wrapper clang++ "$CXX_BIN"
export PATH="$WRAP:$PATH"
for tool in cmake ninja; do
    if ! command -v "$tool" > /dev/null; then
        say "$tool not found: run ./setup_linux.sh first."
        failed
    fi
done

# apt installs system headers with their package build date as the mtime,
# which can be older than the precompiled headers, so ninja keeps a PCH that
# clang then rejects ("has been modified since the precompiled header was
# built"). Drop the PCHs whenever the installed packages changed.
STAMP="$B/.dpkg_status_stamp"
if [ -d "$B" ] && [ /var/lib/dpkg/status -nt "$STAMP" ]; then
    say "=== System packages changed since the last build: rebuilding precompiled headers"
    find "$B" -name 'cmake_pch*.pch' -delete
fi
mkdir -p "$B" && touch "$STAMP"

say "=== Configuring (${PRESET}, ${B}, $(basename "$CXX_BIN"))"
cmake --preset "$PRESET" -B "$B" >> "$LOG" 2>&1 || failed

say "=== Building (the first build compiles the SDK and generated code: slow)"
cmake --build "$B" >> "$LOG" 2>&1 || failed
if [ ! -x "$B/sbx_pc" ]; then
    say "The build reported success but $B/sbx_pc is missing."
    failed
fi

# The test install: what the launcher expects (docs/launcher.md, "Layout").
I="out/install/${PRESET}"
mkdir -p "$I"
rm -f "$I/.case_probe"
touch "$I/.case_probe"
if [ -e "$I/.CASE_PROBE" ]; then
    rm -f "$I/.case_probe"
    I="$HOME/sbx_pc_install/${PRESET}"
    say "This drive ignores case (sbx and SBX would collide): the test install goes in $I"
fi
rm -f "$I/.case_probe"
G="$I/SBX"
REPO_ASSETS="$(cd .. && pwd)/assets"
say "=== Test install ($I)"
# The last runs' leftovers: settings, logs, frame dumps (the caches stay).
for d in "$B" "$G"; do
    rm -rf "$d/sbx.toml" "$d/logs" "$d/frame_dumps"
done
if [ -n "${SBX_FRESH_INSTALL:-}" ]; then
    say "SBX_FRESH_INSTALL: deleting the disc install"
    rm -f "$G/ASSETS/REMAP"  # the link only
    rm -rf "$G/ASSETS" "$G/install.xml"
fi
mkdir -p "$G/ASSETS"
# The program files as this build made them: the old ones out first, so
# nothing a build no longer makes stays behind.
rm -f "$I/sbx" "$G/sbx_pc" "$G"/*.so "$G"/*.so.*
# The launcher at the root; the engine with its .so files and eos/ in SBX/.
cp -f "$B/sbx" "$I/" || failed
cp -f "$B/sbx_pc" "$G/" || failed
# The table schema (addresses only) beside the engine, as a release has it.
cp -f "$B/TABLES.xml" "$G/" || failed
for lib in "$B"/*.so "$B"/*.so.*; do
    if [ -e "$lib" ]; then
        cp -f "$lib" "$G/" || failed
    fi
done
if [ -d "$B/eos" ]; then
    cp -rf "$B/eos" "$G/" || failed
fi
# Our content from the repo, linked so edits show without copying.
link() {
    if [ ! -e "$2" ] && [ ! -L "$2" ]; then
        ln -s "$1" "$2" || { say "Couldn't link $2 to $1"; failed; }
    fi
}
link "$REPO_ASSETS/PATCH_DATA" "$G/PATCH_DATA"
link "$REPO_ASSETS/ADDON_DATA" "$G/ADDON_DATA"
link "$REPO_ASSETS/REMAP" "$G/ASSETS/REMAP"
# The manifest the launcher lists the folder by (install writes the same).
if [ ! -f "$G/game.xml" ]; then
    cat > "$G/game.xml" <<'EOF'
<?xml version="1.0" encoding="utf-8"?>
<!-- A game folder for the launcher: the engine it starts and the content it reads. -->
<Game Id="sbx" Name="Shutokou Battle X" Engine="sbx_pc" Content="ASSETS" Schema="1">
  <Disc Id="sbx"/>
  <Disc Id="itc"/>
</Game>
EOF
fi
echo
echo "Built $B/sbx_pc; test install $I  -  run.sh opens the launcher"
exit 0
