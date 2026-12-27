// wdos program ABI shared by the kernel and program-side support libraries.
//
// Syscall convention (TRAP SOFT):
//   NR1 = syscall number, NR2..NR6 = arguments 0..4, result returned in NR1.
//   LR and TPR are preserved; other registers may be clobbered like a C
//   function call. Syscall number 0 (exit) returns control to the wdos shell;
//   argument 0 is the exit status.
//
// Program entry (wdos loader jump):
//   NR1 = argc, NR2 = argv (standard C argv array, argv[0] = image path).
#ifndef WDOS_ABI_H
#define WDOS_ABI_H

#define WDOS_SYSCALL_EXIT 0
#define WDOS_SYSCALL_OPEN 1
#define WDOS_SYSCALL_READ 2
#define WDOS_SYSCALL_WRITE 3
#define WDOS_SYSCALL_CLOSE 4
#define WDOS_SYSCALL_LSEEK 5
#define WDOS_SYSCALL_BRK 6
#define WDOS_SYSCALL_UNLINK 7
#define WDOS_SYSCALL_FTRUNCATE 8
#define WDOS_SYSCALL_IOCTL 9
#define WDOS_SYSCALL_RENAME 10
#define WDOS_SYSCALL_STAT 11
#define WDOS_SYSCALL_READDIR 12
#define WDOS_SYSCALL_TIME 13
#define WDOS_SYSCALL_SOCKET 14
#define WDOS_SYSCALL_BIND 15
#define WDOS_SYSCALL_LISTEN 16
#define WDOS_SYSCALL_ACCEPT 17
#define WDOS_SYSCALL_CONNECT 18
#define WDOS_SYSCALL_SEND 19
#define WDOS_SYSCALL_RECV 20
#define WDOS_SYSCALL_SENDTO 21
#define WDOS_SYSCALL_RECVFROM 22
#define WDOS_SYSCALL_RESOLVE 23
#define WDOS_SYSCALL_MKDIR 24
#define WDOS_SYSCALL_RMDIR 25
#define WDOS_SYSCALL_UTIME 26

#define WDOS_SOCKET_FD_BASE 1000
#define WDOS_SOCK_STREAM 1
#define WDOS_SOCK_DGRAM 2

// Returned by WDOS_SYSCALL_TIME: seconds since the Unix epoch and nanoseconds.
// Callers pass a pointer to this structure as argument 0.
typedef struct WdosTime {
    uint64_t seconds;
    uint64_t nanoseconds;
} WdosTime;

#define WDOS_NAME_MAX 256

// File metadata returned by WDOS_SYSCALL_STAT. The layout is fixed because it
// is copied directly between the kernel and program address spaces.
typedef struct WdosFileStat {
    uint32_t inode;
    uint32_t mode;
    uint32_t links_count;
    uint32_t file_type;
    uint64_t size;
    uint64_t blocks_bytes;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
} WdosFileStat;

// Directory entry returned by WDOS_SYSCALL_READDIR (index 0-based, excluding
// "." and "..").
typedef struct WdosDirEntry {
    char name[WDOS_NAME_MAX];
    uint32_t inode;
    uint32_t mode;
    uint32_t links_count;
    uint32_t file_type;
    uint64_t size;
    uint64_t blocks_bytes;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
} WdosDirEntry;

// WDOS_SYSCALL_MKDIR: arg0 = path; mode is ignored (wdos has no permissions).
// WDOS_SYSCALL_RMDIR: arg0 = path.
// WDOS_SYSCALL_UTIME: arg0 = path, arg1 = atime seconds, arg2 = mtime seconds.

// Terminal ioctl requests (WDOS_SYSCALL_IOCTL: arg0 = fd, arg1 = request,
// arg2 = request-specific scalar or packed mode value).
//
// GET_TERMIOS returns and SET_TERMIOS accepts:
//   bits 0..7   flags (WDOS_TTY_FLAG_*)
//   bits 8..15  VMIN
//   bits 16..23 VTIME
// GET_WINSIZE returns (rows << 16) | columns.
#define WDOS_IOCTL_GET_TERMIOS 1
#define WDOS_IOCTL_SET_TERMIOS 2
#define WDOS_IOCTL_GET_WINSIZE 3
#define WDOS_IOCTL_ISATTY 4

#define WDOS_TTY_FLAG_CANONICAL 0x01
#define WDOS_TTY_FLAG_ECHO 0x02

// Fallback terminal geometry used when the terminal device reports no size.
#define WDOS_TTY_COLUMNS 80
#define WDOS_TTY_ROWS 24

#define WDOS_O_RDONLY 0
#define WDOS_O_WRONLY 1
#define WDOS_O_RDWR 2
#define WDOS_O_ACCMODE 3
#define WDOS_O_CREAT 0100
#define WDOS_O_EXCL 0200
#define WDOS_O_TRUNC 01000
#define WDOS_O_APPEND 02000

#define WDOS_SEEK_SET 0
#define WDOS_SEEK_CUR 1
#define WDOS_SEEK_END 2

#define WDOS_EPERM 1
#define WDOS_ENOENT 2
#define WDOS_EIO 5
#define WDOS_EBADF 9
#define WDOS_ENOMEM 12
#define WDOS_EACCES 13
#define WDOS_EEXIST 17
#define WDOS_ENOTDIR 20
#define WDOS_EISDIR 21
#define WDOS_EINVAL 22
#define WDOS_EMFILE 24
#define WDOS_ENOTTY 25
#define WDOS_EFBIG 27
#define WDOS_ENOSPC 28
#define WDOS_ESPIPE 29
#define WDOS_ERANGE 34
#define WDOS_ENOSYS 88
#define WDOS_ENOTEMPTY 90
#define WDOS_ENAMETOOLONG 91
#define WDOS_EAGAIN 11
#define WDOS_EOPNOTSUPP 95
#define WDOS_EPROTONOSUPPORT 93
#define WDOS_EADDRINUSE 98
#define WDOS_ENETUNREACH 101
#define WDOS_ECONNRESET 104
#define WDOS_ENOTCONN 107
#define WDOS_ETIMEDOUT 110
#define WDOS_ECONNREFUSED 111
#define WDOS_EHOSTUNREACH 113

#endif
