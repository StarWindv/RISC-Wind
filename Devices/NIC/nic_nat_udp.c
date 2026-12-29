// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_internal.h"

#include <string.h>

static uint64_t nat_min_timeout(uint64_t current, uint64_t candidate) {
    if (candidate < current) {
        return candidate;
    }
    return current;
}

static NatUdpFlow_t *nat_find_udp_flow(
    NatContext_t *context,
    uint32_t guest_ip,
    uint16_t guest_port,
    uint32_t remote_ip,
    uint16_t remote_port
) {
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        NatUdpFlow_t *flow = &context->udp_flows[index];
        if (flow->used && !flow->dns_proxy
            && flow->guest_ip == guest_ip && flow->guest_port == guest_port
            && flow->remote_ip == remote_ip && flow->remote_port == remote_port) {
            return flow;
        }
    }
    return NULL;
}

static NatUdpFlow_t *nat_alloc_udp_flow(NatContext_t *context) {
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        if (!context->udp_flows[index].used) {
            NatUdpFlow_t *flow = &context->udp_flows[index];
            memset(flow, 0, sizeof(*flow));
            flow->socket = INVALID_SOCKET;
            return flow;
        }
    }
    return NULL;
}

static void nat_close_udp_flow(NatUdpFlow_t *flow) {
    if (!flow->used) {
        return;
    }
    if (!flow->shared_listener && flow->socket != INVALID_SOCKET) {
        closesocket(flow->socket);
    }
    memset(flow, 0, sizeof(*flow));
    flow->socket = INVALID_SOCKET;
}

static NatUdpFlow_t *nat_find_shared_flow(
    NatContext_t *context,
    SOCKET socket_handle,
    uint32_t guest_ip,
    uint16_t guest_port,
    uint32_t remote_ip,
    uint16_t remote_port
) {
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        NatUdpFlow_t *flow = &context->udp_flows[index];
        if (flow->used && flow->shared_listener && flow->socket == socket_handle
            && flow->guest_ip == guest_ip && flow->guest_port == guest_port
            && flow->remote_ip == remote_ip && flow->remote_port == remote_port) {
            return flow;
        }
    }
    return NULL;
}

bool nat_open_udp_listener(
    NatContext_t *context,
    const NicPortMapping_t *mapping,
    size_t *listener_index,
    int *last_error
) {
    for (size_t index = 0; index < NAT_MAX_UDP_LISTENERS; index++) {
        if (context->udp_listeners[index].used) {
            continue;
        }
        SOCKET socket_handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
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
        if (!nat_set_nonblocking(socket_handle)) {
            if (last_error != NULL) {
                *last_error = host_net_last_error();
            }
            closesocket(socket_handle);
            return false;
        }
        NatUdpListener_t *listener = &context->udp_listeners[index];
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

void nat_handle_dns_query(NatContext_t *context, const struct NatIpv4View *ip, const struct NatUdpView *udp) {
    if (udp->payload_length > 1472) {
        return;
    }
    NatUdpFlow_t *flow = nat_alloc_udp_flow(context);
    if (flow == NULL) {
        return;
    }
    SOCKET socket_handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_handle == INVALID_SOCKET || !nat_set_nonblocking(socket_handle)) {
        if (socket_handle != INVALID_SOCKET) {
            closesocket(socket_handle);
        }
        memset(flow, 0, sizeof(*flow));
        flow->socket = INVALID_SOCKET;
        return;
    }
    struct sockaddr_in upstream = nat_sockaddr(context->upstream_dns_ip, context->upstream_dns_port);
    if (connect(socket_handle, (const struct sockaddr *)&upstream, sizeof(upstream)) != 0) {
        closesocket(socket_handle);
        memset(flow, 0, sizeof(*flow));
        flow->socket = INVALID_SOCKET;
        return;
    }
    if (udp->payload_length > 0
        && send(socket_handle, (const char *)udp->payload, (int)udp->payload_length, 0) < 0) {
        closesocket(socket_handle);
        memset(flow, 0, sizeof(*flow));
        flow->socket = INVALID_SOCKET;
        return;
    }
    uint64_t now = nat_now_ms();
    flow->used = true;
    flow->dns_proxy = true;
    flow->socket = socket_handle;
    flow->guest_ip = ip->source_ip;
    flow->guest_port = udp->source_port;
    flow->remote_ip = context->config.gateway_ip;
    flow->remote_port = 53;
    flow->last_activity_ms = now;
    flow->expiry_ms = now + NAT_DNS_TIMEOUT_MS;
}

void nat_handle_udp_guest(NatContext_t *context, const struct NatIpv4View *ip, const struct NatUdpView *udp) {
    if (udp->payload_length > 1472) {
        return;
    }
    NatUdpFlow_t *flow = nat_find_udp_flow(
        context,
        ip->source_ip,
        udp->source_port,
        ip->destination_ip,
        udp->destination_port
    );
    uint64_t now = nat_now_ms();
    if (flow != NULL) {
        flow->last_activity_ms = now;
        flow->expiry_ms = now + NAT_UDP_FLOW_TIMEOUT_MS;
        if (flow->shared_listener) {
            if (flow->has_host_peer) {
                sendto(
                    flow->socket,
                    (const char *)udp->payload,
                    (int)udp->payload_length,
                    0,
                    (const struct sockaddr *)&flow->host_peer,
                    (int)sizeof(flow->host_peer)
                );
            }
        } else {
            send(flow->socket, (const char *)udp->payload, (int)udp->payload_length, 0);
        }
        return;
    }
    flow = nat_alloc_udp_flow(context);
    if (flow == NULL) {
        return;
    }
    SOCKET socket_handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_handle == INVALID_SOCKET || !nat_set_nonblocking(socket_handle)) {
        if (socket_handle != INVALID_SOCKET) {
            closesocket(socket_handle);
        }
        memset(flow, 0, sizeof(*flow));
        flow->socket = INVALID_SOCKET;
        return;
    }
    struct sockaddr_in remote = nat_sockaddr(ip->destination_ip, udp->destination_port);
    if (connect(socket_handle, (const struct sockaddr *)&remote, sizeof(remote)) != 0) {
        closesocket(socket_handle);
        memset(flow, 0, sizeof(*flow));
        flow->socket = INVALID_SOCKET;
        return;
    }
    send(socket_handle, (const char *)udp->payload, (int)udp->payload_length, 0);
    flow->used = true;
    flow->socket = socket_handle;
    flow->guest_ip = ip->source_ip;
    flow->guest_port = udp->source_port;
    flow->remote_ip = ip->destination_ip;
    flow->remote_port = udp->destination_port;
    flow->last_activity_ms = now;
    flow->expiry_ms = now + NAT_UDP_FLOW_TIMEOUT_MS;
}

