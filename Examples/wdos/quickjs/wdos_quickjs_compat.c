// wdos platform compatibility layer for QuickJS's quickjs-libc.
//
// wdos is a single-tasking Supervisor-mode DOS: it has no processes, dynamic
// libraries, directory syscalls, or pollable kernel descriptors.  The functions
// below keep the quickjs-libc OS module linkable and make the waker setup work;
// unsupported process/filesystem operations report ENOSYS instead of pretending
// to succeed.

#include "quickjs.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

// CONFIG_ATOMICS is disabled when quickjs.c is built for Wind, but
// quickjs-libc still references these two entry points unconditionally.
int64_t JS_AtomicsPollWaiters(JSContext *ctx) {
    (void)ctx;
    return -1;
}

void JS_AtomicsSetAsyncWaker(JS_AtomicsAsyncWaker *callback, void *opaque) {
    (void)callback;
    (void)opaque;
}

// clang emits a reference to this helper from JS_FreeRuntime even when
// CONFIG_ATOMICS is disabled (Windows clang similarly warns about it).
void js_atomics_free_waiters(void *runtime) {
    (void)runtime;
}

static int wdos_enosys(void) {
    errno = ENOSYS;
    return -1;
}

char *realpath(const char *path, char *resolved_path) {
    if (path == NULL) {
        errno = EINVAL;
        return NULL;
    }
    size_t length = strlen(path);
    char *result = resolved_path;
    if (result == NULL) {
        result = (char *)malloc(length + 1);
        if (result == NULL) {
            errno = ENOMEM;
            return NULL;
        }
    }
    memcpy(result, path, length + 1);
    return result;
}

char *getcwd(char *buffer, size_t size) {
    if (buffer == NULL) {
        if (size == 0) {
            buffer = (char *)malloc(2);
            if (buffer == NULL) {
                errno = ENOMEM;
                return NULL;
            }
            buffer[0] = '/';
            buffer[1] = '\0';
            return buffer;
        }
        errno = EINVAL;
        return NULL;
    }
    if (size < 2) {
        errno = ERANGE;
        return NULL;
    }
    buffer[0] = '/';
    buffer[1] = '\0';
    return buffer;
}

int chdir(const char *path) {
    (void)path;
    return wdos_enosys();
}

int mkdir(const char *path, mode_t mode) {
    (void)path;
    (void)mode;
    return wdos_enosys();
}

int rmdir(const char *path) {
    (void)path;
    return wdos_enosys();
}

int stat(const char *path, struct stat *status) {
    (void)path;
    if (status != NULL) {
        memset(status, 0, sizeof(*status));
    }
    return wdos_enosys();
}

int lstat(const char *path, struct stat *status) {
    (void)path;
    if (status != NULL) {
        memset(status, 0, sizeof(*status));
    }
    return wdos_enosys();
}

DIR *opendir(const char *name) {
    (void)name;
    errno = ENOSYS;
    return NULL;
}

struct dirent *readdir(DIR *directory) {
    (void)directory;
    errno = ENOSYS;
    return NULL;
}

int closedir(DIR *directory) {
    (void)directory;
    return wdos_enosys();
}

ssize_t readlink(const char *path, char *buffer, size_t size) {
    (void)path;
    (void)buffer;
    (void)size;
    return (ssize_t)wdos_enosys();
}

int symlink(const char *target, const char *linkpath) {
    (void)target;
    (void)linkpath;
    return wdos_enosys();
}

int utimes(const char *path, const struct timeval times[2]) {
    (void)path;
    (void)times;
    return wdos_enosys();
}

int nanosleep(const struct timespec *request, struct timespec *remaining) {
    if (request == NULL || request->tv_sec < 0 || request->tv_nsec < 0
        || request->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }
    struct timeval start;
    if (gettimeofday(&start, NULL) != 0) {
        return -1;
    }
    int64_t total_ns = (int64_t)request->tv_sec * 1000000000LL + request->tv_nsec;
    for (;;) {
        struct timeval now;
        if (gettimeofday(&now, NULL) != 0) {
            return -1;
        }
        int64_t elapsed_ns = (int64_t)(now.tv_sec - start.tv_sec) * 1000000000LL
            + (int64_t)(now.tv_usec - start.tv_usec) * 1000LL;
        if (elapsed_ns >= total_ns) {
            break;
        }
    }
    if (remaining != NULL) {
        remaining->tv_sec = 0;
        remaining->tv_nsec = 0;
    }
    return 0;
}

