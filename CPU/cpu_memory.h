#ifndef CPU_MEMORY_H
#define CPU_MEMORY_H

#include "./cpu.h"
#include "./cpu_internal.h"
#include "./cpu_system.h"

bool cpu_fetch_u64_slow(CPU_t *cpu, uint64_t address, uint64_t *value);
bool cpu_read_u64_slow(CPU_t *cpu, uint64_t address, uint64_t *value);
bool cpu_write_u64_slow(CPU_t *cpu, uint64_t address, uint64_t value);

CPU_ALWAYS_INLINE bool cpu_aligned_page_offset(uint64_t address) {
    return (address & 7ULL) == 0;
}

CPU_ALWAYS_INLINE bool cpu_mmio_range8(const CPU_t *cpu, uint64_t address) {
    if (address < cpu->mmio_base) {
        return false;
    }
    uint64_t relative = address - cpu->mmio_base;
    return relative < cpu->mmio_size && 8ULL <= cpu->mmio_size - relative;
}

CPU_ALWAYS_INLINE bool cpu_page_overlaps_mmio(const CPU_t *cpu, uint64_t page_number) {
    if (cpu->mmio_size == 0) {
        return false;
    }
    uint64_t page_start = page_number << MMU_PAGE_SHIFT;
    uint64_t page_end = page_start + MMU_PAGE_SIZE;
    uint64_t mmio_end = cpu->mmio_base + cpu->mmio_size;
    if (page_end < page_start || mmio_end < cpu->mmio_base) {
        return true;
    }
    return page_start < mmio_end && cpu->mmio_base < page_end;
}

CPU_ALWAYS_INLINE CPUPageCacheEntry_t *cpu_page_cache_slot(CPU_t *cpu, uint64_t page_number) {
    size_t index = (size_t)((page_number * 0x9E3779B97F4A7C15ULL) >> 56);
    return &cpu->page_cache[index];
}

CPU_ALWAYS_INLINE bool cpu_data_page_fast(CPU_t *cpu, uint64_t address, uint32_t required, uint8_t **host_out) {
    MMU_t *mmu = &cpu->mmu;
    uint64_t page_number = address >> MMU_PAGE_SHIFT;
    if (CPU_LIKELY(cpu->data_page_key == page_number
            && cpu->data_page_version == mmu->region_version
            && (cpu->data_page_allow & required) != 0
            && !cpu_is_user_mode(cpu)
            && cpu_aligned_page_offset(address))) {
        *host_out = cpu->data_page_host;
        return true;
    }
    return false;
}

CPU_ALWAYS_INLINE void cpu_data_page_update(CPU_t *cpu, uint64_t page_number, const CPUPageCacheEntry_t *entry) {
    if (CPU_UNLIKELY(cpu_page_overlaps_mmio(cpu, page_number))) {
        cpu->data_page_key = CPU_PAGE_KEY_INVALID;
        return;
    }
    cpu->data_page_key = page_number;
    cpu->data_page_host = entry->host;
    cpu->data_page_version = cpu->mmu.region_version;
    cpu->data_page_allow = entry->allow_mask;
}

CPU_ALWAYS_INLINE bool cpu_fetch_u64(CPU_t *cpu, uint64_t address, uint64_t *value) {
    MMU_t *mmu = &cpu->mmu;
    uint64_t page_number = address >> MMU_PAGE_SHIFT;
    if (CPU_LIKELY(cpu->exec_page_key == page_number
            && cpu->exec_page_version == mmu->region_version
            && !cpu_is_user_mode(cpu)
            && cpu_aligned_page_offset(address)
            && !cpu_mmio_range8(cpu, address))) {
        *value = __atomic_load_n(
            (const uint64_t *)(const void *)(cpu->exec_page_host + (address & MMU_PAGE_MASK)),
            __ATOMIC_ACQUIRE
        );
        return true;
    }
    CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
    if (CPU_LIKELY(entry->key == page_number
        && entry->perm_version == mmu->region_version
        && (entry->allow_mask & MMU_PERM_EXECUTE) != 0
        && !cpu_is_user_mode(cpu)
        && cpu_aligned_page_offset(address)
        && !cpu_mmio_range8(cpu, address))) {
        cpu->exec_page_key = page_number;
        cpu->exec_page_host = entry->host;
        cpu->exec_page_version = mmu->region_version;
        *value = __atomic_load_n(
            (const uint64_t *)(const void *)(entry->host + (address & MMU_PAGE_MASK)),
            __ATOMIC_ACQUIRE
        );
        return true;
    }
    uint64_t fallback = 0;
    bool ok = cpu_fetch_u64_slow(cpu, address, &fallback);
    if (ok) {
        *value = fallback;
    }
    return ok;
}

