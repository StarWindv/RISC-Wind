#include "./nic_nat_internal.h"

#include <ipexport.h>
#include <iphlpapi.h>
#include <icmpapi.h>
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
    EnterCriticalSection(&context->icmp_lock);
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
        WakeConditionVariable(&context->icmp_condition);
    }
    LeaveCriticalSection(&context->icmp_lock);
}

static DWORD WINAPI nat_icmp_thread(LPVOID argument) {
    NatContext_t *context = (NatContext_t *)argument;
    HANDLE icmp_handle = IcmpCreateFile();
    uint8_t reply_buffer[sizeof(ICMP_ECHO_REPLY) + NAT_ICMP_MAX_DATA + 128U];
    for (;;) {
        NatIcmpRequest request;
        EnterCriticalSection(&context->icmp_lock);
        while (context->icmp_count == 0
            && InterlockedCompareExchange((volatile LONG *)&context->icmp_stopping, 0, 0) == 0) {
            SleepConditionVariableCS(&context->icmp_condition, &context->icmp_lock, INFINITE);
        }
        if (InterlockedCompareExchange((volatile LONG *)&context->icmp_stopping, 0, 0) != 0) {
            LeaveCriticalSection(&context->icmp_lock);
            break;
        }
        request = context->icmp_requests[context->icmp_head];
        context->icmp_head = (context->icmp_head + 1U) % NAT_ICMP_QUEUE_CAPACITY;
        context->icmp_count--;
        LeaveCriticalSection(&context->icmp_lock);
        if (icmp_handle == INVALID_HANDLE_VALUE) {
            continue;
        }
        DWORD reply_count = IcmpSendEcho(
            icmp_handle,
            htonl(request.remote_ip),
            request.data,
            request.data_length,
            NULL,
            reply_buffer,
            (DWORD)sizeof(reply_buffer),
            1000
        );
        if (reply_count == 0) {
            continue;
        }
        ICMP_ECHO_REPLY *reply = (ICMP_ECHO_REPLY *)reply_buffer;
        if (reply->Status != IP_SUCCESS) {
            continue;
        }
        size_t data_length = reply->DataSize;
        if (data_length > NAT_ICMP_MAX_DATA) {
            data_length = NAT_ICMP_MAX_DATA;
        }
        uint8_t icmp[8 + NAT_ICMP_MAX_DATA];
        memset(icmp, 0, sizeof(icmp));
        icmp[0] = 0;
        icmp[1] = 0;
        nic_write_be16(icmp + 4, request.identifier);
        nic_write_be16(icmp + 6, request.sequence);
        if (data_length > 0 && reply->Data != NULL) {
            memcpy(icmp + 8, reply->Data, data_length);
        } else {
            data_length = request.data_length;
            if (data_length > 0) {
                memcpy(icmp + 8, request.data, data_length);
            }
        }
        nat_emit_ipv4_icmp(context, request.remote_ip, request.guest_ip, icmp, 8 + data_length);
    }
    if (icmp_handle != INVALID_HANDLE_VALUE) {
        IcmpCloseHandle(icmp_handle);
    }
    return 0;
}

bool nat_icmp_worker_init(NatContext_t *context) {
    InitializeCriticalSection(&context->icmp_lock);
    InitializeConditionVariable(&context->icmp_condition);
    context->icmp_head = 0;
    context->icmp_tail = 0;
    context->icmp_count = 0;
    context->icmp_stopping = 0;
    context->icmp_thread = CreateThread(NULL, 0, nat_icmp_thread, context, 0, NULL);
    if (context->icmp_thread == NULL) {
        DeleteCriticalSection(&context->icmp_lock);
        return false;
    }
    return true;
}

void nat_icmp_worker_shutdown(NatContext_t *context) {
    if (context == NULL) {
        return;
    }
    InterlockedExchange((volatile LONG *)&context->icmp_stopping, 1);
    EnterCriticalSection(&context->icmp_lock);
    WakeAllConditionVariable(&context->icmp_condition);
    LeaveCriticalSection(&context->icmp_lock);
    if (context->icmp_thread != NULL) {
        WaitForSingleObject(context->icmp_thread, INFINITE);
        CloseHandle(context->icmp_thread);
        context->icmp_thread = NULL;
    }
    DeleteCriticalSection(&context->icmp_lock);
}
