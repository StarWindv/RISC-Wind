#ifndef MMU_IO_H
#define MMU_IO_H

#include <stdint.h>
#include <stdbool.h>
#include "./mmu.h"
#include "../Devices/mmio.h"

#define MMU_IO_REGISTER_START 0x00ULL
#define MMU_IO_REGISTER_LENGTH 0x08ULL
#define MMU_IO_REGISTER_PERMISSIONS 0x10ULL
#define MMU_IO_REGISTER_COMMAND 0x18ULL
#define MMU_IO_REGISTER_STATUS 0x20ULL
#define MMU_IO_REGISTER_REGION_COUNT 0x28ULL

#define MMU_IO_COMMAND_ADD_REGION 1ULL
#define MMU_IO_COMMAND_CLEAR_REGIONS 2ULL

#define MMU_IO_STATUS_OK 0ULL
#define MMU_IO_STATUS_INVALID 1ULL
#define MMU_IO_STATUS_FULL 2ULL

struct MMUIODevice {
    MMU_t *mmu;
    uint64_t pending_start;
    uint64_t pending_length;
    uint64_t pending_permissions;
    uint64_t status;
};
typedef struct MMUIODevice MMUIODevice_t;

bool mmu_io_device_init(MMUIODevice_t *device, MMU_t *mmu);
MMIODevice_t mmu_io_device_mmio(MMUIODevice_t *device);

#endif
