/*
 * eventlog.c — implementation, see eventlog.h.
 */

#include "eventlog.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define GL_EVENTLOG_CAPACITY  4096
#define GL_EVENTLOG_TEXT_LEN  96

typedef struct {
    uint64_t wall_ns;
    double   sim_time_s;
    char     text[GL_EVENTLOG_TEXT_LEN];
} gl_event_record_t;

static gl_event_record_t G_buf[GL_EVENTLOG_CAPACITY];
static _Atomic size_t    G_count = 0;
static _Atomic int       G_warned_full = 0;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void gl_eventlog_push(double sim_time_s, const char *fmt, ...)
{
    size_t idx = atomic_fetch_add(&G_count, 1);
    if (idx >= GL_EVENTLOG_CAPACITY) {
        if (!atomic_exchange(&G_warned_full, 1))
            fprintf(stderr, "[eventlog] WARN: event buffer full (%d records).\n",
                    GL_EVENTLOG_CAPACITY);
        return;
    }
    gl_event_record_t *r = &G_buf[idx];
    r->wall_ns    = now_ns();
    r->sim_time_s = sim_time_s;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->text, sizeof r->text, fmt, ap);
    va_end(ap);
}

static void ensure_parent_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) return;
    char dir[512];
    size_t len = (size_t)(slash - path);
    if (len >= sizeof dir) return;
    memcpy(dir, path, len);
    dir[len] = '\0';
    mkdir(dir, 0755);
}

int gl_eventlog_flush_csv(const char *path)
{
    ensure_parent_dir(path);

    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "[eventlog] ERROR: cannot open '%s'\n", path);
        return -1;
    }

    fprintf(f, "wall_ns,sim_time_s,event\n");

    size_t n = atomic_load(&G_count);
    if (n > GL_EVENTLOG_CAPACITY) n = GL_EVENTLOG_CAPACITY;
    for (size_t i = 0; i < n; ++i) {
        const gl_event_record_t *r = &G_buf[i];
        fprintf(f, "%llu,%.3f,\"%s\"\n",
                (unsigned long long)r->wall_ns, r->sim_time_s, r->text);
    }

    fclose(f);
    fprintf(stderr, "[eventlog] wrote %zu event records to '%s'\n", n, path);
    return 0;
}
