#include "./cpu.h"
#include "./cpu_system.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#if defined(__clang__) || defined(__GNUC__)
#define CPU_ALWAYS_INLINE static inline __attribute__((always_inline))
#define CPU_NOINLINE static __attribute__((noinline))
#define CPU_LIKELY(value) __builtin_expect(!!(value), 1)
#define CPU_UNLIKELY(value) __builtin_expect(!!(value), 0)
#else
#define CPU_ALWAYS_INLINE static inline
#define CPU_NOINLINE static
#define CPU_LIKELY(value) (value)
#define CPU_UNLIKELY(value) (value)
#endif

CPU_NOINLINE bool cpu_ram_access_fault(
    CPU_t *cpu,
    uint64_t address,
    uint64_t length,
    uint32_t required_permissions,
    const char *operation
) {
    (void)length;
    (void)required_permissions;
    (void)operation;
    cpu_raise_exception(cpu, CPU_VECTOR_MEMORY_ACCESS, address);
    return false;
}

CPU_ALWAYS_INLINE bool cpu_aligned_page_offset(uint64_t address) {
    return (address & 7ULL) == 0;
}

CPU_ALWAYS_INLINE CPUPermCacheEntry_t *cpu_perm_cache_slot(CPU_t *cpu, uint64_t page_number) {
    size_t index = (size_t)((page_number * 0x9E3779B97F4A7C15ULL) >> 58);
    return &cpu->perm_cache[index];
}

CPU_NOINLINE void cpu_compute_page_permissions(
    CPU_t *cpu,
    uint64_t page_number,
    uint8_t *allow_out,
    uint8_t *deny_out,
    uint8_t *user_allow_out,
    uint8_t *user_deny_out
) {
    const MMU_t *mmu = &cpu->mmu;
    uint8_t allow_mask = 0;
    uint8_t deny_mask = 0;
    uint8_t user_allow_mask = 0;
    uint8_t user_deny_mask = 0;
    uint64_t page_start = page_number << MMU_PAGE_SHIFT;
    uint64_t page_end = page_start + MMU_PAGE_SIZE;
    if (page_end < page_start) {
        *allow_out = 0;
        *deny_out = 0;
        *user_allow_out = 0;
        *user_deny_out = MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE;
        return;
    }
    if (mmu->region_count == 0) {
        allow_mask = MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE;
        user_deny_mask = MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_EXECUTE;
    } else {
        for (unsigned int bit = 0; bit < 3; bit++) {
            uint32_t required = 1U << bit;
            bool overlaps = false;
            bool allowed = true;
            bool denied_full = false;
            bool user_any = false;
            bool user_allowed = true;
            bool user_denied_full = false;
            bool user_cover_ok = true;
            uint64_t user_covered = page_start;
            for (size_t index = 0; index < mmu->region_count; index++) {
                const MMURegion_t *region = &mmu->regions[index];
                uint64_t region_start = region->start;
                uint64_t region_end = region_start + region->length;
                if (region_end <= page_start) {
                    continue;
                }
                if (region_start >= page_end) {
                    break;
                }
                overlaps = true;
                user_any = true;
                bool has_perm = (region->permissions & required) == required;
                bool has_user = (region->permissions & MMU_PERM_USER) != 0;
                bool covers_page = region_start <= page_start && region_end >= page_end;
                if (!has_perm) {
                    allowed = false;
                    if (covers_page) {
                        denied_full = true;
                    }
                }
                if (!has_perm || !has_user) {
                    user_allowed = false;
                    if (covers_page) {
                        user_denied_full = true;
                    }
                } else {
                    if (region_start > user_covered) {
                        user_cover_ok = false;
                    }
                    if (region_end > user_covered) {
                        user_covered = region_end;
                    }
                }
            }
            if (!overlaps || allowed) {
                allow_mask |= (uint8_t)required;
            } else if (denied_full) {
                deny_mask |= (uint8_t)required;
            }
            if (!user_any) {
                user_deny_mask |= (uint8_t)required;
            } else if (user_allowed && user_cover_ok && user_covered >= page_end) {
                user_allow_mask |= (uint8_t)required;
            } else if (user_denied_full) {
                user_deny_mask |= (uint8_t)required;
            }
        }
    }
    *allow_out = allow_mask;
    *deny_out = deny_mask;
    *user_allow_out = user_allow_mask;
    *user_deny_out = user_deny_mask;
}

CPU_NOINLINE void cpu_permission_fill(CPU_t *cpu, CPUPermCacheEntry_t *entry, uint64_t page_number) {
    uint8_t allow_mask = 0;
    uint8_t deny_mask = 0;
    uint8_t user_allow_mask = 0;
    uint8_t user_deny_mask = 0;
    cpu_compute_page_permissions(
        cpu, page_number, &allow_mask, &deny_mask, &user_allow_mask, &user_deny_mask
    );
    entry->key = page_number + 1ULL;
    entry->version = cpu->mmu.region_version;
    entry->allow_mask = allow_mask;
    entry->deny_mask = deny_mask;
    entry->user_allow_mask = user_allow_mask;
    entry->user_deny_mask = user_deny_mask;
}

CPU_ALWAYS_INLINE bool cpu_supervisor_access_ok(CPU_t *cpu, uint64_t address, uint32_t required_permissions) {
    MMU_t *mmu = &cpu->mmu;
    if (CPU_LIKELY(mmu->region_count == 0)) {
        return true;
    }
    uint64_t page_number = address >> MMU_PAGE_SHIFT;
    CPUPermCacheEntry_t *entry = cpu_perm_cache_slot(cpu, page_number);
    if (CPU_UNLIKELY(entry->key != page_number + 1ULL || entry->version != mmu->region_version)) {
        cpu_permission_fill(cpu, entry, page_number);
    }
    uint8_t required = (uint8_t)required_permissions;
    if (CPU_LIKELY((entry->allow_mask & required) == required)) {
        return true;
    }
    if (CPU_UNLIKELY((entry->deny_mask & required) != 0)) {
        return false;
    }
    return mmu_check_access(mmu, address, 8ULL, required_permissions);
}

