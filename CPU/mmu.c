#include "./mmu.h"

#include <stdlib.h>
#include <string.h>

bool mmu_init(MMU_t *mmu, uint64_t size) {
    if (mmu == NULL || size == 0 || size > (uint64_t)SIZE_MAX - 4095ULL) {
        return false;
    }
    memset(mmu, 0, sizeof(*mmu));
    uint8_t *buffer = calloc(1, (size_t)size);
    if (buffer == NULL) {
        return false;
    }
    size_t page_count = (size_t)((size + 4095ULL) / 4096ULL);
    uint8_t *page_common = malloc(page_count);
    if (page_common == NULL) {
        free(buffer);
        return false;
    }
    memset(page_common, MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE, page_count);
    mmu->buffer = buffer;
    mmu->page_common = page_common;
    mmu->size = size;
    mmu->page_count = page_count;
    mmu->region_count = 0;
    return true;
}

void mmu_destroy(MMU_t *mmu) {
    if (mmu == NULL) {
        return;
    }
    free(mmu->buffer);
    free(mmu->page_common);
    mmu->buffer = NULL;
    mmu->page_common = NULL;
    mmu->size = 0;
    mmu->page_count = 0;
    mmu->region_count = 0;
}

bool mmu_add_region(MMU_t *mmu, uint64_t start, uint64_t length, uint32_t permissions) {
    if (mmu == NULL || mmu->buffer == NULL || length == 0) {
        return false;
    }
    if (start > mmu->size || length > mmu->size - start) {
        return false;
    }
    if (mmu->region_count >= MMU_MAX_REGIONS) {
        return false;
    }
    size_t position = mmu->region_count;
    while (position > 0 && mmu->regions[position - 1].start > start) {
        mmu->regions[position] = mmu->regions[position - 1];
        position--;
    }
    MMURegion_t *region = &mmu->regions[position];
    region->start = start;
    region->length = length;
    region->permissions = permissions;
    mmu->region_count++;
    size_t first_page = (size_t)(start >> 12);
    size_t last_page = (size_t)((start + length - 1) >> 12);
    for (size_t page = first_page; page <= last_page; page++) {
        mmu->page_common[page] &= (uint8_t)permissions;
    }
    return true;
}

void mmu_clear_regions(MMU_t *mmu) {
    if (mmu != NULL) {
        mmu->region_count = 0;
        if (mmu->page_common != NULL) {
            memset(
                mmu->page_common,
                MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE,
                mmu->page_count
            );
        }
    }
}

bool mmu_check_access_user(
    const MMU_t *mmu,
    uint64_t address,
    uint64_t length,
    uint32_t required_permissions
) {
    if (length == 0) {
        return true;
    }
    if (mmu == NULL || address > UINT64_MAX - length) {
        return false;
    }
    if (mmu->region_count == 0) {
        return false;
    }
    uint64_t access_end = address + length;
    uint64_t covered = address;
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
        if ((region->permissions & MMU_PERM_USER) == 0) {
            return false;
        }
        if (region->start > covered) {
            return false;
        }
        if (region_end > covered) {
            covered = region_end;
        }
    }
    return covered >= access_end;
}
