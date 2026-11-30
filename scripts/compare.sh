#!/usr/bin/env bash
# compare.sh — confronto quantitativo dei controllori semaforici (M5).
#
# Esegue lo STESSO scenario (stessa rete, stesse rotte, stesso seed) con
# tre strategie di controllo e misura le metriche lato SUMO via tripinfo:
#   1. static    — semaforo a tempo fisso ESPLICITO (30s verde / 3s giallo,
#                  tllogic_fixed30.add.xml), nessun controller/TraCI coinvolto
#   2. actuated  — controllo attuato nativo di SUMO
#   3. crt       — il nostro controllore real-time in C via TraCI
#
# Metriche (medie sui veicoli ARRIVATI entro END): tempo di attesa,
# timeLoss (ritardo rispetto al viaggio ideale), durata; piu' il numero
# di veicoli arrivati (throughput) e la latenza di reazione all'emergenza.
#
# Uso:
#   ./compare.sh [seed] [end_s]        # default: seed 42, end 600
#
# Nota sul baseline "static" (aggiornato 2026-07-24): usa
# tllogic_fixed30.add.xml, un ciclo fisso 30s verde/3s giallo scritto a
# mano (non il programma auto-generato da netconvert con durate opache,
# ne' tllogic_static.add.xml che e' pensato per essere pilotato dal
# controller). Nessun controller in questa run: il programma gira sul
# proprio orologio dall'inizio alla fine, esattamente come un semaforo
# "dumb" tradizionale — il punto di riferimento piu' semplice e piu'
# facile da spiegare per il confronto.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
SCEN="$ROOT/scenarios/test1_4"
CTRL="$ROOT/controller/build/greenlight_rt"

SEED="${1:-42}"
END="${2:-600}"
PORT="${TRACI_PORT:-8813}"
mkdir -p "$ROOT/results/compare_runs"
OUT="$(mktemp -d "$ROOT/results/compare_runs/seed_${SEED}_$(date +%Y%m%d_%H%M%S).XXXXXX")"
cp "$SCEN/detectors.add.xml" "$OUT/detectors.add.xml"

NOD="$SCEN/incrocio_test1.nod.xml"
EDG="$SCEN/incrocio_test1.edg.xml"
ROU="$SCEN/incrocio_test1.rou.xml"
NET_STATIC="$OUT/net_static.net.xml"
NET_ACTUATED="$OUT/net_actuated.net.xml"

# Nota: qui si USA il teleport di default di SUMO (300s), a differenza
# dello scenario RT (.sumocfg) che lo disabilita. Motivo: il confronto
# misura l'EFFICIENZA del controllo; con no-teleport un singolo deadlock
# di giunzione diventa permanente e domina la metrica, nascondendo la
# qualita' del controllo. Col teleport i veicoli bloccati oltre 300s
# vengono rimossi (e contano come forte timeLoss), rendendo la metrica
# confrontabile fra i tre controllori.
common_opts=(--route-files "$ROU" --seed "$SEED" --step-length 0.1
             --no-step-log true --end "$END"
             --duration-log.disable true)

echo "[compare] seed=$SEED end=${END}s  output in $OUT"

# ----- 0) genera le due reti (static / actuated) -----
echo "[compare] netconvert (static, actuated)..."
netconvert --node-files="$NOD" --edge-files="$EDG" \
           --output-file="$NET_STATIC" --tls.default-type=static >/dev/null 2>&1
netconvert --node-files="$NOD" --edge-files="$EDG" \
           --output-file="$NET_ACTUATED" --tls.default-type=actuated >/dev/null 2>&1

# ----- 1) static standalone (ciclo fisso 30s verde/3s giallo, no controller) -----
echo "[compare] run static (fixed 30s/3s, no RT)..."
sumo --net-file "$NET_STATIC" \
     --additional-files "$SCEN/tllogic_fixed30.add.xml" \
     --tripinfo-output "$OUT/trip_static.xml" \
     "${common_opts[@]}" >/dev/null 2>&1

# ----- 2) actuated standalone -----
echo "[compare] run actuated..."
sumo --net-file "$NET_ACTUATED" --tripinfo-output "$OUT/trip_actuated.xml" \
     "${common_opts[@]}" >/dev/null 2>&1

# ----- 3) C-RT via TraCI -----
echo "[compare] run C-RT (controllore + SUMO via TraCI)..."
make -C "$ROOT/controller" >/dev/null
sumo --net-file "$NET_STATIC" \
     --additional-files "$SCEN/tllogic_static.add.xml,$OUT/detectors.add.xml" \
     --tripinfo-output "$OUT/trip_crt.xml" \
     --remote-port "$PORT" --num-clients 1 \
     "${common_opts[@]}" >/dev/null 2>&1 &
SUMO_PID=$!
kill_sumo() { kill "$SUMO_PID" 2>/dev/null || true; wait "$SUMO_PID" 2>/dev/null || true; }
trap kill_sumo EXIT INT TERM
# Accelerated functional runs do not establish equivalent scheduling or RT bounds.
# time-scale 0.1: le decisioni del controllore dipendono dal tempo SIMULATO
# (min/max green, ETA), non dal wall-clock, quindi accelerare 10x non le
# cambia — ma rende la run di 600s simulati eseguibile in ~1 minuto.
"$CTRL" --traci-port "$PORT" --time-scale "${COMPARE_TIME_SCALE:-0.1}" --sim-end "$END" --log-dir "$OUT/crt_logs" \
        > "$OUT/crt_run.log" 2>&1
# Il controllore chiude TraCI (comando CLOSE): SUMO termina e scrive il
# tripinfo. Va atteso, NON killato subito, altrimenti il file resta vuoto.
# Polling con timeout (macOS non ha 'timeout').
for _ in $(seq 1 50); do
    kill -0 "$SUMO_PID" 2>/dev/null || break
    sleep 0.2
done
kill_sumo
trap - EXIT INT TERM

# ----- 4) aggregazione e tabella -----
echo
echo "[compare] === RISULTATI (medie sui veicoli arrivati entro ${END}s, seed $SEED) ==="
"$HERE/aggregate_tripinfo.sh" \
    "static:$OUT/trip_static.xml" \
    "actuated:$OUT/trip_actuated.xml" \
    "C-RT:$OUT/trip_crt.xml"

# ----- 5) latenza di reazione all'emergenza (dal log eventi del C-RT) -----
EV="$OUT/crt_logs/events.csv"
if [[ -f "$EV" ]]; then
    echo
    echo "[compare] === reazione emergenza (solo C-RT; static/actuated non la gestiscono) ==="
    awk -F, 'NR>1 { gsub(/"/,"",$3);
        if ($3 ~ /^DETECT/) det=$2;
        if ($3 ~ /^preempt incrocio1/ && det!="") {
            printf "  rilevazione a t=%.1fs, primo preempt a t=%.1fs -> latenza %.1fs (tempo simulato)\n", det, $2, $2-det; det="" }
    }' "$EV"
fi
