// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_internal.h"

#include <string.h>

static const uint8_t nat_tcp_mss_option[4] = { 2, 4, 0x05, 0xB4 };

static uint32_t nat_alloc_isn(NatContext_t *context) {
    if (host_atomic_load_i32(&context->tcp_isn_counter) == 0) {
        host_atomic_store_i32(&context->tcp_isn_counter, (int32_t)(nat_now_ms() * 131U + 0x12345U));
    }
    return (uint32_t)host_atomic_add_i32(&context->tcp_isn_counter, 0x00010001);
}

static uint16_t nat_tcp_advertised_window(const NatTcpFlow_t *flow) {
    size_t available = NAT_TCP_BUFFER_SIZE - flow->to_host_length;
    if (available > NAT_TCP_WINDOW) {
        available = NAT_TCP_WINDOW;
    }
    return (uint16_t)available;
}

static NatTcpFlow_t *nat_tcp_find_flow(
    NatContext_t *context,
    uint32_t guest_ip,
    uint16_t guest_port,
    uint32_t remote_ip,
    uint16_t remote_port
) {
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        NatTcpFlow_t *flow = &context->tcp_flows[index];
        if (flow->used
            && flow->guest_ip == guest_ip && flow->guest_port == guest_port
            && flow->remote_ip == remote_ip && flow->remote_port == remote_port) {
            return flow;
        }
    }
    return NULL;
}

static NatTcpFlow_t *nat_tcp_alloc_flow(NatContext_t *context) {
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        if (!context->tcp_flows[index].used) {
            NatTcpFlow_t *flow = &context->tcp_flows[index];
            memset(flow, 0, sizeof(*flow));
            flow->host_socket = INVALID_SOCKET;
            return flow;
        }
    }
    return NULL;
}

static void nat_tcp_remove_flow(NatTcpFlow_t *flow) {
    if (flow->host_socket != INVALID_SOCKET) {
        closesocket(flow->host_socket);
    }
    memset(flow, 0, sizeof(*flow));
    flow->host_socket = INVALID_SOCKET;
}

static void nat_tcp_touch(NatTcpFlow_t *flow, uint64_t now) {
    flow->last_activity_ms = now;
    flow->idle_deadline_ms = now + NAT_TCP_IDLE_TIMEOUT_MS;
}

static void nat_tcp_arm_retransmit(NatTcpFlow_t *flow, uint64_t now) {
    if (flow->retransmit_deadline_ms == 0) {
        flow->rto_ms = NAT_TCP_RTO_INITIAL_MS;
        flow->retransmit_deadline_ms = now + flow->rto_ms;
    }
}

static uint32_t nat_tcp_next_send_seq(const NatTcpFlow_t *flow) {
    uint32_t sequence = flow->send_una + (uint32_t)flow->send_sent;
    if (flow->fin_sent && flow->send_sent >= flow->send_length) {
        sequence++;
    }
    return sequence;
}

static void nat_tcp_send_packet(
    NatContext_t *context,
    NatTcpFlow_t *flow,
    uint32_t sequence,
    uint32_t acknowledgement,
    uint8_t flags,
    const uint8_t *options,
    size_t option_length,
    const uint8_t *payload,
    size_t length
) {
    uint16_t window = nat_tcp_advertised_window(flow);
    nat_emit_ipv4_tcp(
        context,
        flow->remote_ip,
        flow->remote_port,
        flow->guest_ip,
        flow->guest_port,
        sequence,
        acknowledgement,
        flags,
        window,
        options,
        option_length,
        payload,
        length
    );
    flow->last_advertised_window = window;
}

static void nat_tcp_send_ack(NatContext_t *context, NatTcpFlow_t *flow) {
    nat_tcp_send_packet(
        context,
        flow,
        nat_tcp_next_send_seq(flow),
        flow->guest_expected_seq,
        NAT_TCP_FLAG_ACK,
        NULL,
        0,
        NULL,
        0
    );
}

static void nat_tcp_send_rst(NatContext_t *context, NatTcpFlow_t *flow) {
    nat_emit_ipv4_tcp(
        context,
        flow->remote_ip,
        flow->remote_port,
        flow->guest_ip,
        flow->guest_port,
        flow->send_una + (uint32_t)flow->send_sent,
        flow->guest_expected_seq,
        NAT_TCP_FLAG_RST | NAT_TCP_FLAG_ACK,
        0,
        NULL,
        0,
        NULL,
        0
    );
}