CPU_ALWAYS_INLINE bool cpu_user_access_ok(CPU_t *cpu, uint64_t address, uint32_t required_permissions) {
    MMU_t *mmu = &cpu->mmu;
    if (CPU_UNLIKELY(mmu->region_count == 0)) {
        return false;
    }
    uint64_t page_number = address >> MMU_PAGE_SHIFT;
    CPUPermCacheEntry_t *entry = cpu_perm_cache_slot(cpu, page_number);
    if (CPU_UNLIKELY(entry->key != page_number + 1ULL || entry->version != mmu->region_version)) {
        cpu_permission_fill(cpu, entry, page_number);
    }
    uint8_t required = (uint8_t)required_permissions;
    if (CPU_LIKELY((entry->user_allow_mask & required) == required)) {
        return true;
    }
    if (CPU_UNLIKELY((entry->user_deny_mask & required) != 0)) {
        return false;
    }
    return mmu_check_access_user(mmu, address, 8ULL, required_permissions);
}

CPU_ALWAYS_INLINE bool cpu_permission_allowed(CPU_t *cpu, uint64_t address, uint64_t length, uint32_t required_permissions) {
    if (CPU_LIKELY(!cpu_is_user_mode(cpu))) {
        if (CPU_LIKELY(length == 8ULL && cpu_aligned_page_offset(address))) {
            return cpu_supervisor_access_ok(cpu, address, required_permissions);
        }
        return mmu_check_access(&cpu->mmu, address, length, required_permissions);
    }
    if (CPU_LIKELY(length == 8ULL && cpu_aligned_page_offset(address))) {
        return cpu_user_access_ok(cpu, address, required_permissions);
    }
    return mmu_check_access_user(&cpu->mmu, address, length, required_permissions);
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

CPU_ALWAYS_INLINE void cpu_page_cache_set(
    CPUPageCacheEntry_t *entry,
    uint64_t page_number,
    uint8_t *host,
    uint8_t allow_mask,
    uint8_t deny_mask,
    uint32_t version
) {
    entry->host = host;
    entry->allow_mask = allow_mask;
    entry->deny_mask = deny_mask;
    entry->perm_version = version;
    entry->key = page_number + 1ULL;
}

CPU_NOINLINE void cpu_page_perm_refresh(CPU_t *cpu, CPUPageCacheEntry_t *entry, uint64_t page_number) {
    if (entry->host == NULL) {
        entry->allow_mask = 0;
        entry->deny_mask = 0;
        entry->perm_version = 0;
        return;
    }
    uint8_t allow_mask = 0;
    uint8_t deny_mask = 0;
    uint8_t user_allow_mask = 0;
    uint8_t user_deny_mask = 0;
    cpu_compute_page_permissions(
        cpu, page_number, &allow_mask, &deny_mask, &user_allow_mask, &user_deny_mask
    );
    entry->allow_mask = allow_mask;
    entry->deny_mask = deny_mask;
    entry->perm_version = cpu->mmu.region_version;
}

CPU_NOINLINE uint8_t *cpu_page_cache_fill(CPU_t *cpu, uint64_t page_number, uint8_t *host) {
    uint64_t page_start = page_number << MMU_PAGE_SHIFT;
    if (page_start > cpu->mmu.size || MMU_PAGE_SIZE > cpu->mmu.size - page_start) {
        return host;
    }
    CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
    uint8_t allow_mask = 0;
    uint8_t deny_mask = 0;
    uint8_t user_allow_mask = 0;
    uint8_t user_deny_mask = 0;
    cpu_compute_page_permissions(
        cpu, page_number, &allow_mask, &deny_mask, &user_allow_mask, &user_deny_mask
    );
    cpu_page_cache_set(entry, page_number, host, allow_mask, deny_mask, cpu->mmu.region_version);
    return host;
}

CPU_NOINLINE uint8_t *cpu_page_read_slow(CPU_t *cpu, uint64_t page_number) {
    uint8_t *host = mmu_page_find(&cpu->mmu, page_number);
    if (host != NULL) {
        cpu_page_cache_fill(cpu, page_number, host);
    }
    return host;
}

CPU_NOINLINE uint8_t *cpu_page_write_slow(CPU_t *cpu, uint64_t page_number) {
    uint8_t *host = mmu_page_find(&cpu->mmu, page_number);
    if (host == NULL) {
        host = mmu_page_allocate(&cpu->mmu, page_number);
    }
    if (host != NULL) {
        cpu_page_cache_fill(cpu, page_number, host);
    }
    return host;
}

CPU_NOINLINE bool cpu_fetch_u64_slow(CPU_t *cpu, uint64_t address, uint64_t *value) {
    if (CPU_UNLIKELY(cpu_mmio_range8(cpu, address))) {
        cpu_raise_exception_at(cpu, CPU_VECTOR_MMIO, address, address);
        return false;
    }
    MMU_t *mmu = &cpu->mmu;
    if (CPU_UNLIKELY(!mmu_is_initialized(mmu) || address > mmu->size || 8ULL > mmu->size - address)) {
        cpu_raise_exception_at(cpu, CPU_VECTOR_MEMORY_ACCESS, address, address);
        return false;
    }
    bool aligned = cpu_aligned_page_offset(address);
    uint8_t *page = NULL;
    if (CPU_LIKELY(aligned && !cpu_is_user_mode(cpu))) {
        uint64_t page_number = address >> MMU_PAGE_SHIFT;
        CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
        if (CPU_LIKELY(entry->key == page_number + 1ULL)) {
            if (CPU_UNLIKELY(entry->perm_version != mmu->region_version)) {
                cpu_page_perm_refresh(cpu, entry, page_number);
            }
            if (CPU_UNLIKELY((entry->allow_mask & MMU_PERM_EXECUTE) == 0)) {
                if ((entry->deny_mask & MMU_PERM_EXECUTE) != 0
                    || !mmu_check_access(mmu, address, 8ULL, MMU_PERM_EXECUTE)) {
                    cpu_raise_exception_at(cpu, CPU_VECTOR_MEMORY_ACCESS, address, address);
                    return false;
                }
            }
            page = entry->host;
        } else {
            if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_EXECUTE)) {
                cpu_raise_exception_at(cpu, CPU_VECTOR_MEMORY_ACCESS, address, address);
                return false;
            }
            page = cpu_page_read_slow(cpu, page_number);
        }
    } else {
        if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_EXECUTE)) {
            cpu_raise_exception_at(cpu, CPU_VECTOR_MEMORY_ACCESS, address, address);
            return false;
        }
        if (aligned) {
            page = cpu_page_read_slow(cpu, address >> MMU_PAGE_SHIFT);
        }
    }
    if (CPU_LIKELY(aligned)) {
        if (CPU_LIKELY(page != NULL)) {
            *value = __atomic_load_n(
                (const uint64_t *)(const void *)(page + (address & MMU_PAGE_MASK)),
                __ATOMIC_ACQUIRE
            );
        } else {
            *value = 0;
        }
    } else {
        *value = read_64(mmu, address);
    }
    return true;
}

