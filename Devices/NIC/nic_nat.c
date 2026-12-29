// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAT_TIMEOUT_INFINITE UINT64_MAX

static bool nat_is_stopping(const NatContext_t *context) {
    return host_atomic_load_i32(&context->stopping) != 0;
}

static void nat_signal_wake(NatContext_t *context) {
    if (context->wake_sender == INVALID_SOCKET) {
        return;
    }
    sendto(
        context->wake_sender,
        "x",
        1,
        0,
        (const struct sockaddr *)&context->wake_address,
        (host_socklen_t)sizeof(context->wake_address)
    );
}

static bool nat_link_up(void *context) {
    return !nat_is_stopping((const NatContext_t *)context);
}

static bool nat_transmit(void *context, const uint8_t *frame, size_t length) {
    NatContext_t *nat = (NatContext_t *)context;
    if (frame == NULL || length == 0 || length > NAT_TX_FRAME_CAPACITY) {
        return false;
    }
    host_mutex_lock(&nat->queue_lock);
    if (nat_is_stopping(nat) || nat->tx_count >= NAT_TX_QUEUE_CAPACITY) {
        host_mutex_unlock(&nat->queue_lock);
        return false;
    }
    memcpy(nat->tx_frames[nat->tx_tail], frame, length);
    nat->tx_lengths[nat->tx_tail] = length;
    nat->tx_tail = (nat->tx_tail + 1U) % NAT_TX_QUEUE_CAPACITY;
    nat->tx_count++;
    nat_signal_wake(nat);
    host_mutex_unlock(&nat->queue_lock);
    return true;
}

static void nat_destroy(void *context) {
    NatContext_t *nat = (NatContext_t *)context;
    if (nat == NULL) {
        return;
    }
    host_atomic_store_i32(&nat->stopping, 1);
    nat_signal_wake(nat);
    host_thread_join(&nat->worker_thread);
    nat_icmp_worker_shutdown(nat);
    nat_close_all_tcp(nat);
    nat_close_all_udp(nat);
    if (nat->wake_receiver != INVALID_SOCKET) {
        closesocket(nat->wake_receiver);
        nat->wake_receiver = INVALID_SOCKET;
    }
    if (nat->wake_sender != INVALID_SOCKET) {
        closesocket(nat->wake_sender);
        nat->wake_sender = INVALID_SOCKET;
    }
    host_mutex_destroy(&nat->queue_lock);
    host_net_cleanup();
    free(nat);
}

static const NicBackendOps_t nat_backend_ops = {
    .name = "nat",
    .link_up = nat_link_up,
    .transmit = nat_transmit,
    .destroy = nat_destroy,
};

static void nat_drain_wake(NatContext_t *context) {
    uint8_t buffer[128];
    for (;;) {
        int received = recvfrom(
            context->wake_receiver,
            (char *)buffer,
            (int)sizeof(buffer),
            0,
            NULL,
            NULL
        );
        if (received <= 0) {
            break;
        }
    }
}

static void nat_handle_guest_frame(NatContext_t *context, const uint8_t *frame, size_t length) {
    struct NatFrameView ethernet;
    if (!nat_parse_ethernet(frame, length, &ethernet)) {
        return;
    }
    if (ethernet.ethertype == NIC_ETHER_TYPE_ARP) {
        nat_handle_arp(context, &ethernet);
        return;
    }
    if (ethernet.ethertype != NIC_ETHER_TYPE_IPV4) {
        return;
    }
    struct NatIpv4View ip;
    if (!nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)) {
        return;
    }
    if (ip.fragmented) {
        return;
    }
    if (ip.protocol == 17) {
        struct NatUdpView udp;
        if (!nat_parse_udp(ip.payload, ip.payload_length, &udp)) {
            return;
        }
        if (udp.destination_port == 67 && udp.source_port == 68) {
            nat_handle_dhcp(context, &ip, &udp);
            return;
        }
        if (ip.source_ip == 0) {
            return;
        }
        if (ip.destination_ip == context->config.gateway_ip) {
            if (udp.destination_port == 53) {
                nat_handle_dns_query(context, &ip, &udp);
            }
            return;
        }
        if (ip.destination_ip == 0xFFFFFFFFU
            || ip.destination_ip == (context->config.guest_ip | ~context->config.netmask)) {
            return;
        }
        nat_handle_udp_guest(context, &ip, &udp);
        return;
    }
    if (ip.source_ip == 0) {
        return;
    }
    if (ip.destination_ip == context->config.gateway_ip) {
        if (ip.protocol == 1) {
            nat_handle_local_icmp(context, &ip);
        } else if (ip.protocol == 6) {
            struct NatTcpView tcp;
            if (nat_parse_tcp(ip.payload, ip.payload_length, &tcp)
                && (tcp.flags & NAT_TCP_FLAG_RST) == 0) {
                uint32_t ack = tcp.sequence + (uint32_t)tcp.payload_length;
                if ((tcp.flags & NAT_TCP_FLAG_SYN) != 0) {
                    ack++;
                }
                if ((tcp.flags & NAT_TCP_FLAG_FIN) != 0) {
                    ack++;
                }
                nat_emit_ipv4_tcp(
                    context,
                    ip.destination_ip,
                    tcp.destination_port,
                    ip.source_ip,
                    tcp.source_port,
                    0,
                    ack,
                    NAT_TCP_FLAG_RST | NAT_TCP_FLAG_ACK,
                    0,
                    NULL,
                    0,
                    NULL,
                    0
                );
            }
        }
        return;
    }
    if (ip.destination_ip == 0xFFFFFFFFU
        || ip.destination_ip == (context->config.guest_ip | ~context->config.netmask)) {
        return;
    }
    if (ip.protocol == 1) {
        nat_send_external_icmp(context, &ip);
    } else if (ip.protocol == 6) {
        struct NatTcpView tcp;
        if (nat_parse_tcp(ip.payload, ip.payload_length, &tcp)) {
            nat_handle_tcp_guest(context, &ip, &tcp);
        }
    }
}

