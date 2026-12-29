#include "./wind_jit.h"
#include "./wind_jit_internal.h"
#include "./wind_jit_emit.h"
#include "./wind_jit_translate.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

JIT_ALWAYS_INLINE size_t jit_hash_pc(uint64_t pc) {
    return (size_t)((pc >> 3) & (JIT_BLOCK_ENTRIES - 1U));
}

JIT_ALWAYS_INLINE JitBlock *jit_lookup_block(WindJitState *jit, uint64_t pc) {
    size_t base = jit_hash_pc(pc) & (JIT_BLOCK_ENTRIES - 1U);
    for (size_t probe = 0; probe < JIT_BLOCK_PROBE; probe++) {
        JitBlock *block = &jit->blocks[(base + probe) & (JIT_BLOCK_ENTRIES - 1U)];
        if (block->generation == jit->generation && block->guest_pc == pc) {
            return block;
        }
    }
    return NULL;
}

static void jit_mark_code_page(WindJitState *jit, uint64_t page) {
    if (page < jit->page_count) {
        jit->code_pages[page] = 1U;
    }
}

JIT_ALWAYS_INLINE bool jit_page_is_code(const WindJitState *jit, uint64_t page) {
    if (page >= jit->page_count) {
        return false;
    }
    return jit->code_pages[page] != 0;
}

static void jit_flush(WindJitState *jit) {
    jit->generation++;
    if (jit->generation == 0) {
        memset(jit->blocks, 0, sizeof(jit->blocks));
        jit->generation = 1;
    }
    if (jit->page_count > 0) {
        memset(jit->code_pages, 0, jit->page_count);
    }
    memset(jit->chain_pc, 0xFF, sizeof(jit->chain_pc));
    memset(jit->pending_heads, 0xFF, sizeof(jit->pending_heads));
    jit->pending_count = 0;
    jit->code_used = 0;
}

static uint8_t *jit_alloc_code(WindJitState *jit, size_t size) {
    size = (size + 15U) & ~(size_t)15U;
    if (size > jit->code_capacity) {
        return NULL;
    }
    if (size > jit->code_capacity - jit->code_used) {
        jit_flush(jit);
    }
    uint8_t *destination = jit->code + jit->code_used;
    jit->code_used += size;
    return destination;
}

JIT_ALWAYS_INLINE size_t jit_pending_bucket(uint64_t pc) {
    return (size_t)((pc >> 3) & (JIT_PENDING_BUCKETS - 1U));
}

static void jit_patch_code_disp(uint8_t *disp_location, uint8_t *target_body) {
    int64_t delta = (int64_t)(uintptr_t)target_body - (int64_t)(uintptr_t)(disp_location + 4);
    uint32_t encoded = (uint32_t)(int32_t)delta;
    memcpy(disp_location, &encoded, sizeof(encoded));
}

static void jit_register_pending(WindJitState *jit, uint64_t target_pc, uint8_t *disp_location) {
    if (jit->pending == NULL || jit->pending_count >= JIT_PENDING_CAPACITY) {
        return;
    }
    size_t bucket = jit_pending_bucket(target_pc);
    size_t index = jit->pending_count++;
    JitPendingPatch *entry = &jit->pending[index];
    entry->target_pc = target_pc;
    entry->disp_location = disp_location;
    entry->next = jit->pending_heads[bucket];
    jit->pending_heads[bucket] = (int32_t)index;
}

static void jit_resolve_pending_for(WindJitState *jit, uint64_t target_pc, uint8_t *target_body) {
    size_t bucket = jit_pending_bucket(target_pc);
    int32_t *link = &jit->pending_heads[bucket];
    while (*link >= 0) {
        int32_t index = *link;
        JitPendingPatch *entry = &jit->pending[index];
        if (entry->target_pc == target_pc) {
            jit_patch_code_disp(entry->disp_location, target_body);
            *link = entry->next;
        } else {
            link = &entry->next;
        }
    }
}