static void nat_tcp_abort(NatContext_t *context, NatTcpFlow_t *flow, bool send_rst) {
    if (send_rst) {
        nat_tcp_send_rst(context, flow);
    }
    nat_tcp_remove_flow(flow);
}

static void nat_tcp_flush_to_guest(NatContext_t *context, NatTcpFlow_t *flow, uint64_t now) {
    if (!flow->established) {
        return;
    }
    while (flow->send_sent < flow->send_length) {
        uint32_t window = flow->guest_window;
        if (flow->send_sent >= window) {
            break;
        }
        size_t chunk = flow->send_length - flow->send_sent;
        if (chunk > NAT_TCP_MSS) {
            chunk = NAT_TCP_MSS;
        }
        uint32_t allowed = window - (uint32_t)flow->send_sent;
        if (chunk > allowed) {
            chunk = allowed;
        }
        if (chunk == 0) {
            break;
        }
        uint32_t sequence = flow->send_una + (uint32_t)flow->send_sent;
        nat_tcp_send_packet(
            context,
            flow,
            sequence,
            flow->guest_expected_seq,
            NAT_TCP_FLAG_ACK | NAT_TCP_FLAG_PSH,
            NULL,
            0,
            flow->send_data + flow->send_sent,
            chunk
        );
        flow->send_sent += chunk;
    }
    if (flow->host_eof && flow->send_sent == flow->send_length && !flow->fin_sent) {
        flow->fin_seq = flow->send_una + (uint32_t)flow->send_length;
        nat_tcp_send_packet(
            context,
            flow,
            flow->fin_seq,
            flow->guest_expected_seq,
            NAT_TCP_FLAG_FIN | NAT_TCP_FLAG_ACK,
            NULL,
            0,
            NULL,
            0
        );
        flow->fin_sent = true;
    }
    if (flow->send_sent > 0 || (flow->fin_sent && !flow->fin_acked)) {
        nat_tcp_arm_retransmit(flow, now);
    }
}

static bool nat_tcp_flush_to_host(NatContext_t *context, NatTcpFlow_t *flow, uint64_t now) {
    if (!flow->host_connected || flow->host_socket == INVALID_SOCKET) {
        return true;
    }
    while (flow->to_host_length > 0) {
        int amount = flow->to_host_length > INT32_MAX ? INT32_MAX : (int)flow->to_host_length;
        int sent = send(flow->host_socket, (const char *)flow->to_host, amount, 0);
        if (sent > 0) {
            memmove(flow->to_host, flow->to_host + sent, flow->to_host_length - (size_t)sent);
            flow->to_host_length -= (size_t)sent;
            nat_tcp_touch(flow, now);
        } else {
            int error = host_net_last_error();
            if (host_net_error_is_wouldblock(error)) {
                break;
            }
            return false;
        }
    }
    if (flow->guest_fin_received && flow->to_host_length == 0 && !flow->host_shutdown_send) {
        shutdown(flow->host_socket, SD_SEND);
        flow->host_shutdown_send = true;
    }
    if (flow->established) {
        uint16_t new_window = nat_tcp_advertised_window(flow);
        if ((flow->last_advertised_window == 0 && new_window > 0)
            || new_window > flow->last_advertised_window + NAT_TCP_MSS) {
            nat_tcp_send_ack(context, flow);
        }
    }
    return true;
}

static bool nat_tcp_connect_host(NatContext_t *context, NatTcpFlow_t *flow, uint64_t now) {
    (void)context;
    flow->host_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (flow->host_socket == INVALID_SOCKET) {
        return false;
    }
    if (!nat_set_nonblocking(flow->host_socket)) {
        closesocket(flow->host_socket);
        flow->host_socket = INVALID_SOCKET;
        return false;
    }
    struct sockaddr_in remote = nat_sockaddr(flow->remote_ip, flow->remote_port);
    int result = connect(flow->host_socket, (const struct sockaddr *)&remote, sizeof(remote));
    if (result == 0) {
        flow->host_connected = true;
        flow->host_connecting = false;
    } else {
        int error = host_net_last_error();
        if (host_net_error_is_inprogress(error)) {
            flow->host_connecting = true;
            flow->host_connected = false;
            flow->connect_start_ms = now;
        } else {
            closesocket(flow->host_socket);
            flow->host_socket = INVALID_SOCKET;
            return false;
        }
    }
    return true;
}