CPU_ALWAYS_INLINE bool cpu_read_u64(CPU_t *cpu, uint64_t address, uint64_t *value) {
    uint8_t *page = NULL;
    if (CPU_LIKELY(cpu_data_page_fast(cpu, address, MMU_PERM_READ, &page))) {
        *value = __atomic_load_n(
            (const uint64_t *)(const void *)(page + (address & MMU_PAGE_MASK)),
            __ATOMIC_ACQUIRE
        );
        return true;
    }
    MMU_t *mmu = &cpu->mmu;
    uint64_t page_number = address >> MMU_PAGE_SHIFT;
    CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
    if (CPU_LIKELY(entry->key == page_number + 1ULL
        && entry->perm_version == mmu->region_version
        && (entry->allow_mask & MMU_PERM_READ) != 0
        && !cpu_is_user_mode(cpu)
        && cpu_aligned_page_offset(address)
        && !cpu_mmio_range8(cpu, address))) {
        cpu_data_page_update(cpu, page_number, entry);
        *value = __atomic_load_n(
            (const uint64_t *)(const void *)(entry->host + (address & MMU_PAGE_MASK)),
            __ATOMIC_ACQUIRE
        );
        return true;
    }
    uint64_t fallback = 0;
    bool ok = cpu_read_u64_slow(cpu, address, &fallback);
    if (ok) {
        *value = fallback;
    }
    return ok;
}

CPU_ALWAYS_INLINE bool cpu_write_u64_internal(CPU_t *cpu, uint64_t address, uint64_t value) {
    uint8_t *page = NULL;
    if (CPU_LIKELY(cpu_data_page_fast(cpu, address, MMU_PERM_WRITE, &page))) {
        __atomic_store_n(
            (uint64_t *)(void *)(page + (address & MMU_PAGE_MASK)),
            value,
            __ATOMIC_RELEASE
        );
        return true;
    }
    MMU_t *mmu = &cpu->mmu;
    uint64_t page_number = address >> MMU_PAGE_SHIFT;
    CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
    if (CPU_LIKELY(entry->key == page_number + 1ULL
        && entry->perm_version == mmu->region_version
        && (entry->allow_mask & MMU_PERM_WRITE) != 0
        && !cpu_is_user_mode(cpu)
        && cpu_aligned_page_offset(address)
        && !cpu_mmio_range8(cpu, address))) {
        cpu_data_page_update(cpu, page_number, entry);
        __atomic_store_n(
            (uint64_t *)(void *)(entry->host + (address & MMU_PAGE_MASK)),
            value,
            __ATOMIC_RELEASE
        );
        return true;
    }
    return cpu_write_u64_slow(cpu, address, value);
}

CPU_ALWAYS_INLINE void cpu_jit_notify_write(CPU_t *cpu, uint64_t address, uint64_t length) {
    if (CPU_UNLIKELY(cpu->jit_ops != NULL && cpu->jit_ops->notify_write != NULL)) {
        cpu->jit_ops->notify_write(cpu, address, length);
    }
}

CPU_ALWAYS_INLINE bool cpu_write_u64(CPU_t *cpu, uint64_t address, uint64_t value) {
    bool ok = cpu_write_u64_internal(cpu, address, value);
    if (CPU_UNLIKELY(ok && cpu->jit_ops != NULL)) {
        cpu_jit_notify_write(cpu, address, 8ULL);
    }
    return ok;
}

#endif