JIT_NOINLINE JitBlock *jit_translate_block(CPU_t *cpu, WindJitState *jit, uint64_t start_pc) {
    if (JIT_BLOCK_BUFFER_SIZE + 64U > jit->code_capacity - jit->code_used) {
        jit_flush(jit);
    }
    JitBuilder builder;
    jit_builder_init(
        &builder,
        jit->scratch,
        sizeof(jit->scratch),
        jit->region_version,
        jit->generation
    );
    jit_emit_block_prologue(&builder);

    uint64_t pc = start_pc;
    uint64_t start_page = start_pc >> MMU_PAGE_SHIFT;
    uint32_t instruction_count = 0;
    bool terminated = false;

    while (instruction_count < JIT_MAX_BLOCK_INSTRUCTIONS && (pc >> MMU_PAGE_SHIFT) == start_page) {
        uint64_t instruction = 0;
        if (!cpu_guest_probe_fetch(cpu, pc, &instruction)) {
            break;
        }
        bool pair_handled = false;
        jit_try_translate_shift_pair(
            cpu, &builder, instruction, pc, start_page, instruction_count, &pair_handled
        );
        if (pair_handled) {
            instruction_count += 2U;
            pc += 16ULL;
            continue;
        }
        if (!jit_translate_instruction(&builder, instruction, pc, &terminated)) {
            break;
        }
        instruction_count++;
        pc += 8ULL;
        if (terminated) {
            break;
        }
    }
    if (instruction_count == 0 || builder.overflow) {
        return NULL;
    }
    if (!terminated) {
        jit_emit_fallthrough_exit(&builder, pc);
    }
    size_t exit_offset = builder.length;
    jit_emit_block_epilogue(&builder);
    for (size_t index = 0; index < builder.exit_patch_count; index++) {
        jit_patch_rel32(&builder, builder.exit_patches[index], exit_offset);
    }
    if (builder.overflow) {
        return NULL;
    }
    uint8_t *code = jit_alloc_code(jit, builder.length);
    if (code == NULL) {
        return NULL;
    }
    memcpy(code, builder.data, builder.length);

    size_t base = jit_hash_pc(start_pc) & (JIT_BLOCK_ENTRIES - 1U);
    JitBlock *slot = &jit->blocks[base];
    for (size_t probe = 0; probe < JIT_BLOCK_PROBE; probe++) {
        JitBlock *candidate = &jit->blocks[(base + probe) & (JIT_BLOCK_ENTRIES - 1U)];
        if (candidate->generation != jit->generation) {
            slot = candidate;
            break;
        }
    }
    slot->guest_pc = start_pc;
    slot->generation = jit->generation;
    slot->code = (JitBlockFn)(void *)code;
    slot->instruction_count = instruction_count;
    slot->body_offset = (uint32_t)builder.body_offset;
    uint8_t *body = code + builder.body_offset;
    size_t chain_index = (size_t)((start_pc >> 3) & JIT_CHAIN_MASK);
    jit->chain_pc[chain_index] = start_pc;
    jit->chain_body[chain_index] = body;
    for (size_t index = 0; index < builder.chain_patch_count; index++) {
        const JitChainPatch *patch = &builder.chain_patches[index];
        uint8_t *disp_location = code + patch->disp_offset;
        JitBlock *target = patch->target_pc == start_pc
            ? slot
            : jit_lookup_block(jit, patch->target_pc);
        if (target != NULL) {
            uint8_t *target_body = (uint8_t *)target->code + target->body_offset;
            jit_patch_code_disp(disp_location, target_body);
        } else {
            jit_register_pending(jit, patch->target_pc, disp_location);
        }
    }
    jit_resolve_pending_for(jit, start_pc, body);
    jit_mark_code_page(jit, start_page);
    return slot;
}

static void jit_flush_for_region(CPU_t *cpu, WindJitState *jit) {
    jit_flush(jit);
    jit->region_version = cpu->mmu.region_version;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
}

static bool wind_jit_try_run(
    CPU_t *cpu,
    uint64_t max_steps,
    bool allow_overshoot,
    uint64_t *steps_out
) {
    WindJitState *jit = (WindJitState *)cpu->jit_state;
    if (jit == NULL || steps_out == NULL || cpu->is_halt || cpu->is_waiting || cpu->is_fault) {
        return false;
    }
    if ((cpu->csr_status & CPU_STATUS_IE) != 0) {
        return false;
    }
    if (jit->region_version != cpu->mmu.region_version) {
        jit_flush_for_region(cpu, jit);
    }
    uint64_t total = 0;
    while (!cpu->is_halt && !cpu->is_waiting && !cpu->is_fault && (cpu->csr_status & CPU_STATUS_IE) == 0) {
        if (max_steps != 0 && total >= max_steps) {
            break;
        }
        if (jit->region_version != cpu->mmu.region_version) {
            jit_flush_for_region(cpu, jit);
        }
        uint64_t pc = cpu->reg_s[NIP];
        JitBlock *block = jit_lookup_block(jit, pc);
        if (block == NULL) {
            block = jit_translate_block(cpu, jit, pc);
            if (block == NULL) {
                break;
            }
        }
        if (!allow_overshoot && max_steps != 0 && total < max_steps) {
            uint64_t remaining = max_steps - total;
            if (block->instruction_count > remaining) {
                break;
            }
        }
        uint64_t chain_limit = 0;
        if (max_steps == 0 || allow_overshoot) {
            chain_limit = max_steps != 0 ? max_steps - total : UINT64_MAX;
        }
        uint64_t executed = block->code(cpu, chain_limit);
        total += executed;
        if (executed == 0) {
            break;
        }
    }
    *steps_out = total;
    return total > 0;
}

