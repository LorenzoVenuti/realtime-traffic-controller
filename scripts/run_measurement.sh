#!/usr/bin/env bash
# run_measurement.sh — timing run on Linux with real SCHED_FIFO.
# Historical v0.1.0 workflow. Current guarded campaigns use
# run_timing_validation.py, including capability cleanup and nominal gates.
# This legacy runner leaves any granted capability on its binary.
#
# This is the script every number in docs/analysis.md comes from. It must run on
# the Linux guest, not on macOS: without SCHED_FIFO and CPU affinity the numbers
# describe a best-effort scheduler and mean nothing for a real-time analysis.
#
# Why each choice matters:
#   time-scale 1.0        nominal task periods, so measured response times are
#                         comparable to the deadlines they are checked against
#   headless sumo         no rendering cost distorting the timings
#   SCHED_FIFO via setcap real-time scheduling without running as root
#                         (SUMO in particular should never run as root)
#   sustained demand      the gateway's heavy job scales with the number of
#                         vehicles present, so the network is kept loaded for the
#                         whole run instead of draining after the first minute
#
# Usage:
#   ./scripts/run_measurement.sh              # 1800 s simulated (default)
#   ./scripts/run_measurement.sh 3600         # one simulated hour
#   SIM_END=1800 ./scripts/run_measurement.sh
#   SUMOCFG=incrocio_test1.sumocfg ./scripts/run_measurement.sh   # standard demand
#
# A run takes roughly twice its simulated duration in wall-clock time on a
# virtualised guest, so start it detached from the SSH session:
#   nohup ./scripts/run_measurement.sh 1800 >/tmp/measurement.out 2>&1 &
#   tail -f /tmp/measurement.out
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

SIM_END="${1:-${SIM_END:-1800}}"
SCENARIO="${SCENARIO:-test1_4}"
SUMOCFG="${SUMOCFG:-incrocio_test1.wcet.sumocfg}"
CTRL_BIN="$ROOT/controller/build/greenlight_rt"

STAMP="$(date +%Y-%m-%d_%H%M%S)"
LOG_DIR="$ROOT/results/measurements/$STAMP"
mkdir -p "$LOG_DIR"

echo "=== measurement run (Linux, real SCHED_FIFO) ==="
echo "  scenario   : $SCENARIO ($SUMOCFG)"
echo "  sim-end    : ${SIM_END}s simulated, time-scale 1.0"
echo "  output dir : $LOG_DIR"
echo

if [[ ! -f "$ROOT/scenarios/$SCENARIO/$SUMOCFG" ]]; then
    echo "[measure] ERROR: config '$SUMOCFG' not found in scenarios/$SCENARIO" >&2
    exit 1
fi

# ----- 0) refuse to produce numbers that would be misread -----
if [[ "$(uname)" != "Linux" ]]; then
    echo "[measure] This is $(uname), not Linux. Real-time policies are unavailable here," >&2
    echo "[measure] and the run would silently measure a best-effort scheduler. Stopping." >&2
    exit 1
fi

# ----- 1) build -----
echo "[measure] building the controller..."
make -C "$ROOT/controller" >/dev/null
echo "[measure] binary: $CTRL_BIN"

# ----- 2) SCHED_FIFO without root -----
# The capability belongs to the file, so it has to be re-applied after every
# rebuild — which is why this lives here and not in the setup instructions.
if command -v setcap >/dev/null 2>&1; then
    if sudo -n setcap cap_sys_nice+ep "$CTRL_BIN" 2>/dev/null; then
        echo "[measure] cap_sys_nice+ep granted: real SCHED_FIFO enabled."
    else
        echo "[measure] WARN: non-interactive setcap failed, retrying interactively..." >&2
        sudo setcap cap_sys_nice+ep "$CTRL_BIN" \
            && echo "[measure] cap_sys_nice+ep granted." \
            || echo "[measure] WARN: SCHED_FIFO NOT enabled, falling back to SCHED_OTHER — the timings will not be real-time." >&2
    fi
else
    echo "[measure] WARN: 'setcap' not found (install libcap2-bin). Falling back to SCHED_OTHER." >&2
fi

# ----- 3) run metadata, for reproducibility -----
# Deliberately not recorded: hostname and user. What a later reader needs to
# reproduce or discount a measurement is the toolchain and the machine shape,
# not who ran it — and metadata that never gets collected never has to be
# stripped before publishing.
{
    echo "date        : $STAMP"
    echo "kernel      : $(uname -srm)"
    echo "cpus        : $(nproc 2>/dev/null || echo n/a)"
    echo "gcc         : $(gcc --version 2>/dev/null | head -1)"
    echo "sumo        : $(sumo --version 2>/dev/null | head -1 || echo n/a)"
    echo "scenario    : $SCENARIO"
    echo "sumocfg     : $SUMOCFG"
    echo "sim_end_s   : $SIM_END"
    echo "time_scale  : 1.0"
    echo "binary_caps : $(getcap "$CTRL_BIN" 2>/dev/null || echo none)"
} > "$LOG_DIR/run_meta.txt"
echo "[measure] metadata written to $LOG_DIR/run_meta.txt"

# ----- 4) run: headless SUMO plus controller -----
# --log-dir is absolute so the CSVs land in the timestamped directory rather
# than inside the scenario.
export GUI=0
export CFG_OVERRIDE="$SUMOCFG"
export CONTROLLER_ARGS="--time-scale 1.0 --sim-end $SIM_END --log-dir $LOG_DIR"

echo "[measure] starting. Expect roughly $(awk "BEGIN{printf \"%.0f\", $SIM_END*1.9/60}") minutes of wall-clock time."
echo

"$HERE/run_demo.sh" "$SCENARIO" 2>&1 | tee "$LOG_DIR/run.log"

echo
echo "=== run complete ==="
echo "  per-job timings : $LOG_DIR/jobs.csv"
echo "  events          : $LOG_DIR/events.csv"
echo "  controller log  : $LOG_DIR/run.log"
echo "  metadata        : $LOG_DIR/run_meta.txt"
echo
echo "Copy the whole directory back to the analysis machine, for instance:"
echo "  rsync -av <guest>:'$LOG_DIR' ./results/measurements/"
echo
echo "Before trusting the numbers, check two things in run.log:"
echo "  - the startup line confirming SCHED_FIFO was actually obtained;"
echo "  - that the job counts of tasks with different periods agree on total"
echo "    active time. If they disagree, the guest was suspended mid-run and the"
echo "    measurement is worthless (see docs/setup-linux-vm.md)."
