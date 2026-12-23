#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <termios.h>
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

int ftruncate(int fd, off_t length) {
    if (length < 0) {
        errno = EINVAL;
        return -1;
    }
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_FTRUNCATE,
        (long)fd,
        (long)length,
        0,
        0,
        0
    ));
}

int isatty(int fd) {
    if (fd >= 0 && fd <= 2) {
        return 1;
    }
    errno = EBADF;
    return 0;
}

static struct termios wdos_termios;
static bool wdos_termios_initialized = false;

static void wdos_termios_ensure(void) {
    if (wdos_termios_initialized) {
        return;
    }
    memset(&wdos_termios, 0, sizeof(wdos_termios));
    wdos_termios.c_iflag = ICRNL | IXON;
    wdos_termios.c_oflag = OPOST | ONLCR;
    wdos_termios.c_cflag = CS8 | CREAD;
    wdos_termios.c_lflag = ECHO | ICANON | ISIG | IEXTEN;
    wdos_termios.c_cc[VEOF] = 0x04;
    wdos_termios.c_cc[VERASE] = 0x7F;
    wdos_termios.c_cc[VINTR] = 0x03;
    wdos_termios.c_cc[VKILL] = 0x15;
    wdos_termios.c_cc[VMIN] = 1;
    wdos_termios.c_cc[VTIME] = 0;
    wdos_termios_initialized = true;
}

static bool wdos_console_fd(int fd) {
    return fd >= 0 && fd <= 2;
}

int tcgetattr(int fd, struct termios *attributes) {
    if (!wdos_console_fd(fd) || attributes == NULL) {
        errno = ENOTTY;
        return -1;
    }
    long packed = raw_syscall(
        WDOS_SYSCALL_IOCTL,
        (long)fd,
        WDOS_IOCTL_GET_TERMIOS,
        0,
        0,
        0
    );
    if (packed < 0) {
        errno = (int)(-packed);
        return -1;
    }
    wdos_termios_ensure();
    wdos_termios.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    if (((uint32_t)packed & WDOS_TTY_FLAG_CANONICAL) != 0) {
        wdos_termios.c_lflag |= ICANON;
    }
    if (((uint32_t)packed & WDOS_TTY_FLAG_ECHO) != 0) {
        wdos_termios.c_lflag |= ECHO;
    }
    wdos_termios.c_cc[VMIN] = (cc_t)((packed >> 8) & 0xFF);
    wdos_termios.c_cc[VTIME] = (cc_t)((packed >> 16) & 0xFF);
    *attributes = wdos_termios;
    return 0;
}

int tcsetattr(int fd, int actions, const struct termios *attributes) {
    if (!wdos_console_fd(fd)) {
        errno = ENOTTY;
        return -1;
    }
    if (actions != TCSANOW && actions != TCSADRAIN && actions != TCSAFLUSH) {
        errno = EINVAL;
        return -1;
    }
    if (attributes == NULL) {
        errno = EINVAL;
        return -1;
    }
    wdos_termios_ensure();
    wdos_termios = *attributes;
    uint32_t packed = (uint32_t)attributes->c_cc[VMIN] << 8
        | (uint32_t)attributes->c_cc[VTIME] << 16;
    if ((attributes->c_lflag & ICANON) != 0) {
        packed |= WDOS_TTY_FLAG_CANONICAL;
    }
    if ((attributes->c_lflag & ECHO) != 0) {
        packed |= WDOS_TTY_FLAG_ECHO;
    }
    long result = raw_syscall(
        WDOS_SYSCALL_IOCTL,
        (long)fd,
        WDOS_IOCTL_SET_TERMIOS,
        (long)packed,
        0,
        0
    );
    if (result < 0) {
        errno = (int)(-result);
        return -1;
    }
    return 0;
}

int ioctl(int fd, unsigned long op, void *param) {
    if (op == TIOCGWINSZ) {
        if (!wdos_console_fd(fd)) {
            errno = ENOTTY;
            return -1;
        }
        if (param == NULL) {
            errno = EINVAL;
            return -1;
        }
        long packed = raw_syscall(
            WDOS_SYSCALL_IOCTL,
            (long)fd,
            WDOS_IOCTL_GET_WINSIZE,
            0,
            0,
            0
        );
        if (packed < 0) {
            errno = (int)(-packed);
            return -1;
        }
        struct winsize *size = (struct winsize *)param;
        memset(size, 0, sizeof(*size));
        size->ws_row = (unsigned short)(((unsigned long)packed >> 16) & 0xFFFFUL);
        size->ws_col = (unsigned short)((unsigned long)packed & 0xFFFFUL);
        return 0;
    }
    errno = ENOTTY;
    return -1;
}

int gettimeofday(struct timeval *__restrict now, void *__restrict tz) {
    (void)tz;
    if (now == NULL) {
        errno = EINVAL;
        return -1;
    }
    uint64_t mmio_base = *(volatile uint64_t *)(uintptr_t)0x18ULL;
    if (mmio_base == 0) {
        mmio_base = 0x10000000ULL;
    }
    uint64_t frequency = *(volatile uint64_t *)(uintptr_t)(mmio_base + 0x1000ULL);
    if (frequency == 0) {
        frequency = 1000000ULL;
    }
    uint64_t ticks = *(volatile uint64_t *)(uintptr_t)(mmio_base + 0x1010ULL);
    now->tv_sec = (time_t)(ticks / frequency);
    now->tv_usec = (suseconds_t)(((ticks % frequency) * 1000000ULL) / frequency);
    return 0;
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
