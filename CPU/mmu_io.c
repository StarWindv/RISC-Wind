#include "./mmu_io.h"

static bool mmu_io_read(void *context, uint64_t offset, uint64_t *value) {
    MMUIODevice_t *device = (MMUIODevice_t *)context;
    switch (offset) {
        case MMU_IO_REGISTER_START:
            *value = device->pending_start;
            return true;
        case MMU_IO_REGISTER_LENGTH:
            *value = device->pending_length;
            return true;
        case MMU_IO_REGISTER_PERMISSIONS:
            *value = device->pending_permissions;
            return true;
        case MMU_IO_REGISTER_STATUS:
            *value = device->status;
            return true;
        case MMU_IO_REGISTER_REGION_COUNT:
            *value = device->mmu != NULL ? (uint64_t)device->mmu->region_count : 0ULL;
            return true;
        default:
            return false;
    }
}

static bool mmu_io_write(void *context, uint64_t offset, uint64_t value) {
    MMUIODevice_t *device = (MMUIODevice_t *)context;
    switch (offset) {
        case MMU_IO_REGISTER_START:
            device->pending_start = value;
            return true;
        case MMU_IO_REGISTER_LENGTH:
            device->pending_length = value;
            return true;
        case MMU_IO_REGISTER_PERMISSIONS:
            device->pending_permissions = value;
            return true;
        case MMU_IO_REGISTER_COMMAND:
            if (device->mmu == NULL) {
                device->status = MMU_IO_STATUS_INVALID;
                return true;
            }
            if (value == MMU_IO_COMMAND_ADD_REGION) {
                if ((device->pending_permissions & ~(uint64_t)(MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE | MMU_PERM_USER)) != 0) {
                    device->status = MMU_IO_STATUS_INVALID;
                } else if (device->mmu->region_count >= MMU_MAX_REGIONS) {
                    device->status = MMU_IO_STATUS_FULL;
                } else if (mmu_add_region(
                               device->mmu,
                               device->pending_start,
                               device->pending_length,
                               (uint32_t)device->pending_permissions)) {
                    device->status = MMU_IO_STATUS_OK;
                } else {
                    device->status = MMU_IO_STATUS_INVALID;
                }
                return true;
            }
            if (value == MMU_IO_COMMAND_CLEAR_REGIONS) {
                mmu_clear_regions(device->mmu);
                device->status = MMU_IO_STATUS_OK;
                return true;
            }
            device->status = MMU_IO_STATUS_INVALID;
            return true;
        default:
            return false;
    }
}

bool mmu_io_device_init(MMUIODevice_t *device, MMU_t *mmu) {
    if (device == NULL || mmu == NULL) {
        return false;
    }
    device->mmu = mmu;
    device->pending_start = 0;
    device->pending_length = 0;
    device->pending_permissions = 0;
    device->status = MMU_IO_STATUS_OK;
    return true;
}

MMIODevice_t mmu_io_device_mmio(MMUIODevice_t *device) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_MMU_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = mmu_io_read;
    mmio.write = mmu_io_write;
    return mmio;
}
