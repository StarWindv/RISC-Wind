/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * POSIX socket interface for wdos picolibc programs.  Operations are
 * forwarded to the wdos kernel network syscalls (the network stack lives in
 * the kernel), while the bare-metal picolibc layer in picolibc-wind talks to
 * Firmware/Network directly.
 */

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#include "../include/wdos_abi.h"

extern long wdos_syscall(long number, long a0, long a1, long a2, long a3, long a4);

#define WDOS_SOCKET_SLOTS 8

static long sys5(long number, long a0, long a1, long a2, long a3, long a4) {
    return wdos_syscall(number, a0, a1, a2, a3, a4);
}

static int wdos_socket_errno(long result) {
    long error = -result;
    switch (error) {
        case WDOS_EINVAL:
            return EINVAL;
        case WDOS_ENOMEM:
            return ENOMEM;
        case WDOS_EMFILE:
            return EMFILE;
        case WDOS_ENOENT:
            return ENOENT;
        case WDOS_EAGAIN:
            return EAGAIN;
        case WDOS_EADDRINUSE:
            return EADDRINUSE;
        case WDOS_ENETUNREACH:
            return ENETUNREACH;
        case WDOS_ECONNRESET:
            return ECONNRESET;
        case WDOS_ENOTCONN:
            return ENOTCONN;
        case WDOS_ETIMEDOUT:
            return ETIMEDOUT;
        case WDOS_ECONNREFUSED:
            return ECONNREFUSED;
        case WDOS_EHOSTUNREACH:
            return EHOSTUNREACH;
        default:
            return EIO;
    }
}

static int wdos_socket_valid(int fd) {
    if (fd < WDOS_SOCKET_FD_BASE || fd >= WDOS_SOCKET_FD_BASE + WDOS_SOCKET_SLOTS) {
        errno = EBADF;
        return -1;
    }
    return 0;
}

