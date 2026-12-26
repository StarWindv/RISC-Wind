#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

#define WIND_NO_PARENT 0xFFU

struct WindSocket wind_sockets[WIND_NET_MAX_SOCKETS];
static uint16_t wind_ephemeral_next = 49152;

void wind_socket_reset(struct WindSocket *socket) {
    wind_memset(socket, 0, sizeof(*socket));
    socket->listener_parent = WIND_NO_PARENT;
    socket->peer_mss = WIND_NET_DEFAULT_MSS;
    socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
}

void wind_socket_reset_all(void) {
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        wind_socket_reset(&wind_sockets[index]);
    }
}

void wind_net_reset_sockets(void) {
    wind_socket_reset_all();
}

int wind_socket_index_of(struct WindSocket *socket) {
    if (socket < &wind_sockets[0] || socket >= &wind_sockets[WIND_NET_MAX_SOCKETS]) {
        return -1;
    }
    return (int)(socket - &wind_sockets[0]);
}

struct WindSocket *wind_socket_lookup(int fd) {
    if (fd < 0 || fd >= (int)WIND_NET_MAX_SOCKETS) {
        return NULL;
    }
    struct WindSocket *socket = &wind_sockets[fd];
    if (!socket->used || socket->app_closed) {
        return NULL;
    }
    return socket;
}

struct WindSocket *wind_socket_allocate(int type) {
    struct WindSocket *candidate = NULL;
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        if (!wind_sockets[index].used) {
            candidate = &wind_sockets[index];
            break;
        }
    }
    if (candidate == NULL) {
        for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
            struct WindSocket *socket = &wind_sockets[index];
            if (socket->used && socket->app_closed && socket->tcp_state == WIND_TCP_TIME_WAIT) {
                candidate = socket;
                break;
            }
        }
    }
    if (candidate == NULL) {
        return NULL;
    }
    wind_socket_reset(candidate);
    candidate->used = true;
    candidate->type = (uint8_t)type;
    return candidate;
}

struct WindSocket *wind_socket_find_udp(uint32_t destination_ip, uint16_t destination_port) {
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        struct WindSocket *socket = &wind_sockets[index];
        if (!socket->used || socket->type != WIND_NET_SOCK_DGRAM || socket->local_port != destination_port) {
            continue;
        }
        if (socket->local_ip != 0 && socket->local_ip != destination_ip) {
            continue;
        }
        return socket;
    }
    return NULL;
}

struct WindSocket *wind_socket_find_listener(uint32_t destination_ip, uint16_t destination_port) {
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        struct WindSocket *socket = &wind_sockets[index];
        if (!socket->used || socket->type != WIND_NET_SOCK_STREAM
            || socket->tcp_state != WIND_TCP_LISTEN || socket->local_port != destination_port) {
            continue;
        }
        if (socket->local_ip != 0 && socket->local_ip != destination_ip) {
            continue;
        }
        return socket;
    }
    return NULL;
}

struct WindSocket *wind_socket_find_tcp(
    uint32_t local_ip,
    uint16_t local_port,
    uint32_t peer_ip,
    uint16_t peer_port
) {
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        struct WindSocket *socket = &wind_sockets[index];
        if (!socket->used || socket->type != WIND_NET_SOCK_STREAM
            || socket->tcp_state == WIND_TCP_LISTEN) {
            continue;
        }
        if (socket->local_port != local_port || socket->peer_port != peer_port
            || socket->peer_ip != peer_ip) {
            continue;
        }
        if (socket->local_ip != 0 && socket->local_ip != local_ip) {
            continue;
        }
        return socket;
    }
    return NULL;
}

uint16_t wind_socket_allocate_port(int type) {
    for (uint32_t attempt = 0; attempt < 16384; attempt++) {
        uint16_t port = wind_ephemeral_next++;
        if (wind_ephemeral_next < 49152) {
            wind_ephemeral_next = 49152;
        }
        bool used = false;
        for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
            struct WindSocket *socket = &wind_sockets[index];
            if (socket->used && socket->type == type && socket->local_port == port) {
                used = true;
                break;
            }
        }
        if (!used) {
            return port;
        }
    }
    return 0;
}