CPU_NOINLINE bool cpu_read_u64_slow(CPU_t *cpu, uint64_t address, uint64_t *value) {
    if (CPU_UNLIKELY(cpu_mmio_range8(cpu, address))) {
        if (cpu_is_user_mode(cpu) || cpu->mmio == NULL) {
            cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
            return false;
        }
        uint64_t mmio_value = 0;
        enum MMIOResult result = mmio_bus_read64(cpu->mmio, address, &mmio_value);
        if (result == MMIO_RESULT_OK) {
            *value = mmio_value;
            return true;
        }
        cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
        return false;
    }
    MMU_t *mmu = &cpu->mmu;
    if (CPU_UNLIKELY(!mmu_is_initialized(mmu) || address > mmu->size || 8ULL > mmu->size - address)) {
        return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_READ, "read");
    }
    bool aligned = cpu_aligned_page_offset(address);
    uint8_t *page = NULL;
    if (CPU_LIKELY(aligned && !cpu_is_user_mode(cpu))) {
        uint64_t page_number = address >> MMU_PAGE_SHIFT;
        CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
        if (CPU_LIKELY(entry->key == page_number + 1ULL)) {
            if (CPU_UNLIKELY(entry->perm_version != mmu->region_version)) {
                cpu_page_perm_refresh(cpu, entry, page_number);
            }
            if (CPU_UNLIKELY((entry->allow_mask & MMU_PERM_READ) == 0)) {
                if ((entry->deny_mask & MMU_PERM_READ) != 0
                    || !mmu_check_access(mmu, address, 8ULL, MMU_PERM_READ)) {
                    return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_READ, "read");
                }
            }
            page = entry->host;
        } else {
            if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_READ)) {
                return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_READ, "read");
            }
            page = cpu_page_read_slow(cpu, page_number);
        }
    } else {
        if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_READ)) {
            return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_READ, "read");
        }
        if (aligned) {
            page = cpu_page_read_slow(cpu, address >> MMU_PAGE_SHIFT);
        }
    }
    if (CPU_LIKELY(aligned)) {
        if (CPU_LIKELY(page != NULL)) {
            *value = __atomic_load_n(
                (const uint64_t *)(const void *)(page + (address & MMU_PAGE_MASK)),
                __ATOMIC_ACQUIRE
            );
        } else {
            *value = 0;
        }
    } else {
        *value = read_64(mmu, address);
    }
    return true;
}

CPU_NOINLINE bool cpu_write_u64_slow(CPU_t *cpu, uint64_t address, uint64_t value) {
    if (CPU_UNLIKELY(cpu_mmio_range8(cpu, address))) {
        if (cpu_is_user_mode(cpu) || cpu->mmio == NULL) {
            cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
            return false;
        }
        enum MMIOResult result = mmio_bus_write64(cpu->mmio, address, value);
        if (result == MMIO_RESULT_OK) {
            return true;
        }
        cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
        return false;
    }
    MMU_t *mmu = &cpu->mmu;
    if (CPU_UNLIKELY(!mmu_is_initialized(mmu) || address > mmu->size || 8ULL > mmu->size - address)) {
        return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_WRITE, "write");
    }
    bool aligned = cpu_aligned_page_offset(address);
    uint8_t *page = NULL;
    if (CPU_LIKELY(aligned && !cpu_is_user_mode(cpu))) {
        uint64_t page_number = address >> MMU_PAGE_SHIFT;
        CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
        if (CPU_LIKELY(entry->key == page_number + 1ULL)) {
            if (CPU_UNLIKELY(entry->perm_version != mmu->region_version)) {
                cpu_page_perm_refresh(cpu, entry, page_number);
            }
            if (CPU_UNLIKELY((entry->allow_mask & MMU_PERM_WRITE) == 0)) {
                if ((entry->deny_mask & MMU_PERM_WRITE) != 0
                    || !mmu_check_access(mmu, address, 8ULL, MMU_PERM_WRITE)) {
                    return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_WRITE, "write");
                }
            }
            page = entry->host;
        } else {
            if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_WRITE)) {
                return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_WRITE, "write");
            }
            page = cpu_page_write_slow(cpu, page_number);
        }
    } else {
        if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_WRITE)) {
            return cpu_ram_access_fault(cpu, address, 8, MMU_PERM_WRITE, "write");
        }
        if (aligned) {
            page = cpu_page_write_slow(cpu, address >> MMU_PAGE_SHIFT);
        }
    }
    if (CPU_LIKELY(aligned)) {
        if (CPU_UNLIKELY(page == NULL)) {
            cpu_raise_exception(cpu, CPU_VECTOR_MEMORY_ACCESS, address);
            return false;
        }
        __atomic_store_n(
            (uint64_t *)(void *)(page + (address & MMU_PAGE_MASK)),
            value,
            __ATOMIC_RELEASE
        );
        return true;
    }
    if (CPU_UNLIKELY(!write_64(mmu, address, value))) {
        cpu_raise_exception(cpu, CPU_VECTOR_MEMORY_ACCESS, address);
        return false;
    }
    return true;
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

