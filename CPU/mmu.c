// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./mmu.h"

#include <stdlib.h>
#include <string.h>

#define MMU_PAGE_TABLE_INITIAL_CAPACITY 64U

static uint64_t mmu_page_hash(uint64_t key) {
    key ^= key >> 33;
    key *= 0xff51afd7ed558ccdULL;
    key ^= key >> 33;
    key *= 0xc4ceb9fe1a85ec53ULL;
    key ^= key >> 33;
    return key;
}

static MMUPageTable_t *mmu_page_table_create(size_t capacity) {
    MMUPageTable_t *table = calloc(1, sizeof(*table));
    if (table == NULL) {
        return NULL;
    }
    table->entries = calloc(capacity, sizeof(MMUPageEntry_t));
    if (table->entries == NULL) {
        free(table);
        return NULL;
    }
    table->capacity = capacity;
    return table;
}

static void mmu_page_table_insert(MMUPageTable_t *table, uint64_t key, uint8_t *host) {
    size_t mask = table->capacity - 1ULL;
    size_t index = (size_t)(mmu_page_hash(key) & mask);
    for (;;) {
        uint64_t existing = __atomic_load_n(&table->entries[index].key, __ATOMIC_RELAXED);
        if (existing == 0) {
            __atomic_store_n(&table->entries[index].host, host, __ATOMIC_RELAXED);
            __atomic_store_n(&table->entries[index].key, key, __ATOMIC_RELEASE);
            return;
        }
        if (existing == key) {
            return;
        }
        index = (index + 1ULL) & mask;
    }
}

static bool mmu_page_table_grow(MMU_t *mmu) {
    MMUPageTable_t *old = __atomic_load_n(&mmu->pages, __ATOMIC_RELAXED);
    size_t old_capacity = old == NULL ? 0 : old->capacity;
    size_t new_capacity = old_capacity == 0 ? MMU_PAGE_TABLE_INITIAL_CAPACITY : old_capacity * 2ULL;
    if (new_capacity < old_capacity || new_capacity > SIZE_MAX / sizeof(MMUPageEntry_t)) {
        return false;
    }
    MMUPageTable_t *table = mmu_page_table_create(new_capacity);
    if (table == NULL) {
        return false;
    }
    if (old != NULL) {
        for (size_t index = 0; index < old->capacity; index++) {
            uint64_t key = __atomic_load_n(&old->entries[index].key, __ATOMIC_RELAXED);
            if (key == 0) {
                continue;
            }
            uint8_t *host = __atomic_load_n(&old->entries[index].host, __ATOMIC_RELAXED);
            mmu_page_table_insert(table, key, host);
        }
    }
    table->retired_next = old;
    __atomic_store_n(&mmu->pages, table, __ATOMIC_RELEASE);
    return true;
}

uint8_t *mmu_page_find(const MMU_t *mmu, uint64_t page_number) {
    if (mmu == NULL) {
        return NULL;
    }
    MMUPageTable_t *table = __atomic_load_n(&mmu->pages, __ATOMIC_ACQUIRE);
    if (table == NULL || table->capacity == 0) {
        return NULL;
    }
    uint64_t key = page_number + 1ULL;
    size_t mask = table->capacity - 1ULL;
    size_t index = (size_t)(mmu_page_hash(key) & mask);
    for (;;) {
        uint64_t entry_key = __atomic_load_n(&table->entries[index].key, __ATOMIC_ACQUIRE);
        if (entry_key == 0) {
            return NULL;
        }
        if (entry_key == key) {
            return __atomic_load_n(&table->entries[index].host, __ATOMIC_RELAXED);
        }
        index = (index + 1ULL) & mask;
    }
}

