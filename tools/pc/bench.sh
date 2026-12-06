#!/usr/bin/env bash
# Runs one traced benchmark, and prints how long it took. The same seed and inputs make it the
# same workload every time, so runs can be compared for both speed and gameplay.
#
#   tools/pc/bench.sh JOB FRAMES [SKIPS]
set -euo pipefail

job=$1; frames=$2; skip=${3:-}
here="$(cd "$(dirname "$0")" && pwd)"
D="$here/desktop"
extra=""
[ -z "$skip" ] || extra="--skip $skip"

"$here/hook_run.sh" "$job" trace --speed no-draw --frames "$frames" $extra >/dev/null
for _ in $(seq 1 300); do
    state=$("$D" status --job "ctl-$job" | tr -d '\r' | sed -n 's/.*"state": *"\([a-z]*\)".*/\1/p')
    [ "$state" = running ] || break
    perl -e 'select(undef,undef,undef,1)'
done
"$D" logs --job "ctl-$job" --tail 4 | tr -d '\r' | grep -E 'trace done|rror' | sed "s/^/$job: /" | cut -c1-110
mkdir -p "$here/../../runs/traces"
scp -q "pc:Documents/GitHub/TouhouAI14/runs/$job/hook.log.trace" "$here/../../runs/traces/$job.trace"
"$D" stop --job "$job" >/dev/null