static const uint64_t cpu_immediate_masks[6] = {
    0x1ULL, 0x3ULL, 0xFULL, 0xFFULL, 0xFFFFULL, 0xFFFFFFFFULL
};

static inline bool decode_immediate_value(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t *value) {
    (void)address;
    uint64_t immlen = INST_GET_IMMLEN(instruction);
    if (immlen > 5) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return false;
    }
    *value = INST_GET_IMM(instruction) & cpu_immediate_masks[immlen];
    return true;
}

static bool decode_jump_target(
    CPU_t *cpu,
    uint64_t address,
    uint64_t instruction,
    uint64_t next_nip,
    uint64_t rd,
    uint64_t *target
) {
    (void)address;
    uint64_t tag = INST_GET_IMM_TAG(instruction);
    if (tag == IMM_TAG_JUMP_REGISTER) {
        *target = cpu->reg_s[rd];
        return true;
    }
    if ((tag & ~IMM_TAG_JUMP_BACKWARD) != 0) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return false;
    }
    uint64_t offset = 0;
    if (!decode_immediate_value(cpu, address, instruction, &offset)) {
        return false;
    }
    *target = (tag & IMM_TAG_JUMP_BACKWARD) != 0 ? next_nip - offset : next_nip + offset;
    return true;
}

enum DispatchOp {
    DISPATCH_HALT = 0,
    DISPATCH_LOAD = 1,
    DISPATCH_ALOAD = 2,
    DISPATCH_STR = 3,
    DISPATCH_STRAI = 4,
    DISPATCH_STRA = 5,
    DISPATCH_COPY = 6,
    DISPATCH_JMP = 7,
    DISPATCH_JZ = 8,
    DISPATCH_JNZ = 9,
    DISPATCH_ASTR = 10,
    DISPATCH_SADD = 11,
    DISPATCH_SSUB = 12,
    DISPATCH_NANDT = 13,
    DISPATCH_LGR = 14,
    DISPATCH_LSFT = 15,
    DISPATCH_LRSFT = 16,
    DISPATCH_TRAP = 17,
    DISPATCH_CSR = 18,
    DISPATCH_ERET = 19,
    DISPATCH_INVALID = 20,
};

static const uint8_t cpu_normal_dispatch[256] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 20, 20, 20, 20,
    11, 12, 13, 14, 15, 16, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
};

static inline int cpu_decode_dispatch(uint64_t instruction) {
    uint64_t kind = GENERAL_GET_KIND(instruction);
    if (CPU_LIKELY(kind == NORMAL)) {
        return (int)cpu_normal_dispatch[(instruction >> 52) & 0xFFU];
    }
    if (kind == TRAP) {
        uint64_t trap_op = TRAP_GET_OP(instruction);
        if (trap_op == (uint64_t)DISK || trap_op == (uint64_t)SOFT || trap_op == (uint64_t)WAIT) {
            return DISPATCH_TRAP;
        }
        return DISPATCH_INVALID;
    }
    if (kind == SYSTEM) {
        uint64_t system_op = SYSTEM_GET_OP(instruction);
        if (system_op <= (uint64_t)SYSTEM_CSR_XCHG) {
            return DISPATCH_CSR;
        }
        if (system_op == (uint64_t)SYSTEM_ERET) {
            return DISPATCH_ERET;
        }
        return DISPATCH_INVALID;
    }
    return DISPATCH_INVALID;
}

static inline void op_halt(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)instruction;
    (void)next_nip;
    cpu->is_halt = true;
}

static inline void op_copy(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    cpu->reg_s[INST_GET_RD(instruction)] = cpu->reg_s[INST_GET_S1(instruction)];
}

static inline void op_load(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    uint64_t value = 0;
    if (cpu_read_u64(cpu, cpu->reg_s[INST_GET_S1(instruction)], &value)) {
        cpu->reg_s[INST_GET_RD(instruction)] = value;
    }
}

static inline void op_aload(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    uint64_t pointer = 0;
    uint64_t value = 0;
    if (cpu_read_u64(cpu, cpu->reg_s[INST_GET_S1(instruction)], &pointer)
        && cpu_read_u64(cpu, pointer, &value)) {
        cpu->reg_s[INST_GET_RD(instruction)] = value;
    }
}

static inline void op_str(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    cpu_write_u64(cpu, cpu->reg_s[INST_GET_RD(instruction)], cpu->reg_s[INST_GET_S1(instruction)]);
}

static inline void op_strai(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    if (INST_GET_IMM_TAG(instruction) != 0) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return;
    }
    uint64_t value = 0;
    if (decode_immediate_value(cpu, address, instruction, &value)) {
        cpu_write_u64(cpu, cpu->reg_s[INST_GET_RD(instruction)], value);
    }
}

static inline void op_stra(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    uint64_t value = 0;
    if (cpu_read_u64(cpu, cpu->reg_s[INST_GET_S1(instruction)], &value)) {
        cpu_write_u64(cpu, cpu->reg_s[INST_GET_RD(instruction)], value);
    }
}

static inline void op_astr(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    cpu_write_u64(cpu, cpu->reg_s[INST_GET_RD(instruction)], cpu->reg_s[INST_GET_S1(instruction)]);
}

static inline void op_jmp(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    uint64_t target = 0;
    if (decode_jump_target(cpu, address, instruction, next_nip, INST_GET_RD(instruction), &target)) {
        cpu->reg_s[NIP] = target;
    }
}

static inline void op_jz(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    if (cpu->reg_s[INST_GET_S1(instruction)] == 0) {
        uint64_t target = 0;
        if (decode_jump_target(cpu, address, instruction, next_nip, INST_GET_RD(instruction), &target)) {
            cpu->reg_s[NIP] = target;
        }
    }
}

