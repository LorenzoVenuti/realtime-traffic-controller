/*
 * eventlog.c — implementazione (vedi eventlog.h).
 */

#include "eventlog.h"
#include "tl_config.h"

#include <stdarg.h>
#include <stdbool.h>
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
    bool numeric;
    gl_emergency_event_t kind;
    int target;
    unsigned long long command;
    char vehicle[128];
    char road[128];
    double distance;
} gl_event_record_t;

static gl_event_record_t G_buf[GL_EVENTLOG_CAPACITY];
static _Atomic size_t    G_count = 0;


static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void gl_eventlog_push(double sim_time_s, const char *fmt, ...)
{
    size_t idx = atomic_fetch_add(&G_count, 1);
    if (idx >= GL_EVENTLOG_CAPACITY) return;
    gl_event_record_t *r = &G_buf[idx];
    r->wall_ns    = now_ns();
    r->sim_time_s = sim_time_s;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->text, sizeof r->text, fmt, ap);
    va_end(ap);
}

/* Fixed-size record only. String formatting happens after all threads join. */
void gl_eventlog_emergency(double sim_time, gl_emergency_event_t kind,
                          int target, unsigned long long command,
                          const char *vehicle, const char *road, double distance)
{
    size_t index = atomic_fetch_add(&G_count,1);
    if (index >= GL_EVENTLOG_CAPACITY) return;
    gl_event_record_t *record = &G_buf[index];
    record->wall_ns = now_ns(); record->sim_time_s = sim_time;
    record->numeric = true; record->kind = kind; record->target = target;
    record->command = command; record->distance = distance;
    size_t length = strnlen(vehicle,sizeof record->vehicle-1);
    memcpy(record->vehicle,vehicle,length);
    length = strnlen(road,sizeof record->road-1);
    memcpy(record->road,road,length);
}

static void format_emergency(const gl_event_record_t *record, char *text, size_t size)
{
    const char *target = record->target >= 0 && record->target < GL_NUM_INTERSECTIONS
                       ? GL_TL_IDS[record->target] : "unknown";
    switch(record->kind) {
    case GL_EV_DETECT: snprintf(text,size,"DETECT vehicle=%s road=%s",record->vehicle,record->road); break;
    case GL_EV_CLEAR: snprintf(text,size,"CLEAR last_vehicle=%s",record->vehicle); break;
    case GL_EV_ZONE: snprintf(text,size,"ZONE_ENTER vehicle=%s road=%s tl=%s dist=%.1fm",record->vehicle,record->road,target,record->distance); break;
    case GL_EV_PREEMPT: snprintf(text,size,"preempt %s->%s dist=%.1fm cmd=%llu",target,GL_PROG_EMERGENCY,record->distance,record->command); break;
    case GL_EV_RESTORE: snprintf(text,size,"restore %s->%s cmd=%llu",target,GL_PROG_STATIC,record->command); break;
    }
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
        fprintf(stderr, "[eventlog] ERROR: impossibile aprire '%s'\n", path);
        return -1;
    }

    fprintf(f, "wall_ns,sim_time_s,event\n");

    size_t n = atomic_load(&G_count);
    if (n > GL_EVENTLOG_CAPACITY) n = GL_EVENTLOG_CAPACITY;
    for (size_t i = 0; i < n; ++i) {
        const gl_event_record_t *r = &G_buf[i];
        char formatted[512];
        if (r->numeric) format_emergency(r,formatted,sizeof formatted);
        fprintf(f, "%llu,%.3f,\"%s\"\n",
                (unsigned long long)r->wall_ns, r->sim_time_s, r->numeric ? formatted : r->text);
    }

    int io_error = ferror(f);
    if (fclose(f) != 0) io_error = 1;
    fprintf(stderr, "[eventlog] scritti %zu record eventi in '%s'\n", n, path);
    return io_error || atomic_load(&G_count) > GL_EVENTLOG_CAPACITY ? -1 : 0;
}
