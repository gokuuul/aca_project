#!/usr/bin/env bash
# Alloy aln panel driver. Per cell: run gem5 -> run.txt, parse -> _sum.tsv.
# Usage: RUNLIST=... ACORES=1 MAXJOBS=4 run_alnpanel.sh
# Portable: tools live beside this script; repo root is two levels up.
# Override with NDC_REPO=... if you run from elsewhere.
SC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="${NDC_REPO:-$(cd "$SC/../.." && pwd)}"
REPORT=$SC/aln_report.py
RUNLIST=${RUNLIST:?set RUNLIST}
ACORES=${ACORES:-1}
MAXJOBS=${MAXJOBS:-4}
cd "$ROOT" || exit 1

run_one() {
  local line="$1" tag out nc cmd
  IFS=$'\t' read -r tag out nc cmd <<< "$line"
  [ -z "$out" ] && return
  rm -rf "$out/m5out"; mkdir -p "$out/m5out"
  local t0=$(date +%s)
  timeout 3600 bash -c "$cmd" > "$out/run.txt" 2>&1
  local rc=$?
  echo "$rc" > "$out/wrapper_rc.txt"
  echo $(( $(date +%s) - t0 )) > "$out/host_seconds.txt"
  echo "$cmd" > "$out/command.txt"
  python3 -I "$REPORT" "$out/run.txt" "$tag" "$ACORES" > "$out/_sum.tsv" 2>"$out/_report_err.txt"
  python3 -I "$SC/bank_report.py" "$out/run.txt" "$tag" "$ACORES" > "$out/bank_report.txt" 2>>"$out/_report_err.txt"
  echo "[done] rc=$rc $(cat "$out/host_seconds.txt")s :: $(cat "$out/_sum.tsv" 2>/dev/null)"
}

echo "START $(date -Is) runlist=$RUNLIST MAXJOBS=$MAXJOBS ACORES=$ACORES"
running=0
while IFS= read -r line; do
  [ -z "$line" ] && continue
  run_one "$line" &
  running=$((running+1))
  if [ "$running" -ge "$MAXJOBS" ]; then wait -n 2>/dev/null || wait; running=$((running-1)); fi
done < "$RUNLIST"
wait
echo "ALL DONE $(date -Is)"
