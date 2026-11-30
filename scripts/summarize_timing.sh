#!/usr/bin/env bash
# Summarize recorded runtime deadlines and confirmed emergency actuation.
set -euo pipefail

if [[ $# -ne 1 || ! -f "$1/jobs.csv" || ! -f "$1/commands.csv" ]]; then
    echo "usage: $0 <run-log-directory>" >&2
    exit 1
fi

LC_ALL=C awk -F, '
NR == 1 { next }
{
    task = $1
    jobs[task]++
    misses[task] += $7
    if (NF >= 15) cancelled[task] += $15
    if ($6 + 0 > max_response[task]) max_response[task] = $6 + 0
    if ($8 + 0 > max_cpu[task]) max_cpu[task] = $8 + 0
    if (NF >= 14 && $14 != "") {
        sample_seen[task] = 1
        if ($14 + 0 > max_sample_age[task]) max_sample_age[task] = $14 + 0
    }
    if (NF >= 13 && $13 + 0 > max_instrumentation[task]) max_instrumentation[task] = $13 + 0
    if (NF >= 11) {
        resync_seen[task] = 1
        resynced[task] += $10
        if ($11 != "") {
            age_seen[task] = 1
            if ($11 + 0 > max_snapshot_age[task])
                max_snapshot_age[task] = $11 + 0
        }
    }
}
END {
    print "Recorded task timing (observed maxima, not WCET bounds):"
    split("watchdog emergency_handler phase_planner traci_gateway", names, " ")
    for (i = 1; i <= 4; ++i) {
        task = names[i]
        resync = resync_seen[task] ? sprintf("%d", resynced[task]) : "n/a"
        age = age_seen[task] ? sprintf("%.3f", max_snapshot_age[task] / 1000000) : "n/a"
        sample = sample_seen[task] ? sprintf("%.3f", max_sample_age[task] / 1000000) : "n/a"
        printf "%-20s jobs=%d misses=%d resynced_releases=%s cancelled_releases=%d max_response_ms=%.3f max_cpu_ms=%.3f max_snapshot_age_ms=%s max_sample_age_ms=%s max_instrumentation_ms=%.3f\n",
               task, jobs[task], misses[task], resync, cancelled[task], max_response[task] / 1000000,
               max_cpu[task] / 1000000, age, sample, max_instrumentation[task] / 1000000
    }
}' "$1/jobs.csv"

LC_ALL=C awk -F, '
NR == 1 { next }
$13 != "" {
    requested++
    if ($10 == "state_confirmed" && $9 > 0 && $11 > 0) {
        confirmed++
        latency = ($9 - $11) / 1000000
        if (latency > max_latency) max_latency = latency
    }
}
END {
    printf "Emergency commands: requested=%d confirmed=%d max_observed_zone_to_readback_ms=%.3f\n",
           requested, confirmed, max_latency
}' "$1/commands.csv"

if [[ -f "$1/events.csv" ]]; then
    LC_ALL=C awk 'index($0, "QUEUE_REJECTED") { rejected++ }
        END { printf "Recorded queue rejections: %d\n", rejected }' "$1/events.csv"
fi