static int wdos_parse_address(
    const struct sockaddr *address,
    socklen_t length,
    uint32_t *ip,
    uint16_t *port
) {
    if (address == NULL || length < (socklen_t)sizeof(struct sockaddr_in)) {
        errno = EINVAL;
        return -1;
    }
    struct sockaddr_in copy;
    memcpy(&copy, address, sizeof(copy));
    if (copy.sin_family != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    *ip = ntohl(copy.sin_addr.s_addr);
    *port = ntohs(copy.sin_port);
    return 0;
}

static void wdos_write_address(
    struct sockaddr *address,
    socklen_t *length,
    uint32_t ip,
    uint16_t port
) {
    if (address == NULL || length == NULL) {
        return;
    }
    struct sockaddr_in value;
    memset(&value, 0, sizeof(value));
    value.sin_family = AF_INET;
    value.sin_port = htons(port);
    value.sin_addr.s_addr = htonl(ip);
    socklen_t actual = (socklen_t)sizeof(value);
    socklen_t copy_length = *length < actual ? *length : actual;
    memcpy(address, &value, copy_length);
    *length = actual;
}

int socket(int domain, int type, int protocol) {
    if (domain != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    if (type != SOCK_STREAM && type != SOCK_DGRAM) {
        errno = ESOCKTNOSUPPORT;
        return -1;
    }
    if (protocol == 0) {
        protocol = type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
    }
    if ((type == SOCK_STREAM && protocol != IPPROTO_TCP)
        || (type == SOCK_DGRAM && protocol != IPPROTO_UDP)) {
        errno = EPROTONOSUPPORT;
        return -1;
    }
    long result = sys5(WDOS_SYSCALL_SOCKET, type, 0, 0, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return (int)result;
}

int bind(int fd, const struct sockaddr *address, socklen_t length) {
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    uint32_t ip = 0;
    uint16_t port = 0;
    if (wdos_parse_address(address, length, &ip, &port) < 0) {
        return -1;
    }
    long result = sys5(WDOS_SYSCALL_BIND, fd, ip, port, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return 0;
}

int listen(int fd, int backlog) {
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    long result = sys5(WDOS_SYSCALL_LISTEN, fd, backlog, 0, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return 0;
}

int accept(int fd, struct sockaddr *address, socklen_t *length) {
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    uint64_t peer_ip = 0;
    uint64_t peer_port = 0;
    long result = sys5(WDOS_SYSCALL_ACCEPT, fd, (long)&peer_ip, (long)&peer_port, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    wdos_write_address(address, length, (uint32_t)peer_ip, (uint16_t)peer_port);
    return (int)result;
}

int connect(int fd, const struct sockaddr *address, socklen_t length) {
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    uint32_t ip = 0;
    uint16_t port = 0;
    if (wdos_parse_address(address, length, &ip, &port) < 0) {
        return -1;
    }
    long result = sys5(WDOS_SYSCALL_CONNECT, fd, ip, port, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return 0;
}

ssize_t send(int fd, const void *buffer, size_t length, int flags) {
    (void)flags;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    long result = sys5(WDOS_SYSCALL_SEND, fd, (long)(uintptr_t)buffer, (long)length, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return (ssize_t)result;
}

ssize_t recv(int fd, void *buffer, size_t length, int flags) {
    (void)flags;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    long result = sys5(WDOS_SYSCALL_RECV, fd, (long)(uintptr_t)buffer, (long)length, 0, 0);
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return (ssize_t)result;
}

ssize_t sendto(
    int fd,
    const void *buffer,
    size_t length,
    int flags,
    const struct sockaddr *address,
    socklen_t addrlen
) {
    (void)flags;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    uint32_t ip = 0;
    uint16_t port = 0;
    if (wdos_parse_address(address, addrlen, &ip, &port) < 0) {
        return -1;
    }
    long result = sys5(
        WDOS_SYSCALL_SENDTO,
        fd,
        (long)(uintptr_t)buffer,
        (long)length,
        ip,
        port
    );
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    return (ssize_t)result;
}

ssize_t recvfrom(
    int fd,
    void *buffer,
    size_t length,
    int flags,
    struct sockaddr *address,
    socklen_t *addrlen
) {
    (void)flags;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    uint64_t source_ip = 0;
    uint64_t source_port = 0;
    long result = sys5(
        WDOS_SYSCALL_RECVFROM,
        fd,
        (long)(uintptr_t)buffer,
        (long)length,
        (long)&source_ip,
        (long)&source_port
    );
    if (result < 0) {
        errno = wdos_socket_errno(result);
        return -1;
    }
    wdos_write_address(address, addrlen, (uint32_t)source_ip, (uint16_t)source_port);
    return (ssize_t)result;
}

int shutdown(int fd, int how) {
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    if (how == SHUT_RDWR) {
        return close(fd);
    }
    if (how != SHUT_RD && how != SHUT_WR) {
        errno = EINVAL;
        return -1;
    }
    errno = ENOSYS;
    return -1;
}

int setsockopt(int fd, int level, int option, const void *value, socklen_t length) {
    (void)value;
    (void)length;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    if (level == SOL_SOCKET
        && (option == SO_REUSEADDR || option == SO_BROADCAST || option == SO_KEEPALIVE)) {
        return 0;
    }
    errno = ENOPROTOOPT;
    return -1;
}

int getsockopt(int fd, int level, int option, void *value, socklen_t *length) {
    (void)level;
    (void)option;
    (void)value;
    (void)length;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    errno = ENOPROTOOPT;
    return -1;
}

int getsockname(int fd, struct sockaddr *address, socklen_t *length) {
    (void)address;
    (void)length;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    errno = ENOSYS;
    return -1;
}

int getpeername(int fd, struct sockaddr *address, socklen_t *length) {
    (void)address;
    (void)length;
    if (wdos_socket_valid(fd) < 0) {
        return -1;
    }
    errno = ENOSYS;
    return -1;
}

int inet_aton(const char *text, struct in_addr *output) {
    if (text == NULL || output == NULL) {
        return 0;
    }
    uint32_t result = 0;
    const char *cursor = text;
    for (int part = 0; part < 4; part++) {
        if (*cursor < '0' || *cursor > '9') {
            return 0;
        }
        uint32_t value = 0;
        while (*cursor >= '0' && *cursor <= '9') {
            value = value * 10U + (uint32_t)(*cursor - '0');
            if (value > 255U) {
                return 0;
            }
            cursor++;
        }
        result = (result << 8) | value;
        if (part < 3) {
            if (*cursor != '.') {
                return 0;
            }
            cursor++;
        }
    }
    if (*cursor != '\0') {
        return 0;
    }
    output->s_addr = htonl(result);
    return 1;
}

in_addr_t inet_addr(const char *text) {
    struct in_addr value;
    if (!inet_aton(text, &value)) {
        return INADDR_NONE;
    }
    return value.s_addr;
}

char *inet_ntoa(struct in_addr address) {
    static char buffer[16];
    uint32_t value = ntohl(address.s_addr);
    unsigned char parts[4];
    parts[0] = (unsigned char)(value >> 24);
    parts[1] = (unsigned char)(value >> 16);
    parts[2] = (unsigned char)(value >> 8);
    parts[3] = (unsigned char)value;
    size_t position = 0;
    for (int index = 0; index < 4; index++) {
        if (parts[index] >= 100) {
            buffer[position++] = (char)('0' + parts[index] / 100);
            buffer[position++] = (char)('0' + (parts[index] / 10) % 10);
            buffer[position++] = (char)('0' + parts[index] % 10);
        } else if (parts[index] >= 10) {
            buffer[position++] = (char)('0' + parts[index] / 10);
            buffer[position++] = (char)('0' + parts[index] % 10);
        } else {
            buffer[position++] = (char)('0' + parts[index]);
        }
        if (index < 3) {
            buffer[position++] = '.';
        }
    }
    buffer[position] = '\0';
    return buffer;
}

int inet_pton(int family, const char *source, void *destination) {
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    struct in_addr value;
    if (!inet_aton(source, &value)) {
        return 0;
    }
    memcpy(destination, &value, sizeof(value));
    return 1;
}

const char *inet_ntop(int family, const void *source, char *destination, socklen_t size) {
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    struct in_addr value;
    memcpy(&value, source, sizeof(value));
    char scratch[16];
    char *text = inet_ntoa(value);
    size_t length = strlen(text) + 1;
    memcpy(scratch, text, length);
    if (destination == NULL || size < (socklen_t)length) {
        errno = ENOSPC;
        return NULL;
    }
    memcpy(destination, scratch, length);
    return destination;
}

struct wdos_addrinfo_alloc {
    struct addrinfo info;
    struct sockaddr_in address;
};

static struct addrinfo *wdos_make_addrinfo(uint32_t ip, uint16_t port, int socktype, int protocol) {
    struct wdos_addrinfo_alloc *alloc = (struct wdos_addrinfo_alloc *)calloc(1, sizeof(*alloc));
    if (alloc == NULL) {
        return NULL;
    }
    alloc->info.ai_family = AF_INET;
    alloc->info.ai_socktype = socktype;
    alloc->info.ai_protocol = protocol;
    alloc->info.ai_addrlen = (socklen_t)sizeof(alloc->address);
    alloc->info.ai_addr = (struct sockaddr *)&alloc->address;
    alloc->address.sin_family = AF_INET;
    alloc->address.sin_port = htons(port);
    alloc->address.sin_addr.s_addr = htonl(ip);
    return &alloc->info;
}

static int wdos_parse_service(const char *service, uint16_t *port_out) {
    if (service == NULL || *service == '\0') {
        *port_out = 0;
        return 0;
    }
    unsigned long value = 0;
    const char *cursor = service;
    while (*cursor != '\0') {
        if (*cursor < '0' || *cursor > '9') {
            value = 0;
            break;
        }
        value = value * 10UL + (unsigned long)(*cursor - '0');
        if (value > 65535UL) {
            return -1;
        }
        cursor++;
        if (*cursor == '\0') {
            *port_out = (uint16_t)value;
            return 0;
        }
    }
    if (strcmp(service, "http") == 0) {
        *port_out = 80;
        return 0;
    }
    if (strcmp(service, "https") == 0) {
        *port_out = 443;
        return 0;
    }
    if (strcmp(service, "domain") == 0 || strcmp(service, "dns") == 0) {
        *port_out = 53;
        return 0;
    }
    if (strcmp(service, "echo") == 0) {
        *port_out = 7;
        return 0;
    }
    if (strcmp(service, "ftp") == 0) {
        *port_out = 21;
        return 0;
    }
    return -1;
}

int getaddrinfo(
    const char *node,
    const char *service,
    const struct addrinfo *hints,
    struct addrinfo **result_out
) {
    if (result_out == NULL) {
        return EAI_FAIL;
    }
    *result_out = NULL;
    int flags = 0;
    int family = AF_UNSPEC;
    int socktype = 0;
    int protocol = 0;
    if (hints != NULL) {
        flags = hints->ai_flags;
        family = hints->ai_family;
        socktype = hints->ai_socktype;
        protocol = hints->ai_protocol;
    }
    if (family != AF_UNSPEC && family != AF_INET) {
        return EAI_FAMILY;
    }
    if (socktype != 0 && socktype != SOCK_STREAM && socktype != SOCK_DGRAM) {
        return EAI_SOCKTYPE;
    }
    if (protocol != 0 && protocol != IPPROTO_TCP && protocol != IPPROTO_UDP) {
        return EAI_SOCKTYPE;
    }
    if (socktype == 0) {
        if (protocol == IPPROTO_TCP) {
            socktype = SOCK_STREAM;
        } else if (protocol == IPPROTO_UDP) {
            socktype = SOCK_DGRAM;
        }
    }
    if (protocol == 0) {
        if (socktype == SOCK_STREAM) {
            protocol = IPPROTO_TCP;
        } else if (socktype == SOCK_DGRAM) {
            protocol = IPPROTO_UDP;
        }
    }
    uint16_t port = 0;
    if (wdos_parse_service(service, &port) < 0) {
        return (flags & AI_NUMERICSERV) != 0 ? EAI_NONAME : EAI_SERVICE;
    }
    uint32_t ip = 0;
    if (node == NULL || *node == '\0') {
        ip = (flags & AI_PASSIVE) != 0 ? 0U : 0x7F000001U;
    } else {
        struct in_addr numeric;
        if (inet_aton(node, &numeric)) {
            ip = ntohl(numeric.s_addr);
        } else if ((flags & AI_NUMERICHOST) != 0) {
            return EAI_NONAME;
        } else if (strcmp(node, "localhost") == 0) {
            ip = 0x7F000001U;
        } else {
            uint64_t resolved = 0;
            long result = sys5(
                WDOS_SYSCALL_RESOLVE,
                (long)(uintptr_t)node,
                (long)&resolved,
                0,
                0,
                0
            );
            if (result < 0) {
                int error = wdos_socket_errno(result);
                if (error == ENOENT) {
                    return EAI_NONAME;
                }
                if (error == ETIMEDOUT || error == EAGAIN) {
                    return EAI_AGAIN;
                }
                return EAI_FAIL;
            }
            ip = (uint32_t)resolved;
        }
    }
    struct addrinfo *head = NULL;
    struct addrinfo *tail = NULL;
    int types[2] = { socktype, 0 };
    if (socktype == 0) {
        types[0] = SOCK_STREAM;
        types[1] = SOCK_DGRAM;
    }
    for (int index = 0; index < 2 && types[index] != 0; index++) {
        int entry_protocol = types[index] == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
        if (protocol != 0 && protocol != entry_protocol) {
            continue;
        }
        struct addrinfo *entry = wdos_make_addrinfo(ip, port, types[index], entry_protocol);
        if (entry == NULL) {
            freeaddrinfo(head);
            return EAI_MEMORY;
        }
        if (head == NULL) {
            head = entry;
        } else {
            tail->ai_next = entry;
        }
        tail = entry;
    }
    if (head == NULL) {
        return EAI_SOCKTYPE;
    }
    *result_out = head;
    return 0;
}

void freeaddrinfo(struct addrinfo *res) {
    while (res != NULL) {
        struct addrinfo *next = res->ai_next;
        free(res);
        res = next;
    }
}

const char *gai_strerror(int code) {
    switch (code) {
        case 0:
            return "no error";
        case EAI_BADFLAGS:
            return "invalid flags";
        case EAI_NONAME:
            return "name or service not known";
        case EAI_AGAIN:
            return "temporary failure in name resolution";
        case EAI_FAIL:
            return "non-recoverable failure in name resolution";
        case EAI_FAMILY:
            return "address family not supported";
        case EAI_SOCKTYPE:
            return "socket type not supported";
        case EAI_SERVICE:
            return "service not supported";
        case EAI_MEMORY:
            return "out of memory";
        case EAI_SYSTEM:
            return "system error";
        default:
            return "unknown error";
    }
}

struct hostent *gethostbyname(const char *name) {
    static char host_name[256];
    static char *aliases[1] = { NULL };
    static struct in_addr host_address;
    static char *addresses[2] = { NULL, NULL };
    static struct hostent entry;
    if (name == NULL || *name == '\0') {
        return NULL;
    }
    size_t length = strlen(name);
    if (length >= sizeof(host_name)) {
        return NULL;
    }
    memcpy(host_name, name, length + 1);
    if (inet_aton(name, &host_address)) {
        /* numeric address already stored */
    } else if (strcmp(name, "localhost") == 0) {
        host_address.s_addr = htonl(0x7F000001U);
    } else {
        uint64_t resolved = 0;
        long result = sys5(
            WDOS_SYSCALL_RESOLVE,
            (long)(uintptr_t)name,
            (long)&resolved,
            0,
            0,
            0
        );
        if (result < 0) {
            return NULL;
        }
        host_address.s_addr = htonl((uint32_t)resolved);
    }
    addresses[0] = (char *)&host_address;
    addresses[1] = NULL;
    entry.h_name = host_name;
    entry.h_aliases = aliases;
    entry.h_addrtype = AF_INET;
    entry.h_length = (int)sizeof(struct in_addr);
    entry.h_addr_list = addresses;
    return &entry;
}
