#ifndef THREAD_H
#define THREAD_H

typedef void (*func_t)(void);

// init the thread library and start the first thread
// returns when all threads have finished
void thread_init(func_t func, int timeslice_us);

int thread_create(func_t func);
void thread_yield(void);

void thread_mutex_lock(int id);
int  thread_mutex_unlock(int id);

// Mesa semantics: signal doesn't hand over the lock, so call wait in a while loop
int  thread_cond_wait(int lock_id, int cv_id);
void thread_cond_signal(int cv_id);
void thread_cond_broadcast(int cv_id);

#endif
