#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../include/wdos_abi.h"

long wdos_syscall(long number, long a0, long a1, long a2, long a3, long a4);

static long raw_syscall(long number, long a0, long a1, long a2, long a3, long a4) {
    return wdos_syscall(number, a0, a1, a2, a3, a4);
}

static long syscall_or_errno(long result) {
    if (result < 0) {
        errno = (int)(-result);
        return -1;
    }
    return result;
}

static long wdos_open_flags(int flags) {
    long mapped = flags & WDOS_O_ACCMODE;
    if ((flags & O_CREAT) != 0) {
        mapped |= WDOS_O_CREAT;
    }
    if ((flags & O_EXCL) != 0) {
        mapped |= WDOS_O_EXCL;
    }
    if ((flags & O_TRUNC) != 0) {
        mapped |= WDOS_O_TRUNC;
    }
    if ((flags & O_APPEND) != 0) {
        mapped |= WDOS_O_APPEND;
    }
    return mapped;
}

int open(const char *pathname, int flags, ...) {
    int mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, int);
        va_end(arguments);
    }
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_OPEN,
        (long)(uintptr_t)pathname,
        wdos_open_flags(flags),
        (long)mode,
        0,
        0
    ));
}

ssize_t read(int fd, void *buffer, size_t count) {
    return syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_READ,
        (long)fd,
        (long)(uintptr_t)buffer,
        (long)count,
        0,
        0
    ));
}

ssize_t write(int fd, const void *buffer, size_t count) {
    return syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_WRITE,
        (long)fd,
        (long)(uintptr_t)buffer,
        (long)count,
        0,
        0
    ));
}

int close(int fd) {
    return (int)syscall_or_errno(raw_syscall(WDOS_SYSCALL_CLOSE, (long)fd, 0, 0, 0, 0));
}

off_t lseek(int fd, off_t offset, int whence) {
    return syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_LSEEK,
        (long)fd,
        (long)offset,
        (long)whence,
        0,
        0
    ));
}

int unlink(const char *pathname) {
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_UNLINK,
        (long)(uintptr_t)pathname,
        0,
        0,
        0,
        0
    ));
}

int brk(void *addr) {
    long result = raw_syscall(
        WDOS_SYSCALL_BRK,
        (long)(uintptr_t)addr,
        0,
        0,
        0,
        0
    );
    if (result < 0) {
        errno = ENOMEM;
        return -1;
    }
    return 0;
}

void *sbrk(ptrdiff_t increment) {
    long current = raw_syscall(WDOS_SYSCALL_BRK, 0, 0, 0, 0, 0);
    if (current < 0) {
        errno = ENOMEM;
        return (void *)-1;
    }
    if (increment == 0) {
        return (void *)(uintptr_t)current;
    }
    uintptr_t current_value = (uintptr_t)current;
    uintptr_t next_value;
    if (increment > 0) {
        uintptr_t amount = (uintptr_t)increment;
        if (amount > UINTPTR_MAX - current_value) {
            errno = ENOMEM;
            return (void *)-1;
        }
        next_value = current_value + amount;
    } else {
        uintptr_t amount = (uintptr_t)(-(increment + 1)) + 1;
        if (amount > current_value) {
            errno = ENOMEM;
            return (void *)-1;
        }
        next_value = current_value - amount;
    }
    long result = raw_syscall(
        WDOS_SYSCALL_BRK,
        (long)next_value,
        0,
        0,
        0,
        0
    );
    if (result < 0) {
        errno = ENOMEM;
        return (void *)-1;
    }
    return (void *)current_value;
}

int fstat(int fd, struct stat *status) {
    (void)fd;
    if (status != NULL) {
        memset(status, 0, sizeof(*status));
    }
    errno = EBADF;
    return -1;
}

void _exit(int status) {
    raw_syscall(WDOS_SYSCALL_EXIT, (long)status, 0, 0, 0, 0);
    for (;;) {
    }
}

static int stdout_put(char character, FILE *stream) {
    (void)stream;
    char byte = character;
    raw_syscall(WDOS_SYSCALL_WRITE, 1, (long)(uintptr_t)&byte, 1, 0, 0);
    return (unsigned char)character;
}

static int stderr_put(char character, FILE *stream) {
    (void)stream;
    char byte = character;
    raw_syscall(WDOS_SYSCALL_WRITE, 2, (long)(uintptr_t)&byte, 1, 0, 0);
    return (unsigned char)character;
}

static unsigned char stdin_buffer[256];
static size_t stdin_offset = 0;
static size_t stdin_length = 0;

static int stdin_get(FILE *stream) {
    (void)stream;
    if (stdin_offset >= stdin_length) {
        long count = raw_syscall(
            WDOS_SYSCALL_READ,
            0,
            (long)(uintptr_t)stdin_buffer,
            (long)sizeof(stdin_buffer),
            0,
            0
        );
        if (count <= 0) {
            return EOF;
        }
        stdin_offset = 0;
        stdin_length = (size_t)count;
    }
    return (int)stdin_buffer[stdin_offset++];
}

static FILE wdos_stdout_stream = FDEV_SETUP_STREAM(stdout_put, NULL, NULL, _FDEV_SETUP_WRITE);
static FILE wdos_stderr_stream = FDEV_SETUP_STREAM(stderr_put, NULL, NULL, _FDEV_SETUP_WRITE);
static FILE wdos_stdin_stream = FDEV_SETUP_STREAM(NULL, stdin_get, NULL, _FDEV_SETUP_READ);

FILE *const stdin = &wdos_stdin_stream;
FILE *const stdout = &wdos_stdout_stream;
FILE *const stderr = &wdos_stderr_stream;

extern char __bss_start[];
extern char __bss_end[];
extern void __libc_init_array(void);
extern int main(int argc, char **argv);

void wdos_program_start(int argc, char **argv) {
    for (char *cursor = __bss_start; cursor < __bss_end; cursor++) {
        *cursor = 0;
    }
    __libc_init_array();
    exit(main(argc, argv));
    for (;;) {
    }
}
