#!/bin/bash
# Needs --log_fps, which SBX PC doesn't have yet.
#
# Profiles the render thread in an uncapped attract race and reports cycles
# per frame, to judge changes of a few percent that fps runs can't show.
#
#   sbx_pc/tools/profile_render_thread.sh <dir holding sbx.exe> <name> [symbol pattern]
#
# Run from the repo root. Launches <dir>/sbx (copy each build to compare into
# its own directory with its cache/), records the render thread 14-26 s after
# launch with `perf record -e cycles:u`, and counts frames from the --log_fps
# lines. Prints million cycles a frame and, for each symbol matching the
# pattern (an extended regex), its share and thousand cycles a frame. The
# profile is kept as sbx_pc/out/profiles/<name>.data.
# SBX_ARGS adds flags; a default flag it names again is dropped because the
# game rejects a flag given twice.
# SBX_THREAD=main records the main thread (Main XThread) instead.
set -e
D=$1; NAME=$2; PATTERN=${3:-BlendState_ReplayConstants}
B=sbx_pc/out/build/linux-amd64-release; G="$PWD/assets"
mkdir -p sbx_pc/out/profiles; O=sbx_pc/out/profiles/$NAME.data
# As run.sh: our audio, the mirrors updated once a frame, and a window, not
# fullscreen (the SDK's --fullscreen defaults to true).
defaults=(--native_renderer=true --native_renderer_exclusive=true --native_audio=true
  --native_renderer_mirror_by_tick=true --native_renderer_mirror_to_both=true
  --game_data_root="$G" --mnk_mode=true --max_fps=0 --log_fps=true --interpolate_draw_state=true
  --skip_intro --attract_after_s=1 --fullscreen=false)
read -ra extra <<< "${SBX_ARGS:-}"
flags=()
for flag in "${defaults[@]}"; do
  for arg in "${extra[@]}"; do
    [ "${arg%%=*}" = "${flag%%=*}" ] && continue 2
  done
  flags+=("$flag")
done
XDG_DATA_DIRS=/usr/local/share:/usr/share LD_LIBRARY_PATH=$B:rexglue-sdk/out/linux-amd64 \
  timeout 30 "$D/sbx" "${flags[@]}" "${extra[@]}" > /dev/null 2>&1 &
sleep 14
P=$(pgrep -n -x sbx)
# The render thread: the busiest thread but the main one (its name changes
# from run to run).
if [ "${SBX_THREAD:-}" = main ]; then
  T=$(ps -L -o tid=,comm= -p "$P" | grep "Main XThread" | awk '{print $1}'); WHAT="main thread"
else
  T=$(ps -L -o tid=,pcpu=,comm= -p "$P" | grep -v "Main XThread" | sort -k2 -nr | head -1 |
    awk '{print $1}'); WHAT="render thread"
fi
t0=$(date +%s); perf record -q -e cycles:u -t "$T" -o "$O" -- sleep 12 2>/dev/null; t1=$(date +%s)
wait || true
find /dev/shm -maxdepth 1 -user "$USER" -name 'xenia_memory_*' -delete 2>/dev/null || true
L=$(ls -t "$D"/logs/*.log | head -1)
frames=$(grep -E "\] fps " "$L" | while read -r day time rest; do
  e=$(date -d "${day#[} ${time%]}" +%s)
  if (( e > t0 && e <= t1 )); then echo "$rest" | sed -E 's/.* fps ([0-9]+) .*/\1/'; fi
done | awk '{s+=$1} END{print s+0}')
if (( frames == 0 )); then echo "$NAME: no frames counted (did the race start? see $L)"; exit 1; fi
total=$(perf report -i "$O" --stdio 2>/dev/null | grep -m1 "Event count" | awk '{print $NF}')
awk -v n="$NAME" -v f="$frames" -v t="$total" -v w="$WHAT" \
  'BEGIN{printf "%s: %d frames, %s %.3f Mcycles a frame\n", n, f, w, t/f/1e6}'
perf report -i "$O" --no-children --sort sym --stdio 2>/dev/null | grep -E "$PATTERN" | head -20 |
  awk -v f="$frames" -v t="$total" '{s=$1; sub(/%/,"",s); $1=$2=""; printf "  %6.2f%% %8.1f kcycles a frame %s\n", s, t*s/100/f/1e3, substr($0,1,90)}'
