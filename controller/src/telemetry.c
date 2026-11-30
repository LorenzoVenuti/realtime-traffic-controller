/*
 * telemetry.c — produttore della telemetria RT (shared memory POSIX).
 *
 * Ogni funzione scrive con store atomici su uno slot di cui il chiamante
 * e' l'unico proprietario: non serve nessun lock (ARCHITETTURA.md par.
 * 11). Se l'inizializzazione fallisce, il controllore continua a
 * funzionare normalmente: la telemetria e' solo osservabilita' esterna,
 * mai un requisito per la correttezza RT.
 */

#include "telemetry.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static gl_telemetry_t *G_shm = NULL;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

int gl_telemetry_init(void)
{
    /* Pulisce un eventuale segmento stantio lasciato da una run precedente
     * terminata senza gl_telemetry_close() (es. kill -9, crash). */
    shm_unlink(GL_TELEMETRY_SHM_NAME);

    int fd = shm_open(GL_TELEMETRY_SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (fd < 0) {
        fprintf(stderr, "[telemetry] WARN: shm_open fallita, dashboard disattivata: %s\n",
                strerror(errno));
        return -1;
    }
    if (ftruncate(fd, (off_t)sizeof(gl_telemetry_t)) != 0) {
        fprintf(stderr, "[telemetry] WARN: ftruncate fallita: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    void *p = mmap(NULL, sizeof(gl_telemetry_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);   /* il mapping resta valido dopo la chiusura del fd (POSIX) */
    if (p == MAP_FAILED) {
        fprintf(stderr, "[telemetry] WARN: mmap fallita: %s\n", strerror(errno));
        return -1;
    }

    G_shm = (gl_telemetry_t *)p;
    memset(G_shm, 0, sizeof(*G_shm));
    fprintf(stderr, "[telemetry] shm '%s' pronta (%zu byte, max %d task)\n",
            GL_TELEMETRY_SHM_NAME, sizeof(gl_telemetry_t), GL_TELEMETRY_MAX_TASKS);
    return 0;
}

int gl_telemetry_register(const char *name, int prio, long period_ns)
{
    if (!G_shm) return -1;

    uint32_t idx = atomic_fetch_add(&G_shm->n_tasks, 1);
    if (idx >= GL_TELEMETRY_MAX_TASKS) {
        fprintf(stderr, "[telemetry] WARN: slot esauriti (max %d), '%s' non tracciato\n",
                GL_TELEMETRY_MAX_TASKS, name);
        return -1;
    }

    gl_telemetry_slot_t *s = &G_shm->tasks[idx];
    snprintf(s->name, sizeof s->name, "%s", name);
    s->prio      = prio;
    s->period_ns = period_ns;
    atomic_store(&s->state, (uint32_t)GL_TASK_STATE_INIT);
    atomic_store(&s->state_since_ns, now_ns());
    atomic_store(&s->activations, 0);
    atomic_store(&s->deadline_misses, 0);
    atomic_store(&s->valid, true);
    return (int)idx;
}

void gl_telemetry_set_state(int slot, gl_task_state_t state)
{
    if (slot < 0 || !G_shm) return;
    gl_telemetry_slot_t *s = &G_shm->tasks[slot];
    atomic_store(&s->state, (uint32_t)state);
    atomic_store(&s->state_since_ns, now_ns());
}

void gl_telemetry_bump_activation(int slot)
{
    if (slot < 0 || !G_shm) return;
    atomic_fetch_add(&G_shm->tasks[slot].activations, 1);
}

void gl_telemetry_bump_deadline_miss(int slot)
{
    if (slot < 0 || !G_shm) return;
    atomic_fetch_add(&G_shm->tasks[slot].deadline_misses, 1);
}

void gl_telemetry_close(void)
{
    if (!G_shm) return;
    uint32_t n = atomic_load(&G_shm->n_tasks);
    if (n > GL_TELEMETRY_MAX_TASKS) n = GL_TELEMETRY_MAX_TASKS;
    for (uint32_t i = 0; i < n; ++i)
        atomic_store(&G_shm->tasks[i].state, (uint32_t)GL_TASK_STATE_STOPPED);

    munmap(G_shm, sizeof(gl_telemetry_t));
    G_shm = NULL;
    shm_unlink(GL_TELEMETRY_SHM_NAME);
}
