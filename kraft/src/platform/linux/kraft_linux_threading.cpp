#include <platform/kraft_threading.h>

#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <core/kraft_core_includes.h>

namespace kraft {

struct LinuxThreadStart {
    ThreadEntry* entry;
    void* user_data;
    // pthread_setname_np takes at most 15 characters and a zero; ThreadLaunch cuts a longer name short
    char name[16];
};

// The first function a new thread runs: names it, gives it a signal stack, then calls `entry`
// `parameter` is the LinuxThreadStart that ThreadLaunch allocated, which is freed here
kraft_internal void* LinuxThreadProc(void* parameter) {
    LinuxThreadStart* start = (LinuxThreadStart*)parameter;
    ThreadEntry* entry = start->entry;
    void* user_data = start->user_data;

    // Names the thread, so debuggers and top can show which one it is
    if (start->name[0]) {
        pthread_setname_np(pthread_self(), start->name);
    }

    Free(start, sizeof(LinuxThreadStart), MEMORY_TAG_NONE);

    // A separate stack for signal handlers, so the crash handler can still run when the thread overflows its own
    stack_t alternate = {};
    alternate.ss_size = KRAFT_SIZE_KB(64);
    alternate.ss_sp = malloc(alternate.ss_size);
    if (alternate.ss_sp) {
        sigaltstack(&alternate, nullptr);
    }

    entry(user_data);

    if (alternate.ss_sp) {
        stack_t disabled = {};
        disabled.ss_flags = SS_DISABLE;
        sigaltstack(&disabled, nullptr);
        free(alternate.ss_sp);
    }

    return nullptr;
}

Thread ThreadLaunch(ThreadEntry* entry, void* user_data, String8 name) {
    Thread result = {};

    LinuxThreadStart* start = (LinuxThreadStart*)Malloc(sizeof(LinuxThreadStart), MEMORY_TAG_NONE, false);
    start->entry = entry;
    start->user_data = user_data;
    u64 name_count = name.count < sizeof(start->name) - 1 ? name.count : sizeof(start->name) - 1;
    MemCpy(start->name, name.ptr, name_count);
    start->name[name_count] = 0;

    // Every kraft thread gets 1 MB of stack, rather than the 8 MB Linux gives a thread by default
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, KRAFT_SIZE_MB(1));
    pthread_t thread = 0;
    int error = pthread_create(&thread, &attributes, LinuxThreadProc, start);
    pthread_attr_destroy(&attributes);
    if (error != 0) {
        Free(start, sizeof(LinuxThreadStart), MEMORY_TAG_NONE);
        KERROR("[threading] pthread_create failed (errno %d)", error);
        return result;
    }

    // `id` is the pthread_t, the same number ThreadCurrentId returns on that thread
    result.handle = (void*)thread;
    result.id = (u64)thread;

    return result;
}

void ThreadJoin(Thread thread) {
    if (!thread.handle) {
        return;
    }

    pthread_join((pthread_t)thread.handle, nullptr);
}

void ThreadDetach(Thread thread) {
    if (thread.handle) {
        pthread_detach((pthread_t)thread.handle);
    }
}

u64 ThreadCurrentId() {
    return (u64)pthread_self();
}

u32 LogicalCoreCount() {
    long count = sysconf(_SC_NPROCESSORS_ONLN);

    return count > 0 ? (u32)count : 1;
}

// A POSIX semaphore has no maximum, so `max_count` goes unused
Semaphore SemaphoreCreate(u32 initial_count, u32 max_count) {
    (void)max_count;
    Semaphore result = {};
    sem_t* semaphore = (sem_t*)Malloc(sizeof(sem_t), MEMORY_TAG_NONE, false);
    if (sem_init(semaphore, 0, initial_count) != 0) {
        Free(semaphore, sizeof(sem_t), MEMORY_TAG_NONE);
        return result;
    }

    result.handle = (void*)semaphore;

    return result;
}

void SemaphoreDestroy(Semaphore semaphore) {
    if (semaphore.handle) {
        sem_destroy((sem_t*)semaphore.handle);
        Free(semaphore.handle, sizeof(sem_t), MEMORY_TAG_NONE);
    }
}

