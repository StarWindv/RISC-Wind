#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wbuiltin-macro-redefined"
#endif
#define __has_attribute(x) 0
#ifdef __clang__
#pragma clang diagnostic pop
#endif

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdio-posix.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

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

int rename(const char *oldpath, const char *newpath) {
    if (oldpath == NULL || newpath == NULL) {
        errno = EINVAL;
        return -1;
    }
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_RENAME,
        (long)(uintptr_t)oldpath,
        (long)(uintptr_t)newpath,
        0,
        0,
        0
    ));
}

int mkdir(const char *path, mode_t mode) {
    (void)mode;
    if (path == NULL) {
        errno = EINVAL;
        return -1;
    }
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_MKDIR,
        (long)(uintptr_t)path,
        0,
        0,
        0,
        0
    ));
}

int rmdir(const char *path) {
    if (path == NULL) {
        errno = EINVAL;
        return -1;
    }
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_RMDIR,
        (long)(uintptr_t)path,
        0,
        0,
        0,
        0
    ));
}

int chmod(const char *path, mode_t mode) {
    (void)path;
    (void)mode;
    return 0;
}

int utime(const char *path, const struct utimbuf *times) {
    if (path == NULL) {
        errno = EINVAL;
        return -1;
    }
    uint64_t atime = 0;
    uint64_t mtime = 0;
    if (times != NULL) {
        if (times->actime < 0 || times->modtime < 0) {
            errno = EINVAL;
            return -1;
        }
        atime = (uint64_t)times->actime;
        mtime = (uint64_t)times->modtime;
    } else {
        struct timeval now;
        if (gettimeofday(&now, NULL) != 0) {
            return -1;
        }
        atime = (uint64_t)now.tv_sec;
        mtime = atime;
    }
    return (int)syscall_or_errno(raw_syscall(
        WDOS_SYSCALL_UTIME,
        (long)(uintptr_t)path,
        (long)atime,
        (long)mtime,
        0,
        0
    ));
}

char *mkdtemp(char *path) {
    static uint64_t counter = 0;
    if (path == NULL) {
        errno = EINVAL;
        return NULL;
    }
    size_t length = strlen(path);
    if (length < 6) {
        errno = EINVAL;
        return NULL;
    }
    char *suffix = path + length - 6;
    if (memcmp(suffix, "XXXXXX", 6) != 0) {
        errno = EINVAL;
        return NULL;
    }
    const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (unsigned int attempt = 0; attempt < 128; attempt++) {
        uint64_t value = counter++;
        struct timeval now;
        if (gettimeofday(&now, NULL) == 0) {
            value ^= ((uint64_t)now.tv_sec << 32) ^ (uint64_t)now.tv_usec;
        }
        for (unsigned int index = 0; index < 6; index++) {
            unsigned int sample = (unsigned int)((value >> (index * 6)) % (sizeof(alphabet) - 1));
            suffix[index] = alphabet[sample];
        }
        if (mkdir(path, 0700) == 0) {
            return path;
        }
        if (errno != EEXIST) {
            return NULL;
        }
    }
    errno = EEXIST;
    return NULL;
}

static int wdos_stat_path(const char *path, WdosFileStat *output) {
    if (path == NULL || output == NULL) {
        errno = EINVAL;
        return -1;
    }
    long result = raw_syscall(
        WDOS_SYSCALL_STAT,
        (long)(uintptr_t)path,
        (long)(uintptr_t)output,
        0,
        0,
        0
    );
    if (result < 0) {
        errno = (int)(-result);
        return -1;
    }
    return 0;
}

static void wdos_fill_stat(struct stat *status, const WdosFileStat *source) {
    memset(status, 0, sizeof(*status));
    status->st_dev = 1;
    status->st_ino = (ino_t)source->inode;
    status->st_mode = (mode_t)source->mode;
    status->st_nlink = (nlink_t)source->links_count;
    status->st_size = (off_t)source->size;
    status->st_blksize = 4096;
    status->st_blocks = (blkcnt_t)((source->blocks_bytes + 511ULL) / 512ULL);
    status->st_atim.tv_sec = (time_t)source->atime;
    status->st_atim.tv_nsec = 0;
    status->st_mtim.tv_sec = (time_t)source->mtime;
    status->st_mtim.tv_nsec = 0;
    status->st_ctim.tv_sec = (time_t)source->ctime;
    status->st_ctim.tv_nsec = 0;
}