int wind_socket(int type) {
    if (wind_net_init() != WIND_NET_OK) {
        return WIND_NET_ERR_NETWORK;
    }
    if (type != WIND_NET_SOCK_STREAM && type != WIND_NET_SOCK_DGRAM) {
        return WIND_NET_ERR_INVALID;
    }
    struct WindSocket *socket = wind_socket_allocate(type);
    if (socket == NULL) {
        return WIND_NET_ERR_NO_SPACE;
    }
    return wind_socket_index_of(socket);
}

int wind_bind(int fd, uint32_t ip, uint16_t port) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL) {
        return WIND_NET_ERR_INVALID;
    }
    if (socket->type == WIND_NET_SOCK_STREAM && socket->tcp_state != WIND_TCP_CLOSED) {
        return WIND_NET_ERR_INVALID;
    }
    if (port == 0) {
        port = wind_socket_allocate_port(socket->type);
        if (port == 0) {
            return WIND_NET_ERR_NO_SPACE;
        }
    }
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        struct WindSocket *other = &wind_sockets[index];
        if (other == socket || !other->used || other->type != socket->type
            || other->local_port != port) {
            continue;
        }
        if (ip == 0 || other->local_ip == 0 || other->local_ip == ip) {
            return WIND_NET_ERR_IN_USE;
        }
    }
    socket->local_ip = ip;
    socket->local_port = port;
    return WIND_NET_OK;
}

int wind_listen(int fd, int backlog) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL || socket->type != WIND_NET_SOCK_STREAM || socket->local_port == 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (backlog <= 0) {
        backlog = 1;
    }
    if (backlog > 8) {
        backlog = 8;
    }
    socket->backlog = (uint8_t)backlog;
    socket->tcp_state = WIND_TCP_LISTEN;
    return WIND_NET_OK;
}

int wind_accept(int fd, uint32_t *peer_ip, uint16_t *peer_port) {
    struct WindSocket *listener = wind_socket_lookup(fd);
    if (listener == NULL || listener->type != WIND_NET_SOCK_STREAM
        || listener->tcp_state != WIND_TCP_LISTEN) {
        return WIND_NET_ERR_INVALID;
    }
    for (;;) {
        for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
            struct WindSocket *child = &wind_sockets[index];
            if (!child->used || child->listener_parent != (uint8_t)fd) {
                continue;
            }
            if (child->tcp_state == WIND_TCP_ESTABLISHED
                || child->tcp_state == WIND_TCP_CLOSE_WAIT) {
                child->listener_parent = WIND_NO_PARENT;
                if (peer_ip != NULL) {
                    *peer_ip = child->peer_ip;
                }
                if (peer_port != NULL) {
                    *peer_port = child->peer_port;
                }
                return (int)index;
            }
        }
        wind_net_poll_once(1000);
        if (wind_socket_lookup(fd) == NULL) {
            return WIND_NET_ERR_INVALID;
        }
    }
}

int wind_connect(int fd, uint32_t ip, uint16_t port) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL || port == 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (socket->local_ip == 0) {
        socket->local_ip = wind_net_local_ip;
    }
    if (socket->local_port == 0) {
        socket->local_port = wind_socket_allocate_port(socket->type);
        if (socket->local_port == 0) {
            return WIND_NET_ERR_NO_SPACE;
        }
    }
    if (socket->type == WIND_NET_SOCK_DGRAM) {
        socket->peer_ip = ip;
        socket->peer_port = port;
        return WIND_NET_OK;
    }
    if (socket->tcp_state != WIND_TCP_CLOSED) {
        return WIND_NET_ERR_INVALID;
    }
    socket->peer_ip = ip;
    socket->peer_port = port;
    int result = wind_tcp_connect(socket);
    if (result != WIND_NET_OK) {
        return result;
    }
    uint64_t deadline = wind_net_now_ms() + WIND_NET_TCP_CONNECT_TIMEOUT_MS;
    for (;;) {
        if (socket->tcp_state == WIND_TCP_ESTABLISHED || socket->tcp_state == WIND_TCP_CLOSE_WAIT) {
            return WIND_NET_OK;
        }
        if (!socket->used || socket->tcp_state == WIND_TCP_CLOSED) {
            return socket->last_error != 0 ? socket->last_error : WIND_NET_ERR_REFUSED;
        }
        uint64_t now = wind_net_now_ms();
        if (now >= deadline) {
            socket->last_error = WIND_NET_ERR_TIMEOUT;
            socket->tcp_state = WIND_TCP_CLOSED;
            socket->retransmit_deadline_ms = 0;
            return WIND_NET_ERR_TIMEOUT;
        }
        wind_net_poll_once(deadline - now);
    }
}

