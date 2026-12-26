#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "./nic_backend.h"

#include <stdlib.h>
#include <string.h>

#define NIC_VNET_QUEUE_CAPACITY 64U
#define NIC_VNET_MAX_FRAME 1600U

struct NicVnetContext {
    NicBackend_t *backend;
    SOCKET socket_handle;
    struct sockaddr_in peer_address;
    bool has_peer;
    volatile LONG stopping;
    bool link_up;

    CRITICAL_SECTION queue_lock;
    CONDITION_VARIABLE queue_condition;
    uint8_t queue_frames[NIC_VNET_QUEUE_CAPACITY][NIC_VNET_MAX_FRAME];
    size_t queue_lengths[NIC_VNET_QUEUE_CAPACITY];
    size_t queue_head;
    size_t queue_tail;
    size_t queue_count;

    HANDLE receive_thread;
    HANDLE send_thread;
};
typedef struct NicVnetContext NicVnetContext_t;

static bool vnet_is_stopping(const NicVnetContext_t *context) {
    return InterlockedCompareExchange((volatile LONG *)&context->stopping, 0, 0) != 0;
}

static bool vnet_link_up(void *context) {
    NicVnetContext_t *vnet = (NicVnetContext_t *)context;
    return vnet->link_up;
}

static bool vnet_enqueue(NicVnetContext_t *vnet, const uint8_t *frame, size_t length) {
    if (length == 0 || length > NIC_VNET_MAX_FRAME) {
        return false;
    }
    EnterCriticalSection(&vnet->queue_lock);
    if (vnet->queue_count >= NIC_VNET_QUEUE_CAPACITY) {
        LeaveCriticalSection(&vnet->queue_lock);
        return false;
    }
    memcpy(vnet->queue_frames[vnet->queue_tail], frame, length);
    vnet->queue_lengths[vnet->queue_tail] = length;
    vnet->queue_tail = (vnet->queue_tail + 1U) % NIC_VNET_QUEUE_CAPACITY;
    vnet->queue_count++;
    WakeConditionVariable(&vnet->queue_condition);
    LeaveCriticalSection(&vnet->queue_lock);
    return true;
}

static bool vnet_transmit(void *context, const uint8_t *frame, size_t length) {
    NicVnetContext_t *vnet = (NicVnetContext_t *)context;
    if (!vnet->has_peer) {
        return false;
    }
    return vnet_enqueue(vnet, frame, length);
}

static DWORD WINAPI vnet_receive_thread(LPVOID argument) {
    NicVnetContext_t *vnet = (NicVnetContext_t *)argument;
    uint8_t buffer[NIC_VNET_MAX_FRAME + 256U];
    for (;;) {
        struct sockaddr_in source;
        int source_length = (int)sizeof(source);
        int received = recvfrom(
            vnet->socket_handle,
            (char *)buffer,
            (int)sizeof(buffer),
            0,
            (struct sockaddr *)&source,
            &source_length
        );
        if (received <= 0) {
            if (vnet_is_stopping(vnet)) {
                break;
            }
            continue;
        }
        if (vnet->has_peer) {
            if (source.sin_port != vnet->peer_address.sin_port
                || source.sin_addr.s_addr != vnet->peer_address.sin_addr.s_addr) {
                continue;
            }
        }
        nic_backend_deliver_frame(vnet->backend, buffer, (size_t)received);
    }
    return 0;
}

static DWORD WINAPI vnet_send_thread(LPVOID argument) {
    NicVnetContext_t *vnet = (NicVnetContext_t *)argument;
    uint8_t frame[NIC_VNET_MAX_FRAME];
    for (;;) {
        size_t length = 0;
        EnterCriticalSection(&vnet->queue_lock);
        while (vnet->queue_count == 0 && !vnet_is_stopping(vnet)) {
            SleepConditionVariableCS(&vnet->queue_condition, &vnet->queue_lock, INFINITE);
        }
        if (vnet->queue_count == 0 && vnet_is_stopping(vnet)) {
            LeaveCriticalSection(&vnet->queue_lock);
            break;
        }
        length = vnet->queue_lengths[vnet->queue_head];
        memcpy(frame, vnet->queue_frames[vnet->queue_head], length);
        vnet->queue_head = (vnet->queue_head + 1U) % NIC_VNET_QUEUE_CAPACITY;
        vnet->queue_count--;
        LeaveCriticalSection(&vnet->queue_lock);
        sendto(
            vnet->socket_handle,
            (const char *)frame,
            (int)length,
            0,
            (const struct sockaddr *)&vnet->peer_address,
            (int)sizeof(vnet->peer_address)
        );
    }
    return 0;
}

