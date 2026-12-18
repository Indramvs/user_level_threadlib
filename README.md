# User-Level Thread Library

A preemptive user-level thread library for Linux, written in C++ on top of `ucontext`. A `SIGALRM` interval timer preempts threads that don't yield, a scheduler runs them round robin, and threads synchronize with mutexes and condition variables.

## Build and run

Linux only (`ucontext` and signals are POSIX). On Windows, use WSL.

```bash
make            # builds the demo, tests and benchmarks
./mythreads     # demo: two threads taking turns
make test       # run the tests
make valgrind   # demo and tests under valgrind
make bench      # run the benchmarks
```

## API

```cpp
void thread_init(func_t func, int timeslice_us);   // run func as the first thread, return when all threads finish
int  thread_create(func_t func);                    // 0 on success, -1 on failure
void thread_yield(void);

void thread_mutex_lock(int id);
int  thread_mutex_unlock(int id);                   // -1 if the caller doesn't hold the lock

int  thread_cond_wait(int lock_id, int cv_id);      // -1 if the caller doesn't hold the lock
void thread_cond_signal(int cv_id);
void thread_cond_broadcast(int cv_id);
```

- `timeslice_us = 0` means cooperative scheduling with no timer.
- Locks and condition variables are identified by integer ids and created on first use.
- A thread finishes by returning from its function.

```cpp
void worker(void) {
    for (int i = 0; i < 3; ++i) {
        printf("iteration %d\n", i);
        thread_yield();
    }
}

void start(void) {
    thread_create(worker);
    thread_create(worker);
}

int main() {
    thread_init(start, 10000);   // 10 ms time slice
    return 0;
}
```

## Design

**Scheduler.** `thread_init` runs the scheduler loop on main's stack. Every switch goes through it: thread → scheduler → next thread. A thread that yields goes to the back of the ready queue. When a thread's function returns, `uc_link` brings it back to the scheduler, which frees its stack and TCB. A thread can't free the stack it is running on, so the freeing happens in the scheduler.

**Preemption.** `setitimer(ITIMER_REAL)` sends `SIGALRM` every time slice, and the handler moves the running thread to the back of the ready queue and switches to the scheduler. `ITIMER_REAL` is used because `ITIMER_VIRTUAL` only fired about 99 times per second on WSL, whatever interval was set.

**Critical sections.** Library code blocks `SIGALRM` with `sigprocmask` while it changes the ready queue, a TCB or a lock, which works like disabling an interrupt. Every context switch happens with the signal blocked, and a thread unblocks it when it leaves the library. New threads start with it blocked and unblock it first thing.

**Mutex.** Each lock id has an owner and a FIFO queue of blocked threads. Unlock hands the lock straight to the first waiter, so waiters get it in the order they arrived.

**Condition variables.** Mesa semantics: `signal` moves a waiter to the ready queue and the signaller keeps running, so waiters recheck their condition in a `while` loop. `wait` releases the lock and blocks with the timer disabled, so a signal can't be lost in between, and reacquires the lock when woken.

## Tests

`make test` runs `test.cpp`:

- Yielding with nothing else to run returns instead of exiting.
- 10,000 threads are created, run and freed.
- 4 threads that spin without ever yielding all run once preemption is on. In cooperative mode, only the first one runs.
- 8 threads × 100,000 increments under a mutex give exactly 800,000 with a 100 µs time slice. Without the mutex, most updates are lost.
- Mutex waiters get the lock in the order they arrived.
- Unlock or `cond_wait` without holding the lock returns -1.
- Producer/consumer with a bounded buffer, 150,000 items at 0, 100 and 20 µs slices: nothing lost or duplicated.
- Stress: 64 threads with a 20 µs time slice, mutex increments plus a condition variable barrier.

All tests pass, and valgrind reports no leaks and no errors.

## Results

Measured with `make bench` on an Intel Core i9-13900HX (plugged in) under WSL2, g++ 13.3 `-O2`, pinned to one core, median of 5 runs.

| Metric | Result |
|---|---|
| Context switch (`thread_yield`, thread → scheduler → thread) | ~365 ns |
| Preemption overhead, 10 ms and 1 ms slices | within noise (under 1%) |
| Preemption overhead, 100 µs slice | about 2% or less |
| Preemption overhead, 20 µs slice | 11–14% |
| CPU share, 4 spinning threads | 25% ± 0.1% each |

## Limitations

- All threads run on one kernel thread, so the library uses one core and a blocking system call blocks every thread.
- libc functions like `printf` and `malloc` aren't safe to interrupt and then call again from another user thread. The tests keep them out of code that can be preempted.
- The ready queue and wait queues are `std::queue`, which can allocate memory inside the timer handler. A queue that never allocates (a linked list through the TCB) would remove that risk.
- If every remaining thread is blocked (a deadlock), `thread_init` returns and those threads are never freed.

## Files

| File | Contents |
|---|---|
| `thread.h`, `thread.cpp` | the library |
| `main.cpp` | demo |
| `test.cpp` | tests |
| `bench.cpp` | benchmarks |

## Notes

The test suite, benchmarks and condition variable implementation were written with help from Claude (Anthropic's AI assistant). The scheduler, preemption and mutex are my own.
