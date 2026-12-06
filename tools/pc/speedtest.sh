#!/usr/bin/env bash
# Runs the speed test on the PC, with N muted copies of the hooked game.
#
#   tools/pc/speedtest.sh NAME COPIES normal|draw|no-draw SECONDS [KEYS] [SKIPS] [AI_HIDDEN] [AI_GRID]
#
# Each copy goes through the menus straight after launching, because the title screen starts
# a demo if left alone. They then wait in Stage 1, and all speed up together.
# Results go in runs/NAME-<n>/ on the PC, and get copied to the Mac.
set -euo pipefail

name=$1; copies=$2; speed=$3; seconds=$4; keys=${5:-z}; skips=${6:-}; hidden=${7:-0}; grid=${8:-0}
extra=""
[ -z "$skips" ] || extra="--skip $skips"
[ "$hidden" = 0 ] || extra="$extra --ai-hidden $hidden --ai-grid $grid"
here="$(cd "$(dirname "$0")" && pwd)"
D="$here/desktop"
# Paths on the PC come from its own environment, so no username lives in this repo.
home=$(ssh -o BatchMode=yes pc "echo %USERPROFILE%" | tr -d '\r')
game="$home\\Desktop\\Touhou Ai\\Touhou 14 - Double-Dealing Character"
repo="$home\\Documents\\GitHub\\TouhouAI14"
python='C:\Python312\python.exe'
pause() { perl -e "select(undef,undef,undef,$1)"; }

# Allow for launching each copy, plus the menus. Uses the PC's clock.
now=$(ssh -o BatchMode=yes pc "$python -c \"import time;print(int(time.time()))\"" | tr -d '\r')
start_at=$(( now + copies * 7 + 35 ))

for n in $(seq 1 "$copies"); do
    job="$name-$n"
    "$D" start --job "$job" --exe "$repo\\native\\build\\launch.exe" --cwd "$repo" \
        --args "\"$game\\th14.exe\" \"$repo\\native\\build\\th14hook.dll\" \"$repo\\runs\\$job\\hook.log\" mute" >/dev/null
    pause 1
    pid=$("$D" logs --job "$job" | tr -d '\r' | sed -n 's/.*game running, pid \([0-9]*\).*/\1/p' | head -1)
    [ -n "$pid" ] || { echo "No game pid for $job"; exit 1; }
    "$D" start --job "ctl-$job" --exe "$python" --cwd "$repo" \
        --args "tools\\pc\\th14_control.py --pid $pid speedtest --speed $speed --seconds $seconds --keys $keys --start-at $start_at $extra --out $repo\\runs\\$job\\speed.jsonl" >/dev/null
done

running=1
for _ in $(seq 1 $(( copies * 7 + 35 + seconds + 90 ))); do
    pause 1
    running=0
    for n in $(seq 1 "$copies"); do
        state=$("$D" status --job "ctl-$name-$n" | tr -d '\r' | sed -n 's/.*"state": *"\([a-z]*\)".*/\1/p')
        if [ "$state" = running ]; then running=1; break; fi
    done
    [ "$running" = 1 ] || break
done

for n in $(seq 1 "$copies"); do
    job="$name-$n"
    "$D" status --job "ctl-$job" | tr -d '\r' | grep -E '"(state|exitCode|error)"' | tr -s ' ' | tr -d '\n'; echo
    "$D" stop --job "$job" >/dev/null || true
    mkdir -p "$here/../../runs/$job"
    scp -q "pc:Documents/GitHub/TouhouAI14/runs/$job/speed.jsonl" "$here/../../runs/$job/" || echo "no results for $job"
done
