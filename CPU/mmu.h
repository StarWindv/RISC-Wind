// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef MMU_H
#define MMU_H

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include "../Image/host_platform.h"

#include "./constant.h"

#define MMU_PERM_READ 0x1U
#define MMU_PERM_WRITE 0x2U
#define MMU_PERM_EXECUTE 0x4U
#define MMU_PERM_USER 0x8U
#define MMU_PERM_ALL (MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE)
#define MMU_MAX_REGIONS 64U
#define MMU_PAGE_SHIFT 12U
#define MMU_PAGE_SIZE (1ULL << MMU_PAGE_SHIFT)
#define MMU_PAGE_MASK (MMU_PAGE_SIZE - 1ULL)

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

struct MMUPageEntry {
    uint64_t key;
    uint8_t *host;
};
typedef struct MMUPageEntry MMUPageEntry_t;

struct MMUPageTable {
    size_t capacity;
    MMUPageEntry_t *entries;
    struct MMUPageTable *retired_next;
};
typedef struct MMUPageTable MMUPageTable_t;

struct MMU;
typedef struct MMU MMU_t;

struct MMU {
    uint64_t size;
    MMUPageTable_t *pages;
    size_t page_count;
    host_mutex_t page_lock;
    bool lock_initialized;
    MMURegion_t regions[MMU_MAX_REGIONS];
    size_t region_count;
    uint32_t region_version;
};

bool mmu_init(MMU_t *mmu, uint64_t size);
void mmu_destroy(MMU_t *mmu);
bool mmu_add_region(MMU_t *mmu, uint64_t start, uint64_t length, uint32_t permissions);
void mmu_clear_regions(MMU_t *mmu);
uint8_t *mmu_page_find(const MMU_t *mmu, uint64_t page_number);
uint8_t *mmu_page_allocate(MMU_t *mmu, uint64_t page_number);
void mmu_read_bytes(const MMU_t *mmu, uint64_t address, void *destination, uint64_t length);
bool mmu_write_bytes(MMU_t *mmu, uint64_t address, const void *source, uint64_t length);

MMU_ALWAYS_INLINE bool mmu_is_initialized(const MMU_t *mmu) {
    return mmu != NULL && mmu->size != 0;
}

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

static inline void mmu_invariant_check(MMU_t *mmu, uint64_t address, uint64_t length) {
    if (mmu == NULL || address > mmu->size || length > mmu->size - address) {
        abort();
    }
}

static inline uint8_t read_08(MMU_t *mmu, uint64_t address) {
    mmu_invariant_check(mmu, address, 1);
    uint8_t value = 0;
    mmu_read_bytes(mmu, address, &value, 1);
    return value;
}

static inline uint16_t read_16(MMU_t *mmu, uint64_t address) {
    mmu_invariant_check(mmu, address, 2);
    uint16_t value = 0;
    mmu_read_bytes(mmu, address, &value, 2);
    return value;
}

static inline uint32_t read_32(MMU_t *mmu, uint64_t address) {
    mmu_invariant_check(mmu, address, 4);
    uint32_t value = 0;
    mmu_read_bytes(mmu, address, &value, 4);
    return value;
}

MMU_ALWAYS_INLINE uint64_t read_64(MMU_t *mmu, uint64_t address) {
    if ((address & 7ULL) != 0 || (address & MMU_PAGE_MASK) > MMU_PAGE_SIZE - 8ULL) {
        uint8_t bytes[8];
        mmu_invariant_check(mmu, address, sizeof(bytes));
        mmu_read_bytes(mmu, address, bytes, sizeof(bytes));
        uint64_t value;
        memcpy(&value, bytes, sizeof(value));
        return value;
    }
    uint8_t *page = mmu_page_find(mmu, address >> MMU_PAGE_SHIFT);
    if (page == NULL) {
        return 0;
    }
    return __atomic_load_n(
        (const uint64_t *)(const void *)(page + (address & MMU_PAGE_MASK)),
        __ATOMIC_ACQUIRE
    );
}

static inline bool write_08(MMU_t *mmu, uint64_t address, uint8_t value) {
    mmu_invariant_check(mmu, address, 1);
    return mmu_write_bytes(mmu, address, &value, 1);
}

static inline bool write_16(MMU_t *mmu, uint64_t address, uint16_t value) {
    mmu_invariant_check(mmu, address, 2);
    return mmu_write_bytes(mmu, address, &value, 2);
}

static inline bool write_32(MMU_t *mmu, uint64_t address, uint32_t value) {
    mmu_invariant_check(mmu, address, 4);
    return mmu_write_bytes(mmu, address, &value, 4);
}

MMU_ALWAYS_INLINE bool write_64(MMU_t *mmu, uint64_t address, uint64_t value) {
    if ((address & 7ULL) != 0 || (address & MMU_PAGE_MASK) > MMU_PAGE_SIZE - 8ULL) {
        mmu_invariant_check(mmu, address, sizeof(value));
        return mmu_write_bytes(mmu, address, &value, sizeof(value));
    }
    uint8_t *page = mmu_page_allocate(mmu, address >> MMU_PAGE_SHIFT);
    if (page == NULL) {
        return false;
    }
    __atomic_store_n(
        (uint64_t *)(void *)(page + (address & MMU_PAGE_MASK)),
        value,
        __ATOMIC_RELEASE
    );
    return true;
}

#endif