int stat(const char *path, struct stat *status) {
    if (status == NULL) {
        errno = EINVAL;
        return -1;
    }
    WdosFileStat wdos_status;
    memset(&wdos_status, 0, sizeof(wdos_status));
    if (wdos_stat_path(path, &wdos_status) != 0) {
        return -1;
    }
    wdos_fill_stat(status, &wdos_status);
    return 0;
}

int lstat(const char *path, struct stat *status) {
    return stat(path, status);
}

DIR *opendir(const char *name) {
    WdosFileStat status;
    memset(&status, 0, sizeof(status));
    if (wdos_stat_path(name, &status) != 0) {
        return NULL;
    }
    if ((status.mode & S_IFMT) != S_IFDIR) {
        errno = ENOTDIR;
        return NULL;
    }
    DIR *directory = (DIR *)calloc(1, sizeof(*directory));
    if (directory == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    directory->fd = (int)status.inode;
    directory->offset = 0;
    return directory;
}

struct dirent *readdir(DIR *directory) {
    WdosDirEntry entry;
    if (directory == NULL) {
        errno = EINVAL;
        return NULL;
    }
    memset(&entry, 0, sizeof(entry));
    long result = raw_syscall(
        WDOS_SYSCALL_READDIR,
        (long)directory->fd,
        (long)directory->offset,
        (long)(uintptr_t)&entry,
        0,
        0
    );
    if (result < 0) {
        errno = (int)(-result);
        return NULL;
    }
    if (result == 1) {
        return NULL;
    }
    directory->offset++;
    memset(&directory->dirent, 0, sizeof(directory->dirent));
    directory->dirent.d_ino = (ino_t)entry.inode;
    uint32_t type = entry.mode & S_IFMT;
    if (type == S_IFDIR) {
        directory->dirent.d_type = DT_DIR;
    } else if (type == S_IFREG) {
        directory->dirent.d_type = DT_REG;
    } else if (type == S_IFLNK) {
        directory->dirent.d_type = DT_LNK;
    } else {
        directory->dirent.d_type = DT_UNKNOWN;
    }
    size_t length = strlen(entry.name);
    if (length >= sizeof(directory->dirent.d_name)) {
        length = sizeof(directory->dirent.d_name) - 1;
    }
    memcpy(directory->dirent.d_name, entry.name, length);
    directory->dirent.d_name[length] = '\0';
    return &directory->dirent;
}

int closedir(DIR *directory) {
    if (directory == NULL) {
        errno = EINVAL;
        return -1;
    }
    free(directory);
    return 0;
}

int system(const char *command) {
    if (command == NULL) {
        return 0;
    }
    errno = ENOSYS;
    return -1;
}

int isatty(int fd) {
    if (fd < 0 || fd > 2) {
        errno = EBADF;
        return 0;
    }
    long result = raw_syscall(
        WDOS_SYSCALL_IOCTL,
        (long)fd,
        WDOS_IOCTL_ISATTY,
        0,
        0,
        0
    );
    if (result < 0) {
        errno = (int)(-result);
        return 0;
    }
    return result != 0;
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
    uint64_t result[2] = { 0, 0 };
    long status = raw_syscall(WDOS_SYSCALL_TIME, (long)(uintptr_t)result, 0, 0, 0, 0);
    if (status < 0) {
        errno = (int)(-status);
        return -1;
    }
    now->tv_sec = (time_t)result[0];
    now->tv_usec = (suseconds_t)(result[1] / 1000ULL);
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

// picolibc's <sys/param.h> uses HZ=60 for the traditional times() tick rate.
// wdos is single-tasking, so process time is approximated by elapsed clock time.
#define WDOS_TIMES_HZ 60ULL

clock_t times(struct tms *buffer) {
    struct timeval now;
    if (gettimeofday(&now, NULL) != 0) {
        return (clock_t)-1;
    }
    uint64_t microseconds = (uint64_t)now.tv_sec * 1000000ULL + (uint64_t)now.tv_usec;
    uint64_t ticks = (microseconds * WDOS_TIMES_HZ) / 1000000ULL;
    if (buffer != NULL) {
        buffer->tms_utime = (clock_t)ticks;
        buffer->tms_stime = 0;
        buffer->tms_cutime = 0;
        buffer->tms_cstime = 0;
    }
    return (clock_t)ticks;
}

clock_t clock(void) {
    static bool started = false;
    static struct timeval start;
    struct timeval now;
    if (gettimeofday(&now, NULL) != 0) {
        return (clock_t)-1;
    }
    if (!started) {
        start = now;
        started = true;
    }
    int64_t microseconds = (int64_t)(now.tv_sec - start.tv_sec) * 1000000LL
        + (int64_t)(now.tv_usec - start.tv_usec);
    if (microseconds < 0) {
        microseconds = 0;
    }
    return (clock_t)((microseconds * (int64_t)CLOCKS_PER_SEC) / 1000000LL);
}

int getentropy(void *buffer, size_t length) {
    if (length > 256) {
        errno = EIO;
        return -1;
    }
    if (length != 0 && buffer == NULL) {
        errno = EINVAL;
        return -1;
    }
    static uint64_t state = 0;
    uint8_t *out = (uint8_t *)buffer;
    if (state == 0) {
        struct timeval now;
        if (gettimeofday(&now, NULL) != 0) {
            return -1;
        }
        state = ((uint64_t)now.tv_sec << 32) ^ (uint64_t)now.tv_usec;
        state ^= (uint64_t)(uintptr_t)buffer * 0x9E3779B97F4A7C15ULL;
        if (state == 0) {
            state = 0x9E3779B97F4A7C15ULL;
        }
    }
    for (size_t index = 0; index < length; index += 8) {
        state += 0x9E3779B97F4A7C15ULL;
        uint64_t value = state;
        value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ULL;
        value = (value ^ (value >> 27)) * 0x94D049BB133111EBULL;
        value ^= value >> 31;
        for (size_t byte = 0; byte < 8 && index + byte < length; ++byte) {
            out[index + byte] = (uint8_t)(value >> (byte * 8));
        }
    }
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

static void wdos_stdio_flush_all(void);

void _exit(int status) {
    wdos_stdio_flush_all();
    raw_syscall(WDOS_SYSCALL_EXIT, (long)status, 0, 0, 0, 0);
    for (;;) {
    }
}

static char wdos_stdout_buffer[BUFSIZ];
static char wdos_stderr_buffer[1];
static char wdos_stdin_buffer[BUFSIZ];

/* The Wind LLVM backend cannot emit integer-to-pointer relocations in
 * global data, so the fd slots are patched at program startup. */
static struct __file_bufio wdos_stdout_stream =
    FDEV_SETUP_POSIX(0, wdos_stdout_buffer, BUFSIZ, __SWR, __BLBF);
static struct __file_bufio wdos_stderr_stream =
    FDEV_SETUP_POSIX(0, wdos_stderr_buffer, 1, __SWR, __BLBF);
static struct __file_bufio wdos_stdin_stream =
    FDEV_SETUP_POSIX(0, wdos_stdin_buffer, BUFSIZ, __SRD, 0);

FILE *const stdin = &wdos_stdin_stream.xfile.cfile.file;
FILE *const stdout = &wdos_stdout_stream.xfile.cfile.file;
FILE *const stderr = &wdos_stderr_stream.xfile.cfile.file;

/* picolibc is configured without its global stream registry, so exit-time
 * flushing of streams created by fopen/fdopen is handled here. Stream
 * functions are built without compiler nonnull attributes so that
 * fflush(NULL) remains well-defined and flushes every open stream. */

#define WDOS_MAX_STREAMS 32
static FILE *wdos_streams[WDOS_MAX_STREAMS];

static void wdos_stream_track(FILE *stream) {
    size_t i;
    for (i = 0; i < WDOS_MAX_STREAMS; ++i) {
        if (wdos_streams[i] == NULL) {
            wdos_streams[i] = stream;
            return;
        }
    }
}

static void wdos_stream_untrack(FILE *stream) {
    size_t i;
    for (i = 0; i < WDOS_MAX_STREAMS; ++i) {
        if (wdos_streams[i] == stream) {
            wdos_streams[i] = NULL;
            return;
        }
    }
}

static int wdos_flush_stream(FILE *stream) {
    if (stream->flush != NULL) {
        if (stream->flush(stream) < 0) {
            stream->flags |= __SERR;
            return EOF;
        }
        return 0;
    }
    stream->unget = 0;
    return 0;
}

static void wdos_stdio_flush_all(void) {
    size_t i;

    (void)wdos_flush_stream(stdout);
    (void)wdos_flush_stream(stderr);
    for (i = 0; i < WDOS_MAX_STREAMS; ++i) {
        if (wdos_streams[i] != NULL) {
            (void)wdos_flush_stream(wdos_streams[i]);
        }
    }
}

extern int __stdio_flags(const char *mode, int *optr);

FILE *fdopen(int fd, const char *mode) {
    struct __file_bufio *stream;
    int stdio_flags;
    int open_flags;
    char *buffer;

    stdio_flags = __stdio_flags(mode, &open_flags);
    if (stdio_flags == 0) {
        return NULL;
    }
    stream = calloc(1, sizeof(*stream) + BUFSIZ);
    if (stream == NULL) {
        return NULL;
    }
    buffer = (char *)(stream + 1);
    *stream = (struct __file_bufio)FDEV_SETUP_POSIX(
        fd, buffer, BUFSIZ, stdio_flags, __BFALL
    );
    if ((open_flags & O_APPEND) != 0) {
        (void)fseeko(&stream->xfile.cfile.file, 0, SEEK_END);
    }
    wdos_stream_track(&stream->xfile.cfile.file);
    return &stream->xfile.cfile.file;
}

FILE *fopen(const char *pathname, const char *mode) {
    FILE *stream;
    int stdio_flags;
    int open_flags;
    int fd;

    stdio_flags = __stdio_flags(mode, &open_flags);
    if (stdio_flags == 0) {
        return NULL;
    }
    fd = open(pathname, open_flags, 0666);
    if (fd < 0) {
        return NULL;
    }
    stream = fdopen(fd, mode);
    if (stream == NULL) {
        close(fd);
    }
    return stream;
}

int fclose(FILE *stream) {
    struct __file_close *file;
    int result = 0;

    if (stream == NULL) {
        errno = EINVAL;
        return EOF;
    }
    wdos_stream_untrack(stream);
    file = (struct __file_close *)stream;
    if ((stream->flags & __SCLOSE) != 0 && file->close != NULL) {
        int close_result = file->close(stream);
        if (close_result != 0) {
            result = close_result;
        }
    }
    return result;
}

int fflush(FILE *stream) {
    int result = 0;

    if (stream == NULL) {
        size_t i;
        if (wdos_flush_stream(stdout) != 0) {
            result = EOF;
        }
        if (wdos_flush_stream(stderr) != 0) {
            result = EOF;
        }
        for (i = 0; i < WDOS_MAX_STREAMS; ++i) {
            if (wdos_streams[i] != NULL && wdos_flush_stream(wdos_streams[i]) != 0) {
                result = EOF;
            }
        }
        return result;
    }
    return wdos_flush_stream(stream);
}


extern char __bss_start[];
extern char __bss_end[];
extern void __libc_init_array(void);
extern int main(int argc, char **argv);

void wdos_program_start(int argc, char **argv) {
    for (char *cursor = __bss_start; cursor < __bss_end; cursor++) {
        *cursor = 0;
    }
    wdos_stdin_stream.ptr = (void *)(intptr_t)0;
    wdos_stdout_stream.ptr = (void *)(intptr_t)1;
    wdos_stderr_stream.ptr = (void *)(intptr_t)2;
    __libc_init_array();
    exit(main(argc, argv));
    for (;;) {
    }
}
