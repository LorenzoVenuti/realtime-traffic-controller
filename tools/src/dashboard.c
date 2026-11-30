/*
 * dashboard.c — visualizzatore live dello stato dei task RT di
 * greenlight_rt.
 *
 * Processo separato e indipendente (non linkato al controllore): apre in
 * sola lettura la shared memory di telemetria e ridisegna una tabella
 * testuale ogni ~150 ms. E' osservabilita' pura — non scrive mai nella
 * shm, non introduce nessun lock, non puo' alterare il comportamento del
 * sistema misurato (ARCHITETTURA.md par. 11).
 *
 * Uso: ./dashboard   (si aggancia da solo appena greenlight_rt e' avviato;
 *                      se non lo e' ancora, aspetta e ritenta)
 */

#include "telemetry_shm.h"

#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define HISTORY_LEN     50
#define REFRESH_MS      150
#define WAIT_RETRY_MS   300

static volatile sig_atomic_t g_stop = 0;
static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(long ms)
{
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static const gl_telemetry_t *attach_shm(void)
{
    int fd;
    while ((fd = shm_open(GL_TELEMETRY_SHM_NAME, O_RDONLY, 0)) < 0) {
        printf("\r\x1b[2K[dashboard] in attesa che greenlight_rt sia avviato...");
        fflush(stdout);
        sleep_ms(WAIT_RETRY_MS);
        if (g_stop) exit(0);
    }
    void *p = mmap(NULL, sizeof(gl_telemetry_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);   /* il mapping resta valido dopo la chiusura del fd (POSIX) */
    if (p == MAP_FAILED) {
        fprintf(stderr, "\n[dashboard] mmap fallita.\n");
        exit(1);
    }
    printf("\r\x1b[2K[dashboard] agganciata alla telemetria.\n");
    return (const gl_telemetry_t *)p;
}

static char state_char(gl_task_state_t s)
{
    switch (s) {
    case GL_TASK_STATE_RUNNING:    return 'R';
    case GL_TASK_STATE_SLEEPING:   return '.';
    case GL_TASK_STATE_GW_CMDQ:    return 'C';
    case GL_TASK_STATE_GW_SIMSTEP: return 'S';
    case GL_TASK_STATE_STOPPED:    return 'X';
    default:                       return '?';
    }
}

static const char *state_color(gl_task_state_t s)
{
    switch (s) {
    case GL_TASK_STATE_RUNNING:    return "\x1b[32m";   /* verde */
    case GL_TASK_STATE_SLEEPING:   return "\x1b[90m";   /* grigio */
    case GL_TASK_STATE_GW_CMDQ:    return "\x1b[36m";   /* ciano */
    case GL_TASK_STATE_GW_SIMSTEP: return "\x1b[35m";   /* magenta */
    case GL_TASK_STATE_STOPPED:    return "\x1b[31m";   /* rosso */
    default:                       return "\x1b[37m";   /* bianco */
    }
}

static const char *state_name(gl_task_state_t s)
{
    switch (s) {
    case GL_TASK_STATE_RUNNING:    return "running";
    case GL_TASK_STATE_SLEEPING:   return "sleeping";
    case GL_TASK_STATE_GW_CMDQ:    return "GW: coda comandi";
    case GL_TASK_STATE_GW_SIMSTEP: return "GW: I/O TraCI";
    case GL_TASK_STATE_STOPPED:    return "stopped";
    default:                       return "init";
    }
}

static char g_history[GL_TELEMETRY_MAX_TASKS][HISTORY_LEN];
static int  g_hist_len[GL_TELEMETRY_MAX_TASKS];

static void push_history(int slot, char c)
{
    int hl = g_hist_len[slot];
    if (hl < HISTORY_LEN) {
        g_history[slot][hl] = c;
        g_hist_len[slot] = hl + 1;
    } else {
        memmove(g_history[slot], g_history[slot] + 1, HISTORY_LEN - 1);
        g_history[slot][HISTORY_LEN - 1] = c;
    }
}

int main(void)
{
    signal(SIGINT,  on_sigint);
    signal(SIGTERM, on_sigint);

    const gl_telemetry_t *shm = attach_shm();
    memset(g_history, 0, sizeof g_history);
    memset(g_hist_len, 0, sizeof g_hist_len);

    printf("\x1b[?25l");   /* nasconde il cursore */

    while (!g_stop) {
        uint32_t n = atomic_load(&shm->n_tasks);
        if (n > GL_TELEMETRY_MAX_TASKS) n = GL_TELEMETRY_MAX_TASKS;

        printf("\x1b[2J\x1b[H");
        printf("Green_Light — chi ha il controllo adesso (Ctrl+C per uscire)\n\n");
        printf("%-18s %5s %7s  %-20s %8s %8s %6s   %s\n",
               "TASK", "PRIO", "T(ms)", "STATO", "DA(ms)", "ATTIV.", "MISS",
               "ultime attivazioni ->");
        printf("---------------------------------------------------------------------------------------------\n");

        uint64_t t_now = now_ns();

        for (uint32_t i = 0; i < n; ++i) {
            const gl_telemetry_slot_t *s = &shm->tasks[i];
            if (!atomic_load(&s->valid)) continue;

            gl_task_state_t state = (gl_task_state_t)atomic_load(&s->state);
            uint64_t        since = atomic_load(&s->state_since_ns);
            uint64_t        act   = atomic_load(&s->activations);
            uint64_t        miss  = atomic_load(&s->deadline_misses);
            double          age_ms = (double)(t_now - since) / 1.0e6;

            push_history((int)i, state_char(state));

            printf("%-18s %5d %7ld  %s%-20s\x1b[0m %8.0f %8llu %6llu   %.*s\n",
                   s->name, s->prio, s->period_ns / 1000000L,
                   state_color(state), state_name(state), age_ms,
                   (unsigned long long)act, (unsigned long long)miss,
                   g_hist_len[i], g_history[i]);
        }

        printf("\nLegenda timeline: R=running  .=sleeping  C=gateway/coda comandi  "
               "S=gateway/I-O TraCI  X=stopped\n");
        fflush(stdout);
        sleep_ms(REFRESH_MS);
    }

    printf("\x1b[?25h\n[dashboard] uscita.\n");
    return 0;
}
