#include "./nic_backend.h"

#include <string.h>

void nic_backend_shutdown(NicBackend_t *backend) {
    if (backend == NULL) {
        return;
    }
    if (backend->ops != NULL && backend->ops->destroy != NULL) {
        backend->ops->destroy(backend->context);
    }
    memset(backend, 0, sizeof(*backend));
}