static void nat_tcp_send_synack(NatContext_t *context, NatTcpFlow_t *flow) {
    nat_tcp_send_packet(
        context,
        flow,
        flow->proxy_isn,
        flow->guest_expected_seq,
        NAT_TCP_FLAG_SYN | NAT_TCP_FLAG_ACK,
        nat_tcp_mss_option,
        sizeof(nat_tcp_mss_option),
        NULL,
        0
    );
}

static void nat_tcp_send_syn(NatContext_t *context, NatTcpFlow_t *flow) {
    nat_tcp_send_packet(
        context,
        flow,
        flow->proxy_isn,
        0,
        NAT_TCP_FLAG_SYN,
        nat_tcp_mss_option,
        sizeof(nat_tcp_mss_option),
        NULL,
        0
    );
}

static void nat_tcp_begin_guest_flow(
    NatContext_t *context,
    NatTcpFlow_t *flow,
    const struct NatIpv4View *ip,
    const struct NatTcpView *tcp,
    uint64_t now
) {
    flow->used = true;
    flow->guest_initiated = true;
    flow->guest_ip = ip->source_ip;
    flow->guest_port = tcp->source_port;
    flow->remote_ip = ip->destination_ip;
    flow->remote_port = tcp->destination_port;
    flow->guest_expected_seq = tcp->sequence + 1U;
    flow->guest_window = tcp->window;
    flow->proxy_isn = nat_alloc_isn(context);
    flow->send_una = flow->proxy_isn + 1U;
    flow->rto_ms = NAT_TCP_RTO_INITIAL_MS;
    nat_tcp_touch(flow, now);
    nat_tcp_send_synack(context, flow);
    flow->retransmit_deadline_ms = now + flow->rto_ms;
    if (!nat_tcp_connect_host(context, flow, now)) {
        nat_tcp_send_rst(context, flow);
        nat_tcp_remove_flow(flow);
    }
}

static void nat_tcp_handle_guest_ack(NatContext_t *context, NatTcpFlow_t *flow, uint32_t acknowledgement, uint64_t now) {
    (void)context;
    uint32_t delta = acknowledgement - flow->send_una;
    if ((int32_t)delta <= 0) {
        return;
    }
    size_t data_acked = (size_t)delta;
    if (data_acked > flow->send_length) {
        data_acked = flow->send_length;
    }
    if (data_acked > 0) {
        memmove(flow->send_data, flow->send_data + data_acked, flow->send_length - data_acked);
        flow->send_length -= data_acked;
        if (flow->send_sent > data_acked) {
            flow->send_sent -= data_acked;
        } else {
            flow->send_sent = 0;
        }
        flow->send_una += (uint32_t)data_acked;
        nat_tcp_touch(flow, now);
    }
    uint32_t remaining = delta - (uint32_t)data_acked;
    if (flow->fin_sent && remaining >= 1U && flow->send_una == flow->fin_seq) {
        flow->fin_acked = true;
        nat_tcp_touch(flow, now);
    }
    if (flow->fin_acked && flow->guest_fin_received && flow->host_eof) {
        nat_tcp_remove_flow(flow);
        return;
    }
    if (flow->send_sent > 0 || (flow->fin_sent && !flow->fin_acked)) {
        if (flow->retransmit_deadline_ms != 0) {
            flow->rto_ms = NAT_TCP_RTO_INITIAL_MS;
            flow->retransmit_deadline_ms = now + flow->rto_ms;
        }
    } else {
        flow->retransmit_deadline_ms = 0;
    }
}

