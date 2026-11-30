#include <assert.h>
#include <pthread.h>
#include <time.h>
#include "snapshot.h"

int gl_mutex_init_pi(pthread_mutex_t *mutex) { return pthread_mutex_init(mutex, NULL); }

int main(void)
{
    assert(gl_snapshot_init() == 0);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t time_ns = (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
    gl_snapshot_t source = { .valid = true, .sample_wall_ns = time_ns - 600000000ULL };
    gl_snapshot_publish(&source);
    gl_snapshot_t copy;
    gl_snapshot_read(&copy);
    assert(copy.valid);
    assert(gl_snapshot_age_ns(&copy) < 100000000ULL);
    assert(gl_snapshot_sample_age_ns(&copy) >= 600000000ULL);
    source.valid = false;
    gl_snapshot_publish(&source);
    gl_snapshot_read(&copy);
    assert(!copy.valid);
    assert(gl_snapshot_sample_age_ns(&copy) == UINT64_MAX);
    return 0;
}
