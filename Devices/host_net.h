// Host socket portability helpers for Windows (Winsock) and POSIX (BSD sockets).
// Host-only header; never include in freestanding guest/firmware code.
// SPDX-License-Identifier: Apache-2.0
// Modifications: Added POSIX socket compatibility layer for macOS/Linux (2026).

#ifndef HOST_NET_H
#define HOST_NET_H

#include "../Image/host_platform.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef FD_SETSIZE
#define FD_SETSIZE 512
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

typedef int host_socklen_t;

static inline bool host_net_startup(void) {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

static inline void host_net_cleanup(void) {
    WSACleanup();
}

static inline int host_net_last_error(void) {
    return WSAGetLastError();
}

static inline void host_net_set_recv_timeout_ms(SOCKET sock, uint32_t timeout_ms) {
    DWORD value = (DWORD)timeout_ms;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&value, (int)sizeof(value));
}

static inline void host_net_set_both_timeout_ms(SOCKET sock, uint32_t timeout_ms) {
    DWORD value = (DWORD)timeout_ms;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&value, (int)sizeof(value));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&value, (int)sizeof(value));
}

static inline int host_net_set_nonblocking(SOCKET sock) {
    u_long mode = 1;
    return ioctlsocket(sock, FIONBIO, &mode) == 0;
}

static inline int host_net_shutdown_both(SOCKET sock) {
    return shutdown(sock, SD_BOTH);
}

static inline int host_net_select(
    int nfds,
    fd_set *readfds,
    fd_set *writefds,
    fd_set *exceptfds,
    struct timeval *timeout
) {
    return select(nfds, readfds, writefds, exceptfds, timeout);
}

static inline bool host_net_error_is_wouldblock(int error) {
    return error == WSAEWOULDBLOCK || error == WSAEINTR;
}

static inline bool host_net_error_is_inprogress(int error) {
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}

#else

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

typedef int SOCKET;
typedef socklen_t host_socklen_t;

#ifndef INVALID_SOCKET
#define INVALID_SOCKET (-1)
#endif
#ifndef SOCKET_ERROR
#define SOCKET_ERROR (-1)
#endif
#ifndef SD_RECEIVE
#define SD_RECEIVE SHUT_RD
#endif
#ifndef SD_SEND
#define SD_SEND SHUT_WR
#endif
#ifndef SD_BOTH
#define SD_BOTH SHUT_RDWR
#endif

#define closesocket(fd) close(fd)

#define WSAEINTR EINTR
#define WSAEWOULDBLOCK EAGAIN
#define WSAEINPROGRESS EINPROGRESS
#define WSAEALREADY EALREADY
#define WSAENOTSOCK EBADF
#define WSAEDESTADDRREQ EDESTADDRREQ
#define WSAEMSGSIZE EMSGSIZE
#define WSAEPROTOTYPE EPROTOTYPE
#define WSAENOPROTOOPT ENOPROTOOPT
#define WSAEPROTONOSUPPORT EPROTONOSUPPORT
#define WSAESOCKTNOSUPPORT ESOCKTNOSUPPORT
#define WSAEOPNOTSUPP EOPNOTSUPP
#define WSAEPFNOSUPPORT EPFNOSUPPORT
#define WSAEAFNOSUPPORT EAFNOSUPPORT
#define WSAEADDRINUSE EADDRINUSE
#define WSAEADDRNOTAVAIL EADDRNOTAVAIL
#define WSAENETDOWN ENETDOWN
#define WSAENETUNREACH ENETUNREACH
#define WSAENETRESET ENETRESET
#define WSAECONNABORTED ECONNABORTED
#define WSAECONNRESET ECONNRESET
#define WSAENOBUFS ENOBUFS
#define WSAEISCONN EISCONN
#define WSAENOTCONN ENOTCONN
#define WSAESHUTDOWN ESHUTDOWN
#define WSAETIMEDOUT ETIMEDOUT
#define WSAECONNREFUSED ECONNREFUSED
#define WSAEHOSTDOWN EHOSTDOWN
#define WSAEHOSTUNREACH EHOSTUNREACH
#define WSAEMFILE EMFILE
#define WSAEACCES EACCES
#define WSAEINVAL EINVAL
#define WSANOTINITIALISED (-10093)

static inline bool host_net_startup(void) {
    return true;
}

static inline void host_net_cleanup(void) {
}

static inline int host_net_last_error(void) {
    return errno;
}

static inline void host_net_set_recv_timeout_ms(SOCKET sock, uint32_t timeout_ms) {
    struct timeval tv;
    tv.tv_sec = (time_t)(timeout_ms / 1000U);
    tv.tv_usec = (suseconds_t)((timeout_ms % 1000U) * 1000U);
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, (socklen_t)sizeof(tv));
}

static inline void host_net_set_both_timeout_ms(SOCKET sock, uint32_t timeout_ms) {
    struct timeval tv;
    tv.tv_sec = (time_t)(timeout_ms / 1000U);
    tv.tv_usec = (suseconds_t)((timeout_ms % 1000U) * 1000U);
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, (socklen_t)sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, (socklen_t)sizeof(tv));
}

static inline bool host_net_set_nonblocking(SOCKET sock) {
    int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return fcntl(sock, F_SETFL, flags | O_NONBLOCK) == 0;
}

static inline int host_net_shutdown_both(SOCKET sock) {
    return shutdown(sock, SHUT_RDWR);
}

static inline int host_net_select(
    int nfds,
    fd_set *readfds,
    fd_set *writefds,
    fd_set *exceptfds,
    struct timeval *timeout
) {
    return select(nfds, readfds, writefds, exceptfds, timeout);
}

static inline bool host_net_error_is_wouldblock(int error) {
    return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
}

static inline bool host_net_error_is_inprogress(int error) {
    return error == EINPROGRESS || error == EAGAIN || error == EWOULDBLOCK;
}

#endif

#endif // HOST_NET_H