bool nat_handle_arp(NatContext_t *context, const struct NatFrameView *frame) {
    if (frame->payload_length < 28) {
        return false;
    }
    const uint8_t *arp = frame->payload;
    if (nic_read_be16(arp + 0) != 1 || nic_read_be16(arp + 2) != NIC_ETHER_TYPE_IPV4) {
        return false;
    }
    if (arp[4] != 6 || arp[5] != 4 || nic_read_be16(arp + 6) != 1) {
        return false;
    }
    uint32_t target_ip = nic_read_be32(arp + 24);
    if (target_ip != context->config.gateway_ip) {
        return false;
    }
    nat_emit_arp_reply(context, arp, frame->payload_length, frame->source_mac);
    return true;
}

void nat_handle_dhcp(NatContext_t *context, const struct NatIpv4View *ip, const struct NatUdpView *udp) {
    (void)ip;
    const uint8_t *request = udp->payload;
    size_t length = udp->payload_length;
    if (length < 240 || request[0] != 1 || request[1] != 1 || request[2] != 6) {
        return;
    }
    if (!(request[236] == 99 && request[237] == 130 && request[238] == 83 && request[239] == 99)) {
        return;
    }
    uint8_t message_type = 0;
    uint32_t requested_ip = 0;
    bool has_requested_ip = false;
    uint32_t server_id = 0;
    bool has_server_id = false;
    size_t position = 240;
    while (position < length) {
        uint8_t code = request[position++];
        if (code == 0) {
            continue;
        }
        if (code == 255) {
            break;
        }
        if (position >= length) {
            break;
        }
        uint8_t option_length = request[position++];
        if (position + option_length > length) {
            break;
        }
        if (code == 53 && option_length >= 1) {
            message_type = request[position];
        } else if (code == 50 && option_length == 4) {
            requested_ip = nic_read_be32(request + position);
            has_requested_ip = true;
        } else if (code == 54 && option_length == 4) {
            server_id = nic_read_be32(request + position);
            has_server_id = true;
        }
        position += option_length;
    }
    if (message_type != 1 && message_type != 3 && message_type != 8) {
        return;
    }
    bool nak = false;
    uint8_t reply_type = 5;
    if (message_type == 1) {
        reply_type = 2;
    } else if (message_type == 3) {
        if (has_requested_ip && requested_ip != context->config.guest_ip) {
            nak = true;
        }
        if (has_server_id && server_id != context->config.gateway_ip) {
            nak = true;
        }
        reply_type = nak ? 6 : 5;
    } else {
        reply_type = 5;
    }
    uint8_t reply[300];
    memset(reply, 0, sizeof(reply));
    reply[0] = 2;
    reply[1] = 1;
    reply[2] = 6;
    reply[3] = 0;
    memcpy(reply + 4, request + 4, 4);
    memcpy(reply + 10, request + 10, 2);
    memcpy(reply + 12, request + 12, 4);
    if (!nak) {
        nic_write_be32(reply + 16, context->config.guest_ip);
    }
    nic_write_be32(reply + 20, context->config.gateway_ip);
    memcpy(reply + 24, request + 24, 4);
    memcpy(reply + 28, request + 28, 16);
    size_t option = 236;
    reply[option++] = 99;
    reply[option++] = 130;
    reply[option++] = 83;
    reply[option++] = 99;
    reply[option++] = 53;
    reply[option++] = 1;
    reply[option++] = reply_type;
    reply[option++] = 54;
    reply[option++] = 4;
    nic_write_be32(reply + option, context->config.gateway_ip);
    option += 4;
    if (!nak) {
        reply[option++] = 51;
        reply[option++] = 4;
        nic_write_be32(reply + option, 86400U);
        option += 4;
        reply[option++] = 1;
        reply[option++] = 4;
        nic_write_be32(reply + option, context->config.netmask);
        option += 4;
        reply[option++] = 3;
        reply[option++] = 4;
        nic_write_be32(reply + option, context->config.gateway_ip);
        option += 4;
        reply[option++] = 6;
        reply[option++] = 4;
        nic_write_be32(reply + option, context->config.gateway_ip);
        option += 4;
        reply[option++] = 28;
        reply[option++] = 4;
        nic_write_be32(reply + option, context->config.guest_ip | ~context->config.netmask);
        option += 4;
    }
    reply[option++] = 255;
    nat_emit_ipv4_udp_ethernet(
        context,
        0xFFFFFFFFFFFFULL,
        context->config.gateway_ip,
        67,
        0xFFFFFFFFU,
        68,
        reply,
        sizeof(reply)
    );
}

