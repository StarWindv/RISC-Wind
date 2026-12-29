// Host-only portability layer for Windows (Win32) and POSIX (macOS/Linux).
// Never include this header in freestanding guest/firmware code.
// SPDX-License-Identifier: Apache-2.0
// Modifications: Added POSIX host support for macOS/Linux (2026).

#ifndef HOST_PLATFORM_H
#define HOST_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef CRITICAL_SECTION host_mutex_t;
typedef CONDITION_VARIABLE host_cond_t;
typedef HANDLE host_thread_t;
typedef HANDLE host_event_t;
typedef volatile LONG host_atomic_i32_t;

typedef DWORD (WINAPI *host_thread_fn_t)(LPVOID);

#define HOST_EVENT_WAIT_OK WAIT_OBJECT_0
#define HOST_EVENT_WAIT_TIMEOUT WAIT_TIMEOUT

static inline bool host_mutex_init(host_mutex_t *mutex) {
    if (mutex == NULL) {
        return false;
    }
    InitializeCriticalSection(mutex);
    return true;
}

static inline void host_mutex_destroy(host_mutex_t *mutex) {
    if (mutex != NULL) {
        DeleteCriticalSection(mutex);
    }
}

static inline void host_mutex_lock(host_mutex_t *mutex) {
    EnterCriticalSection(mutex);
}

static inline void host_mutex_unlock(host_mutex_t *mutex) {
    LeaveCriticalSection(mutex);
}

static inline bool host_cond_init(host_cond_t *cond) {
    if (cond == NULL) {
        return false;
    }
    InitializeConditionVariable(cond);
    return true;
}

static inline void host_cond_destroy(host_cond_t *cond) {
    (void)cond;
}

static inline void host_cond_signal(host_cond_t *cond) {
    WakeConditionVariable(cond);
}

static inline void host_cond_broadcast(host_cond_t *cond) {
    WakeAllConditionVariable(cond);
}

static inline void host_cond_wait(host_cond_t *cond, host_mutex_t *mutex) {
    SleepConditionVariableCS(cond, mutex, INFINITE);
}

static inline void host_cond_wait_ms(host_cond_t *cond, host_mutex_t *mutex, uint32_t timeout_ms) {
    SleepConditionVariableCS(cond, mutex, (DWORD)timeout_ms);
}

static inline bool host_thread_create(
    host_thread_t *thread,
    host_thread_fn_t entry,
    void *argument
) {
    if (thread == NULL || entry == NULL) {
        return false;
    }
    *thread = CreateThread(NULL, 0, entry, argument, 0, NULL);
    return *thread != NULL;
}

static inline void host_thread_join(host_thread_t *thread) {
    if (thread != NULL && *thread != NULL) {
        WaitForSingleObject(*thread, INFINITE);
        CloseHandle(*thread);
        *thread = NULL;
    }
}

static inline bool host_event_create(host_event_t *event, bool manual_reset) {
    if (event == NULL) {
        return false;
    }
    *event = CreateEventW(NULL, manual_reset ? TRUE : FALSE, FALSE, NULL);
    return *event != NULL;
}

static inline void host_event_destroy(host_event_t *event) {
    if (event != NULL && *event != NULL) {
        CloseHandle(*event);
        *event = NULL;
    }
}

static inline void host_event_signal(host_event_t *event) {
    if (event != NULL && *event != NULL) {
        SetEvent(*event);
    }
}

static inline void host_event_consume(host_event_t *event) {
    (void)event;
}

static inline uint32_t host_event_wait_ms(host_event_t *event, uint32_t timeout_ms) {
    if (event == NULL || *event == NULL) {
        return HOST_EVENT_WAIT_TIMEOUT;
    }
    return (uint32_t)WaitForSingleObject(*event, (DWORD)timeout_ms);
}

static inline bool host_monotonic_counter_freq(int64_t *counter, int64_t *frequency) {
    LARGE_INTEGER freq;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) {
        return false;
    }
    if (frequency != NULL) {
        *frequency = (int64_t)freq.QuadPart;
    }
    if (counter != NULL) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        *counter = (int64_t)now.QuadPart;
    }
    return true;
}

static inline uint64_t host_monotonic_ns_now(void) {
    LARGE_INTEGER freq;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (freq.QuadPart <= 0) {
        return 0;
    }
    uint64_t f = (uint64_t)freq.QuadPart;
    uint64_t c = (uint64_t)now.QuadPart;
    return (c / f) * 1000000000ULL + ((c % f) * 1000000000ULL) / f;
}

