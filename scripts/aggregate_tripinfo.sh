#!/usr/bin/env bash
# aggregate_tripinfo.sh — average traffic metrics from one or more SUMO
# tripinfo files.
#
# Usage: ./aggregate_tripinfo.sh "label:path.xml" ["label:path.xml"] ...
#
# For each file, over the vehicles that arrived: how many, mean waiting time,
# mean time loss (delay against a free-flow trip), mean duration.
#
# Averages are over ARRIVED vehicles only, which is why the count is printed
# next to them: a controller that lets fewer vehicles through can post better
# averages while being worse, and the two numbers have to be read together.
#
# Plain awk, no dependencies.
set -euo pipefail

printf "%-10s %8s %12s %12s %12s\n" "mode" "arrived" "waiting(s)" "timeLoss(s)" "duration(s)"
printf "%-10s %8s %12s %12s %12s\n" "----------" "--------" "------------" "------------" "------------"

for arg in "$@"; do
    label="${arg%%:*}"
    file="${arg#*:}"
    if [[ ! -f "$file" ]]; then
        printf "%-10s %8s %12s %12s %12s\n" "$label" "n/a" "-" "-" "-"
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