static void nat_track_max_fd(SOCKET sock, int *max_fd) {
#ifndef _WIN32
    if (sock != INVALID_SOCKET && (int)sock > *max_fd) {
        *max_fd = (int)sock;
    }
#else
    (void)sock;
    (void)max_fd;
#endif
}

static void nat_drain_tx_queue(NatContext_t *context) {
    uint8_t frame[NAT_TX_FRAME_CAPACITY];
    for (;;) {
        size_t length = 0;
        host_mutex_lock(&context->queue_lock);
        if (context->tx_count == 0 || nat_is_stopping(context)) {
            host_mutex_unlock(&context->queue_lock);
            break;
        }
        length = context->tx_lengths[context->tx_head];
        memcpy(frame, context->tx_frames[context->tx_head], length);
        context->tx_head = (context->tx_head + 1U) % NAT_TX_QUEUE_CAPACITY;
        context->tx_count--;
        host_mutex_unlock(&context->queue_lock);
        nat_handle_guest_frame(context, frame, length);
    }
}

#ifdef _WIN32
static DWORD WINAPI nat_worker_thread(LPVOID argument)
#else
static void *nat_worker_thread(void *argument)
#endif
{
    NatContext_t *context = (NatContext_t *)argument;
    while (!nat_is_stopping(context)) {
        nat_drain_tx_queue(context);
        if (nat_is_stopping(context)) {
            break;
        }
        uint64_t now = nat_now_ms();
        nat_process_udp_timers(context, now);
        nat_process_tcp_timers(context, now);
        now = nat_now_ms();
        uint64_t timeout = UINT64_MAX;
        uint64_t udp_timeout = nat_udp_next_timeout(context, now);
        uint64_t tcp_timeout = nat_tcp_next_timeout(context, now);
        if (udp_timeout < timeout) {
            timeout = udp_timeout;
        }
        if (tcp_timeout < timeout) {
            timeout = tcp_timeout;
        }
        fd_set read_set;
        fd_set write_set;
        fd_set except_set;
        FD_ZERO(&read_set);
        FD_ZERO(&write_set);
        FD_ZERO(&except_set);
        int max_fd = 0;
        FD_SET(context->wake_receiver, &read_set);
        nat_track_max_fd(context->wake_receiver, &max_fd);
        for (size_t index = 0; index < NAT_MAX_UDP_LISTENERS; index++) {
            if (context->udp_listeners[index].used) {
                FD_SET(context->udp_listeners[index].socket, &read_set);
                nat_track_max_fd(context->udp_listeners[index].socket, &max_fd);
            }
        }
        for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
            NatUdpFlow_t *flow = &context->udp_flows[index];
            if (flow->used && !flow->shared_listener) {
                FD_SET(flow->socket, &read_set);
                nat_track_max_fd(flow->socket, &max_fd);
            }
        }
        nat_add_tcp_select_sets(context, &read_set, &write_set, &except_set);
        for (size_t index = 0; index < NAT_MAX_TCP_LISTENERS; index++) {
            if (context->tcp_listeners[index].used) {
                nat_track_max_fd(context->tcp_listeners[index].socket, &max_fd);
            }
        }
        for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
            NatTcpFlow_t *flow = &context->tcp_flows[index];
            if (flow->used && flow->host_socket != INVALID_SOCKET) {
                nat_track_max_fd(flow->host_socket, &max_fd);
            }
        }
        struct timeval time_value;
        struct timeval *timeout_pointer = NULL;
        if (timeout != NAT_TIMEOUT_INFINITE) {
            uint64_t milliseconds = timeout == 0 ? 1 : timeout;
            if (milliseconds > 0x7FFFFFFFULL) {
                milliseconds = 0x7FFFFFFFULL;
            }
            time_value.tv_sec = (long)(milliseconds / 1000U);
            time_value.tv_usec = (long)((milliseconds % 1000U) * 1000U);
            timeout_pointer = &time_value;
        }
        int ready = host_net_select(max_fd + 1, &read_set, &write_set, &except_set, timeout_pointer);
        if (ready == SOCKET_ERROR) {
            if (nat_is_stopping(context)) {
                break;
            }
            host_sleep_ms(1);
            continue;
        }
        if (ready > 0) {
            if (FD_ISSET(context->wake_receiver, &read_set)) {
                nat_drain_wake(context);
            }
            nat_process_udp_sockets(context, &read_set);
            nat_process_tcp_sockets(context, &read_set, &write_set, &except_set);
        }
    }
    return 0;
}

