/*
 * logbuf.c — implementation, see logbuf.h.
 */

#include "logbuf.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* Capacity: sized for a one-hour run at full speed — gateway and emergency
 * handler at 50 ms produce 72000 jobs each, the planner at 500 ms another 7200,
 * so roughly 150k per hour — with wide margin for longer runs or an accelerated
 * time scale during testing. */
#define GL_LOGBUF_CAPACITY  400000

typedef struct {
    char     task_name[24];
    unsigned long job_seq;
    uint64_t release_ns;
    uint64_t start_ns;
    uint64_t end_ns;
    int      miss;
} gl_job_record_t;

static gl_job_record_t G_buf[GL_LOGBUF_CAPACITY];
static _Atomic size_t  G_count = 0;
static _Atomic int     G_warned_full = 0;

void gl_logbuf_push(const char *task_name, unsigned long job_seq,
                    uint64_t release_ns, uint64_t start_ns, uint64_t end_ns,
                    int miss)
{
    size_t idx = atomic_fetch_add(&G_count, 1);
    if (idx >= GL_LOGBUF_CAPACITY) {
        if (!atomic_exchange(&G_warned_full, 1))
            fprintf(stderr, "[logbuf] WARN: job buffer full (%d records), "
                            "later jobs will not be logged.\n",
                    GL_LOGBUF_CAPACITY);
        return;
    }
    gl_job_record_t *r = &G_buf[idx];
    snprintf(r->task_name, sizeof r->task_name, "%s", task_name);
    r->job_seq     = job_seq;
    r->release_ns  = release_ns;
    r->start_ns    = start_ns;
    r->end_ns      = end_ns;
    r->miss        = miss;
}

/* mkdir of the directory immediately containing 'path'. Not recursive: enough
 * for the "logs/file.csv" convention this is used with. */
static void ensure_parent_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) return;
    char dir[512];
    size_t len = (size_t)(slash - path);
    if (len >= sizeof dir) return;
    memcpy(dir, path, len);
    dir[len] = '\0';
    mkdir(dir, 0755);   /* ignore the error if it already exists */
}

int gl_logbuf_flush_csv(const char *path)
{
    ensure_parent_dir(path);

    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "[logbuf] ERROR: cannot open '%s'\n", path);
        return -1;
    }

    fprintf(f, "task,job_seq,release_ns,start_ns,end_ns,response_ns,miss\n");

    size_t n = atomic_load(&G_count);
    if (n > GL_LOGBUF_CAPACITY) n = GL_LOGBUF_CAPACITY;
    for (size_t i = 0; i < n; ++i) {
        const gl_job_record_t *r = &G_buf[i];
        fprintf(f, "%s,%lu,%llu,%llu,%llu,%llu,%d\n",
                r->task_name, r->job_seq,
                (unsigned long long)r->release_ns,
                (unsigned long long)r->start_ns,
                (unsigned long long)r->end_ns,
                (unsigned long long)(r->end_ns - r->release_ns),
                r->miss);
    }

    fclose(f);
    fprintf(stderr, "[logbuf] wrote %zu job records to '%s'\n", n, path);
    return 0;
}