int clock_gettime(clockid_t clock_id, struct timespec *tp) {
    (void)clock_id;
    if (tp == NULL) {
        errno = EINVAL;
        return -1;
    }
    struct timeval now;
    if (gettimeofday(&now, NULL) != 0) {
        return -1;
    }
    tp->tv_sec = now.tv_sec;
    tp->tv_nsec = (long)now.tv_usec * 1000L;
    return 0;
}

int clock_getres(clockid_t clock_id, struct timespec *resolution) {
    (void)clock_id;
    if (resolution != NULL) {
        resolution->tv_sec = 0;
        resolution->tv_nsec = 1000;
    }
    return 0;
}

// quickjs-libc creates a self-pipe for its async waker at startup.  wdos has
// no pipe or pollable descriptors, so reserve two out-of-range descriptors that
// make read/write/close fail harmlessly with EBADF.
#define WDOS_FAKE_PIPE_READ_FD 1000
#define WDOS_FAKE_PIPE_WRITE_FD 1001

int pipe(int fds[2]) {
    if (fds == NULL) {
        errno = EINVAL;
        return -1;
    }
    fds[0] = WDOS_FAKE_PIPE_READ_FD;
    fds[1] = WDOS_FAKE_PIPE_WRITE_FD;
    return 0;
}

int fcntl(int fd, int command, ...) {
    (void)fd;
    if (command == F_GETFL) {
        return O_NONBLOCK;
    }
    if (command == F_SETFL) {
        va_list args;
        va_start(args, command);
        (void)va_arg(args, int);
        va_end(args);
        return 0;
    }
    errno = EINVAL;
    return -1;
}

int poll(struct pollfd fds[], nfds_t nfds, int timeout) {
    int ready = 0;

    if (fds != NULL) {
        for (nfds_t index = 0; index < nfds; ++index) {
            fds[index].revents = 0;
            int fd = fds[index].fd;
            short events = fds[index].events;
            short revents = 0;
            // wdos console descriptors are always ready.  Reporting stdin as
            // readable lets QuickJS's event loop invoke the read handler,
            // whose blocking read uses TRAP WAIT instead of spinning.
            if (fd >= 0 && fd <= 2) {
                if ((events & POLLIN) != 0)
                    revents |= POLLIN;
                if ((events & POLLOUT) != 0)
                    revents |= POLLOUT;
            }
            if (revents != 0) {
                fds[index].revents = revents;
                ready++;
            }
        }
    }
    if (ready > 0)
        return ready;
    if (timeout > 0) {
        struct timespec request;
        request.tv_sec = timeout / 1000;
        request.tv_nsec = (long)(timeout % 1000) * 1000000L;
        (void)nanosleep(&request, NULL);
    }
    return 0;
}

pid_t fork(void) {
    return (pid_t)wdos_enosys();
}

int execve(const char *pathname, char *const argv[], char *const envp[]) {
    (void)pathname;
    (void)argv;
    (void)envp;
    return wdos_enosys();
}

pid_t waitpid(pid_t pid, int *status, int options) {
    (void)pid;
    (void)status;
    (void)options;
    return (pid_t)wdos_enosys();
}

int dup(int oldfd) {
    (void)oldfd;
    return wdos_enosys();
}

int dup2(int oldfd, int newfd) {
    (void)oldfd;
    (void)newfd;
    return wdos_enosys();
}

uid_t getuid(void) {
    return 0;
}

int setuid(uid_t uid) {
    (void)uid;
    return wdos_enosys();
}

int setgid(gid_t gid) {
    (void)gid;
    return wdos_enosys();
}

void *dlopen(const char *filename, int flags) {
    (void)filename;
    (void)flags;
    errno = ENOSYS;
    return NULL;
}

void *dlsym(void *handle, const char *symbol) {
    (void)handle;
    (void)symbol;
    errno = ENOSYS;
    return NULL;
}

int dlclose(void *handle) {
    (void)handle;
    return wdos_enosys();
}
