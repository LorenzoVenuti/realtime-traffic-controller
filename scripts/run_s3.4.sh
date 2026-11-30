#!/usr/bin/env bash
# run_s3.4.sh — Run S3.4: observed task timing on Linux with SCHED_FIFO.
#
# Da eseguire SULLA VM LINUX (greenlight-vm), non su macOS.
# Fa una run headless a velocita' reale (time-scale 1.0) per una durata
# simulata configurabile (default 1800 s = 30 min simulati) e raccoglie i
# CSV di job/eventi in una cartella datata dentro docs/logs/, insieme allo
# stderr del controllore (riepilogo deadline-miss + log emergenza).
#
# Perche' e' una run "vera":
#   - time-scale 1.0            -> periodi RT nominali, misure valide
#   - sumo headless             -> nessun costo di rendering a falsare i tempi
#   - SCHED_FIFO via setcap     -> scheduling real-time senza girare da root
#                                  (SUMO non deve girare da root)
#
# Scenario: usa di default la domanda di traffico SOSTENUTO
# (incrocio_test1.wcet.sumocfg, flussi continui) invece dei 50 veicoli una
# tantum: rete carica per tutti i 30 min -> latenze del gateway campionate a
# regime, non solo nella finestra iniziale. Per usare lo scenario standard:
#   WCET_CFG=incrocio_test1.sumocfg ./scripts/run_s3.4.sh
#
# Uso:
#   ./scripts/run_s3.4.sh                # 1800 s simulati (default), traffico sostenuto
#   ./scripts/run_s3.4.sh 3600           # 1 h simulata
#   SIM_END=1800 ./scripts/run_s3.4.sh
#
# Suggerito per non dipendere dalla sessione SSH (la run dura ~1 h reale):
#   nohup ./scripts/run_s3.4.sh 1800 >/tmp/s3.4.out 2>&1 &
#   tail -f /tmp/s3.4.out
#
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

SIM_END="${1:-${SIM_END:-1800}}"
SCENARIO="${SCENARIO:-test1_4}"
WCET_CFG="${WCET_CFG:-incrocio_test1.wcet.sumocfg}"
CTRL_BIN="$ROOT/controller/build/greenlight_rt"

# ----- cartella di output datata -----
STAMP="$(date +%Y-%m-%d_%H%M%S)"
HOSTTAG="$(hostname -s 2>/dev/null || echo linux)"
LOG_DIR="$ROOT/docs/logs/s3.4_${HOSTTAG}_${STAMP}"
mkdir -p "$LOG_DIR"

echo "=== S3.4 — observed timing run (Linux, SCHED_FIFO) ==="
echo "  scenario   : $SCENARIO ($WCET_CFG)"
echo "  sim-end    : ${SIM_END}s simulati (time-scale 1.0)"
echo "  output dir : $LOG_DIR"
echo

# ----- verifica che la configurazione scelta esista -----
if [[ ! -f "$ROOT/scenarios/$SCENARIO/$WCET_CFG" ]]; then
    echo "[s3.4] ERRORE: config '$WCET_CFG' non trovata in scenarios/$SCENARIO" >&2
    exit 1
fi

# ----- 0) sanity: siamo su Linux? -----
if [[ "$(uname)" != "Linux" ]]; then
    echo "[s3.4] ATTENZIONE: questo non e' Linux ($(uname)). La run RT va fatta sulla VM." >&2
    echo "[s3.4] interrompo per evitare misure non valide." >&2
    exit 1
fi

# ----- 1) build -----
echo "[s3.4] build del controllore..."
make -C "$ROOT/controller" -B >/dev/null
echo "[s3.4] binario: $CTRL_BIN"

# ----- 2) optional, explicitly authorized file capability setup -----
# Default: do not change privileges. Strict runtime policy checks will fail if
# the target has no FIFO permission. Opt in only after authorizing this setup.
if [[ "${GL_ALLOW_SETCAP:-0}" == "1" ]]; then
    command -v setcap >/dev/null || { echo "setcap is unavailable" >&2; exit 1; }
    sudo -n setcap cap_sys_nice+ep "$CTRL_BIN"