static void vnet_destroy(void *context) {
    NicVnetContext_t *vnet = (NicVnetContext_t *)context;
    if (vnet == NULL) {
        return;
    }
    InterlockedExchange((volatile LONG *)&vnet->stopping, 1);
    EnterCriticalSection(&vnet->queue_lock);
    WakeAllConditionVariable(&vnet->queue_condition);
    LeaveCriticalSection(&vnet->queue_lock);
    if (vnet->socket_handle != INVALID_SOCKET) {
        shutdown(vnet->socket_handle, SD_BOTH);
        closesocket(vnet->socket_handle);
        vnet->socket_handle = INVALID_SOCKET;
    }
    if (vnet->receive_thread != NULL) {
        WaitForSingleObject(vnet->receive_thread, INFINITE);
        CloseHandle(vnet->receive_thread);
    }
    if (vnet->send_thread != NULL) {
        WaitForSingleObject(vnet->send_thread, INFINITE);
        CloseHandle(vnet->send_thread);
    }
    DeleteCriticalSection(&vnet->queue_lock);
    WSACleanup();
    free(vnet);
}

static bool vnet_fill_address(
    struct sockaddr_in *address,
    uint32_t ip_host_order,
    uint16_t port
) {
    memset(address, 0, sizeof(*address));
    address->sin_family = AF_INET;
    address->sin_port = htons(port);
    address->sin_addr.s_addr = htonl(ip_host_order);
    return true;
}

static const NicBackendOps_t nic_vnet_ops = {
    .name = "udp-vnet",
    .link_up = vnet_link_up,
    .transmit = vnet_transmit,
    .destroy = vnet_destroy,
};

bool nic_backend_udp_vnet_init(
    NicBackend_t *backend,
    uint32_t bind_ip,
    uint16_t bind_port,
    uint32_t peer_ip,
    uint16_t peer_port,
    bool has_peer
) {
    if (backend == NULL || bind_port == 0) {
        return false;
    }
    if (has_peer && (peer_ip == 0 || peer_port == 0)) {
        return false;
    }
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return false;
    }
    NicVnetContext_t *vnet = (NicVnetContext_t *)calloc(1, sizeof(*vnet));
    if (vnet == NULL) {
        WSACleanup();
        return false;
    }
    vnet->backend = backend;
    vnet->socket_handle = INVALID_SOCKET;
    vnet->has_peer = has_peer;
    InitializeCriticalSection(&vnet->queue_lock);
    InitializeConditionVariable(&vnet->queue_condition);
    vnet_fill_address(&vnet->peer_address, peer_ip, peer_port);

    SOCKET handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (handle == INVALID_SOCKET) {
        DeleteCriticalSection(&vnet->queue_lock);
        free(vnet);
        WSACleanup();
        return false;
    }
    vnet->socket_handle = handle;
    struct sockaddr_in bind_address;
    vnet_fill_address(&bind_address, bind_ip, bind_port);
    if (bind(handle, (const struct sockaddr *)&bind_address, sizeof(bind_address)) != 0) {
        closesocket(handle);
        DeleteCriticalSection(&vnet->queue_lock);
        free(vnet);
        WSACleanup();
        return false;
    }
    vnet->link_up = true;
    vnet->receive_thread = CreateThread(NULL, 0, vnet_receive_thread, vnet, 0, NULL);
    if (vnet->receive_thread == NULL) {
        closesocket(handle);
        DeleteCriticalSection(&vnet->queue_lock);
        free(vnet);
        WSACleanup();
        return false;
    }
    vnet->send_thread = CreateThread(NULL, 0, vnet_send_thread, vnet, 0, NULL);
    if (vnet->send_thread == NULL) {
        InterlockedExchange(&vnet->stopping, 1);
        closesocket(handle);
        WaitForSingleObject(vnet->receive_thread, INFINITE);
        CloseHandle(vnet->receive_thread);
        DeleteCriticalSection(&vnet->queue_lock);
        free(vnet);
        WSACleanup();
        return false;
    }
    memset(backend, 0, sizeof(*backend));
    backend->ops = &nic_vnet_ops;
    backend->context = vnet;
    return true;
}