static inline void op_jnz(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    if (cpu->reg_s[INST_GET_S1(instruction)] != 0) {
        uint64_t target = 0;
        if (decode_jump_target(cpu, address, instruction, next_nip, INST_GET_RD(instruction), &target)) {
            cpu->reg_s[NIP] = target;
        }
    }
}

static inline bool decode_scalar_operands(
    CPU_t *cpu,
    uint64_t address,
    uint64_t instruction,
    uint64_t *left,
    uint64_t *right,
    bool *immediate_is_s2
) {
    uint64_t s1 = INST_GET_S1(instruction);
    uint64_t s2 = INST_GET_S2(instruction);
    uint64_t tag = INST_GET_IMM_TAG(instruction);
    *immediate_is_s2 = false;

    if (tag == 0) {
        *left = cpu->reg_s[s1];
        *right = cpu->reg_s[s2];
        return true;
    }
    if (tag == IMM_TAG_ALU_HAS_IMMEDIATE) {
        if (!decode_immediate_value(cpu, address, instruction, left)) {
            return false;
        }
        *right = cpu->reg_s[s2];
        return true;
    }
    if (tag == (IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2)) {
        *left = cpu->reg_s[s1];
        if (!decode_immediate_value(cpu, address, instruction, right)) {
            return false;
        }
        *immediate_is_s2 = true;
        return true;
    }
    cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
    return false;
}

static inline void op_sadd(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)next_nip;
    uint64_t left, right;
    bool immediate_is_s2 = false;
    if (!decode_scalar_operands(cpu, address, instruction, &left, &right, &immediate_is_s2)) {
        return;
    }
    cpu->reg_s[INST_GET_RD(instruction)] = left + right;
}

static inline void op_ssub(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)next_nip;
    uint64_t left, right;
    bool immediate_is_s2 = false;
    if (!decode_scalar_operands(cpu, address, instruction, &left, &right, &immediate_is_s2)) {
        return;
    }
    cpu->reg_s[INST_GET_RD(instruction)] = left - right;
}

static inline void op_nandt(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)next_nip;
    uint64_t left, right;
    bool immediate_is_s2 = false;
    if (!decode_scalar_operands(cpu, address, instruction, &left, &right, &immediate_is_s2)) {
        return;
    }
    cpu->reg_s[INST_GET_RD(instruction)] = ~(left & right);
}

static inline void op_lgr(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)next_nip;
    uint64_t left, right;
    bool immediate_is_s2 = false;
    if (!decode_scalar_operands(cpu, address, instruction, &left, &right, &immediate_is_s2)) {
        return;
    }
    cpu->reg_s[INST_GET_RD(instruction)] = left > right ? 1ULL : 0ULL;
}

static inline void op_lsft(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)next_nip;
    uint64_t left, right;
    bool immediate_is_s2 = false;
    if (!decode_scalar_operands(cpu, address, instruction, &left, &right, &immediate_is_s2)) {
        return;
    }
    if (immediate_is_s2) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return;
    }
    cpu->reg_s[INST_GET_RD(instruction)] = left >= 64 ? 0ULL : (right << left);
}

static inline void op_lrsft(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)next_nip;
    uint64_t left, right;
    bool immediate_is_s2 = false;
    if (!decode_scalar_operands(cpu, address, instruction, &left, &right, &immediate_is_s2)) {
        return;
    }
    if (immediate_is_s2) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return;
    }
    cpu->reg_s[INST_GET_RD(instruction)] = left >= 64 ? 0ULL : (right >> left);
}

static inline void op_trap(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    uint64_t trap_op = TRAP_GET_OP(instruction);
    if (trap_op == SOFT) {
        if ((instruction & ~((0xFULL << IDX_0) | (0xFULL << IDX_1))) != 0) {
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            return;
        }
        cpu_raise_exception(cpu, CPU_VECTOR_SOFTWARE_TRAP, 0);
        return;
    }
    if (trap_op == WAIT) {
        if ((instruction & ~((0xFULL << IDX_0) | (0xFULL << IDX_1))) != 0) {
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            return;
        }
        if (!cpu_has_pending_interrupt(cpu)) {
            cpu->is_waiting = true;
        }
        return;
    }
    if (trap_op != DISK) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return;
    }
    uint64_t addr_reg = TRAP_GET_ADDR(instruction);
    uint64_t sub_op = TRAP_GET_SUB_OP(instruction);
    uint64_t rs1 = TRAP_GET_RS1(instruction);
    uint64_t rs2 = TRAP_GET_RS2(instruction);
    uint64_t block_count = 0;
    if (sub_op == READ_D || sub_op == WRITE_D) {
        block_count = 1;
    } else if (sub_op != SELECT_D) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return;
    }
    if (cpu->disk_submit == NULL) {
        cpu_raise_exception(cpu, CPU_VECTOR_DISK, 0);
        return;
    }
    bool submitted = cpu->disk_submit(
        cpu->disk_context,
        (enum DiskOp)sub_op,
        cpu->reg_s[addr_reg],
        block_count,
        cpu->reg_s[rs1],
        cpu->reg_s[rs2]
    );
    if (!submitted) {
        cpu_raise_exception(cpu, CPU_VECTOR_DISK, 0);
    }
}

static inline void op_csr(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    if ((instruction & ~SYSTEM_VALID_MASK) != 0 || cpu_is_user_mode(cpu)) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return;
    }
    uint64_t operation = SYSTEM_GET_OP(instruction);
    uint64_t csr = SYSTEM_GET_CSR(instruction);
    uint64_t reg = SYSTEM_GET_REG(instruction);
    if (operation == SYSTEM_CSR_GET) {
        uint64_t value = 0;
        if (!cpu_csr_read(cpu, csr, &value)) {
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            return;
        }
        cpu->reg_s[reg] = value;
        return;
    }
    if (operation == SYSTEM_CSR_SET) {
        if (!cpu_csr_write(cpu, csr, cpu->reg_s[reg])) {
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        }
        return;
    }
    if (operation == SYSTEM_CSR_XCHG) {
        if (!cpu_csr_exchange(cpu, csr, &cpu->reg_s[reg])) {
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        }
        return;
    }
    cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
}