long wind_send(int fd, const void *data, size_t length) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL || data == NULL && length > 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (socket->type == WIND_NET_SOCK_DGRAM) {
        if (socket->peer_ip == 0) {
            return WIND_NET_ERR_NOT_CONNECTED;
        }
        if (socket->local_port == 0) {
            socket->local_port = wind_socket_allocate_port(WIND_NET_SOCK_DGRAM);
        }
        if (socket->local_port == 0) {
            return WIND_NET_ERR_NO_SPACE;
        }
        uint32_t source_ip = socket->local_ip != 0 ? socket->local_ip : wind_net_local_ip;
        return wind_udp_send(
            source_ip,
            socket->local_port,
            socket->peer_ip,
            socket->peer_port,
            (const uint8_t *)data,
            length
        ) == WIND_NET_OK ? (long)length : WIND_NET_ERR_NETWORK;
    }
    return wind_tcp_send(socket, (const uint8_t *)data, length);
}

long wind_recv(int fd, void *buffer, size_t length) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL || buffer == NULL && length > 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (socket->type == WIND_NET_SOCK_DGRAM) {
        for (;;) {
            if (wind_udp_has_data(socket)) {
                return wind_udp_receive(socket, (uint8_t *)buffer, length, NULL, NULL);
            }
            wind_net_poll_once(1000);
            if (wind_socket_lookup(fd) == NULL) {
                return WIND_NET_ERR_INVALID;
            }
        }
    }
    return wind_tcp_recv(socket, (uint8_t *)buffer, length);
}

long wind_sendto(int fd, const void *data, size_t length, uint32_t ip, uint16_t port) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL || socket->type != WIND_NET_SOCK_DGRAM || port == 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (socket->local_port == 0) {
        socket->local_port = wind_socket_allocate_port(WIND_NET_SOCK_DGRAM);
    }
    if (socket->local_port == 0) {
        return WIND_NET_ERR_NO_SPACE;
    }
    uint32_t source_ip = socket->local_ip != 0 ? socket->local_ip : wind_net_local_ip;
    int result = wind_udp_send(source_ip, socket->local_port, ip, port, (const uint8_t *)data, length);
    return result == WIND_NET_OK ? (long)length : result;
}

long wind_recvfrom(int fd, void *buffer, size_t length, uint32_t *ip, uint16_t *port) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL || socket->type != WIND_NET_SOCK_DGRAM) {
        return WIND_NET_ERR_INVALID;
    }
    for (;;) {
        if (wind_udp_has_data(socket)) {
            return wind_udp_receive(socket, (uint8_t *)buffer, length, ip, port);
        }
        wind_net_poll_once(1000);
        if (wind_socket_lookup(fd) == NULL) {
            return WIND_NET_ERR_INVALID;
        }
    }
}

int wind_socket_close(int fd) {
    struct WindSocket *socket = wind_socket_lookup(fd);
    if (socket == NULL) {
        return WIND_NET_ERR_INVALID;
    }
    if (socket->type == WIND_NET_SOCK_DGRAM) {
        socket->used = false;
        socket->app_closed = true;
        return WIND_NET_OK;
    }
    if (socket->tcp_state == WIND_TCP_LISTEN) {
        for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
            struct WindSocket *child = &wind_sockets[index];
            if (child->used && child->listener_parent == (uint8_t)fd) {
                child->used = false;
                child->app_closed = true;
            }
        }
        socket->used = false;
        socket->app_closed = true;
        return WIND_NET_OK;
    }
    return wind_tcp_close(socket);
}