static void wind_jit_invalidate(CPU_t *cpu) {
    WindJitState *jit = (WindJitState *)cpu->jit_state;
    if (jit != NULL) {
        jit_flush(jit);
        jit->region_version = cpu->mmu.region_version;
    }
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
}

void wind_jit_notify_write(CPU_t *cpu, uint64_t address, uint64_t length) {
    WindJitState *jit = (WindJitState *)cpu->jit_state;
    if (jit == NULL || length == 0) {
        return;
    }
    uint64_t first_page = address >> MMU_PAGE_SHIFT;
    uint64_t last_address = address + length - 1ULL;
    if (last_address < address) {
        jit_flush(jit);
        return;
    }
    uint64_t last_page = last_address >> MMU_PAGE_SHIFT;
    for (uint64_t page = first_page; page <= last_page; page++) {
        if (jit_page_is_code(jit, page)) {
            jit_flush(jit);
            return;
        }
        if (page == UINT64_MAX) {
            break;
        }
    }
}

static void wind_jit_detach_impl(CPU_t *cpu) {
    WindJitState *jit = (WindJitState *)cpu->jit_state;
    if (jit != NULL) {
#ifdef _WIN32
        if (jit->code != NULL) {
            VirtualFree(jit->code, 0, MEM_RELEASE);
        }
#else
        if (jit->code != NULL) {
            munmap(jit->code, jit->code_capacity);
        }
#endif
        free(jit->pending);
        free(jit->code_pages);
        free(jit);
    }
    cpu->jit_state = NULL;
    cpu->jit_ops = NULL;
}

static const CPUJitOps_t wind_jit_ops = {
    wind_jit_try_run,
    wind_jit_invalidate,
    wind_jit_notify_write,
    wind_jit_detach_impl,
};

bool wind_jit_attach(CPU_t *cpu) {
    if (cpu == NULL) {
        return false;
    }
    if (cpu->jit_state != NULL && cpu->jit_ops == &wind_jit_ops) {
        return true;
    }
    if (cpu->mmu.size == 0) {
        return false;
    }
    uint64_t page_count = (cpu->mmu.size + MMU_PAGE_SIZE - 1ULL) >> MMU_PAGE_SHIFT;
    if (page_count == 0 || page_count > JIT_MAX_TRACKED_PAGES) {
        return false;
    }
    WindJitState *jit = (WindJitState *)calloc(1, sizeof(WindJitState));
    if (jit == NULL) {
        return false;
    }
    jit->page_count = (size_t)page_count;
    jit->code_pages = (uint8_t *)calloc(jit->page_count, sizeof(uint8_t));
    jit->pending = (JitPendingPatch *)calloc(JIT_PENDING_CAPACITY, sizeof(JitPendingPatch));
    jit->code_capacity = JIT_CODE_CAPACITY;
#ifdef _WIN32
    jit->code = (uint8_t *)VirtualAlloc(
        NULL,
        jit->code_capacity,
        MEM_COMMIT | MEM_RESERVE,
        PAGE_EXECUTE_READWRITE
    );
#else
    jit->code = (uint8_t *)mmap(
        NULL,
        jit->code_capacity,
        PROT_READ | PROT_WRITE | PROT_EXEC,
        MAP_PRIVATE | MAP_ANONYMOUS,
        -1,
        0
    );
    if (jit->code == MAP_FAILED) {
        jit->code = NULL;
    }
#endif
    if (jit->code_pages == NULL || jit->pending == NULL || jit->code == NULL) {
#ifdef _WIN32
        if (jit->code != NULL) {
            VirtualFree(jit->code, 0, MEM_RELEASE);
        }
#endif
        free(jit->pending);
        free(jit->code_pages);
        free(jit);
        return false;
    }
    jit->generation = 1;
    jit->region_version = cpu->mmu.region_version;
    memset(jit->chain_pc, 0xFF, sizeof(jit->chain_pc));
    memset(jit->pending_heads, 0xFF, sizeof(jit->pending_heads));
    cpu->jit_state = jit;
    cpu->jit_ops = &wind_jit_ops;
    return true;
}

void wind_jit_detach(CPU_t *cpu) {
    if (cpu == NULL) {
        return;
    }
    if (cpu->jit_ops != NULL && cpu->jit_ops->detach != NULL) {
        cpu->jit_ops->detach(cpu);
    }
}
