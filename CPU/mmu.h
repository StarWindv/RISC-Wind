#ifndef MMU_H
#define MMU_H

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

#include "./constant.h"

#define MMU_PERM_READ 0x1U
#define MMU_PERM_WRITE 0x2U
#define MMU_PERM_EXECUTE 0x4U
#define MMU_PERM_USER 0x8U
#define MMU_PERM_ALL (MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE)
#define MMU_MAX_REGIONS 64U

#if defined(__clang__) || defined(__GNUC__)
#define MMU_ALWAYS_INLINE static inline __attribute__((always_inline))
#else
#define MMU_ALWAYS_INLINE static inline
#endif

struct MMURegion {
    uint64_t start;
    uint64_t length;
    uint32_t permissions;
};
typedef struct MMURegion MMURegion_t;

struct MMU;
typedef struct MMU MMU_t;

struct MMU {
    uint8_t *buffer;
    uint8_t *page_common;
    uint64_t size;
    size_t page_count;
    MMURegion_t regions[MMU_MAX_REGIONS];
    size_t region_count;
};

bool mmu_init(MMU_t *mmu, uint64_t size);
void mmu_destroy(MMU_t *mmu);
bool mmu_add_region(MMU_t *mmu, uint64_t start, uint64_t length, uint32_t permissions);
void mmu_clear_regions(MMU_t *mmu);

MMU_ALWAYS_INLINE bool mmu_check_access(const MMU_t *mmu, uint64_t address, uint64_t length, uint32_t required_permissions) {
    if (length == 0) {
        return true;
    }
    if (mmu == NULL || address > UINT64_MAX - length) {
        return false;
    }
    if (mmu->region_count == 0) {
        return true;
    }
    uint64_t access_end = address + length;
    if (mmu->page_common != NULL && address <= mmu->size && length <= mmu->size - address) {
        size_t first_page = (size_t)(address >> 12);
        size_t last_page = (size_t)((access_end - 1) >> 12);
        if (first_page == last_page
            && first_page < mmu->page_count
            && (mmu->page_common[first_page] & required_permissions) == required_permissions) {
            return true;
        }
    }
    for (size_t index = 0; index < mmu->region_count; index++) {
        const MMURegion_t *region = &mmu->regions[index];
        if (region->start >= access_end) {
            break;
        }
        uint64_t region_end = region->start + region->length;
        if (region_end <= address) {
            continue;
        }
        if ((region->permissions & required_permissions) != required_permissions) {
            return false;
        }
    }
    return true;
}

bool mmu_check_access_user(
    const MMU_t *mmu,
    uint64_t address,
    uint64_t length,
    uint32_t required_permissions
);

MMU_ALWAYS_INLINE bool mmu_check_access_mode(
    const MMU_t *mmu,
    uint64_t address,
    uint64_t length,
    uint32_t required_permissions,
    bool user_mode
) {
    if (user_mode) {
        return mmu_check_access_user(mmu, address, length, required_permissions);
    }
    return mmu_check_access(mmu, address, length, required_permissions);
}

static inline void mmu_invariant_check(MMU_t *mmu, uint64_t address, size_t length) {
    if (mmu->buffer == NULL || address > mmu->size || length > mmu->size - address) {
        abort();
    }
}

static inline uint8_t read_08(MMU_t *mmu, uint64_t address) {
    mmu_invariant_check(mmu, address, 1);
    return mmu->buffer[address];
}

static inline uint16_t read_16(MMU_t *mmu, uint64_t address) {
    mmu_invariant_check(mmu, address, 2);
    return (uint16_t)mmu->buffer[address] | ((uint16_t)mmu->buffer[address + 1] << 8);
}

static inline uint32_t read_32(MMU_t *mmu, uint64_t address) {
    mmu_invariant_check(mmu, address, 4);
    return (uint32_t)mmu->buffer[address]
        | ((uint32_t)mmu->buffer[address + 1] << 8)
        | ((uint32_t)mmu->buffer[address + 2] << 16)
        | ((uint32_t)mmu->buffer[address + 3] << 24);
}

MMU_ALWAYS_INLINE uint64_t read_64(MMU_t *mmu, uint64_t address) {
    uint64_t value;
    if ((address & 7ULL) == 0) {
        value = __atomic_load_n(
            (const uint64_t *)(const void *)(mmu->buffer + address),
            __ATOMIC_ACQUIRE
        );
    } else {
        memcpy(&value, mmu->buffer + address, sizeof(value));
    }
    return value;
}

static inline void write_08(MMU_t *mmu, uint64_t address, uint8_t value) {
    mmu_invariant_check(mmu, address, 1);
    mmu->buffer[address] = value;
}

static inline void write_16(MMU_t *mmu, uint64_t address, uint16_t value) {
    mmu_invariant_check(mmu, address, 2);
    mmu->buffer[address + 0] = (uint8_t)(value);
    mmu->buffer[address + 1] = (uint8_t)(value >> 8);
}

static inline void write_32(MMU_t *mmu, uint64_t address, uint32_t value) {
    mmu_invariant_check(mmu, address, 4);
    mmu->buffer[address + 0] = (uint8_t)(value);
    mmu->buffer[address + 1] = (uint8_t)(value >> 8);
    mmu->buffer[address + 2] = (uint8_t)(value >> 16);
    mmu->buffer[address + 3] = (uint8_t)(value >> 24);
}

MMU_ALWAYS_INLINE void write_64(MMU_t *mmu, uint64_t address, uint64_t value) {
    if ((address & 7ULL) == 0) {
        __atomic_store_n(
            (uint64_t *)(void *)(mmu->buffer + address),
            value,
            __ATOMIC_RELEASE
        );
    } else {
        memcpy(mmu->buffer + address, &value, sizeof(value));
    }
}

#endif