static void nat_tcp_process_guest_segment(
    NatContext_t *context,
    NatTcpFlow_t *flow,
    const struct NatTcpView *tcp,
    uint64_t now
) {
    if ((tcp->flags & NAT_TCP_FLAG_RST) != 0) {
        nat_tcp_remove_flow(flow);
        return;
    }
    if (!flow->established) {
        if (flow->guest_initiated) {
            if ((tcp->flags & NAT_TCP_FLAG_SYN) != 0) {
                nat_tcp_send_synack(context, flow);
                return;
            }
            if ((tcp->flags & NAT_TCP_FLAG_ACK) != 0 && tcp->acknowledgement == flow->proxy_isn + 1U) {
                flow->established = true;
                flow->syn_acked = true;
                nat_tcp_touch(flow, now);
                nat_tcp_flush_to_guest(context, flow, now);
            } else {
                return;
            }
        } else {
            if ((tcp->flags & (NAT_TCP_FLAG_SYN | NAT_TCP_FLAG_ACK)) == (NAT_TCP_FLAG_SYN | NAT_TCP_FLAG_ACK)
                && tcp->acknowledgement == flow->proxy_isn + 1U) {
                flow->guest_expected_seq = tcp->sequence + 1U;
                flow->guest_window = tcp->window;
                flow->established = true;
                flow->syn_acked = true;
                nat_tcp_touch(flow, now);
                nat_tcp_send_ack(context, flow);
            } else {
                return;
            }
        }
    }

    if ((tcp->flags & NAT_TCP_FLAG_ACK) != 0) {
        flow->guest_window = tcp->window;
        nat_tcp_handle_guest_ack(context, flow, tcp->acknowledgement, now);
        if (!flow->used) {
            return;
        }
    }

    size_t original_length = tcp->payload_length;
    const uint8_t *payload = tcp->payload;
    size_t payload_length = original_length;
    uint32_t segment_end = tcp->sequence + (uint32_t)original_length;
    if (payload_length > 0) {
        int32_t difference = (int32_t)(flow->guest_expected_seq - tcp->sequence);
        if (difference > 0) {
            if ((size_t)difference >= payload_length) {
                payload_length = 0;
            } else {
                payload += difference;
                payload_length -= (size_t)difference;
            }
        } else if (difference < 0) {
            if (flow->to_host_length < NAT_TCP_BUFFER_SIZE) {
                nat_tcp_send_ack(context, flow);
            }
            payload_length = 0;
        }
        if (payload_length > 0) {
            size_t available = NAT_TCP_BUFFER_SIZE - flow->to_host_length;
            size_t accept = payload_length < available ? payload_length : available;
            if (accept > 0) {
                memcpy(flow->to_host + flow->to_host_length, payload, accept);
                flow->to_host_length += accept;
                flow->guest_expected_seq += (uint32_t)accept;
                nat_tcp_touch(flow, now);
            }
        }
    }
    bool fin_consumed = false;
    if ((tcp->flags & NAT_TCP_FLAG_FIN) != 0 && flow->guest_expected_seq == segment_end) {
        flow->guest_expected_seq++;
        flow->guest_fin_received = true;
        fin_consumed = true;
        nat_tcp_touch(flow, now);
    }
    if (payload_length > 0 || original_length > 0 || fin_consumed
        || (tcp->flags & NAT_TCP_FLAG_FIN) != 0) {
        nat_tcp_send_ack(context, flow);
    }
    if (!nat_tcp_flush_to_host(context, flow, now)) {
        nat_tcp_abort(context, flow, true);
        return;
    }
    nat_tcp_flush_to_guest(context, flow, now);
    if (flow->fin_acked && flow->guest_fin_received && flow->host_eof) {
        nat_tcp_remove_flow(flow);
    }
}

void nat_handle_tcp_guest(NatContext_t *context, const struct NatIpv4View *ip, const struct NatTcpView *tcp) {
    uint64_t now = nat_now_ms();
    NatTcpFlow_t *flow = nat_tcp_find_flow(
        context,
        ip->source_ip,
        tcp->source_port,
        ip->destination_ip,
        tcp->destination_port
    );
    if (flow == NULL) {
        if ((tcp->flags & NAT_TCP_FLAG_SYN) == 0 || (tcp->flags & NAT_TCP_FLAG_ACK) != 0) {
            return;
        }
        flow = nat_tcp_alloc_flow(context);
        if (flow == NULL) {
            return;
        }
        nat_tcp_begin_guest_flow(context, flow, ip, tcp, now);
        return;
    }
    nat_tcp_process_guest_segment(context, flow, tcp, now);
}