static void nat_cleanup_partial(NatContext_t *context, bool icmp_initialized, bool queue_initialized) {
    if (icmp_initialized) {
        nat_icmp_worker_shutdown(context);
    }
    nat_close_all_tcp(context);
    nat_close_all_udp(context);
    if (context->wake_receiver != INVALID_SOCKET) {
        closesocket(context->wake_receiver);
    }
    if (context->wake_sender != INVALID_SOCKET) {
        closesocket(context->wake_sender);
    }
    if (queue_initialized) {
        host_mutex_destroy(&context->queue_lock);
    }
    host_net_cleanup();
    free(context);
}

static void nat_set_error(char *error, size_t error_size, const char *format, ...) {
    if (error == NULL || error_size == 0) {
        return;
    }
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error, error_size, format, arguments);
    va_end(arguments);
}

static void nat_format_winsock_error(int code, char *buffer, size_t buffer_size) {
    if (buffer == NULL || buffer_size == 0) {
        return;
    }
    const char *text = "socket error";
    switch (code) {
        case WSAEADDRINUSE:
            text = "address already in use";
            break;
        case WSAEACCES:
            text = "permission denied";
            break;
        case WSAEADDRNOTAVAIL:
            text = "address not available";
            break;
        case WSAEINVAL:
            text = "invalid argument";
            break;
        case WSAEMFILE:
            text = "too many open sockets";
            break;
        case WSAENOBUFS:
            text = "no buffer space available";
            break;
        case WSAENETDOWN:
            text = "network is down";
            break;
        case WSAENOTSOCK:
            text = "not a socket";
            break;
        case WSANOTINITIALISED:
            text = "Winsock not initialized";
            break;
        default:
            break;
    }
    snprintf(buffer, buffer_size, "%s (WSA %d)", text, code);
}