static inline void op_eret(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)next_nip;
    if ((instruction & ~SYSTEM_VALID_MASK) != 0
        || SYSTEM_GET_CSR(instruction) != 0
        || SYSTEM_GET_REG(instruction) != 0
        || cpu_is_user_mode(cpu)
        || !cpu_exception_return(cpu)) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
    }
}

static inline void op_invalid(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t next_nip) {
    (void)address;
    (void)instruction;
    (void)next_nip;
    cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
}

static inline void cpu_execute_dispatch(
    CPU_t *cpu,
    int dispatch,
    uint64_t address,
    uint64_t instruction,
    uint64_t next_nip
) {
    switch (dispatch) {
        case DISPATCH_HALT:
            op_halt(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_LOAD:
            op_load(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_ALOAD:
            op_aload(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_STR:
            op_str(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_STRAI:
            op_strai(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_STRA:
            op_stra(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_COPY:
            op_copy(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_JMP:
            op_jmp(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_JZ:
            op_jz(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_JNZ:
            op_jnz(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_ASTR:
            op_astr(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_SADD:
            op_sadd(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_SSUB:
            op_ssub(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_NANDT:
            op_nandt(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_LGR:
            op_lgr(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_LSFT:
            op_lsft(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_LRSFT:
            op_lrsft(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_TRAP:
            op_trap(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_CSR:
            op_csr(cpu, address, instruction, next_nip);
            break;
        case DISPATCH_ERET:
            op_eret(cpu, address, instruction, next_nip);
            break;
        default:
            op_invalid(cpu, address, instruction, next_nip);
            break;
    }
}

bool cpu_init_with_memory(CPU_t *cpu, uint64_t memory_size, uint64_t reset_vector) {
    if (cpu == NULL) {
        return false;
    }
    memset(cpu, 0, sizeof(CPU_t));
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
    if (!mmu_init(&cpu->mmu, memory_size)) {
        return false;
    }
    cpu->disk_context = NULL;
    cpu->disk_submit = NULL;
    cpu->mmio = NULL;
    cpu->mmio_base = MMIO_BASE;
    cpu->mmio_size = MMIO_REGION_SIZE;
    cpu->terminal = NULL;
    reset_cpu(cpu, reset_vector);
    return true;
}

void cpu_init(CPU_t *cpu, uint64_t reset_vector) {
    if (!cpu_init_with_memory(cpu, DEFAULT_MEMORY_SIZE, reset_vector)) {
        abort();
    }
}

void cpu_destroy(CPU_t *cpu) {
    if (cpu == NULL) {
        return;
    }
    if (cpu->jit_ops != NULL && cpu->jit_ops->detach != NULL) {
        cpu->jit_ops->detach(cpu);
    }
    mmu_destroy(&cpu->mmu);
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->exec_page_host = NULL;
    cpu->exec_page_version = 0;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_host = NULL;
    cpu->data_page_version = 0;
    cpu->data_page_allow = 0;
    memset(cpu->page_cache, 0, sizeof(cpu->page_cache));
    memset(cpu->perm_cache, 0, sizeof(cpu->perm_cache));
}

void reset_cpu(CPU_t *cpu, uint64_t reset_vector) {
    for (unsigned int index = 0; index < 16; index++) {
        cpu->reg_s[index] = 0;
    }
    cpu->reg_s[NIP] = reset_vector;
    cpu->is_halt = false;
    cpu->is_waiting = false;
    cpu->is_fault = false;
    cpu->fault = CPU_FAULT_NONE;
    cpu->fault_address = 0;
    cpu->csr_status = CPU_STATUS_MODE | CPU_STATUS_PMODE;
    cpu->csr_epc = 0;
    cpu->csr_cause = 0;
    cpu->csr_fault_addr = 0;
    cpu->csr_vector_base = 0;
    cpu->csr_scratch = 0;
    if (cpu->jit_ops != NULL && cpu->jit_ops->invalidate != NULL) {
        cpu->jit_ops->invalidate(cpu);
    }
}

void cpu_attach_disk(CPU_t *cpu, CPUDiskSubmitFunction submit, void *context) {
    cpu->disk_submit = submit;
    cpu->disk_context = context;
}

void cpu_attach_mmio(CPU_t *cpu, MMIOBus_t *bus) {
    cpu->mmio = bus;
    if (bus != NULL) {
        cpu->mmio_base = bus->base;
        cpu->mmio_size = bus->size;
    } else {
        cpu->mmio_base = MMIO_BASE;
        cpu->mmio_size = MMIO_REGION_SIZE;
    }
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
}

bool cpu_mmio_contains(const CPU_t *cpu, uint64_t address, uint64_t length) {
    if (cpu == NULL) {
        return false;
    }
    if (cpu->mmio != NULL) {
        return mmio_bus_contains(cpu->mmio, address, length);
    }
    if (address < MMIO_BASE) {
        return false;
    }
    uint64_t relative = address - MMIO_BASE;
    return relative < MMIO_REGION_SIZE && length <= MMIO_REGION_SIZE - relative;
}

void cpu_attach_terminal(CPU_t *cpu, Terminal_t *terminal) {
    cpu->terminal = terminal;
}

void cpu_attach_interrupt_controller(CPU_t *cpu, InterruptController_t *controller) {
    cpu->interrupt_controller = controller;
}

bool cpu_has_pending_interrupt(const CPU_t *cpu) {
    if (cpu == NULL || cpu->interrupt_controller == NULL) {
        return false;
    }
    uint32_t line = 0;
    return intc_get_pending_line(cpu->interrupt_controller, &line);
}

CPU_NOINLINE bool cpu_next_instruction_slow(
    CPU_t *cpu,
    uint64_t *address,
    uint64_t *instruction,
    uint64_t *next_nip
) {
    for (;;) {
        if (cpu->is_halt) {
            return false;
        }
        if (cpu->is_waiting) {
            if (!cpu_has_pending_interrupt(cpu)) {
                return false;
            }
            cpu->is_waiting = false;
        }
        if ((cpu->csr_status & CPU_STATUS_IE) != 0) {
            if (cpu_deliver_pending_interrupt(cpu) && cpu->is_halt) {
                return false;
            }
        }
        uint64_t current = cpu->reg_s[NIP];
        uint64_t fetched = 0;
        if (cpu_fetch_u64(cpu, current, &fetched)) {
            *address = current;
            *instruction = fetched;
            *next_nip = current + 8;
            cpu->reg_s[NIP] = *next_nip;
            return true;
        }
        if (cpu->is_halt) {
            return false;
        }
    }
}

CPU_ALWAYS_INLINE bool cpu_next_instruction(
    CPU_t *cpu,
    uint64_t *address,
    uint64_t *instruction,
    uint64_t *next_nip
) {
    if (cpu->is_halt) {
        return false;
    }
    if (cpu->is_waiting) {
        if (!cpu_has_pending_interrupt(cpu)) {
            return false;
        }
        cpu->is_waiting = false;
    }
    if ((cpu->csr_status & CPU_STATUS_IE) != 0) {
        if (cpu_deliver_pending_interrupt(cpu) && cpu->is_halt) {
            return false;
        }
    }
    uint64_t current = cpu->reg_s[NIP];
    uint64_t fetched = 0;
    if (CPU_UNLIKELY(!cpu_fetch_u64(cpu, current, &fetched))) {
        uint64_t slow_address = 0;
        uint64_t slow_instruction = 0;
        uint64_t slow_next_nip = 0;
        if (!cpu_next_instruction_slow(cpu, &slow_address, &slow_instruction, &slow_next_nip)) {
            return false;
        }
        *address = slow_address;
        *instruction = slow_instruction;
        *next_nip = slow_next_nip;
        return true;
    }
    *address = current;
    *instruction = fetched;
    *next_nip = current + 8;
    cpu->reg_s[NIP] = *next_nip;
    return true;
}

void step_cpu(CPU_t *cpu) {
    if (cpu->is_halt) {
        return;
    }
    if (cpu->is_waiting) {
        if (!cpu_has_pending_interrupt(cpu)) {
            return;
        }
        cpu->is_waiting = false;
    }
    uint64_t address = 0;
    uint64_t instruction = 0;
    uint64_t next_nip = 0;
    if (!cpu_next_instruction(cpu, &address, &instruction, &next_nip)) {
        return;
    }
    int dispatch = cpu_decode_dispatch(instruction);
    cpu_execute_dispatch(cpu, dispatch, address, instruction, next_nip);
}

#if (defined(__clang__) || defined(__GNUC__)) && !defined(CPU_FORCE_SWITCH_DISPATCH)
#define CPU_HAS_COMPUTED_GOTO 1
#endif

#if CPU_HAS_COMPUTED_GOTO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wgnu-label-as-value"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif

static uint64_t run_cpu_interpreter_limited(CPU_t *cpu, uint64_t max_steps) {
    if (cpu->is_halt) {
        return 0;
    }
    if (cpu->is_waiting) {
        if (!cpu_has_pending_interrupt(cpu)) {
            return 0;
        }
        cpu->is_waiting = false;
    }
    uint64_t steps = 0;
    uint64_t address = 0;
    uint64_t instruction = 0;
    uint64_t next_nip = 0;
    if (!cpu_next_instruction(cpu, &address, &instruction, &next_nip)) {
        return 1;
    }
    void *dispatch_table[] = {
        &&handle_halt,
        &&handle_load,
        &&handle_aload,
        &&handle_str,
        &&handle_strai,
        &&handle_stra,
        &&handle_copy,
        &&handle_jmp,
        &&handle_jz,
        &&handle_jnz,
        &&handle_astr,
        &&handle_sadd,
        &&handle_ssub,
        &&handle_nandt,
        &&handle_lgr,
        &&handle_lsft,
        &&handle_lrsft,
        &&handle_trap,
        &&handle_csr,
        &&handle_eret,
        &&handle_invalid
    };
    goto dispatch_instruction;

fetch_next:
    steps++;
    if (cpu->is_halt) {
        return steps;
    }
    if (cpu->is_waiting) {
        if (cpu_has_pending_interrupt(cpu)) {
            cpu->is_waiting = false;
        } else {
            return steps;
        }
    }
    if (max_steps != 0 && steps >= max_steps) {
        return steps;
    }
    if (!cpu_next_instruction(cpu, &address, &instruction, &next_nip)) {
        steps++;
        return steps;
    }
dispatch_instruction:
    goto *dispatch_table[cpu_decode_dispatch(instruction)];

handle_halt:
    op_halt(cpu, address, instruction, next_nip);
    return steps + 1;
handle_load:
    op_load(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_aload:
    op_aload(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_str:
    op_str(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_strai:
    op_strai(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_stra:
    op_stra(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_copy:
    op_copy(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_jmp:
    op_jmp(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_jz:
    op_jz(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_jnz:
    op_jnz(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_astr:
    op_astr(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_sadd:
    op_sadd(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_ssub:
    op_ssub(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_nandt:
    op_nandt(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_lgr:
    op_lgr(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_lsft:
    op_lsft(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_lrsft:
    op_lrsft(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_trap:
    op_trap(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_csr:
    op_csr(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_eret:
    op_eret(cpu, address, instruction, next_nip);
    goto fetch_next;
handle_invalid:
    op_invalid(cpu, address, instruction, next_nip);
    goto fetch_next;
}
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#else
static uint64_t run_cpu_interpreter_limited(CPU_t *cpu, uint64_t max_steps) {
    if (cpu->is_halt) {
        return 0;
    }
    if (cpu->is_waiting) {
        if (!cpu_has_pending_interrupt(cpu)) {
            return 0;
        }
        cpu->is_waiting = false;
    }
    uint64_t steps = 0;
    while (!cpu->is_halt) {
        step_cpu(cpu);
        steps++;
        if (cpu->is_waiting) {
            if (cpu_has_pending_interrupt(cpu)) {
                cpu->is_waiting = false;
            } else {
                break;
            }
        }
        if (max_steps != 0 && steps >= max_steps) {
            break;
        }
    }
    return steps;
}
#endif

CPU_ALWAYS_INLINE uint64_t run_cpu_with_jit(CPU_t *cpu, uint64_t max_steps, bool allow_overshoot) {
    const CPUJitOps_t *jit_ops = cpu->jit_ops;
    if (jit_ops == NULL || jit_ops->try_run == NULL) {
        return run_cpu_interpreter_limited(cpu, max_steps);
    }
    uint64_t total = 0;
    for (;;) {
        if (cpu->is_halt || cpu->is_fault) {
            break;
        }
        if (cpu->is_waiting) {
            if (!cpu_has_pending_interrupt(cpu)) {
                break;
            }
            cpu->is_waiting = false;
        }
        if (max_steps != 0 && total >= max_steps) {
            break;
        }
        uint64_t remaining = max_steps != 0 ? max_steps - total : 0;
        uint64_t jit_steps = 0;
        if (jit_ops->try_run(cpu, remaining, allow_overshoot, &jit_steps) && jit_steps > 0) {
            total += jit_steps;
            continue;
        }
        uint64_t chunk = remaining != 0 && remaining < 64 ? remaining : 64;
        uint64_t interpreted = run_cpu_interpreter_limited(cpu, chunk);
        total += interpreted;
        if (interpreted == 0) {
            break;
        }
    }
    return total;
}

uint64_t run_cpu_limited(CPU_t *cpu, uint64_t max_steps) {
    if (cpu == NULL) {
        return 0;
    }
    return run_cpu_with_jit(cpu, max_steps, false);
}

uint64_t run_cpu_slice(CPU_t *cpu, uint64_t max_steps) {
    if (cpu == NULL) {
        return 0;
    }
    return run_cpu_with_jit(cpu, max_steps, true);
}

void run_cpu(CPU_t *cpu) {
    (void)run_cpu_limited(cpu, 0);
}

bool cpu_memory_read(CPU_t *cpu, uint64_t address, void *destination, uint64_t length) {
    if (cpu == NULL || destination == NULL || !mmu_is_initialized(&cpu->mmu)) {
        return false;
    }
    if (length == 0) {
        return address <= cpu->mmu.size;
    }
    if (address > cpu->mmu.size || length > cpu->mmu.size - address) {
        return false;
    }
    if (length == 8 && (address & 7ULL) == 0) {
        uint64_t value = read_64(&cpu->mmu, address);
        memcpy(destination, &value, sizeof(value));
    } else {
        mmu_read_bytes(&cpu->mmu, address, destination, length);
    }
    return true;
}

bool cpu_memory_write(CPU_t *cpu, uint64_t address, const void *source, uint64_t length) {
    if (cpu == NULL || source == NULL || !mmu_is_initialized(&cpu->mmu)) {
        return false;
    }
    if (length == 0) {
        return address <= cpu->mmu.size;
    }
    if (address > cpu->mmu.size || length > cpu->mmu.size - address) {
        return false;
    }
    if (length == 8 && (address & 7ULL) == 0) {
        uint64_t value;
        memcpy(&value, source, sizeof(value));
        bool ok = write_64(&cpu->mmu, address, value);
        if (ok) {
            cpu_jit_notify_write(cpu, address, length);
        }
        return ok;
    }
    bool ok = mmu_write_bytes(&cpu->mmu, address, source, length);
    if (ok) {
        cpu_jit_notify_write(cpu, address, length);
    }
    return ok;
}

bool cpu_guest_read_u64(CPU_t *cpu, uint64_t address, uint64_t *value) {
    if (cpu == NULL || value == NULL) {
        return false;
    }
    if (CPU_UNLIKELY(cpu_mmio_range8(cpu, address))) {
        if (cpu_is_user_mode(cpu) || cpu->mmio == NULL) {
            cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
            return false;
        }
        uint64_t mmio_value = 0;
        enum MMIOResult result = mmio_bus_read64(cpu->mmio, address, &mmio_value);
        if (result == MMIO_RESULT_OK) {
            *value = mmio_value;
            return true;
        }
        cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
        return false;
    }
    return cpu_read_u64(cpu, address, value);
}

bool cpu_guest_write_u64(CPU_t *cpu, uint64_t address, uint64_t value) {
    if (cpu == NULL) {
        return false;
    }
    if (CPU_UNLIKELY(cpu_mmio_range8(cpu, address))) {
        if (cpu_is_user_mode(cpu) || cpu->mmio == NULL) {
            cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
            return false;
        }
        enum MMIOResult result = mmio_bus_write64(cpu->mmio, address, value);
        if (result == MMIO_RESULT_OK) {
            cpu_jit_notify_write(cpu, address, 8ULL);
            return true;
        }
        cpu_raise_exception(cpu, CPU_VECTOR_MMIO, address);
        return false;
    }
    return cpu_write_u64(cpu, address, value);
}

bool cpu_guest_probe_fetch(CPU_t *cpu, uint64_t address, uint64_t *value) {
    if (cpu == NULL || value == NULL) {
        return false;
    }
    if (cpu_mmio_range8(cpu, address)) {
        return false;
    }
    MMU_t *mmu = &cpu->mmu;
    if (!mmu_is_initialized(mmu) || address > mmu->size || 8ULL > mmu->size - address) {
        return false;
    }
    if (!cpu_permission_allowed(cpu, address, 8ULL, MMU_PERM_EXECUTE)) {
        return false;
    }
    return cpu_fetch_u64(cpu, address, value);
}