static bool nat_tcp_create_inbound_flow(
    NatContext_t *context,
    SOCKET accepted_socket,
    const struct sockaddr_in *peer,
    uint32_t guest_ip,
    uint16_t guest_port,
    uint64_t now
) {
    NatTcpFlow_t *flow = nat_tcp_alloc_flow(context);
    if (flow == NULL) {
        return false;
    }
    uint32_t remote_ip = nat_sockaddr_ip(peer);
    uint16_t remote_port = nat_sockaddr_port(peer);
    if (remote_ip == 0) {
        remote_ip = 0x7F000001U;
    }
    if (remote_port == 0 || nat_tcp_find_flow(context, guest_ip, guest_port, remote_ip, remote_port) != NULL) {
        uint16_t selected = 0;
        for (uint16_t candidate = 49152; candidate != 0; candidate++) {
            if (nat_tcp_find_flow(context, guest_ip, guest_port, remote_ip, candidate) == NULL) {
                selected = candidate;
                break;
            }
            if (candidate == 65535) {
                break;
            }
        }
        if (selected == 0) {
            memset(flow, 0, sizeof(*flow));
            flow->host_socket = INVALID_SOCKET;
            return false;
        }
        remote_port = selected;
    }
    flow->used = true;
    flow->guest_initiated = false;
    flow->guest_ip = guest_ip;
    flow->guest_port = guest_port;
    flow->remote_ip = remote_ip;
    flow->remote_port = remote_port;
    flow->host_socket = accepted_socket;
    flow->host_connected = true;
    flow->proxy_isn = nat_alloc_isn(context);
    flow->send_una = flow->proxy_isn + 1U;
    flow->rto_ms = NAT_TCP_RTO_INITIAL_MS;
    nat_tcp_touch(flow, now);
    nat_tcp_send_syn(context, flow);
    flow->retransmit_deadline_ms = now + flow->rto_ms;
    return true;
}

static void nat_tcp_process_host_read(NatContext_t *context, NatTcpFlow_t *flow, uint64_t now) {
    uint8_t buffer[NAT_TCP_MSS];
    while (flow->established && !flow->host_eof && flow->send_length < NAT_TCP_BUFFER_SIZE) {
        size_t space = NAT_TCP_BUFFER_SIZE - flow->send_length;
        size_t amount = space < sizeof(buffer) ? space : sizeof(buffer);
        int received = recv(flow->host_socket, (char *)buffer, (int)amount, 0);
        if (received > 0) {
            memcpy(flow->send_data + flow->send_length, buffer, (size_t)received);
            flow->send_length += (size_t)received;
            nat_tcp_touch(flow, now);
            nat_tcp_flush_to_guest(context, flow, now);
        } else if (received == 0) {
            flow->host_eof = true;
            nat_tcp_touch(flow, now);
            nat_tcp_flush_to_guest(context, flow, now);
            break;
        } else {
            int error = host_net_last_error();
            if (host_net_error_is_wouldblock(error)) {
                break;
            }
            nat_tcp_abort(context, flow, true);
            return;
        }
    }
}

bool nat_open_tcp_listener(
    NatContext_t *context,
    const NicPortMapping_t *mapping,
    size_t *listener_index,
    int *last_error
) {
    for (size_t index = 0; index < NAT_MAX_TCP_LISTENERS; index++) {
        if (context->tcp_listeners[index].used) {
            continue;
        }
        SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket_handle == INVALID_SOCKET) {
            if (last_error != NULL) {
                *last_error = host_net_last_error();
            }
            return false;
        }
        struct sockaddr_in address = nat_sockaddr(0, mapping->host_port);
        if (bind(socket_handle, (const struct sockaddr *)&address, sizeof(address)) != 0) {
            if (last_error != NULL) {
                *last_error = host_net_last_error();
            }
            closesocket(socket_handle);
            return false;
        }
        if (listen(socket_handle, SOMAXCONN) != 0) {
            if (last_error != NULL) {
                *last_error = host_net_last_error();
            }
            closesocket(socket_handle);
            return false;
        }
        if (!nat_set_nonblocking(socket_handle)) {
            if (last_error != NULL) {
                *last_error = host_net_last_error();
            }
            closesocket(socket_handle);
            return false;
        }
        NatTcpListener_t *listener = &context->tcp_listeners[index];
        listener->used = true;
        listener->socket = socket_handle;
        listener->guest_ip = mapping->guest_ip;
        listener->guest_port = mapping->guest_port;
        listener->host_port = mapping->host_port;
        *listener_index = index;
        return true;
    }
    if (last_error != NULL) {
        *last_error = WSAEMFILE;
    }
    return false;
}

