#include "./mmio.h"


static bool mmio_range_overlaps(uint64_t left_start, uint64_t left_size, uint64_t right_start, uint64_t right_size) {
    uint64_t left_end = left_start + left_size;
    uint64_t right_end = right_start + right_size;
    return left_start < right_end && right_start < left_end;
}

void mmio_bus_init(MMIOBus_t *bus) {
    bus->device_count = 0;
}

bool mmio_bus_register(MMIOBus_t *bus, const MMIODevice_t *device) {
    if (bus == NULL || device == NULL) {
        return false;
    }
    if (device->size == 0 || device->base + device->size < device->base) {
        return false;
    }
    if ((device->base % 8) != 0 || (device->size % 8) != 0) {
        return false;
    }
    if ((device->read == NULL && device->write == NULL)) {
        return false;
    }
    if (bus->device_count >= MMIO_MAX_DEVICES) {
        return false;
    }
    for (size_t index = 0; index < bus->device_count; index++) {
        const MMIODevice_t *existing = &bus->devices[index];
        if (mmio_range_overlaps(existing->base, existing->size, device->base, device->size)) {
            return false;
        }
    }
    bus->devices[bus->device_count] = *device;
    bus->device_count++;
    return true;
}

static MMIODevice_t *mmio_bus_find(MMIOBus_t *bus, uint64_t address, uint64_t *offset) {
    for (size_t index = 0; index < bus->device_count; index++) {
        MMIODevice_t *device = &bus->devices[index];
        if (address < device->base) {
            continue;
        }
        uint64_t relative = address - device->base;
        if (relative <= device->size && device->size - relative >= 8) {
            *offset = relative;
            return device;
        }
    }
    return NULL;
}

enum MMIOResult mmio_bus_read64(MMIOBus_t *bus, uint64_t address, uint64_t *value) {
    if (bus == NULL || value == NULL) {
        return MMIO_RESULT_ERROR;
    }
    uint64_t offset = 0;
    MMIODevice_t *device = mmio_bus_find(bus, address, &offset);
    if (device == NULL) {
        return MMIO_RESULT_UNMAPPED;
    }
    if ((offset % 8) != 0 || device->read == NULL) {
        return MMIO_RESULT_ERROR;
    }
    if (!device->read(device->context, offset, value)) {
        return MMIO_RESULT_ERROR;
    }
    return MMIO_RESULT_OK;
}

enum MMIOResult mmio_bus_write64(MMIOBus_t *bus, uint64_t address, uint64_t value) {
    if (bus == NULL) {
        return MMIO_RESULT_ERROR;
    }
    uint64_t offset = 0;
    MMIODevice_t *device = mmio_bus_find(bus, address, &offset);
    if (device == NULL) {
        return MMIO_RESULT_UNMAPPED;
    }
    if ((offset % 8) != 0 || device->write == NULL) {
        return MMIO_RESULT_ERROR;
    }
    if (!device->write(device->context, offset, value)) {
        return MMIO_RESULT_ERROR;
    }
    return MMIO_RESULT_OK;
}
