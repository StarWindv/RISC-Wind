// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./cpu_memory.h"
#include "./cpu_system.h"

#include <string.h>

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

CPU_NOINLINE_EXTERN bool cpu_fetch_u64_slow(CPU_t *cpu, uint64_t address, uint64_t *value) {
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
            uint64_t v;
            memcpy(&v, page + (address & MMU_PAGE_MASK), sizeof(v));
            *value = v;
            if (!cpu_is_user_mode(cpu)) {
                uint64_t page_number = address >> MMU_PAGE_SHIFT;
                if (!cpu_page_overlaps_mmio(cpu, page_number)) {
                    CPUPageCacheEntry_t *entry = cpu_page_cache_slot(cpu, page_number);
                    if (entry->key == page_number + 1ULL
                            && entry->host == page
                            && entry->perm_version == mmu->region_version
                            && (entry->allow_mask & MMU_PERM_EXECUTE) != 0) {
                        cpu->exec_page_key = page_number;
                        cpu->exec_page_host = page;
                        cpu->exec_page_version = mmu->region_version;
                    }
                }
            }
        } else {
            *value = 0;
        }
    } else {
        *value = read_64(mmu, address);
    }
    return true;
}

CPU_NOINLINE_EXTERN bool cpu_read_u64_slow(CPU_t *cpu, uint64_t address, uint64_t *value) {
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
            uint64_t v;
            memcpy(&v, page + (address & MMU_PAGE_MASK), sizeof(v));
            *value = v;
        } else {
            *value = 0;
        }
    } else {
        *value = read_64(mmu, address);
    }
    return true;
}

CPU_NOINLINE_EXTERN bool cpu_write_u64_slow(CPU_t *cpu, uint64_t address, uint64_t value) {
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
        memcpy(page + (address & MMU_PAGE_MASK), &value, sizeof(value));
        return true;
    }
    if (CPU_UNLIKELY(!write_64(mmu, address, value))) {
        cpu_raise_exception(cpu, CPU_VECTOR_MEMORY_ACCESS, address);
        return false;
    }
    return true;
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
