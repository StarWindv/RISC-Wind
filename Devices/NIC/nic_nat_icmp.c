// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_internal.h"

#ifdef _WIN32
#include <ipexport.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#else
#include <sys/time.h>
#endif
#include <string.h>

void nat_handle_local_icmp(NatContext_t *context, const struct NatIpv4View *ip) {
    if (ip->protocol != 1 || ip->payload_length < 8) {
        return;
    }
    const uint8_t *request = ip->payload;
    if (request[0] != 8 || request[1] != 0) {
        return;
    }
    uint8_t reply[1500];
    size_t length = ip->payload_length;
    if (length > sizeof(reply)) {
        return;
    }
    memcpy(reply, request, length);
    reply[0] = 0;
    reply[1] = 0;
    nat_emit_ipv4_icmp(context, ip->destination_ip, ip->source_ip, reply, length);
}

void nat_send_external_icmp(NatContext_t *context, const struct NatIpv4View *ip) {
    if (ip->protocol != 1 || ip->payload_length < 8) {
        return;
    }
    const uint8_t *request = ip->payload;
    if (request[0] != 8 || request[1] != 0) {
        return;
    }
    size_t data_length = ip->payload_length - 8;
    if (data_length > NAT_ICMP_MAX_DATA) {
        data_length = NAT_ICMP_MAX_DATA;
    }
    host_mutex_lock(&context->icmp_lock);
    if (context->icmp_count < NAT_ICMP_QUEUE_CAPACITY) {
        NatIcmpRequest *slot = &context->icmp_requests[context->icmp_tail];
        slot->remote_ip = ip->destination_ip;
        slot->guest_ip = ip->source_ip;
        slot->identifier = nic_read_be16(request + 4);
        slot->sequence = nic_read_be16(request + 6);
        slot->data_length = (uint16_t)data_length;
        if (data_length > 0) {
            memcpy(slot->data, request + 8, data_length);
        }
        context->icmp_tail = (context->icmp_tail + 1U) % NAT_ICMP_QUEUE_CAPACITY;
        context->icmp_count++;
        host_cond_signal(&context->icmp_condition);
    }
    host_mutex_unlock(&context->icmp_lock);
}

#ifdef _WIN32
static bool nat_icmp_execute_request(
    void *icmp_handle,
    const NatIcmpRequest *request,
    uint8_t *out_data,
    size_t *out_length
) {
    uint8_t reply_buffer[sizeof(ICMP_ECHO_REPLY) + NAT_ICMP_MAX_DATA + 128U];
    DWORD reply_count = IcmpSendEcho(
        (HANDLE)icmp_handle,
        htonl(request->remote_ip),
        request->data,
        request->data_length,
        NULL,
        reply_buffer,
        (DWORD)sizeof(reply_buffer),
        1000
    );
    if (reply_count == 0) {
        return false;
    }
    ICMP_ECHO_REPLY *reply = (ICMP_ECHO_REPLY *)reply_buffer;
    if (reply->Status != IP_SUCCESS) {
        return false;
    }
    size_t data_length = reply->DataSize;
    if (data_length > NAT_ICMP_MAX_DATA) {
        data_length = NAT_ICMP_MAX_DATA;
    }
    if (data_length > 0 && reply->Data != NULL) {
        memcpy(out_data, reply->Data, data_length);
        *out_length = data_length;
    } else {
        data_length = request->data_length;
        if (data_length > 0) {
            memcpy(out_data, request->data, data_length);
        }
        *out_length = data_length;
    }
    return true;
}
#else
static uint16_t nat_icmp_checksum_local(const uint8_t *data, size_t length) {
    return nic_icmp_checksum(data, length);
}

