#include <cstdio>
#include "thread.h"

void thread_func1(void) {
    for (int i = 0; i < 3; ++i) {
        printf("Thread 1: iteration %d\n", i);
        thread_yield();
    }
}

void thread_func2(void) {
    for (int i = 0; i < 3; ++i) {
        printf("Thread 2: iteration %d\n", i);
        thread_yield();
    }
}

// first thread, creates the others
void start(void) {
    thread_create(thread_func1);
    thread_create(thread_func2);
}

int main() {
    thread_init(start,10000);
    return 0;
}
