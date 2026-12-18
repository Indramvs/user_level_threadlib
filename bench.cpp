// Benchmarks for the thread library: switch cost, preemption overhead and
// fairness. The process is pinned to one core so it doesn't migrate between
// cores mid-run, and every number is the median of RUNS runs.

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <sched.h>
#include "thread.h"

#define RUNS 5
#define ID_LOCK 1

static double now_sec(void) {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static double median(double* v, int n) {
    std::sort(v, v + n);
    return v[n / 2];
}

// ---- switch cost: two threads yielding back and forth -------------------

static long yield_iters;

static void yielder(void) {
    for (long i = 0; i < yield_iters; i++)
        thread_yield();
}

static void yield_start(void) {
    thread_create(yielder);
    thread_create(yielder);
}

static void bench_yield(void) {
    yield_iters = 1000000;
    double r[RUNS];
    for (int k = 0; k < RUNS; k++) {
        double t0 = now_sec();
        thread_init(yield_start, 0);
        r[k] = (now_sec() - t0) * 1e9 / (2.0 * yield_iters);
    }
    printf("thread_yield: %.0f ns per yield\n", median(r, RUNS));
}

// ---- preemption overhead: same work with and without the timer ----------

#define WORKERS 4
static long work_iters;

static void cpu_worker(void) {
    volatile unsigned long x = 0;
    for (long i = 0; i < work_iters; i++)
        x += i;
}

static void work_start(void) {
    for (int i = 0; i < WORKERS; i++)
        thread_create(cpu_worker);
}

static void bench_overhead(void) {
    work_iters = 2500000000L;
    int slices[] = {0, 10000, 1000, 100, 20};
    const char* names[] = {"none", "10 ms", "1 ms", "100 us", "20 us"};
    double r[5][RUNS];

    // runs are interleaved across slices so drift hits every row the same
    for (int k = 0; k < RUNS; k++) {
        for (int s = 0; s < 5; s++) {
            double t0 = now_sec();
            thread_init(work_start, slices[s]);
            r[s][k] = now_sec() - t0;
        }
    }

    printf("\npreemption overhead, %d CPU-bound threads, same work\n", WORKERS);
    printf("  %-8s %9s %10s\n", "slice", "time (s)", "overhead");
    double base = median(r[0], RUNS);
    for (int s = 0; s < 5; s++) {
        double t = median(r[s], RUNS);
        printf("  %-8s %9.3f %9.1f%%\n", names[s], t, 100.0 * (t - base) / base);
    }
}

// ---- fairness: share of iterations over a fixed time --------------------

#define SPINNERS 4
static volatile long spin_count[SPINNERS];
static int next_index;
static double spin_deadline;

static void spinner(void) {
    thread_mutex_lock(ID_LOCK);
    int idx = next_index++;
    thread_mutex_unlock(ID_LOCK);
    while (now_sec() < spin_deadline)
        spin_count[idx]++;
}

static void spin_start(void) {
    for (int i = 0; i < SPINNERS; i++)
        thread_create(spinner);
}

static void bench_fairness(void) {
    int slices[] = {10000, 1000, 100};
    const char* names[] = {"10 ms", "1 ms", "100 us"};
    printf("\nfairness, %d threads spinning for 2 s, share of the CPU\n", SPINNERS);
    for (int s = 0; s < 3; s++) {
        for (int i = 0; i < SPINNERS; i++) spin_count[i] = 0;
        next_index = 0;
        spin_deadline = now_sec() + 2.0;
        thread_init(spin_start, slices[s]);
        double total = 0;
        for (int i = 0; i < SPINNERS; i++) total += spin_count[i];
        printf("  %-8s", names[s]);
        for (int i = 0; i < SPINNERS; i++)
            printf(" %6.2f%%", 100.0 * spin_count[i] / total);
        printf("\n");
    }
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);

    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(2, &one);
    sched_setaffinity(0, sizeof(one), &one);

    bench_yield();
    bench_overhead();
    bench_fairness();
    return 0;
}
