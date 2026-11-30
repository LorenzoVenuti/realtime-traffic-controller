#!/usr/bin/env bash
# aggregate_tripinfo.sh — stampa una tabella di metriche medie da uno o
# piu' file tripinfo di SUMO.
#
# Uso: ./aggregate_tripinfo.sh "etichetta:percorso.xml" ["etichetta:...] ...
#
# Per ogni file calcola, sui veicoli arrivati: numero, tempo di attesa
# medio, timeLoss medio, durata media. Solo awk, nessuna dipendenza.
set -euo pipefail

printf "%-10s %8s %12s %12s %12s\n" "modo" "arrivati" "attesa(s)" "timeLoss(s)" "durata(s)"
printf "%-10s %8s %12s %12s %12s\n" "----------" "--------" "------------" "------------" "------------"

for arg in "$@"; do
    label="${arg%%:*}"
    file="${arg#*:}"
    if [[ ! -f "$file" ]]; then
        printf "%-10s %8s %12s %12s %12s\n" "$label" "n/d" "-" "-" "-"
        continue
    fi
    awk -v label="$label" '
        match($0, /waitingTime="[0-9.]*"/) { sw += substr($0,RSTART+13,RLENGTH-14) }
        match($0, /timeLoss="[0-9.]*"/)    { st += substr($0,RSTART+10,RLENGTH-11) }
        match($0, /duration="[0-9.]*"/)    { sd += substr($0,RSTART+10,RLENGTH-11) }
        /<tripinfo / { n++ }
        END {
            if (n == 0) { printf "%-10s %8s %12s %12s %12s\n", label, 0, "-", "-", "-"; }
            else printf "%-10s %8d %12.2f %12.2f %12.2f\n", label, n, sw/n, st/n, sd/n;
        }
    ' "$file"
done