static bool nat_icmp_execute_request(
    void *icmp_handle,
    const NatIcmpRequest *request,
    uint8_t *out_data,
    size_t *out_length
) {
    SOCKET sock = *(SOCKET *)icmp_handle;
    if (sock == INVALID_SOCKET) {
        return false;
    }
    uint8_t packet[8 + NAT_ICMP_MAX_DATA];
    memset(packet, 0, sizeof(packet));
    packet[0] = 8;
    packet[1] = 0;
    nic_write_be16(packet + 4, request->identifier);
    nic_write_be16(packet + 6, request->sequence);
    if (request->data_length > 0) {
        memcpy(packet + 8, request->data, request->data_length);
    }
    size_t total = 8 + request->data_length;
    nic_write_be16(packet + 2, nat_icmp_checksum_local(packet, total));

    struct sockaddr_in dest = nat_sockaddr(request->remote_ip, 0);
    if (sendto(sock, (const char *)packet, (int)total, 0, (const struct sockaddr *)&dest, (host_socklen_t)sizeof(dest)) < 0) {
        return false;
    }
    uint8_t reply_buffer[8 + NAT_ICMP_MAX_DATA + 64U];
    for (int attempt = 0; attempt < 4; attempt++) {
        struct sockaddr_in source;
        host_socklen_t source_length = (host_socklen_t)sizeof(source);
        int received = (int)recvfrom(
            sock,
            (char *)reply_buffer,
            (int)sizeof(reply_buffer),
            0,
            (struct sockaddr *)&source,
            &source_length
        );
        if (received < 8) {
            return false;
        }
        const uint8_t *icmp = reply_buffer;
        size_t icmp_length = (size_t)received;
        if ((reply_buffer[0] >> 4) == 4 && icmp_length >= 28) {
            size_t ip_header_length = (size_t)(reply_buffer[0] & 0x0FU) * 4U;
            if (ip_header_length >= 20 && ip_header_length + 8 <= icmp_length) {
                icmp = reply_buffer + ip_header_length;
                icmp_length -= ip_header_length;
            }
        }
        if (icmp[0] != 0 || icmp[1] != 0) {
            continue;
        }
        size_t data_length = icmp_length - 8;
        if (data_length > NAT_ICMP_MAX_DATA) {
            data_length = NAT_ICMP_MAX_DATA;
        }
        if (data_length > 0) {
            memcpy(out_data, icmp + 8, data_length);
            *out_length = data_length;
        } else {
            data_length = request->data_length;
            if (data_length > 0) {
                memcpy(out_data, request->data, data_length);
            }
            *out_length = data_length;
        }
        return true;
    }
    return false;
}
#endif

#ifdef _WIN32
static DWORD WINAPI nat_icmp_thread(LPVOID argument)
#else
static void *nat_icmp_thread(void *argument)
#endif
{
    NatContext_t *context = (NatContext_t *)argument;
#ifdef _WIN32
    HANDLE icmp_handle = IcmpCreateFile();
    void *handle_ptr = (void *)icmp_handle;
#else
    SOCKET icmp_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    if (icmp_socket != INVALID_SOCKET) {
        host_net_set_recv_timeout_ms(icmp_socket, 1000);
    }
    void *handle_ptr = (void *)&icmp_socket;
#endif
    for (;;) {
        NatIcmpRequest request;
        host_mutex_lock(&context->icmp_lock);
        while (context->icmp_count == 0
            && host_atomic_load_i32(&context->icmp_stopping) == 0) {
            host_cond_wait(&context->icmp_condition, &context->icmp_lock);
        }
        if (host_atomic_load_i32(&context->icmp_stopping) != 0) {
            host_mutex_unlock(&context->icmp_lock);
            break;
        }
        request = context->icmp_requests[context->icmp_head];
        context->icmp_head = (context->icmp_head + 1U) % NAT_ICMP_QUEUE_CAPACITY;
        context->icmp_count--;
        host_mutex_unlock(&context->icmp_lock);
        uint8_t data_buffer[NAT_ICMP_MAX_DATA];
        size_t data_length = 0;
        if (!nat_icmp_execute_request(handle_ptr, &request, data_buffer, &data_length)) {
            continue;
        }
        uint8_t icmp[8 + NAT_ICMP_MAX_DATA];
        memset(icmp, 0, sizeof(icmp));
        icmp[0] = 0;
        icmp[1] = 0;
        nic_write_be16(icmp + 4, request.identifier);
        nic_write_be16(icmp + 6, request.sequence);
        if (data_length > 0) {
            memcpy(icmp + 8, data_buffer, data_length);
        }
        nat_emit_ipv4_icmp(context, request.remote_ip, request.guest_ip, icmp, 8 + data_length);
    }
#ifdef _WIN32
    if (icmp_handle != INVALID_HANDLE_VALUE) {
        IcmpCloseHandle(icmp_handle);
    }
#else
    if (icmp_socket != INVALID_SOCKET) {
        closesocket(icmp_socket);
    }
#endif
    return 0;
}

bool nat_icmp_worker_init(NatContext_t *context) {
    if (!host_mutex_init(&context->icmp_lock)) {
        return false;
    }
    if (!host_cond_init(&context->icmp_condition)) {
        host_mutex_destroy(&context->icmp_lock);
        return false;
    }
    context->icmp_head = 0;
    context->icmp_tail = 0;
    context->icmp_count = 0;
    context->icmp_stopping = 0;
    if (!host_thread_create(&context->icmp_thread, nat_icmp_thread, context)) {
        host_cond_destroy(&context->icmp_condition);
        host_mutex_destroy(&context->icmp_lock);
        return false;
    }
    return true;
}

void nat_icmp_worker_shutdown(NatContext_t *context) {
    if (context == NULL) {
        return;
    }
    host_atomic_store_i32(&context->icmp_stopping, 1);
    host_mutex_lock(&context->icmp_lock);
    host_cond_broadcast(&context->icmp_condition);
    host_mutex_unlock(&context->icmp_lock);
    host_thread_join(&context->icmp_thread);
    host_cond_destroy(&context->icmp_condition);
    host_mutex_destroy(&context->icmp_lock);
}