bool nic_backend_nat_init_with_error(
    NicBackend_t *backend,
    const NicNatConfig_t *config,
    char *error,
    size_t error_size
) {
    nat_set_error(error, error_size, "");
    if (backend == NULL || !nat_validate_config(config)) {
        nat_set_error(error, error_size, "invalid NAT configuration");
        return false;
    }
    if (!host_net_startup()) {
        nat_set_error(error, error_size, "socket initialization failed");
        return false;
    }
    NatContext_t *context = (NatContext_t *)calloc(1, sizeof(*context));
    if (context == NULL) {
        host_net_cleanup();
        nat_set_error(error, error_size, "out of memory");
        return false;
    }
    context->backend = backend;
    context->config = *config;
    context->guest_mac = config->mac_address & 0xFFFFFFFFFFFFULL;
    if (context->guest_mac == 0) {
        context->guest_mac = 0x020000000001ULL;
    }
    context->gateway_mac = NAT_GATEWAY_MAC;
    if (context->gateway_mac == context->guest_mac) {
        context->gateway_mac ^= 1ULL;
    }
    context->wake_receiver = INVALID_SOCKET;
    context->wake_sender = INVALID_SOCKET;
    bool dns_fallback = nat_resolve_upstream_dns(context);
    if (!host_mutex_init(&context->queue_lock)) {
        host_net_cleanup();
        free(context);
        nat_set_error(error, error_size, "cannot initialize queue lock");
        return false;
    }
    bool queue_initialized = true;
    bool icmp_initialized = false;
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        context->udp_flows[index].socket = INVALID_SOCKET;
    }
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        context->tcp_flows[index].host_socket = INVALID_SOCKET;
    }

    context->wake_receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    context->wake_sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (context->wake_receiver == INVALID_SOCKET || context->wake_sender == INVALID_SOCKET) {
        int code = host_net_last_error();
        nat_cleanup_partial(context, false, queue_initialized);
        nat_set_error(error, error_size, "cannot create wake sockets (err %d)", code);
        return false;
    }
    struct sockaddr_in local = nat_sockaddr(0x7F000001U, 0);
    if (bind(context->wake_receiver, (const struct sockaddr *)&local, (host_socklen_t)sizeof(local)) != 0) {
        int code = host_net_last_error();
        nat_cleanup_partial(context, false, queue_initialized);
        nat_set_error(error, error_size, "cannot bind wake socket (err %d)", code);
        return false;
    }
    if (!nat_set_nonblocking(context->wake_receiver) || !nat_set_nonblocking(context->wake_sender)) {
        int code = host_net_last_error();
        nat_cleanup_partial(context, false, queue_initialized);
        nat_set_error(error, error_size, "cannot configure wake sockets (err %d)", code);
        return false;
    }
    host_socklen_t local_length = (host_socklen_t)sizeof(local);
    if (getsockname(context->wake_receiver, (struct sockaddr *)&local, &local_length) != 0) {
        int code = host_net_last_error();
        nat_cleanup_partial(context, false, queue_initialized);
        nat_set_error(error, error_size, "cannot query wake socket (err %d)", code);
        return false;
    }
    context->wake_port = nat_sockaddr_port(&local);
    context->wake_address = nat_sockaddr(0x7F000001U, context->wake_port);

    for (uint32_t index = 0; index < config->port_mapping_count; index++) {
        const NicPortMapping_t *mapping = &config->port_mappings[index];
        size_t listener_index = 0;
        int code = 0;
        bool opened = mapping->protocol == 1
            ? nat_open_tcp_listener(context, mapping, &listener_index, &code)
            : nat_open_udp_listener(context, mapping, &listener_index, &code);
        if (!opened) {
            char detail[128];
            nat_format_winsock_error(code, detail, sizeof(detail));
            nat_cleanup_partial(context, false, queue_initialized);
            nat_set_error(
                error,
                error_size,
                "cannot bind %s host port %u: %s",
                mapping->protocol == 1 ? "tcp" : "udp",
                (unsigned int)mapping->host_port,
                detail
            );
            return false;
        }
    }
    if (!nat_icmp_worker_init(context)) {
        nat_cleanup_partial(context, false, queue_initialized);
        nat_set_error(error, error_size, "cannot start ICMP worker thread");
        return false;
    }
    icmp_initialized = true;
    if (!host_thread_create(&context->worker_thread, nat_worker_thread, context)) {
        nat_cleanup_partial(context, icmp_initialized, queue_initialized);
        nat_set_error(error, error_size, "cannot start NAT worker thread");
        return false;
    }
    memset(backend, 0, sizeof(*backend));
    backend->ops = &nat_backend_ops;
    backend->context = context;
    if (dns_fallback) {
        uint32_t configured_ip = config->dns_ip;
        uint16_t configured_port = config->dns_port == 0 ? 53U : config->dns_port;
        uint32_t host_ip = context->upstream_dns_ip;
        uint16_t host_port = context->upstream_dns_port;
        fprintf(
            stderr,
            "[NIC] NAT DNS upstream %u.%u.%u.%u:%u is shadowed by a UDP port map on host port %u; "
            "using host DNS %u.%u.%u.%u:%u instead\n",
            (unsigned int)(configured_ip >> 24) & 0xFFU,
            (unsigned int)(configured_ip >> 16) & 0xFFU,
            (unsigned int)(configured_ip >> 8) & 0xFFU,
            (unsigned int)configured_ip & 0xFFU,
            (unsigned int)configured_port,
            (unsigned int)configured_port,
            (unsigned int)(host_ip >> 24) & 0xFFU,
            (unsigned int)(host_ip >> 16) & 0xFFU,
            (unsigned int)(host_ip >> 8) & 0xFFU,
            (unsigned int)host_ip & 0xFFU,
            (unsigned int)host_port
        );
        fflush(stderr);
    }
    return true;
}

bool nic_backend_nat_init(NicBackend_t *backend, const NicNatConfig_t *config) {
    return nic_backend_nat_init_with_error(backend, config, NULL, 0);
}
