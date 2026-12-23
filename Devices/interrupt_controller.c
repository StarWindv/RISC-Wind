#include "./interrupt_controller.h"

#include <string.h>

static bool intc_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    InterruptController_t *controller = (InterruptController_t *)context;
    switch (offset) {
        case INTC_MMIO_REGISTER_PENDING:
            *value = __atomic_load_n(&controller->pending, __ATOMIC_ACQUIRE) & INTC_LINE_MASK;
            return true;
        case INTC_MMIO_REGISTER_ENABLE:
            *value = __atomic_load_n(&controller->enable, __ATOMIC_ACQUIRE) & INTC_LINE_MASK;
            return true;
        default:
            return false;
    }
}

static bool intc_mmio_write(void *context, uint64_t offset, uint64_t value) {
    InterruptController_t *controller = (InterruptController_t *)context;
    switch (offset) {
        case INTC_MMIO_REGISTER_ENABLE:
            __atomic_store_n(&controller->enable, value & INTC_LINE_MASK, __ATOMIC_RELEASE);
            return true;
        case INTC_MMIO_REGISTER_CLEAR:
            __atomic_fetch_and(&controller->pending, ~(value & INTC_LINE_MASK), __ATOMIC_RELEASE);
            return true;
        case INTC_MMIO_REGISTER_TRIGGER:
            __atomic_fetch_or(&controller->pending, value & INTC_LINE_MASK, __ATOMIC_RELEASE);
            return true;
        default:
            return false;
    }
}

bool intc_init(InterruptController_t *controller) {
    if (controller == NULL) {
        return false;
    }
    memset(controller, 0, sizeof(*controller));
    return true;
}

MMIODevice_t intc_mmio(InterruptController_t *controller) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_INTC_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = controller;
    mmio.read = intc_mmio_read;
    mmio.write = intc_mmio_write;
    return mmio;
}

void intc_set_notify(InterruptController_t *controller, InterruptNotifyFunction notify, void *context) {
    if (controller == NULL) {
        return;
    }
    controller->notify = notify;
    controller->notify_context = context;
}

void intc_raise(InterruptController_t *controller, uint32_t line) {
    if (controller == NULL || line >= INTC_LINE_COUNT) {
        return;
    }
    __atomic_fetch_or(&controller->pending, 1ULL << line, __ATOMIC_RELEASE);
    if (controller->notify != NULL) {
        controller->notify(controller->notify_context);
    }
}

bool intc_get_pending_line(const InterruptController_t *controller, uint32_t *line) {
    if (controller == NULL || line == NULL) {
        return false;
    }
    uint64_t pending = __atomic_load_n(&controller->pending, __ATOMIC_ACQUIRE)
        & __atomic_load_n(&controller->enable, __ATOMIC_ACQUIRE)
        & INTC_LINE_MASK;
    if (pending == 0) {
        return false;
    }
    uint32_t selected = 0;
    while ((pending & (1ULL << selected)) == 0) {
        selected++;
    }
    *line = selected;
    return true;
}
