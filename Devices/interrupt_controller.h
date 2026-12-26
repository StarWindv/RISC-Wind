#ifndef INTERRUPT_CONTROLLER_H
#define INTERRUPT_CONTROLLER_H

#include <stdint.h>
#include <stdbool.h>
#include "./mmio.h"

#define INTC_MMIO_REGISTER_PENDING 0x00ULL
#define INTC_MMIO_REGISTER_ENABLE 0x08ULL
#define INTC_MMIO_REGISTER_CLEAR 0x10ULL
#define INTC_MMIO_REGISTER_TRIGGER 0x18ULL

#define INTC_LINE_COUNT 6U
#define INTC_LINE_MASK ((1ULL << INTC_LINE_COUNT) - 1ULL)

enum InterruptLine {
    INTC_LINE_TIMER = 0,
    INTC_LINE_DISK = 1,
    INTC_LINE_SOFTWARE = 2,
    INTC_LINE_KEYBOARD = 3,
    INTC_LINE_RTC = 4,
    INTC_LINE_NIC = 5,
};

typedef void (*InterruptNotifyFunction)(void *context);

struct InterruptController {
    uint64_t pending;
    uint64_t enable;
    InterruptNotifyFunction notify;
    void *notify_context;
};
typedef struct InterruptController InterruptController_t;

bool intc_init(InterruptController_t *controller);
MMIODevice_t intc_mmio(InterruptController_t *controller);
void intc_set_notify(InterruptController_t *controller, InterruptNotifyFunction notify, void *context);
void intc_raise(InterruptController_t *controller, uint32_t line);
bool intc_get_pending_line(const InterruptController_t *controller, uint32_t *line);

#endif
