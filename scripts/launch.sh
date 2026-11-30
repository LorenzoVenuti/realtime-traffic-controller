#!/usr/bin/env bash
# launch.sh — punto d'ingresso unico per la demo Green_Light.
#
# Compila il controllore se serve, chiede (o accetta da CLI) i parametri
# della run, e invoca run_demo.sh con le variabili d'ambiente giuste.
# Senza argomenti e con stdin interattivo mostra un menu; con argomenti
# (o stdin non interattivo) usa i default e prosegue senza chiedere nulla,
# comodo per gli smoke test automatici.
#
# Uso:
#   ./launch.sh                       # menu interattivo
#   ./launch.sh --headless --fast --duration 90 --yes
#   ./launch.sh --gui --rt --dashboard --yes
#
# Flag:
#   --gui | --headless      sumo-gui oppure sumo (default: gui)
#   --fast | --real         time-scale 0.1 (10x, solo test funzionali) oppure 1.0 reale (default: real)
#   --duration <s>          ferma al tempo simulato s (default: illimitata, fino a fine SUMO)
#   --rt | --normal         Require SCHED_FIFO (fail if unavailable) oppure SCHED_OTHER (default: normal)
#   --dashboard | --no-dashboard   apre anche tools/dashboard in una finestra separata (default: no)
#   --scenario <nome>       default: test1_4
#   -y | --yes              non interattivo: usa i default per tutto il resto non specificato
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

# ----- default -----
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
        *) echo "[launch] opzione sconosciuta: $1" >&2; exit 1 ;;
    esac
    shift
done

# ----- rifiuta il fall-through silenzioso: senza terminale interattivo e
# senza argomenti, i default (GUI, durata illimitata) aprirebbero SUMO
# a tempo indeterminato senza che nessuno l'abbia chiesto esplicitamente. -----
if [[ $NONINTERACTIVE -eq 0 && $ARGS_GIVEN -eq 0 && ! -t 0 ]]; then
    echo "[launch] stdin non interattivo e nessun argomento: specifica --yes (o dei flag espliciti) per evitare un avvio ambiguo." >&2
    exit 1
fi

# ----- menu interattivo (solo se nessun argomento e stdin e' un terminale) -----
if [[ $NONINTERACTIVE -eq 0 && $ARGS_GIVEN -eq 0 && -t 0 ]]; then
    echo "=== Green_Light — avvio demo ==="
    read -rp "Interfaccia SUMO grafica? [S/n] " a
    [[ "$a" =~ ^[Nn] ]] && MODE_GUI=0 || MODE_GUI=1

    read -rp "Velocita': reale (misure valide) o accelerata (test rapidi)? [reale/accelerata] (reale) " a
    [[ "$a" =~ ^[Aa] ]] && TIME_SCALE=0.1 || TIME_SCALE=1.0

    read -rp "Durata simulata in secondi (invio = illimitata, fino a fine SUMO): " a
    [[ -n "$a" ]] && DURATION="$a"

    read -rp "Require SCHED_FIFO (fail if unavailable)? [s/N] " a
    [[ "$a" =~ ^[Ss] ]] && RT_MODE=1 || RT_MODE=0

    read -rp "Aprire anche la dashboard RT in una finestra separata? [s/N] " a
    [[ "$a" =~ ^[Ss] ]] && WANT_DASHBOARD=1 || WANT_DASHBOARD=0
    echo
fi

# ----- build controllore se manca o e' vecchio -----
echo "[launch] verifica build del controllore..."
make -C "$ROOT/controller" >/dev/null
echo "[launch] controllore pronto: $ROOT/controller/build/greenlight_rt"

# ----- build + avvio dashboard (best-effort: non blocca la demo se manca) -----
if [[ $WANT_DASHBOARD -eq 1 ]]; then
    if make -C "$ROOT/tools" >/dev/null 2>&1; then
        DASH_BIN="$ROOT/tools/build/dashboard"
        if [[ "$(uname)" == "Darwin" ]]; then
            "$DASH_BIN" >"${TMPDIR:-/tmp}/greenlight-dashboard.log" 2>&1 &
            echo "[launch] dashboard running in background; output in ${TMPDIR:-/tmp}/greenlight-dashboard.log"
        else
            echo "[launch] apri manualmente una seconda finestra ed esegui: $DASH_BIN"
        fi
    else
        echo "[launch] WARN: build della dashboard fallita o non ancora implementata, proseguo senza." >&2
    fi
fi

# ----- assembla argomenti del controllore -----
CTRL_ARGS=(--time-scale "$TIME_SCALE")
[[ "$DURATION" != "0" ]] && CTRL_ARGS+=(--sim-end "$DURATION")
export GUI=$MODE_GUI
unset CONTROLLER_ARGS
if [[ $RT_MODE -eq 1 ]]; then
    CTRL_ARGS+=(--require-fifo)
    echo "[launch] FIFO policy is required; use existing Linux CAP_SYS_NICE permissions."
fi
exec "$HERE/run_demo.sh" "$SCENARIO" "${CTRL_ARGS[@]}"