b32 SemaphoreTake(Semaphore semaphore, u64 timeout_milliseconds) {
    if (!semaphore.handle) {
        return false;
    }

    sem_t* handle = (sem_t*)semaphore.handle;
    if (timeout_milliseconds == KRAFT_WAIT_FOREVER) {
        while (sem_wait(handle) != 0) {
            if (errno != EINTR) {
                return false;
            }
        }

        return true;
    }

    // sem_timedwait takes its deadline on the wall clock, the only clock every C library supports for it
    // So changing the system clock during the wait moves when it ends
    struct timespec until = {};
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (time_t)(timeout_milliseconds / 1000);
    until.tv_nsec += (long)((timeout_milliseconds % 1000) * 1000000);
    if (until.tv_nsec >= 1000000000) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000;
    }

    while (sem_timedwait(handle, &until) != 0) {
        if (errno != EINTR) {
            return false;
        }
    }

    return true;
}

void SemaphoreDrop(Semaphore semaphore, u32 count) {
    if (!semaphore.handle) {
        return;
    }

    for (u32 index = 0; index < count; index++) {
        sem_post((sem_t*)semaphore.handle);
    }
}

// The futex system call, which the C library has no function for
kraft_internal long LinuxFutex(volatile i32* word, int operation, i32 value) {
    return syscall(SYS_futex, word, operation, value, nullptr, nullptr, 0);
}

// The lock is an i32 inside the Mutex, so a zeroed Mutex is an unlocked one and needs no setting up
// 0 is unlocked, 1 locked, and 2 locked with someone waiting, who is woken through a futex
void MutexCreate(Mutex* mutex) {
    mutex->value = nullptr;
}

void MutexDestroy(Mutex* mutex) {
    mutex->value = nullptr;
}

void MutexLock(Mutex* mutex) {
    volatile i32* state = (volatile i32*)&mutex->value;

    // Unlocked: 0 becomes 1 and the lock is ours, with no system call
    i32 seen = 0;
    if (__atomic_compare_exchange_n(state, &seen, 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return;
    }

    // Locked: marks it 2, so the unlock knows to wake someone; if it was 0 by then, the lock is ours
    if (seen != 2) {
        seen = __atomic_exchange_n(state, 2, __ATOMIC_SEQ_CST);
    }

    // Sleeps while it is 2, then tries again; the lock is ours once the exchange finds 0
    while (seen != 0) {
        LinuxFutex(state, FUTEX_WAIT_PRIVATE, 2);
        seen = __atomic_exchange_n(state, 2, __ATOMIC_SEQ_CST);
    }
}

void MutexUnlock(Mutex* mutex) {
    volatile i32* state = (volatile i32*)&mutex->value;

    // From 1, nobody waits and it is now 0; from 2, it is set to 0 and one waiter is woken
    if (__atomic_fetch_sub(state, 1, __ATOMIC_SEQ_CST) != 1) {
        __atomic_store_n(state, 0, __ATOMIC_SEQ_CST);
        LinuxFutex(state, FUTEX_WAKE_PRIVATE, 1);
    }
}

i64 AtomicIncrement64(volatile i64* target) {
    return __atomic_add_fetch(target, 1, __ATOMIC_SEQ_CST);
}

i64 AtomicDecrement64(volatile i64* target) {
    return __atomic_sub_fetch(target, 1, __ATOMIC_SEQ_CST);
}

i64 AtomicAdd64(volatile i64* target, i64 addend) {
    return __atomic_add_fetch(target, addend, __ATOMIC_SEQ_CST);
}

i64 AtomicExchange64(volatile i64* target, i64 value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

i64 AtomicCompareExchange64(volatile i64* target, i64 value, i64 comparand) {
    __atomic_compare_exchange_n(target, &comparand, value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);

    return comparand;
}

i64 AtomicLoad64(volatile i64* target) {
    return __atomic_load_n(target, __ATOMIC_SEQ_CST);
}

void AtomicStore64(volatile i64* target, i64 value) {
    __atomic_store_n(target, value, __ATOMIC_SEQ_CST);
}

void* AtomicExchangePointer(void* volatile* target, void* value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

i32 AtomicIncrement32(volatile i32* target) {
    return __atomic_add_fetch(target, 1, __ATOMIC_SEQ_CST);
}

i32 AtomicDecrement32(volatile i32* target) {
    return __atomic_sub_fetch(target, 1, __ATOMIC_SEQ_CST);
}

i32 AtomicExchange32(volatile i32* target, i32 value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

i32 AtomicCompareExchange32(volatile i32* target, i32 value, i32 comparand) {
    __atomic_compare_exchange_n(target, &comparand, value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);

    return comparand;
}

i32 AtomicLoad32(volatile i32* target) {
    return __atomic_load_n(target, __ATOMIC_SEQ_CST);
}

void AtomicStore32(volatile i32* target, i32 value) {
    __atomic_store_n(target, value, __ATOMIC_SEQ_CST);
}

} // namespace kraft