void nat_add_tcp_select_sets(
    NatContext_t *context,
    fd_set *read_set,
    fd_set *write_set,
    fd_set *except_set
) {
    for (size_t index = 0; index < NAT_MAX_TCP_LISTENERS; index++) {
        if (context->tcp_listeners[index].used) {
            FD_SET(context->tcp_listeners[index].socket, read_set);
        }
    }
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        NatTcpFlow_t *flow = &context->tcp_flows[index];
        if (!flow->used || flow->host_socket == INVALID_SOCKET) {
            continue;
        }
        if (flow->host_connecting) {
            FD_SET(flow->host_socket, write_set);
            FD_SET(flow->host_socket, except_set);
        } else if (flow->host_connected) {
            if (flow->established && !flow->host_eof && flow->send_length < NAT_TCP_BUFFER_SIZE) {
                FD_SET(flow->host_socket, read_set);
            }
            if (flow->to_host_length > 0) {
                FD_SET(flow->host_socket, write_set);
            }
        }
    }
}

void nat_process_tcp_sockets(
    NatContext_t *context,
    fd_set *read_set,
    fd_set *write_set,
    fd_set *except_set
) {
    uint64_t now = nat_now_ms();
    for (size_t index = 0; index < NAT_MAX_TCP_LISTENERS; index++) {
        NatTcpListener_t *listener = &context->tcp_listeners[index];
        if (!listener->used || !FD_ISSET(listener->socket, read_set)) {
            continue;
        }
        for (;;) {
            struct sockaddr_in peer;
            host_socklen_t peer_length = (host_socklen_t)sizeof(peer);
            SOCKET accepted = accept(
                listener->socket,
                (struct sockaddr *)&peer,
                &peer_length
            );
            if (accepted == INVALID_SOCKET) {
                break;
            }
            if (!nat_set_nonblocking(accepted)
                || !nat_tcp_create_inbound_flow(
                    context,
                    accepted,
                    &peer,
                    listener->guest_ip,
                    listener->guest_port,
                    now)) {
                closesocket(accepted);
            }
        }
    }
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        NatTcpFlow_t *flow = &context->tcp_flows[index];
        if (!flow->used || flow->host_socket == INVALID_SOCKET) {
            continue;
        }
        if (flow->host_connecting) {
            if (FD_ISSET(flow->host_socket, write_set) || FD_ISSET(flow->host_socket, except_set)) {
                int error = 0;
                host_socklen_t length = (host_socklen_t)sizeof(error);
#ifdef _WIN32
                getsockopt(flow->host_socket, SOL_SOCKET, SO_ERROR, (char *)&error, &length);
#else
                getsockopt(flow->host_socket, SOL_SOCKET, SO_ERROR, &error, &length);
#endif
                if (error != 0) {
                    nat_tcp_abort(context, flow, true);
                    continue;
                }
                flow->host_connecting = false;
                flow->host_connected = true;
                flow->connect_start_ms = 0;
                nat_tcp_touch(flow, now);
                if (!nat_tcp_flush_to_host(context, flow, now)) {
                    nat_tcp_abort(context, flow, true);
                    continue;
                }
            }
        }
        if (!flow->used || flow->host_socket == INVALID_SOCKET) {
            continue;
        }
        if (flow->host_connected) {
            if (FD_ISSET(flow->host_socket, write_set)) {
                if (!nat_tcp_flush_to_host(context, flow, now)) {
                    nat_tcp_abort(context, flow, true);
                    continue;
                }
            }
            if (FD_ISSET(flow->host_socket, read_set)) {
                nat_tcp_process_host_read(context, flow, now);
                if (!flow->used) {
                    continue;
                }
            }
            if (FD_ISSET(flow->host_socket, except_set)) {
                int error = 0;
                host_socklen_t length = (host_socklen_t)sizeof(error);
#ifdef _WIN32
                getsockopt(flow->host_socket, SOL_SOCKET, SO_ERROR, (char *)&error, &length);
#else
                getsockopt(flow->host_socket, SOL_SOCKET, SO_ERROR, &error, &length);
#endif
                if (error != 0) {
                    nat_tcp_abort(context, flow, true);
                }
            }
        }
    }
}

