#ifndef MMIO_H
#define MMIO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MMIO_BASE 0x10000000ULL
#define MMIO_DEVICE_WINDOW 0x1000ULL
#define MMIO_WINDOW_COUNT 16U
#define MMIO_REGION_SIZE (MMIO_DEVICE_WINDOW * (uint64_t)MMIO_WINDOW_COUNT)
#define MMIO_TERMINAL_OFFSET 0x0000ULL
#define MMIO_CLOCK_OFFSET 0x1000ULL
#define MMIO_MMU_OFFSET 0x2000ULL
#define MMIO_INTC_OFFSET 0x3000ULL
#define MMIO_KEYBOARD_OFFSET 0x4000ULL
#define MMIO_RTC_OFFSET 0x5000ULL
#define MMIO_NIC_OFFSET 0x6000ULL
#define MMIO_TERMINAL_BASE (MMIO_BASE + MMIO_TERMINAL_OFFSET)
#define MMIO_CLOCK_BASE (MMIO_BASE + MMIO_CLOCK_OFFSET)
#define MMIO_MMU_BASE (MMIO_BASE + MMIO_MMU_OFFSET)
#define MMIO_INTC_BASE (MMIO_BASE + MMIO_INTC_OFFSET)
#define MMIO_KEYBOARD_BASE (MMIO_BASE + MMIO_KEYBOARD_OFFSET)
#define MMIO_RTC_BASE (MMIO_BASE + MMIO_RTC_OFFSET)
#define MMIO_NIC_BASE (MMIO_BASE + MMIO_NIC_OFFSET)
#define MMIO_REGION_END (MMIO_BASE + MMIO_REGION_SIZE)
#define MMIO_MAX_DEVICES 8U

enum MMIOResult {
    MMIO_RESULT_UNMAPPED = 0,
    MMIO_RESULT_OK = 1,
    MMIO_RESULT_ERROR = 2,
};

typedef bool (*MMIOReadFunction)(void *context, uint64_t offset, uint64_t *value);
typedef bool (*MMIOWriteFunction)(void *context, uint64_t offset, uint64_t value);

struct MMIODevice {
    uint64_t offset;
    uint64_t size;
    void *context;
    MMIOReadFunction read;
    MMIOWriteFunction write;
};
typedef struct MMIODevice MMIODevice_t;

struct MMIOBus {
    uint64_t base;
    uint64_t size;
    MMIODevice_t devices[MMIO_MAX_DEVICES];
    size_t device_count;
};
typedef struct MMIOBus MMIOBus_t;

void mmio_bus_init(MMIOBus_t *bus);
void mmio_bus_init_with_base(MMIOBus_t *bus, uint64_t base);
bool mmio_bus_contains(const MMIOBus_t *bus, uint64_t address, uint64_t length);
bool mmio_bus_register(MMIOBus_t *bus, const MMIODevice_t *device);
enum MMIOResult mmio_bus_read64(MMIOBus_t *bus, uint64_t address, uint64_t *value);
enum MMIOResult mmio_bus_write64(MMIOBus_t *bus, uint64_t address, uint64_t value);

#endif
