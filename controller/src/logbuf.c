/*
 * logbuf.c — implementazione (vedi logbuf.h).
 */

#include "logbuf.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* Capacita': dimensionata per una run di ~1h a piena velocita' (gateway +
 * emergency a 50ms = 72000 job/h ciascuno, planner a 500ms = 7200/h;
 * totale ~150k/h) con ampio margine per run piu' lunghe o time-scale
 * accelerato in fase di test. */
#define GL_LOGBUF_CAPACITY  400000

typedef struct {
    char     task_name[24];
    unsigned long job_seq;
    uint64_t release_ns;
    uint64_t start_ns;
    uint64_t end_ns;
    uint64_t body_end_ns;
    int      miss;
    uint64_t cpu_ns;
    uint64_t simstep_roundtrip_ns;
    uint64_t resynced_releases;
    uint64_t snapshot_age_ns;
    uint64_t sample_age_ns;
    uint64_t cancelled_releases;
    uint64_t sleep_enter_ns, previous_end_ns, period_ns, deadline_ns;
} gl_job_record_t;

static gl_job_record_t G_buf[GL_LOGBUF_CAPACITY];
static _Atomic size_t  G_count = 0;


size_t gl_logbuf_push(const char *task_name, unsigned long job_seq,
                    uint64_t release_ns, uint64_t start_ns, uint64_t end_ns,
                    int miss, uint64_t cpu_ns, uint64_t simstep_roundtrip_ns,
                    uint64_t resynced_releases, uint64_t snapshot_age_ns)
{
    size_t idx = atomic_fetch_add(&G_count, 1);
    if (idx >= GL_LOGBUF_CAPACITY) return SIZE_MAX;
    gl_job_record_t *r = &G_buf[idx];
    size_t length = strnlen(task_name,sizeof r->task_name-1);
    memcpy(r->task_name,task_name,length);
    r->task_name[length] = '\0';
    r->job_seq     = job_seq;
    r->release_ns  = release_ns;
    r->start_ns    = start_ns;
    r->end_ns      = end_ns;
    r->body_end_ns = end_ns;
    r->miss        = miss;
    r->cpu_ns      = cpu_ns;
    r->simstep_roundtrip_ns = simstep_roundtrip_ns;
    r->resynced_releases = resynced_releases;
    r->snapshot_age_ns = snapshot_age_ns;
    r->sample_age_ns = UINT64_MAX;
    return idx;
}

void gl_logbuf_complete(size_t index, uint64_t end_ns, int miss, uint64_t cpu_ns,
                        uint64_t resynced_releases, uint64_t sample_age_ns, uint64_t cancelled_releases)
{
    if (index == SIZE_MAX) return;
    G_buf[index].end_ns = end_ns;
    G_buf[index].miss = miss;
    G_buf[index].cpu_ns = cpu_ns;
    G_buf[index].resynced_releases = resynced_releases;
    G_buf[index].sample_age_ns = sample_age_ns;
    G_buf[index].cancelled_releases = cancelled_releases;
}

void gl_logbuf_activation(size_t index, uint64_t sleep_enter_ns,
                          uint64_t previous_end_ns, uint64_t period_ns,
                          uint64_t deadline_ns)
{
    if (index == SIZE_MAX) return;
    G_buf[index].sleep_enter_ns = sleep_enter_ns;
    G_buf[index].previous_end_ns = previous_end_ns;
    G_buf[index].period_ns = period_ns;
    G_buf[index].deadline_ns = deadline_ns;
}

/* mkdir della sola directory immediatamente contenente 'path' (non
 * ricorsivo: sufficiente per la convenzione "logs/nomefile.csv"). */
static void ensure_parent_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) return;
    char dir[512];
    size_t len = (size_t)(slash - path);
    if (len >= sizeof dir) return;
    memcpy(dir, path, len);
    dir[len] = '\0';
    mkdir(dir, 0755);   /* ignora l'errore se esiste gia' */
}

int gl_logbuf_flush_csv(const char *path)
{
    ensure_parent_dir(path);

    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "[logbuf] ERROR: impossibile aprire '%s'\n", path);
        return -1;
    }

    fprintf(f, "task,job_seq,release_ns,start_ns,end_ns,response_ns,miss,cpu_ns,simstep_roundtrip_ns,resynced_releases,snapshot_age_ns,body_end_ns,instrumentation_ns,sample_age_ns,cancelled_releases,sleep_enter_ns,previous_end_ns,period_ns,deadline_ns\n");

    size_t n = atomic_load(&G_count);
    if (n > GL_LOGBUF_CAPACITY) n = GL_LOGBUF_CAPACITY;
    for (size_t i = 0; i < n; ++i) {
        const gl_job_record_t *r = &G_buf[i];
        fprintf(f, "%s,%lu,%llu,%llu,%llu,%llu,%d,%llu,%llu,%llu,",
                r->task_name, r->job_seq,
                (unsigned long long)r->release_ns,
                (unsigned long long)r->start_ns,
                (unsigned long long)r->end_ns,
                (unsigned long long)(r->end_ns - r->release_ns),
                r->miss,
                (unsigned long long)r->cpu_ns,
                (unsigned long long)r->simstep_roundtrip_ns,
                (unsigned long long)r->resynced_releases);
        if (r->snapshot_age_ns != UINT64_MAX)
            fprintf(f, "%llu", (unsigned long long)r->snapshot_age_ns);
        fprintf(f, ",%llu,%llu,", (unsigned long long)r->body_end_ns,
                (unsigned long long)(r->end_ns - r->body_end_ns));
        if (r->sample_age_ns != UINT64_MAX) fprintf(f, "%llu", (unsigned long long)r->sample_age_ns);
        fprintf(f,",%llu,%llu,%llu,%llu,%llu\n",(unsigned long long)r->cancelled_releases,
                (unsigned long long)r->sleep_enter_ns,
                (unsigned long long)r->previous_end_ns,
                (unsigned long long)r->period_ns,
                (unsigned long long)r->deadline_ns);
    }

    int io_error = ferror(f);
    if (fclose(f) != 0) io_error = 1;
    fprintf(stderr, "[logbuf] scritti %zu record job in '%s'\n", n, path);
    return io_error || atomic_load(&G_count) > GL_LOGBUF_CAPACITY ? -1 : 0;
}
