#!/usr/bin/env bash
# run_demo.sh — start SUMO and the real-time controller on a scenario.
#
# Usage:
#   ./run_demo.sh [scenario]        # default: test1_4
#
# Environment:
#   GUI=1|0            sumo-gui (default) or headless sumo
#   TRACI_PORT=8813    TraCI server port
#   CONTROLLER_BIN     controller executable (default: controller/build/greenlight_rt)
#   CONTROLLER_ARGS    extra controller arguments, e.g. "--time-scale 0.1 --sim-end 90"
#   CFG_OVERRIDE       use a different .sumocfg from the same scenario directory
#
# No sleep between starting SUMO and starting the controller: the controller
# retries the TraCI connection until the server is up. Sleeping a fixed amount
# instead would be a race that passes on a fast machine and fails on a loaded one.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

SCENARIO="${1:-test1_4}"
SCEN_DIR="$ROOT/scenarios/$SCENARIO"
[[ -d "$SCEN_DIR" ]] || { echo "[run_demo] scenario '$SCENARIO' not found in $ROOT/scenarios"; exit 1; }

TRACI_PORT="${TRACI_PORT:-8813}"
GUI="${GUI:-1}"
CONTROLLER_BIN="${CONTROLLER_BIN:-$ROOT/controller/build/greenlight_rt}"
CONTROLLER_ARGS="${CONTROLLER_ARGS:-}"

cd "$SCEN_DIR"

# ----- 1) locate the scenario files, regenerate the network if stale -----
NOD_FILE="$(ls ./*.nod.xml)"
BASE="${NOD_FILE%.nod.xml}"
EDG_FILE="$BASE.edg.xml"
NET_FILE="$BASE.net.xml"
CFG_FILE="${CFG_OVERRIDE:-$BASE.sumocfg}"

if [[ ! -f "$NET_FILE" || "$NOD_FILE" -nt "$NET_FILE" || "$EDG_FILE" -nt "$NET_FILE" ]]; then
    echo "[run_demo] (re)generating $NET_FILE with netconvert..."
    netconvert \
        --node-files="$NOD_FILE" \
        --edge-files="$EDG_FILE" \
        --output-file="$NET_FILE" \
        --tls.default-type=static
    echo "[run_demo] NOTE: traffic light state strings are positional over the link"
    echo "[run_demo]       order of this file. Re-verify them if netconvert changed version."
fi

# ----- 2) start SUMO as a TraCI server -----
if [[ "$GUI" == "1" ]]; then SUMO_BIN=sumo-gui; else SUMO_BIN=sumo; fi
echo "[run_demo] starting $SUMO_BIN on TraCI port $TRACI_PORT (scenario $SCENARIO)..."
"$SUMO_BIN" -c "$CFG_FILE" \
            --remote-port "$TRACI_PORT" \
            --num-clients 1 &
SUMO_PID=$!

cleanup() {
    echo
    echo "[run_demo] stopping $SUMO_BIN (pid $SUMO_PID)..."
    kill "$SUMO_PID" 2>/dev/null || true
    wait "$SUMO_PID" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

# ----- 3) start the controller -----
echo "[run_demo] starting controller: $CONTROLLER_BIN $CONTROLLER_ARGS"
# shellcheck disable=SC2086
"$CONTROLLER_BIN" $CONTROLLER_ARGS

echo "[run_demo] controller exited, shutting down."