void nat_process_udp_sockets(NatContext_t *context, fd_set *read_set) {
    uint8_t buffer[1600];
    for (size_t index = 0; index < NAT_MAX_UDP_LISTENERS; index++) {
        NatUdpListener_t *listener = &context->udp_listeners[index];
        if (!listener->used || !FD_ISSET(listener->socket, read_set)) {
            continue;
        }
        for (;;) {
            struct sockaddr_in peer;
            host_socklen_t peer_length = (host_socklen_t)sizeof(peer);
            int received = recvfrom(
                listener->socket,
                (char *)buffer,
                (int)sizeof(buffer),
                0,
                (struct sockaddr *)&peer,
                &peer_length
            );
            if (received <= 0) {
                break;
            }
            uint32_t remote_ip = nat_sockaddr_ip(&peer);
            uint16_t remote_port = nat_sockaddr_port(&peer);
            NatUdpFlow_t *flow = nat_find_shared_flow(
                context,
                listener->socket,
                listener->guest_ip,
                listener->guest_port,
                remote_ip,
                remote_port
            );
            uint64_t now = nat_now_ms();
            if (flow == NULL) {
                flow = nat_alloc_udp_flow(context);
                if (flow == NULL) {
                    continue;
                }
                flow->used = true;
                flow->shared_listener = true;
                flow->socket = listener->socket;
                flow->guest_ip = listener->guest_ip;
                flow->guest_port = listener->guest_port;
                flow->remote_ip = remote_ip;
                flow->remote_port = remote_port;
                flow->has_host_peer = true;
                flow->host_peer = peer;
            }
            flow->last_activity_ms = now;
            flow->expiry_ms = now + NAT_UDP_FLOW_TIMEOUT_MS;
            nat_emit_ipv4_udp(
                context,
                remote_ip,
                remote_port,
                listener->guest_ip,
                listener->guest_port,
                buffer,
                (size_t)received
            );
        }
    }
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        NatUdpFlow_t *flow = &context->udp_flows[index];
        if (!flow->used || flow->shared_listener || !FD_ISSET(flow->socket, read_set)) {
            continue;
        }
        for (;;) {
            int received = recv(flow->socket, (char *)buffer, (int)sizeof(buffer), 0);
            if (received <= 0) {
                if (received < 0) {
                    int error = host_net_last_error();
                    if (!host_net_error_is_wouldblock(error)) {
                        nat_close_udp_flow(flow);
                    }
                }
                break;
            }
            uint64_t now = nat_now_ms();
            flow->last_activity_ms = now;
            flow->expiry_ms = now + NAT_UDP_FLOW_TIMEOUT_MS;
            nat_emit_ipv4_udp(
                context,
                flow->remote_ip,
                flow->remote_port,
                flow->guest_ip,
                flow->guest_port,
                buffer,
                (size_t)received
            );
            if (flow->dns_proxy) {
                nat_close_udp_flow(flow);
                break;
            }
        }
    }
}

uint64_t nat_udp_next_timeout(const NatContext_t *context, uint64_t now_ms) {
    uint64_t timeout = UINT64_MAX;
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        const NatUdpFlow_t *flow = &context->udp_flows[index];
        if (!flow->used) {
            continue;
        }
        uint64_t remaining = flow->expiry_ms > now_ms ? flow->expiry_ms - now_ms : 0;
        if (remaining == 0) {
            remaining = 1;
        }
        timeout = nat_min_timeout(timeout, remaining);
    }
    return timeout;
}

void nat_process_udp_timers(NatContext_t *context, uint64_t now_ms) {
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        NatUdpFlow_t *flow = &context->udp_flows[index];
        if (flow->used && flow->expiry_ms <= now_ms) {
            nat_close_udp_flow(flow);
        }
    }
}

void nat_close_all_udp(NatContext_t *context) {
    for (size_t index = 0; index < NAT_MAX_UDP_FLOWS; index++) {
        if (context->udp_flows[index].used) {
            nat_close_udp_flow(&context->udp_flows[index]);
        }
    }
    for (size_t index = 0; index < NAT_MAX_UDP_LISTENERS; index++) {
        NatUdpListener_t *listener = &context->udp_listeners[index];
        if (listener->used) {
            closesocket(listener->socket);
            memset(listener, 0, sizeof(*listener));
        }
    }
}
