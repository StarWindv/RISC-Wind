#include "./nic_backend.h"

#include <string.h>

static bool nic_loopback_link_up(void *context) {
    (void)context;
    return true;
}

static bool nic_loopback_transmit(void *context, const uint8_t *frame, size_t length) {
    NicBackend_t *backend = (NicBackend_t *)context;
    nic_backend_deliver_frame(backend, frame, length);
    return true;
}

static void nic_loopback_destroy(void *context) {
    (void)context;
}

static const NicBackendOps_t nic_loopback_ops = {
    .name = "loopback",
    .link_up = nic_loopback_link_up,
    .transmit = nic_loopback_transmit,
    .destroy = nic_loopback_destroy,
};

bool nic_backend_loopback_init(NicBackend_t *backend) {
    if (backend == NULL) {
        return false;
    }
    memset(backend, 0, sizeof(*backend));
    backend->ops = &nic_loopback_ops;
    backend->context = backend;
    return true;
}
