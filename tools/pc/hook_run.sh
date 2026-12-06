#!/usr/bin/env bash
# Launches one muted hooked copy, and runs a th14_control.py command against it in the background.
#
#   tools/pc/hook_run.sh JOB CONTROL_ARGS...
#
# Anything in CONTROL_ARGS written as {RUN} becomes that job's folder on the PC.
set -euo pipefail

job=$1; shift
here="$(cd "$(dirname "$0")" && pwd)"
D="$here/desktop"
home=$(ssh -o BatchMode=yes pc "echo %USERPROFILE%" | tr -d '\r')
game="$home\\Desktop\\Touhou Ai\\Touhou 14 - Double-Dealing Character"
repo="$home\\Documents\\GitHub\\TouhouAI14"

"$D" start --job "$job" --exe "$repo\\native\\build\\launch.exe" --cwd "$repo" \
    --args "\"$game\\th14.exe\" \"$repo\\native\\build\\th14hook.dll\" \"$repo\\runs\\$job\\hook.log\" mute" >/dev/null
perl -e 'select(undef,undef,undef,1)'
pid=$("$D" logs --job "$job" | tr -d '\r' | sed -n 's/.*game running, pid \([0-9]*\).*/\1/p' | head -1)
[ -n "$pid" ] || { echo "No game pid for $job"; exit 1; }
args="$*"
args="${args//\{RUN\}/$repo\\runs\\$job}"
"$D" start --job "ctl-$job" --exe 'C:\Python312\python.exe' --cwd "$repo" \
    --args "tools\\pc\\th14_control.py --pid $pid $args" >/dev/null
echo "$job pid $pid"