uint64_t nat_tcp_next_timeout(const NatContext_t *context, uint64_t now_ms) {
    uint64_t timeout = UINT64_MAX;
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        const NatTcpFlow_t *flow = &context->tcp_flows[index];
        if (!flow->used) {
            continue;
        }
        uint64_t candidates[3] = { 0, 0, 0 };
        if (flow->retransmit_deadline_ms != 0) {
            candidates[0] = flow->retransmit_deadline_ms;
        }
        if (flow->host_connecting) {
            candidates[1] = flow->connect_start_ms + NAT_TCP_CONNECT_TIMEOUT_MS;
        }
        if (flow->idle_deadline_ms != 0) {
            candidates[2] = flow->idle_deadline_ms;
        }
        for (size_t candidate_index = 0; candidate_index < 3; candidate_index++) {
            uint64_t deadline = candidates[candidate_index];
            if (deadline == 0) {
                continue;
            }
            uint64_t remaining = deadline > now_ms ? deadline - now_ms : 1;
            if (remaining < timeout) {
                timeout = remaining;
            }
        }
    }
    return timeout;
}

void nat_process_tcp_timers(NatContext_t *context, uint64_t now_ms) {
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        NatTcpFlow_t *flow = &context->tcp_flows[index];
        if (!flow->used) {
            continue;
        }
        if (flow->host_connecting
            && now_ms - flow->connect_start_ms >= NAT_TCP_CONNECT_TIMEOUT_MS) {
            nat_tcp_abort(context, flow, true);
            continue;
        }
        if (flow->idle_deadline_ms != 0 && now_ms >= flow->idle_deadline_ms) {
            nat_tcp_abort(context, flow, true);
            continue;
        }
        if (flow->retransmit_deadline_ms != 0 && now_ms >= flow->retransmit_deadline_ms) {
            if (!flow->established) {
                if (flow->guest_initiated) {
                    nat_tcp_send_synack(context, flow);
                } else {
                    nat_tcp_send_syn(context, flow);
                }
            } else if (flow->send_sent > 0) {
                size_t chunk = flow->send_sent < NAT_TCP_MSS ? flow->send_sent : NAT_TCP_MSS;
                nat_tcp_send_packet(
                    context,
                    flow,
                    flow->send_una,
                    flow->guest_expected_seq,
                    NAT_TCP_FLAG_ACK | NAT_TCP_FLAG_PSH,
                    NULL,
                    0,
                    flow->send_data,
                    chunk
                );
            } else if (flow->fin_sent && !flow->fin_acked) {
                nat_tcp_send_packet(
                    context,
                    flow,
                    flow->fin_seq,
                    flow->guest_expected_seq,
                    NAT_TCP_FLAG_FIN | NAT_TCP_FLAG_ACK,
                    NULL,
                    0,
                    NULL,
                    0
                );
            } else {
                flow->retransmit_deadline_ms = 0;
                continue;
            }
            if (flow->rto_ms < NAT_TCP_RTO_MAX_MS) {
                flow->rto_ms *= 2U;
                if (flow->rto_ms > NAT_TCP_RTO_MAX_MS) {
                    flow->rto_ms = NAT_TCP_RTO_MAX_MS;
                }
            }
            flow->retransmit_deadline_ms = now_ms + flow->rto_ms;
        }
    }
}

void nat_close_all_tcp(NatContext_t *context) {
    for (size_t index = 0; index < NAT_MAX_TCP_FLOWS; index++) {
        if (context->tcp_flows[index].used) {
            nat_tcp_remove_flow(&context->tcp_flows[index]);
        }
    }
    for (size_t index = 0; index < NAT_MAX_TCP_LISTENERS; index++) {
        NatTcpListener_t *listener = &context->tcp_listeners[index];
        if (listener->used) {
            closesocket(listener->socket);
            memset(listener, 0, sizeof(*listener));
        }
    }
}
