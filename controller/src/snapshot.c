/*
 * snapshot.c — implementation of the copy-on-read shared state.
 */

#include "snapshot.h"
#include "rt_task.h"

#include <pthread.h>
#include <string.h>

static pthread_mutex_t G_mu;
static gl_snapshot_t   G_snap;   /* .valid stays false until the first publish */

int gl_snapshot_init(void)
{
    memset(&G_snap, 0, sizeof G_snap);
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i)
        G_snap.tl_phase[i] = -1;
    return gl_mutex_init_pi(&G_mu);
}

void gl_snapshot_publish(const gl_snapshot_t *s)
{
    pthread_mutex_lock(&G_mu);
    uint64_t next_seq = G_snap.seq + 1;
    G_snap = *s;
    G_snap.seq   = next_seq;
    G_snap.valid = true;
    pthread_mutex_unlock(&G_mu);
}

void gl_snapshot_read(gl_snapshot_t *out)
{
    pthread_mutex_lock(&G_mu);
    *out = G_snap;
    pthread_mutex_unlock(&G_mu);
}