static inline uint64_t host_realtime_ns_now(void) {
    FILETIME file_time;
    GetSystemTimePreciseAsFileTime(&file_time);
    const uint64_t unix_epoch = 116444736000000000ULL;
    uint64_t ticks = ((uint64_t)file_time.dwHighDateTime << 32) | (uint64_t)file_time.dwLowDateTime;
    if (ticks <= unix_epoch) {
        return 0;
    }
    return (ticks - unix_epoch) * 100ULL;
}

static inline void host_sleep_ms(uint32_t milliseconds) {
    Sleep((DWORD)milliseconds);
}

static inline int32_t host_atomic_load_i32(const volatile host_atomic_i32_t *value) {
    return (int32_t)InterlockedCompareExchange((volatile LONG *)value, 0, 0);
}

static inline void host_atomic_store_i32(volatile host_atomic_i32_t *value, int32_t desired) {
    InterlockedExchange((volatile LONG *)value, (LONG)desired);
}

static inline int32_t host_atomic_inc_i32(volatile host_atomic_i32_t *value) {
    return (int32_t)InterlockedIncrement((volatile LONG *)value);
}

static inline int32_t host_atomic_add_i32(volatile host_atomic_i32_t *value, int32_t delta) {
    return (int32_t)InterlockedExchangeAdd((volatile LONG *)value, (LONG)delta);
}

#else

#if !defined(_POSIX_C_SOURCE) || _POSIX_C_SOURCE < 200809L
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

typedef pthread_mutex_t host_mutex_t;
typedef pthread_cond_t host_cond_t;
typedef int32_t host_atomic_i32_t;

typedef struct host_thread {
    pthread_t handle;
    bool started;
} host_thread_t;

typedef struct host_event {
    int read_fd;
    int write_fd;
    bool manual_reset;
    bool signaled;
    host_mutex_t lock;
    bool lock_initialized;
} host_event_t;

typedef void *(*host_thread_fn_t)(void *);

#define HOST_EVENT_WAIT_OK 0U
#define HOST_EVENT_WAIT_TIMEOUT 1U

static inline bool host_mutex_init(host_mutex_t *mutex) {
    if (mutex == NULL) {
        return false;
    }
    return pthread_mutex_init(mutex, NULL) == 0;
}

static inline void host_mutex_destroy(host_mutex_t *mutex) {
    if (mutex != NULL) {
        pthread_mutex_destroy(mutex);
    }
}

static inline void host_mutex_lock(host_mutex_t *mutex) {
    pthread_mutex_lock(mutex);
}

static inline void host_mutex_unlock(host_mutex_t *mutex) {
    pthread_mutex_unlock(mutex);
}

static inline bool host_cond_init(host_cond_t *cond) {
    if (cond == NULL) {
        return false;
    }
    return pthread_cond_init(cond, NULL) == 0;
}

static inline void host_cond_destroy(host_cond_t *cond) {
    if (cond != NULL) {
        pthread_cond_destroy(cond);
    }
}

static inline void host_cond_signal(host_cond_t *cond) {
    pthread_cond_signal(cond);
}

static inline void host_cond_broadcast(host_cond_t *cond) {
    pthread_cond_broadcast(cond);
}

static inline void host_cond_wait(host_cond_t *cond, host_mutex_t *mutex) {
    pthread_cond_wait(cond, mutex);
}

static inline void host_cond_wait_ms(host_cond_t *cond, host_mutex_t *mutex, uint32_t timeout_ms) {
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) {
        return;
    }
    deadline.tv_sec += (time_t)(timeout_ms / 1000U);
    deadline.tv_nsec += (long)(timeout_ms % 1000U) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(cond, mutex, &deadline);
}

static inline bool host_thread_create(
    host_thread_t *thread,
    host_thread_fn_t entry,
    void *argument
) {
    if (thread == NULL || entry == NULL) {
        return false;
    }
    thread->started = false;
    if (pthread_create(&thread->handle, NULL, entry, argument) != 0) {
        return false;
    }
    thread->started = true;
    return true;
}

static inline void host_thread_join(host_thread_t *thread) {
    if (thread != NULL && thread->started) {
        pthread_join(thread->handle, NULL);
        thread->started = false;
    }
}

