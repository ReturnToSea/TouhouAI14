#!/usr/bin/env bash
# Runs the speed test on the PC, with N muted copies of the hooked game.
#
#   tools/pc/speedtest.sh NAME COPIES normal|draw|no-draw SECONDS [KEYS]
#
# Results go in runs/NAME-<n>/ on the PC, and get copied to the Mac.
set -euo pipefail

name=$1; copies=$2; speed=$3; seconds=$4; keys=${5:-z}
here="$(cd "$(dirname "$0")" && pwd)"
D="$here/desktop"
# Paths on the PC come from its own environment, so no username lives in this repo.
home=$(ssh -o BatchMode=yes pc "echo %USERPROFILE%" | tr -d '\r')
game="$home\\Desktop\\Touhou Ai\\Touhou 14 - Double-Dealing Character"
repo="$home\\Documents\\GitHub\\TouhouAI14"
pause() { perl -e "select(undef,undef,undef,$1)"; }

pids=()
for n in $(seq 1 "$copies"); do
    job="$name-$n"
    "$D" start --job "$job" --exe "$repo\\native\\build\\launch.exe" --cwd "$repo" \
        --args "\"$game\\th14.exe\" \"$repo\\native\\build\\th14hook.dll\" \"$repo\\runs\\$job\\hook.log\" mute" >/dev/null
    pause 2
    pid=$("$D" logs --job "$job" | tr -d '\r' | sed -n 's/.*game running, pid \([0-9]*\).*/\1/p' | head -1)
    [ -n "$pid" ] || { echo "No game pid for $job"; exit 1; }
    pids+=("$pid")
done

for n in $(seq 1 "$copies"); do
    job="$name-$n"
    "$D" start --job "ctl-$job" --exe 'C:\Python312\python.exe' --cwd "$repo" \
        --args "tools\\pc\\th14_control.py --pid ${pids[$((n-1))]} speedtest --speed $speed --seconds $seconds --keys $keys --out $repo\\runs\\$job\\speed.jsonl" >/dev/null
done

# Menus take about 15 seconds at normal speed.
for _ in $(seq 1 $(( seconds + 60 ))); do
    pause 1
    state=$("$D" status --job "ctl-$name-1" | tr -d '\r' | sed -n 's/.*"state": *"\([a-z]*\)".*/\1/p')
    [ "$state" = running ] || break
done
pause 3

for n in $(seq 1 "$copies"); do
    job="$name-$n"
    "$D" status --job "ctl-$job" | tr -d '\r' | grep -E '"(state|exitCode|error)"' | tr -s ' ' | tr -d '\n'; echo
    "$D" stop --job "$job" >/dev/null || true
    mkdir -p "$here/../../runs/$job"
    scp -q "pc:Documents/GitHub/TouhouAI14/runs/$job/speed.jsonl" "$here/../../runs/$job/" || echo "no results for $job"
done
