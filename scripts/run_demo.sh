#!/usr/bin/env bash
# Launch SUMO and the C controller; keep generated files in a fresh run directory.
# Usage: GUI=0 ./scripts/run_demo.sh test1_4 [controller arguments...]
# CFG_OVERRIDE selects a scenario config. CONTROLLER_ARGS is legacy whitespace-
# separated input; use positional arguments for paths containing spaces.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
SCENARIO="${1:-test1_4}"
if [[ $# -gt 0 ]]; then shift; fi
SCEN_DIR="$ROOT/scenarios/$SCENARIO"
[[ -d "$SCEN_DIR" ]] || { echo "[run_demo] unknown scenario: $SCENARIO" >&2; exit 1; }
TRACI_PORT="${TRACI_PORT:-8813}"
GUI="${GUI:-1}"
CONTROLLER_BIN="${CONTROLLER_BIN:-$ROOT/controller/build/greenlight_rt}"
CFG_FILE="${CFG_OVERRIDE:-incrocio_test1.sumocfg}"
[[ "$CFG_FILE" = /* ]] || CFG_FILE="$SCEN_DIR/$CFG_FILE"
[[ -f "$CFG_FILE" ]] || { echo "[run_demo] missing config: $CFG_FILE" >&2; exit 1; }
mkdir -p "$ROOT/results/runs"
RUN_DIR="$(mktemp -d "$ROOT/results/runs/${SCENARIO}_$(date +%Y%m%d_%H%M%S).XXXXXX")"
echo "[run_demo] output: $RUN_DIR"
cp "$SCEN_DIR/detectors.add.xml" "$RUN_DIR/detectors.add.xml"
# Reuse the packaged, functionally checked network while topology inputs are
# unchanged. Regeneration needs a working netconvert installation.
PACKAGED_NET="$SCEN_DIR/incrocio_test1.net.xml"
if [[ -f "$PACKAGED_NET" && ! "$SCEN_DIR/incrocio_test1.nod.xml" -nt "$PACKAGED_NET" &&
      ! "$SCEN_DIR/incrocio_test1.edg.xml" -nt "$PACKAGED_NET" ]]; then
    cp "$PACKAGED_NET" "$RUN_DIR/network.net.xml"
else
    netconvert --node-files "$SCEN_DIR/incrocio_test1.nod.xml" \
        --edge-files "$SCEN_DIR/incrocio_test1.edg.xml" \
        --output-file "$RUN_DIR/network.net.xml" --tls.default-type=static
fi
controller_args=(--traci-port "$TRACI_PORT" --log-dir "$RUN_DIR/logs")
if [[ -n "${CONTROLLER_ARGS:-}" ]]; then
    read -r -a legacy_args <<< "$CONTROLLER_ARGS"
    controller_args+=("${legacy_args[@]}")
fi
controller_args+=("$@")
if [[ "$GUI" == "1" ]]; then SUMO_BIN=sumo-gui; else SUMO_BIN=sumo; fi
"$SUMO_BIN" -c "$CFG_FILE" --net-file "$RUN_DIR/network.net.xml" \
    --additional-files "$SCEN_DIR/tllogic_static.add.xml,$RUN_DIR/detectors.add.xml" \
    --remote-port "$TRACI_PORT" --num-clients 1 &
SUMO_PID=$!
cleanup() {
    kill "$SUMO_PID" 2>/dev/null || true
    wait "$SUMO_PID" 2>/dev/null || true
}
trap cleanup EXIT INT TERM
# Defaults precede caller arguments, which can explicitly select another log dir.
controller_status=0
"$CONTROLLER_BIN" "${controller_args[@]}" || controller_status=$?
# CLOSE must finish so SUMO can flush detector/trip outputs before cleanup.
for _ in $(seq 1 50); do
    kill -0 "$SUMO_PID" 2>/dev/null || break
    sleep 0.1
done

exit "$controller_status"