static inline bool host_fd_set_nonblock_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        return false;
    }
    int fd_flags = fcntl(fd, F_GETFD, 0);
    if (fd_flags >= 0) {
        (void)fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
    }
    return true;
}

static inline bool host_event_create(host_event_t *event, bool manual_reset) {
    if (event == NULL) {
        return false;
    }
    event->read_fd = -1;
    event->write_fd = -1;
    event->manual_reset = manual_reset;
    event->signaled = false;
    event->lock_initialized = false;
    if (!host_mutex_init(&event->lock)) {
        return false;
    }
    event->lock_initialized = true;
    int fds[2];
    if (pipe(fds) != 0) {
        host_mutex_destroy(&event->lock);
        event->lock_initialized = false;
        return false;
    }
    if (!host_fd_set_nonblock_cloexec(fds[0]) || !host_fd_set_nonblock_cloexec(fds[1])) {
        close(fds[0]);
        close(fds[1]);
        host_mutex_destroy(&event->lock);
        event->lock_initialized = false;
        return false;
    }
    event->read_fd = fds[0];
    event->write_fd = fds[1];
    return true;
}

static inline void host_event_destroy(host_event_t *event) {
    if (event == NULL) {
        return;
    }
    if (event->read_fd >= 0) {
        close(event->read_fd);
        event->read_fd = -1;
    }
    if (event->write_fd >= 0) {
        close(event->write_fd);
        event->write_fd = -1;
    }
    if (event->lock_initialized) {
        host_mutex_destroy(&event->lock);
        event->lock_initialized = false;
    }
    event->signaled = false;
}

static inline void host_event_signal(host_event_t *event) {
    if (event == NULL || !event->lock_initialized || event->write_fd < 0) {
        return;
    }
    host_mutex_lock(&event->lock);
    if (!event->signaled) {
        uint8_t byte = 1;
        ssize_t written = write(event->write_fd, &byte, 1);
        if (written == 1 || errno == EAGAIN || errno == EWOULDBLOCK) {
            event->signaled = true;
        }
    }
    host_mutex_unlock(&event->lock);
}

static inline void host_event_consume(host_event_t *event) {
    if (event == NULL || !event->lock_initialized || event->read_fd < 0 || event->manual_reset) {
        return;
    }
    uint8_t buffer[32];
    host_mutex_lock(&event->lock);
    while (read(event->read_fd, buffer, sizeof(buffer)) > 0) {
    }
    event->signaled = false;
    host_mutex_unlock(&event->lock);
}

static inline uint32_t host_event_wait_ms(host_event_t *event, uint32_t timeout_ms) {
    if (event == NULL || event->read_fd < 0) {
        return HOST_EVENT_WAIT_TIMEOUT;
    }
    struct pollfd pfd;
    pfd.fd = event->read_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int ready = poll(&pfd, 1, (int)timeout_ms);
    if (ready > 0 && (pfd.revents & POLLIN) != 0) {
        host_event_consume(event);
        return HOST_EVENT_WAIT_OK;
    }
    return HOST_EVENT_WAIT_TIMEOUT;
}

static inline bool host_monotonic_counter_freq(int64_t *counter, int64_t *frequency) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return false;
    }
    if (frequency != NULL) {
        *frequency = 1000000000LL;
    }
    if (counter != NULL) {
        *counter = (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
    }
    return true;
}

static inline uint64_t host_monotonic_ns_now(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline uint64_t host_realtime_ns_now(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline void host_sleep_ms(uint32_t milliseconds) {
    struct timespec req;
    req.tv_sec = (time_t)(milliseconds / 1000U);
    req.tv_nsec = (long)(milliseconds % 1000U) * 1000000L;
    while (nanosleep(&req, &req) != 0 && errno == EINTR) {
    }
}

static inline int32_t host_atomic_load_i32(const volatile host_atomic_i32_t *value) {
    return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}

static inline void host_atomic_store_i32(volatile host_atomic_i32_t *value, int32_t desired) {
    __atomic_store_n(value, desired, __ATOMIC_RELEASE);
}

static inline int32_t host_atomic_inc_i32(volatile host_atomic_i32_t *value) {
    return __atomic_add_fetch(value, 1, __ATOMIC_ACQ_REL);
}

static inline int32_t host_atomic_add_i32(volatile host_atomic_i32_t *value, int32_t delta) {
    return __atomic_fetch_add(value, delta, __ATOMIC_ACQ_REL);
}

#endif

#endif // HOST_PLATFORM_H
