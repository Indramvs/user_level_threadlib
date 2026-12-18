#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <new>
#include <queue>
#include <ucontext.h>
#include <signal.h>
#include <sys/time.h>
#include "thread.h"
#include <unordered_map>



using namespace std;

#define STACK_SIZE (32 * 1024) // 32 KB



// Thread states
typedef enum thread_state {
    RUNNABLE = 0,
    RUNNING,
    BLOCKED,
    END
} thread_state;

// Thread Control Block (TCB)
typedef struct TCB {
    int thread_id;
    thread_state state;
    unsigned char *stack;
    func_t func;
    ucontext_t context;
} TCB;

// Global variables
bool thread_lib_init = false;
TCB* current_thread = nullptr;
int thread_id_counter = 0;
queue<TCB*> ready_queue;

struct mutex_state {
    int owner = -1;              // thread id of the holder, -1 = unlocked
    queue<TCB*> waiters;
};

static unordered_map<int, mutex_state> mutexes;

// cv id -> threads waiting on it
static unordered_map<int, queue<TCB*>> cvs;

// scheduler runs on main's stack inside thread_init
static ucontext_t scheduler_ctx;

static sigset_t timer_mask;

static void interrupt_disable(void){
    sigprocmask(SIG_BLOCK, &timer_mask,nullptr);
}
static void interrupt_enable(void){
    sigprocmask(SIG_UNBLOCK, &timer_mask,nullptr);
}

static void timer_handler(int){
    if (ready_queue.empty()){
        return;
    }

    TCB* thread = current_thread;
    thread->state = RUNNABLE;
    ready_queue.push(thread);
    swapcontext(&(thread->context), &scheduler_ctx);
}

static struct sigaction sa;

// every thread starts here, returning goes back to the scheduler via uc_link
static void thread_start(void) {
    interrupt_enable();
    current_thread->func();
    interrupt_disable();
    current_thread->state = END;
}

static void free_thread(TCB* thread) {
    delete[] thread->stack;
    delete thread;
}

// Initialize the thread library, run func as the first thread and schedule
// until no runnable threads are left
void thread_init(func_t func, int timeslice_us) {
    if(thread_lib_init)return;
    thread_lib_init = true;

    sigemptyset(&timer_mask);

    sigaddset(&timer_mask, SIGALRM);

    sa.sa_handler = timer_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGALRM, &sa, nullptr);
    struct itimerval timer = {};    

    if (thread_create(func) != 0) {
        thread_lib_init = false;
        return;
    }
    interrupt_disable();
    if(timeslice_us>0){
        timer.it_value.tv_sec = timeslice_us / 1000000;
        timer.it_value.tv_usec = timeslice_us % 1000000;
        timer.it_interval.tv_sec = timeslice_us / 1000000;
        timer.it_interval.tv_usec = timeslice_us % 1000000;
        setitimer(ITIMER_REAL, &timer, nullptr);
    }
    while (true) {
        if (ready_queue.empty()) {
            cout << "exiting from thread library!\n";
            break;
        }
        TCB* thread = ready_queue.front();
        ready_queue.pop();
        thread->state = RUNNING;
        current_thread = thread;

        swapcontext(&scheduler_ctx, &(thread->context));

        // back here after the thread yielded or finished
        if (thread->state == END)
            free_thread(thread);
    }
    struct itimerval timerstop = {};
    setitimer(ITIMER_REAL, &timerstop, nullptr);
    interrupt_enable();
    current_thread = nullptr;
    thread_lib_init = false;
}

// Create a new thread
int thread_create(func_t func) {
    if(!thread_lib_init)return -1;
    interrupt_disable();
    TCB* newtcb = nullptr;
    try {
        newtcb = new TCB;
        newtcb->stack = new unsigned char[STACK_SIZE];
    }
    catch (const bad_alloc& e) {
        cerr << "thread_create: " << e.what() << "\n";
        delete newtcb;
        interrupt_enable();
        return -1;
    }

    getcontext(&(newtcb->context));
    newtcb->context.uc_stack.ss_sp = newtcb->stack;
    newtcb->context.uc_stack.ss_size = STACK_SIZE;
    newtcb->context.uc_link = &scheduler_ctx;

    newtcb->thread_id = thread_id_counter++;
    newtcb->state = RUNNABLE;
    newtcb->func = func;

    makecontext(&(newtcb->context), thread_start, 0);

    ready_queue.push(newtcb);
    interrupt_enable();
    return 0;
}

void thread_yield(void) {
    if(!thread_lib_init){
        return;
    }
    interrupt_disable();
    // nothing else to run, keep going
    if (ready_queue.empty()){
        interrupt_enable();
         return;
    }

    TCB* thread = current_thread;
    thread->state = RUNNABLE;
    ready_queue.push(thread);
    swapcontext(&(thread->context), &scheduler_ctx);
    interrupt_enable();
}

// lock and unlock logic, interrupts must already be disabled
static void lock_internal(int id){
    if(current_thread->thread_id ==mutexes[id].owner)return;
    if(mutexes[id].owner!=-1){
        current_thread->state=BLOCKED;
        mutexes[id].waiters.push(current_thread);
        swapcontext(&(current_thread->context), &scheduler_ctx);
    }
    mutexes[id].owner = current_thread->thread_id;
}

static int unlock_internal(int id){
    if(mutexes[id].owner!=current_thread->thread_id)return -1;
    if(mutexes[id].waiters.size()==0){
        mutexes[id].owner=-1;
    }
    else{
        TCB* thread = mutexes[id].waiters.front();
        mutexes[id].waiters.pop();
        mutexes[id].owner=thread->thread_id;
        thread->state=RUNNABLE;
        ready_queue.push(thread);
    }
    return 0;
}

void thread_mutex_lock(int id){
    if(!thread_lib_init)return;
    interrupt_disable();
    lock_internal(id);
    interrupt_enable();
}

int  thread_mutex_unlock(int id){
    if(!thread_lib_init)return -1;
    interrupt_disable();
    int ret = unlock_internal(id);
    interrupt_enable();
    return ret;
}

// release the lock and sleep as one step, so a signal can't slip in between
int thread_cond_wait(int lock_id, int cv_id){
    if(!thread_lib_init)return -1;
    interrupt_disable();
    if(unlock_internal(lock_id) != 0){
        interrupt_enable();
        return -1;
    }
    current_thread->state=BLOCKED;
    cvs[cv_id].push(current_thread);
    swapcontext(&(current_thread->context), &scheduler_ctx);

    // woken by signal or broadcast, the lock may be taken by now
    lock_internal(lock_id);
    interrupt_enable();
    return 0;
}

void thread_cond_signal(int cv_id){
    if(!thread_lib_init)return;
    interrupt_disable();
    if(cvs[cv_id].size()!=0){
        TCB* thread = cvs[cv_id].front();
        cvs[cv_id].pop();
        thread->state=RUNNABLE;
        ready_queue.push(thread);
    }
    interrupt_enable();
}

void thread_cond_broadcast(int cv_id){
    if(!thread_lib_init)return;
    interrupt_disable();
    while(cvs[cv_id].size()!=0){
        TCB* thread = cvs[cv_id].front();
        cvs[cv_id].pop();
        thread->state=RUNNABLE;
        ready_queue.push(thread);
    }
    interrupt_enable();
}
