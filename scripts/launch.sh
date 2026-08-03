#!/usr/bin/env bash
# launch.sh — one entry point for the demo.
#
# Builds the controller if needed, collects the run parameters, and calls
# run_demo.sh with the right environment. With no arguments on an interactive
# terminal it asks; with arguments, or on a non-interactive stdin, it uses
# defaults and proceeds silently, which is what automated smoke tests need.
#
# Usage:
#   ./launch.sh                       # interactive menu
#   ./launch.sh --headless --fast --duration 90 --yes
#   ./launch.sh --gui --rt --dashboard --yes
#
# Flags:
#   --gui | --headless      sumo-gui or headless sumo (default: gui)
#   --fast | --real         time-scale 0.1 (ten times faster, functional tests only)
#                           or 1.0 (default: real)
#   --duration <s>          stop at simulated time s (default: until SUMO ends)
#   --rt | --normal         real SCHED_FIFO, needs sudo, or SCHED_OTHER (default: normal)
#   --dashboard | --no-dashboard   also open tools/dashboard in a separate window (default: no)
#   --scenario <name>       default: test1_4
#   -y | --yes              non-interactive: defaults for anything not specified
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

# ----- defaults -----
MODE_GUI=1
TIME_SCALE=1.0
DURATION=0
RT_MODE=0
WANT_DASHBOARD=0
SCENARIO="test1_4"
NONINTERACTIVE=0
ARGS_GIVEN=$#

while [[ $# -gt 0 ]]; do
    case "$1" in
        --gui) MODE_GUI=1 ;;
        --headless) MODE_GUI=0 ;;
        --fast) TIME_SCALE=0.1 ;;
        --real) TIME_SCALE=1.0 ;;
        --duration) DURATION="$2"; shift ;;
        --rt) RT_MODE=1 ;;
        --normal) RT_MODE=0 ;;
        --dashboard) WANT_DASHBOARD=1 ;;
        --no-dashboard) WANT_DASHBOARD=0 ;;
        --scenario) SCENARIO="$2"; shift ;;
        -y|--yes) NONINTERACTIVE=1 ;;
        -h|--help) grep '^#' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "[launch] unknown option: $1" >&2; exit 1 ;;
    esac
    shift
done

# ----- refuse to fall through silently: with no terminal and no arguments, the
# defaults (GUI, unlimited duration) would open SUMO indefinitely without anyone
# having asked for it. -----
if [[ $NONINTERACTIVE -eq 0 && $ARGS_GIVEN -eq 0 && ! -t 0 ]]; then
    echo "[launch] non-interactive stdin and no arguments: pass --yes, or explicit flags, to avoid an ambiguous start." >&2
    exit 1
fi

# ----- interactive menu, only with no arguments and a real terminal -----
if [[ $NONINTERACTIVE -eq 0 && $ARGS_GIVEN -eq 0 && -t 0 ]]; then
    echo "=== real-time traffic controller — demo ==="
    read -rp "Graphical SUMO interface? [Y/n] " a
    [[ "$a" =~ ^[Nn] ]] && MODE_GUI=0 || MODE_GUI=1

    read -rp "Speed: real (valid measurements) or accelerated (quick tests)? [real/accelerated] (real) " a
    [[ "$a" =~ ^[Aa] ]] && TIME_SCALE=0.1 || TIME_SCALE=1.0

    read -rp "Simulated duration in seconds (empty = until SUMO ends): " a
    [[ -n "$a" ]] && DURATION="$a"

    read -rp "Real SCHED_FIFO (needs sudo)? [y/N] " a
    [[ "$a" =~ ^[Yy] ]] && RT_MODE=1 || RT_MODE=0

    read -rp "Also open the dashboard in a separate window? [y/N] " a
    [[ "$a" =~ ^[Yy] ]] && WANT_DASHBOARD=1 || WANT_DASHBOARD=0
    echo
fi

# ----- build the controller if missing or stale -----
echo "[launch] checking the controller build..."
make -C "$ROOT/controller" >/dev/null
echo "[launch] controller ready: $ROOT/controller/build/greenlight_rt"

# ----- build and start the dashboard; best effort, never blocks the demo -----
if [[ $WANT_DASHBOARD -eq 1 ]]; then
    if make -C "$ROOT/tools" >/dev/null 2>&1; then
        DASH_BIN="$ROOT/tools/build/dashboard"
        if [[ "$(uname)" == "Darwin" ]]; then
            osascript -e "tell application \"Terminal\" to do script \"'$DASH_BIN'\"" >/dev/null
            echo "[launch] dashboard opened in a new Terminal window."
        else
            echo "[launch] open a second terminal and run: $DASH_BIN"
        fi
    else
        echo "[launch] WARN: dashboard build failed, continuing without it." >&2
    fi
fi

# ----- assemble the controller arguments -----
CTRL_ARGS="--time-scale $TIME_SCALE"
[[ "$DURATION" != "0" ]] && CTRL_ARGS="$CTRL_ARGS --sim-end $DURATION"

export GUI=$MODE_GUI
export CONTROLLER_ARGS="$CTRL_ARGS"

echo "[launch] scenario=$SCENARIO gui=$MODE_GUI time-scale=$TIME_SCALE duration=${DURATION:-unlimited} rt=$RT_MODE dashboard=$WANT_DASHBOARD"

if [[ $RT_MODE -eq 1 ]]; then
    echo "[launch] starting with real SCHED_FIFO (sudo)..."
    exec sudo -E "$HERE/run_demo.sh" "$SCENARIO"
else
    exec "$HERE/run_demo.sh" "$SCENARIO"
fi
