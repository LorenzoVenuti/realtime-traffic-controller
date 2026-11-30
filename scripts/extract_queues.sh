#!/usr/bin/env bash
# extract_queues.sh — estrae la serie temporale delle code per incrocio dal
# log testuale del controllore (le righe "[planner t=...] queues = ...").
#
# Uso: ./extract_queues.sh <run.log> <output.csv>
#
# Il controller logga una riga cosi' ad ogni ciclo del planner (planner.c):
#   [planner t=  69.2s] queues = incrocio1=16 incrocio2=8 incrocio3=9 incrocio4=1 | emergency=...
#
# Output CSV: sim_time_s,incrocio1,incrocio2,incrocio3,incrocio4
set -euo pipefail

IN="${1:?uso: extract_queues.sh <run.log> <output.csv>}"
OUT="${2:?uso: extract_queues.sh <run.log> <output.csv>}"

echo "sim_time_s,incrocio1,incrocio2,incrocio3,incrocio4" > "$OUT"
awk '
    match($0, /\[planner t=[ ]*[0-9.]+s\]/) {
        t = $0
        sub(/^.*\[planner t=[ ]*/, "", t)
        sub(/s\].*$/, "", t)

        q1=q2=q3=q4="0"
        if (match($0, /incrocio1=[0-9]+/)) q1 = substr($0, RSTART+10, RLENGTH-10)
        if (match($0, /incrocio2=[0-9]+/)) q2 = substr($0, RSTART+10, RLENGTH-10)
        if (match($0, /incrocio3=[0-9]+/)) q3 = substr($0, RSTART+10, RLENGTH-10)
        if (match($0, /incrocio4=[0-9]+/)) q4 = substr($0, RSTART+10, RLENGTH-10)

        printf "%s,%s,%s,%s,%s\n", t, q1, q2, q3, q4
    }
' "$IN" >> "$OUT"

echo "[extract_queues] $(($(wc -l < "$OUT") - 1)) campioni -> $OUT"
