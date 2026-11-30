/*
 * snapshot.c — implementazione dello stato condiviso a copia.
 */

#include "snapshot.h"
#include "rt_task.h"

#include <pthread.h>
#include <string.h>
#include <time.h>

static pthread_mutex_t G_mu;
static gl_snapshot_t   G_snap;   /* .valid = false finche' non si pubblica */

int gl_snapshot_init(void)
{
    memset(&G_snap, 0, sizeof G_snap);
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i)
        G_snap.tl_phase[i] = -1;
    return gl_mutex_init_pi(&G_mu);
}

void gl_snapshot_publish(const gl_snapshot_t *s)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    pthread_mutex_lock(&G_mu);
    uint64_t next_seq = G_snap.seq + 1;
    G_snap = *s;
    G_snap.seq   = next_seq;
    G_snap.valid = s->valid;
    G_snap.publish_wall_ns = (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
    pthread_mutex_unlock(&G_mu);
}

void gl_snapshot_read(gl_snapshot_t *out)
{
    pthread_mutex_lock(&G_mu);
    *out = G_snap;
    pthread_mutex_unlock(&G_mu);
}

uint64_t gl_snapshot_age_ns(const gl_snapshot_t *s)
{
    if (!s->valid || s->publish_wall_ns == 0) return UINT64_MAX;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t now_ns = (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
    return now_ns >= s->publish_wall_ns ? now_ns - s->publish_wall_ns : 0;
}

uint64_t gl_snapshot_sample_age_ns(const gl_snapshot_t *s)
{
    if (!s->valid || !s->sample_wall_ns) return UINT64_MAX;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t current = (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
    return current >= s->sample_wall_ns ? current - s->sample_wall_ns : UINT64_MAX;
}
