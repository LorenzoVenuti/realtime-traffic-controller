/* Isolated Linux wake-up probe: no SUMO, TraCI, or controller locks.
 * Usage: cc -O2 -std=c11 -Wall -Wextra -o probe_wakeup probe_wakeup.c
 *        setcap cap_sys_nice+ep ./probe_wakeup
 *        ./probe_wakeup [samples] [period_ms] [cpu]
 * Output is buffered and flushed only after restoring the original scheduler.
 * Memory locking is mandatory; failure produces no timing evidence. */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>

typedef struct {
    uint64_t target_ns, armed_ns, woke_ns;
} wake_sample_t;

static uint64_t to_ns(struct timespec t)
{
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static struct timespec from_ns(uint64_t ns)
{
    return (struct timespec){ .tv_sec = (time_t)(ns / UINT64_C(1000000000)),
                              .tv_nsec = (long)(ns % UINT64_C(1000000000)) };
}

static int parse_positive(const char *s, long *out)
{
    char *end = NULL;
    errno = 0;
    long value = strtol(s, &end, 10);
    if (errno || end == s || *end || value <= 0)
        return -1;
    *out = value;
    return 0;
}

int main(int argc, char **argv)
{
    long samples = 600, period_ms = 50, cpu = 0;
    if (argc > 4 || (argc > 1 && parse_positive(argv[1], &samples)) ||
        (argc > 2 && parse_positive(argv[2], &period_ms)) ||
        (argc > 3 && strcmp(argv[3], "0") != 0 && parse_positive(argv[3], &cpu)) ||
        cpu >= CPU_SETSIZE || samples > 1000000 || period_ms > 60000) {
        fprintf(stderr, "usage: %s [samples] [period_ms] [cpu>=0]\n", argv[0]);
        return 2;
    }
    size_t bytes = (size_t)samples * sizeof(wake_sample_t);
    wake_sample_t *records = calloc((size_t)samples, sizeof(*records));
    if (!records || mlock(records, bytes)) {
        perror("allocate/lock sample buffer");
        free(records);
        return 1;
    }
    /* Populate stack pages before the periodic loop as well. */
    volatile unsigned char stack_pages[65536];
    for (size_t offset = 0; offset < sizeof stack_pages; offset += 4096)
        stack_pages[offset] = 0;
    cpu_set_t set, original_set;
    struct sched_param original_param;
    int original_policy = sched_getscheduler(0);
    if (original_policy < 0 || sched_getparam(0, &original_param) ||
        sched_getaffinity(0, sizeof(original_set), &original_set)) {
        perror("read original scheduling");
        munlock(records, bytes); free(records);
        return 1;
    }
    CPU_ZERO(&set);
    CPU_SET((int)cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set)) {
        perror("sched_setaffinity");
        munlock(records, bytes); free(records);
        return 1;
    }
    struct sched_param param = { .sched_priority = 94 };
    if (sched_setscheduler(0, SCHED_FIFO, &param)) {
        perror("sched_setscheduler");
        (void)sched_setaffinity(0, sizeof(original_set), &original_set);
        munlock(records, bytes); free(records);
        return 1;
    }
    struct sched_param actual;
    cpu_set_t actual_set;
    if (sched_getscheduler(0) != SCHED_FIFO || sched_getparam(0, &actual) ||
        actual.sched_priority != 94 ||
        sched_getaffinity(0, sizeof(actual_set), &actual_set) ||
        CPU_COUNT(&actual_set) != 1 || !CPU_ISSET((int)cpu, &actual_set)) {
        fprintf(stderr, "scheduler/affinity readback failed\n");
        (void)sched_setscheduler(0, original_policy, &original_param);
        munlock(records, bytes); free(records);
        return 1;
    }
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) {
        perror("clock_gettime");
        (void)sched_setscheduler(0, original_policy, &original_param);
        munlock(records, bytes); free(records);
        return 1;
    }
    uint64_t period_ns = (uint64_t)period_ms * UINT64_C(1000000);
    uint64_t target_ns = to_ns(now);
    long collected = 0;
    int failure = 0;
    for (long i = 0; i < samples; i++) {
        target_ns += period_ns;
        struct timespec target = from_ns(target_ns);
        if (clock_gettime(CLOCK_MONOTONIC, &now)) { failure = errno; break; }
        records[i].armed_ns = to_ns(now);
        int rc;
        do {
            rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, NULL);
        } while (rc == EINTR);
        if (rc) {
            failure = rc;
            break;
        }
        if (clock_gettime(CLOCK_MONOTONIC, &now)) {
            failure = errno;
            break;
        }
        uint64_t woke_ns = to_ns(now);
        records[i].target_ns = target_ns;
        records[i].woke_ns = woke_ns;
        collected++;
        /* Keep the same nominal releases to expose late and missed wake-ups. */
    }
    if (sched_setscheduler(0, original_policy, &original_param) ||
        sched_setaffinity(0, sizeof(original_set), &original_set)) {
        perror("restore scheduling");
        munlock(records, bytes); free(records);
        return 1;
    }
    fprintf(stderr, "policy=%d priority=%d cpu=%ld period_ms=%ld samples=%ld collected=%ld locked_bytes=%zu\n",
            SCHED_FIFO, actual.sched_priority, cpu, period_ms, samples, collected, bytes);
    if (failure) fprintf(stderr, "measurement failed: %s\n", strerror(failure));
    puts("sample,target_ns,woke_ns,lateness_ns,armed_ns");
    for (long i = 0; i < collected; ++i)
        printf("%ld,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n", i,
               records[i].target_ns, records[i].woke_ns,
               records[i].woke_ns > records[i].target_ns ? records[i].woke_ns-records[i].target_ns : 0,
               records[i].armed_ns);
    if (fflush(stdout) || ferror(stdout)) failure = EIO;
    munlock(records, bytes);
    free(records);
    return failure ? 1 : 0;
}
