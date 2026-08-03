#!/usr/bin/env bash
# compare.sh — run the same scenario under three control strategies and measure
# what the traffic actually did.
#
# Same network, same routes, same seed:
#   1. static    — explicit fixed-time signals (30 s green / 3 s yellow,
#                  tllogic_fixed30.add.xml). No controller, no TraCI.
#   2. actuated  — SUMO's own actuated control, using its internal sensors.
#   3. crt       — this real-time controller, over TraCI.
#
# Metrics, averaged over vehicles that ARRIVED within the window: waiting time,
# time loss against a free-flow trip, duration — plus how many arrived at all,
# and the emergency reaction latency, which only the third mode has.
#
# Usage:
#   ./compare.sh [seed] [end_s]        # defaults: seed 42, end 600
#
# The static baseline is a hand-written fixed cycle, not the program netconvert
# generates by default and not tllogic_static.add.xml, which exists to be driven
# by the controller. Comparing against a baseline nobody can describe in one
# sentence would make the result unreadable.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
SCEN="$ROOT/scenarios/test1_4"
CTRL="$ROOT/controller/build/greenlight_rt"

SEED="${1:-42}"
END="${2:-600}"
PORT="${TRACI_PORT:-8813}"
OUT="$ROOT/results/comparison"
mkdir -p "$OUT"

NOD="$SCEN/incrocio_test1.nod.xml"
EDG="$SCEN/incrocio_test1.edg.xml"
ROU="$SCEN/incrocio_test1.rou.xml"
NET_STATIC="$OUT/net_static.net.xml"
NET_ACTUATED="$OUT/net_actuated.net.xml"

# Note: these runs USE SUMO's default teleporting (300 s), unlike the
# controller scenario, which disables it. The comparison measures how
# EFFICIENT the control is; with teleporting off, a single junction deadlock
# becomes permanent and dominates every metric, hiding the quality of the
# control entirely. With it on, vehicles stuck beyond 300 s are removed and
# counted as a large time loss, which keeps the three modes comparable.
common_opts=(--route-files "$ROU" --seed "$SEED" --step-length 0.1
             --no-step-log true --end "$END"
             --duration-log.disable true)

echo "[compare] seed=$SEED end=${END}s  output in $OUT"

# ----- 0) generate the two networks (static, actuated) -----
echo "[compare] netconvert (static, actuated)..."
netconvert --node-files="$NOD" --edge-files="$EDG" \
           --output-file="$NET_STATIC" --tls.default-type=static >/dev/null 2>&1
netconvert --node-files="$NOD" --edge-files="$EDG" \
           --output-file="$NET_ACTUATED" --tls.default-type=actuated >/dev/null 2>&1

# ----- 1) static standalone (fixed 30 s / 3 s cycle, no controller) -----
echo "[compare] run static (fixed 30s/3s, no controller)..."
sumo --net-file "$NET_STATIC" \
     --additional-files "$SCEN/tllogic_fixed30.add.xml" \
     --tripinfo-output "$OUT/trip_static.xml" \
     "${common_opts[@]}" >/dev/null 2>&1

# ----- 2) actuated standalone -----
echo "[compare] run actuated..."
sumo --net-file "$NET_ACTUATED" --tripinfo-output "$OUT/trip_actuated.xml" \
     "${common_opts[@]}" >/dev/null 2>&1

# ----- 3) the real-time controller over TraCI -----
echo "[compare] run C-RT (controller + SUMO over TraCI)..."
[[ -x "$CTRL" ]] || { echo "[compare] controller not built, running make"; make -C "$ROOT/controller" >/dev/null; }
sumo --net-file "$NET_STATIC" \
     --additional-files "$SCEN/tllogic_static.add.xml,$SCEN/detectors.add.xml" \
     --tripinfo-output "$OUT/trip_crt.xml" \
     --remote-port "$PORT" --num-clients 1 \
     "${common_opts[@]}" >/dev/null 2>&1 &
SUMO_PID=$!
kill_sumo() { kill "$SUMO_PID" 2>/dev/null || true; wait "$SUMO_PID" 2>/dev/null || true; }
trap kill_sumo EXIT INT TERM
# time-scale 0.1: the controller's decisions depend on SIMULATED time (minimum
# and maximum green, arrival estimates), not on the wall clock, so running ten
# times faster does not change them — it just makes 600 simulated seconds take
# about a minute. Timing measurements from such a run would be meaningless, but
# this run measures traffic, not timing.
"$CTRL" --time-scale 0.1 --sim-end "$END" --log-dir "$OUT/crt_logs" \
        > "$OUT/crt_run.log" 2>&1 || true
# The controller closes TraCI itself, and SUMO then terminates and writes its
# tripinfo file. It has to be waited for, not killed immediately, or the file
# comes out empty. Polling with a timeout, since macOS has no 'timeout'.
for _ in $(seq 1 50); do
    kill -0 "$SUMO_PID" 2>/dev/null || break
    sleep 0.2
done
kill_sumo
trap - EXIT INT TERM

# ----- 4) aggregate -----
echo
echo "[compare] === RESULTS (means over vehicles arrived within ${END}s, seed $SEED) ==="
"$HERE/aggregate_tripinfo.sh" \
    "static:$OUT/trip_static.xml" \
    "actuated:$OUT/trip_actuated.xml" \
    "C-RT:$OUT/trip_crt.xml"

# ----- 5) emergency reaction latency (from the controller's event log) -----
EV="$OUT/crt_logs/events.csv"
if [[ -f "$EV" ]]; then
    echo
    echo "[compare] === emergency reaction (C-RT only; the baselines do not handle it) ==="
    awk -F, 'NR>1 { gsub(/"/,"",$3);
        if ($3 ~ /^DETECT/) det=$2;
        if ($3 ~ /^preempt incrocio1/ && det!="") {
            printf "  detected at t=%.1fs, first preemption at t=%.1fs -> %.1fs latency (simulated time)\n", det, $2, $2-det; det="" }
    }' "$EV"
fi
