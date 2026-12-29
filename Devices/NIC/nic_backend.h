#ifndef NIC_BACKEND_H
#define NIC_BACKEND_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct NicBackend NicBackend_t;
typedef void (*NicBackendReceiveFunction)(void *context, const uint8_t *frame, size_t length);
typedef void (*NicBackendLinkFunction)(void *context, bool link_up);

struct NicBackendOps {
    const char *name;
    bool (*link_up)(void *context);
    bool (*transmit)(void *context, const uint8_t *frame, size_t length);
    void (*destroy)(void *context);
};
typedef struct NicBackendOps NicBackendOps_t;

struct NicBackend {
    const NicBackendOps_t *ops;
    void *context;
    NicBackendReceiveFunction receive;
    void *receive_context;
    NicBackendLinkFunction link_change;
    void *link_context;
};
typedef struct NicBackend NicBackend_t;

static inline void nic_backend_deliver_frame(NicBackend_t *backend, const uint8_t *frame, size_t length) {
    if (backend != NULL && backend->receive != NULL) {
        backend->receive(backend->receive_context, frame, length);
    }
}

static inline void nic_backend_report_link(NicBackend_t *backend, bool link_up) {
    if (backend != NULL && backend->link_change != NULL) {
        backend->link_change(backend->link_context, link_up);
    }
}

void nic_backend_shutdown(NicBackend_t *backend);

bool nic_backend_loopback_init(NicBackend_t *backend);
bool nic_backend_udp_vnet_init(
    NicBackend_t *backend,
    uint32_t bind_ip,
    uint16_t bind_port,
    uint32_t peer_ip,
    uint16_t peer_port,
    bool has_peer
);

#define NIC_PORT_MAPPING_CAPACITY 16U

struct NicPortMapping {
    uint8_t protocol;
    uint16_t host_port;
    uint16_t guest_port;
    uint32_t guest_ip;
};
typedef struct NicPortMapping NicPortMapping_t;

struct NicNatConfig {
    uint64_t mac_address;
    uint32_t guest_ip;
    uint32_t gateway_ip;
    uint32_t netmask;
    uint32_t dns_ip;
    uint16_t dns_port;
    uint32_t port_mapping_count;
    NicPortMapping_t port_mappings[NIC_PORT_MAPPING_CAPACITY];
};
typedef struct NicNatConfig NicNatConfig_t;

bool nic_backend_nat_init(NicBackend_t *backend, const NicNatConfig_t *config);
bool nic_backend_nat_init_with_error(
    NicBackend_t *backend,
    const NicNatConfig_t *config,
    char *error,
    size_t error_size
);
bool nic_nat_validate_config(const NicNatConfig_t *config);

#endif
