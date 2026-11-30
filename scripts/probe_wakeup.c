/* Isolated Linux wake-up probe: no SUMO, TraCI, or controller locks.
 * Usage: cc -O2 -std=c11 -Wall -Wextra -o probe_wakeup probe_wakeup.c
 *        setcap cap_sys_nice+ep ./probe_wakeup
 *        ./probe_wakeup [samples] [period_ms] [cpu]
 * Output: one CSV row per absolute CLOCK_MONOTONIC wake-up. */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
        (argc > 3 && cpu >= CPU_SETSIZE)) {
        fprintf(stderr, "usage: %s [samples] [period_ms] [cpu>=0]\n", argv[0]);
        return 2;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET((int)cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set)) {
        perror("sched_setaffinity");
        return 1;
    }
    struct sched_param param = { .sched_priority = 94 };
    if (sched_setscheduler(0, SCHED_FIFO, &param)) {
        perror("sched_setscheduler");
        return 1;
    }
    fprintf(stderr, "policy=%d priority=%d cpu=%ld period_ms=%ld samples=%ld\n",
            sched_getscheduler(0), param.sched_priority, cpu, period_ms, samples);
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) {
        perror("clock_gettime");
        return 1;
    }
    uint64_t period_ns = (uint64_t)period_ms * UINT64_C(1000000);
    uint64_t target_ns = to_ns(now);
    puts("sample,target_ns,woke_ns,lateness_ns");
    for (long i = 0; i < samples; i++) {
        target_ns += period_ns;
        struct timespec target = from_ns(target_ns);
        int rc;
        do {
            rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, NULL);
        } while (rc == EINTR);
        if (rc) {
            fprintf(stderr, "clock_nanosleep: %s\n", strerror(rc));
            return 1;
        }
        if (clock_gettime(CLOCK_MONOTONIC, &now)) {
            perror("clock_gettime");
            return 1;
        }
        uint64_t woke_ns = to_ns(now);
        printf("%ld,%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n", i,
               target_ns, woke_ns, woke_ns > target_ns ? woke_ns - target_ns : 0);
        /* Keep the same nominal releases to expose late and missed wake-ups. */
    }
    return 0;
}