fi

# ----- 3) metadati della run (per riproducibilita' nella relazione) -----
{
    echo "run         : S3.4 observed task timing (not a WCET proof)"
    echo "date        : $STAMP"
    # Volutamente NON registrati: hostname e utente. Per riprodurre o scartare
    # una misura serve la toolchain e la forma della macchina, non chi l'ha
    # lanciata — e un dato che non si raccoglie non va poi ripulito prima di
    # pubblicare. (Allineato a run_measurement.sh del repo pubblico.)
    echo "kernel      : $(uname -srm)"
    echo "cpus        : $(nproc 2>/dev/null || echo n/a)"
    echo "gcc         : $(gcc --version 2>/dev/null | head -1)"
    echo "sumo        : $(sumo --version 2>/dev/null | head -1 || echo n/a)"
    echo "scenario    : $SCENARIO"
    echo "sumocfg     : $WCET_CFG"
    echo "sim_end_s   : $SIM_END"
    echo "time_scale  : 1.0"
    echo "binary_caps : $(getcap "$CTRL_BIN" 2>/dev/null | sed 's|^.*/||' || echo none)"
    echo "binary_sha256: $(sha256sum "$CTRL_BIN" | awk '{print $1}')"
    echo "affinity_cpu: $(awk '/^#define GL_RT_AFFINITY_CPU/{print $3}' "$ROOT/controller/include/common.h")"
    echo "job_wall_clock : CLOCK_MONOTONIC"
    echo "job_cpu_clock  : CLOCK_THREAD_CPUTIME_ID"
    echo "simstep_clock  : CLOCK_MONOTONIC"
    echo "jobs_csv_extra : cpu_ns,simstep_roundtrip_ns,resynced_releases,snapshot_age_ns,body_end_ns,instrumentation_ns,sample_age_ns"
    echo "gateway_steps_csv : per-step TraCI call categories"
    echo "commands_csv      : enqueue, dequeue, TraCI result, state readback"
    echo "emergency_origin  : first handler observation of approach-zone entry"
    echo "traci_command_send: one write for length prefix and command body"
} > "$LOG_DIR/run_meta.txt"
(cd "$ROOT" && sha256sum controller/src/*.c controller/include/*.h common/*.h scripts/*.sh) > "$LOG_DIR/source_hashes.txt"
echo "[s3.4] metadati in $LOG_DIR/run_meta.txt"

# ----- 4) avvio: SUMO headless + controller, via run_demo.sh -----
# Passiamo --log-dir assoluto cosi' i CSV finiscono nella cartella datata,
# non nella cartella dello scenario.
export GUI=0
export CFG_OVERRIDE="$WCET_CFG"
unset CONTROLLER_ARGS


echo "[s3.4] avvio run (headless). Durata attesa ~$(awk "BEGIN{printf \"%.0f\", $SIM_END*1.9/60}") min reali su questa VM..."
echo

# stderr del controllore (deadline-miss + DETECT/preempt/CLEAR) in run.log
"$HERE/run_demo.sh" "$SCENARIO" --require-fifo --time-scale 1.0 --sim-end "$SIM_END" --log-dir "$LOG_DIR" 2>&1 | tee "$LOG_DIR/run.log"

"$HERE/summarize_timing.sh" "$LOG_DIR" | tee "$LOG_DIR/timing_summary.txt"

echo
echo "=== S3.4 completata ==="
echo "  CSV job    : $LOG_DIR/jobs.csv"
echo "  CSV eventi : $LOG_DIR/events.csv"
echo "  stderr     : $LOG_DIR/run.log"
echo "  metadati   : $LOG_DIR/run_meta.txt"
echo
echo "Riporta l'intera cartella sul Mac (rsync inverso) cosi' l'analisi puo' leggerla:"
echo "  rsync -av greenlight-vm:'$LOG_DIR' \"<Progetto>/docs/logs/\""
