#!/usr/bin/env bash
# extract_tripinfo_csv.sh — estrae un CSV per-veicolo da uno o piu' file
# tripinfo di SUMO, con una colonna 'label' per distinguere le modalita'
# di controllo (static/actuated/C-RT) nello stesso file, pronto per
# scripts/plots/plot_traffic_comparison.gp.
#
# Uso: ./extract_tripinfo_csv.sh "etichetta:percorso.xml" [...] > output.csv
set -euo pipefail

echo "label,id,depart,arrival,waitingTime,timeLoss,duration"

for arg in "$@"; do
    label="${arg%%:*}"
    file="${arg#*:}"
    [[ -f "$file" ]] || { echo "[extract_tripinfo_csv] file non trovato: $file" >&2; continue; }

    awk -v label="$label" '
        /<tripinfo / {
            id = ""; depart = ""; arrival = ""; wait = ""; loss = ""; dur = ""
            if (match($0, /id="[^"]*"/))          id     = substr($0, RSTART+4,  RLENGTH-5)
            if (match($0, /depart="[^"]*"/))      depart = substr($0, RSTART+8,  RLENGTH-9)
            if (match($0, /arrival="[^"]*"/))     arrival= substr($0, RSTART+9,  RLENGTH-10)
            if (match($0, /waitingTime="[^"]*"/)) wait   = substr($0, RSTART+13, RLENGTH-14)
            if (match($0, /timeLoss="[^"]*"/))    loss   = substr($0, RSTART+10, RLENGTH-11)
            if (match($0, /duration="[^"]*"/))    dur    = substr($0, RSTART+10, RLENGTH-11)
            printf "%s,%s,%s,%s,%s,%s,%s\n", label, id, depart, arrival, wait, loss, dur
        }
    ' "$file"
done
