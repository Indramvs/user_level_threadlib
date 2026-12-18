// Tests for the thread library. Threads don't print, they record results in
// globals and main checks them after thread_init returns.
// ./threadtest        full run
// ./threadtest quick  smaller sizes, for valgrind

#include <cstdio>
#include <cstring>
#include <ctime>
#include "thread.h"

static int failures = 0;
static bool quick = false;

#define CHECK(cond, ...) do {                     \
    if (cond) printf("  PASS  ");                 \
    else { printf("  FAIL  "); failures++; }      \
    printf(__VA_ARGS__);                          \
    printf("\n");                                 \
} while (0)

static double now_sec(void) {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// lock and cv ids used by the tests
enum { ID_LOCK = 1, BUF_LOCK = 2, FIFO_LOCK = 3, ERR_LOCK = 4, STRESS_LOCK = 5 };
enum { NOT_FULL = 1, NOT_EMPTY = 2, ERR_CV = 3, STRESS_CV = 4 };

// ---- yield as the only thread just returns ------------------------------

static int alone_yields = 0;

static void alone_worker(void) {
    for (int i = 0; i < 1000; i++) {
        thread_yield();
        alone_yields++;
    }
}

static void test_yield_alone(void) {
    alone_yields = 0;
    thread_init(alone_worker, 0);
    CHECK(alone_yields == 1000, "yield with nothing else to run returns (%d/1000)", alone_yields);
}

// ---- many short threads, all run and freed ------------------------------

static int tiny_ran = 0;

static void tiny_worker(void) {
    tiny_ran++;
}

static void spawner(void) {
    int n = quick ? 1000 : 10000;
    for (int i = 0; i < n; i++) {
        thread_create(tiny_worker);
        if (i % 64 == 0) thread_yield();
    }
}

static void test_many_threads(void) {
    tiny_ran = 0;
    int n = quick ? 1000 : 10000;
    thread_init(spawner, 0);
    CHECK(tiny_ran == n, "%d threads created, run and freed", tiny_ran);
}

// ---- preemption: spinning threads that never yield still share the CPU --

#define SPINNERS 4
static volatile long spin_count[SPINNERS];
static int next_index = 0;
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

static void run_spinners(int timeslice_us, double seconds) {
    memset((void*)spin_count, 0, sizeof(spin_count));
    next_index = 0;
    spin_deadline = now_sec() + seconds;
    thread_init(spin_start, timeslice_us);
}

static void test_preemption(void) {
    run_spinners(0, 0.2);
    int ran = 0;
    for (int i = 0; i < SPINNERS; i++) ran += spin_count[i] > 0;
    CHECK(ran == 1, "cooperative: only the first spinner runs (%d/%d ran)", ran, SPINNERS);

    run_spinners(1000, 0.3);
    long total = 0, lo = spin_count[0], hi = spin_count[0];
    ran = 0;
    for (int i = 0; i < SPINNERS; i++) {
        total += spin_count[i];
        ran += spin_count[i] > 0;
        if (spin_count[i] < lo) lo = spin_count[i];
        if (spin_count[i] > hi) hi = spin_count[i];
    }
    CHECK(ran == SPINNERS, "1 ms slice: all %d spinners ran without yielding", ran);
    CHECK(total > 0 && lo * 1.0 / total > 0.15,
          "1 ms slice: CPU share between %.1f%% and %.1f%% (ideal 25%%)",
          100.0 * lo / total, 100.0 * hi / total);
}

// ---- mutex: N threads x M increments give an exact count ----------------

#define INC_THREADS 8
static volatile long shared_count = 0;
static int inc_per_thread;
static bool use_lock;

// read, waste a little time, write back: wide window for a lost update
static void incrementer(void) {
    for (int i = 0; i < inc_per_thread; i++) {
        if (use_lock) thread_mutex_lock(ID_LOCK);
        long tmp = shared_count;
        for (volatile int k = 0; k < 20; k++) {}
        shared_count = tmp + 1;
        if (use_lock) thread_mutex_unlock(ID_LOCK);
    }
}

static void inc_start(void) {
    for (int i = 0; i < INC_THREADS; i++)
        thread_create(incrementer);
}

static long run_increments(bool lock) {
    use_lock = lock;
    shared_count = 0;
    thread_init(inc_start, 100);
    return shared_count;
}

static void test_mutex(void) {
    inc_per_thread = quick ? 2000 : 100000;
    long expect = (long)INC_THREADS * inc_per_thread;

    long got = run_increments(true);
    CHECK(got == expect, "mutex, 100 us slice: %ld/%ld increments", got, expect);

    got = run_increments(false);
    printf("  INFO  no mutex, 100 us slice: %ld/%ld increments (%ld lost)\n", got, expect, expect - got);
}

// ---- mutex waiters get the lock in FIFO order ---------------------------

static int arrive_log[4], acquire_log[4];
static int arrive_n = 0, acquire_n = 0;

static void fifo_waiter(void) {
    int me = arrive_n++;
    arrive_log[me] = me;
    thread_mutex_lock(FIFO_LOCK);
    acquire_log[acquire_n++] = me;
    thread_mutex_unlock(FIFO_LOCK);
}

static void fifo_holder(void) {
    thread_mutex_lock(FIFO_LOCK);
    for (int i = 0; i < 4; i++) thread_create(fifo_waiter);
    thread_yield();   // all four run and block on the lock in creation order
    thread_mutex_unlock(FIFO_LOCK);
}

static void test_mutex_fifo(void) {
    arrive_n = acquire_n = 0;
    thread_init(fifo_holder, 0);
    bool ok = acquire_n == 4;
    for (int i = 0; ok && i < 4; i++) ok = acquire_log[i] == arrive_log[i];
    CHECK(ok, "mutex waiters get the lock in the order they arrived");
}

// ---- error cases --------------------------------------------------------

static int err_unlock = 0, err_wait = 0;

static void error_worker(void) {
    err_unlock = thread_mutex_unlock(ERR_LOCK);
    err_wait = thread_cond_wait(ERR_LOCK, ERR_CV);
}

static void test_errors(void) {
    thread_init(error_worker, 0);
    CHECK(err_unlock == -1 && err_wait == -1, "unlock or cond_wait without holding the lock returns -1");
}

// ---- condition variables: bounded buffer --------------------------------

#define BUF_SIZE 4
#define PRODUCERS 3
#define CONSUMERS 3
static int buffer[BUF_SIZE];
static int buf_head = 0, buf_count = 0, consumed = 0;
static int items_per_producer;
static long produced_sum = 0, consumed_sum = 0;

static void producer(void) {
    for (int i = 1; i <= items_per_producer; i++) {
        thread_mutex_lock(BUF_LOCK);
        while (buf_count == BUF_SIZE)
            thread_cond_wait(BUF_LOCK, NOT_FULL);
        buffer[(buf_head + buf_count) % BUF_SIZE] = i;
        buf_count++;
        produced_sum += i;
        thread_cond_signal(NOT_EMPTY);
        thread_mutex_unlock(BUF_LOCK);
    }
}

static void consumer(void) {
    int total = PRODUCERS * items_per_producer;
    while (true) {
        thread_mutex_lock(BUF_LOCK);
        while (buf_count == 0 && consumed < total)
            thread_cond_wait(BUF_LOCK, NOT_EMPTY);
        if (consumed == total) {
            thread_mutex_unlock(BUF_LOCK);
            return;
        }
        consumed_sum += buffer[buf_head];
        buf_head = (buf_head + 1) % BUF_SIZE;
        buf_count--;
        consumed++;
        if (consumed == total)
            thread_cond_broadcast(NOT_EMPTY);   // let the other consumers out
        thread_cond_signal(NOT_FULL);
        thread_mutex_unlock(BUF_LOCK);
    }
}

static void buffer_start(void) {
    for (int i = 0; i < CONSUMERS; i++) thread_create(consumer);
    for (int i = 0; i < PRODUCERS; i++) thread_create(producer);
}

static void test_bounded_buffer(int timeslice_us) {
    items_per_producer = quick ? 2000 : 50000;
    buf_head = buf_count = consumed = 0;
    produced_sum = consumed_sum = 0;
    thread_init(buffer_start, timeslice_us);
    int total = PRODUCERS * items_per_producer;
    CHECK(consumed == total && consumed_sum == produced_sum,
          "bounded buffer, %d us slice: %d items, nothing lost or duplicated", timeslice_us, consumed);
}

// ---- stress: many threads, tiny time slice ------------------------------

#define STRESS_THREADS 64
static volatile long stress_count = 0;
static int stress_iters;
static int stress_arrived = 0;

static void stress_worker(void) {
    for (int i = 0; i < stress_iters; i++) {
        thread_mutex_lock(STRESS_LOCK);
        stress_count++;
        thread_mutex_unlock(STRESS_LOCK);
        if (i % 100 == 0) thread_yield();
    }
    // barrier: everyone waits until the last thread arrives
    thread_mutex_lock(STRESS_LOCK);
    stress_arrived++;
    if (stress_arrived == STRESS_THREADS)
        thread_cond_broadcast(STRESS_CV);
    while (stress_arrived < STRESS_THREADS)
        thread_cond_wait(STRESS_LOCK, STRESS_CV);
    thread_mutex_unlock(STRESS_LOCK);
}

static void stress_start(void) {
    for (int i = 0; i < STRESS_THREADS; i++) thread_create(stress_worker);
}

static void test_stress(void) {
    stress_iters = quick ? 500 : 20000;
    stress_count = 0;
    stress_arrived = 0;
    thread_init(stress_start, 20);
    long expect = (long)STRESS_THREADS * stress_iters;
    CHECK(stress_count == expect && stress_arrived == STRESS_THREADS,
          "stress, %d threads, 20 us slice: %ld/%ld increments, barrier passed",
          STRESS_THREADS, stress_count, expect);
}

int main(int argc, char** argv) {
    quick = argc > 1 && strcmp(argv[1], "quick") == 0;
    setvbuf(stdout, nullptr, _IONBF, 0);

    printf("scheduling\n");
    test_yield_alone();
    test_many_threads();
    test_preemption();

    printf("mutex\n");
    test_mutex();
    test_mutex_fifo();
    test_errors();

    printf("condition variables\n");
    test_bounded_buffer(0);
    test_bounded_buffer(100);
    test_bounded_buffer(20);
    test_stress();

    printf(failures ? "%d test(s) failed\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
