#!/usr/bin/env bash
# Runs several traced benchmarks at once, each with its own optimizations.
#
#   tools/pc/bench_parallel.sh PREFIX FRAMES TIMEOUT NAME:SKIPS:ANM_EVERY ...
#
# SKIPS can be empty, and ANM_EVERY can be 0. Times are comparable, but noisier than one run alone.
set -euo pipefail

prefix=$1; frames=$2; timeout=$3; shift 3
here="$(cd "$(dirname "$0")" && pwd)"
D="$here/desktop"
names=()
for spec in "$@"; do
    IFS=: read -r name skips every <<< "$spec"
    job="$prefix-$name"
    names+=("$job")
    extra=""
    [ -z "$skips" ] || extra="--skip $skips"
    [ "${every:-0}" = 0 ] || extra="$extra --anm-every $every"
    "$here/hook_run.sh" "$job" trace --speed no-draw --frames "$frames" --timeout "$timeout" $extra >/dev/null
done

deadline=$(( $(date +%s) + timeout + 90 ))
while [ "$(date +%s)" -lt "$deadline" ]; do
    running=0
    for job in "${names[@]}"; do
        state=$("$D" status --job "ctl-$job" | tr -d '\r' | sed -n 's/.*"state": *"\([a-z]*\)".*/\1/p')
        if [ "$state" = running ]; then running=1; break; fi
    done
    [ "$running" = 1 ] || break
    perl -e 'select(undef,undef,undef,2)'
done

mkdir -p "$here/../../runs/traces"
for job in "${names[@]}"; do
    result=$("$D" logs --job "ctl-$job" --tail 3 | tr -d '\r' | grep -E 'trace done|Error' | tail -1 | cut -c1-100 || true)
    echo "$job: ${result:-still running, stopped}"
    "$D" stop --job "ctl-$job" >/dev/null 2>&1 || true
    "$D" stop --job "$job" >/dev/null 2>&1 || true
    scp -q "pc:Documents/GitHub/TouhouAI14/runs/$job/hook.log.trace" "$here/../../runs/traces/$job.trace" 2>/dev/null || echo "  no trace for $job"
done