uint8_t *mmu_page_allocate(MMU_t *mmu, uint64_t page_number) {
    if (mmu == NULL || !mmu->lock_initialized) {
        return NULL;
    }
    host_mutex_lock(&mmu->page_lock);
    uint8_t *existing = mmu_page_find(mmu, page_number);
    if (existing != NULL) {
        host_mutex_unlock(&mmu->page_lock);
        return existing;
    }
    MMUPageTable_t *table = __atomic_load_n(&mmu->pages, __ATOMIC_RELAXED);
    if (table == NULL
        || mmu->page_count >= table->capacity - table->capacity / 4ULL) {
        if (!mmu_page_table_grow(mmu)) {
            host_mutex_unlock(&mmu->page_lock);
            return NULL;
        }
        table = __atomic_load_n(&mmu->pages, __ATOMIC_RELAXED);
    }
    uint8_t *host = calloc(1, (size_t)MMU_PAGE_SIZE);
    if (host == NULL) {
        host_mutex_unlock(&mmu->page_lock);
        return NULL;
    }
    mmu_page_table_insert(table, page_number + 1ULL, host);
    mmu->page_count++;
    host_mutex_unlock(&mmu->page_lock);
    return host;
}

bool mmu_init(MMU_t *mmu, uint64_t size) {
    if (mmu == NULL || size == 0) {
        return false;
    }
    memset(mmu, 0, sizeof(*mmu));
    mmu->size = size;
    mmu->region_version = 1;
    if (!host_mutex_init(&mmu->page_lock)) {
        return false;
    }
    mmu->lock_initialized = true;
    return true;
}

void mmu_destroy(MMU_t *mmu) {
    if (mmu == NULL) {
        return;
    }
    MMUPageTable_t *current = __atomic_load_n(&mmu->pages, __ATOMIC_RELAXED);
    MMUPageTable_t *table = current;
    while (table != NULL) {
        MMUPageTable_t *next = table->retired_next;
        if (table == current) {
            for (size_t index = 0; index < table->capacity; index++) {
                uint64_t key = __atomic_load_n(&table->entries[index].key, __ATOMIC_RELAXED);
                if (key != 0) {
                    free(__atomic_load_n(&table->entries[index].host, __ATOMIC_RELAXED));
                }
            }
        }
        free(table->entries);
        free(table);
        table = next;
    }
    if (mmu->lock_initialized) {
        host_mutex_destroy(&mmu->page_lock);
        mmu->lock_initialized = false;
    }
    mmu->pages = NULL;
    mmu->page_count = 0;
    mmu->size = 0;
    mmu->region_count = 0;
    mmu->region_version = 0;
}

void mmu_read_bytes(const MMU_t *mmu, uint64_t address, void *destination, uint64_t length) {
    uint8_t *output = (uint8_t *)destination;
    while (length > 0) {
        uint64_t page_offset = address & MMU_PAGE_MASK;
        uint64_t chunk = MMU_PAGE_SIZE - page_offset;
        if (chunk > length) {
            chunk = length;
        }
        uint8_t *page = mmu_page_find(mmu, address >> MMU_PAGE_SHIFT);
        if (page != NULL) {
            memcpy(output, page + page_offset, (size_t)chunk);
        } else {
            memset(output, 0, (size_t)chunk);
        }
        address += chunk;
        output += chunk;
        length -= chunk;
    }
}

bool mmu_write_bytes(MMU_t *mmu, uint64_t address, const void *source, uint64_t length) {
    const uint8_t *input = (const uint8_t *)source;
    while (length > 0) {
        uint64_t page_offset = address & MMU_PAGE_MASK;
        uint64_t chunk = MMU_PAGE_SIZE - page_offset;
        if (chunk > length) {
            chunk = length;
        }
        uint8_t *page = mmu_page_allocate(mmu, address >> MMU_PAGE_SHIFT);
        if (page == NULL) {
            return false;
        }
        memcpy(page + page_offset, input, (size_t)chunk);
        address += chunk;
        input += chunk;
        length -= chunk;
    }
    return true;
}

bool mmu_add_region(MMU_t *mmu, uint64_t start, uint64_t length, uint32_t permissions) {
    if (mmu == NULL || length == 0 || mmu->size == 0) {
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
    mmu->region_version++;
    return true;
}

void mmu_clear_regions(MMU_t *mmu) {
    if (mmu != NULL && mmu->region_count != 0) {
        mmu->region_count = 0;
        mmu->region_version++;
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
