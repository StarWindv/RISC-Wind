#include "./wind_jit.h"
#include "../cpu.h"
#include "../cpu_jit.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#if defined(__clang__) || defined(__GNUC__)
#define JIT_NOINLINE static __attribute__((noinline))
#define JIT_ALWAYS_INLINE static inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define JIT_NOINLINE static __declspec(noinline)
#define JIT_ALWAYS_INLINE static __forceinline
#else
#define JIT_NOINLINE static
#define JIT_ALWAYS_INLINE static inline
#endif

#define JIT_BLOCK_ENTRIES 4096U
#define JIT_BLOCK_PROBE 4U
#define JIT_CODE_CAPACITY (8U * 1024U * 1024U)
#define JIT_BLOCK_BUFFER_SIZE 16384U
#define JIT_MAX_BLOCK_INSTRUCTIONS 64U
#define JIT_EXIT_PATCH_CAPACITY 512U
#define JIT_MAX_TRACKED_PAGES (1ULL << 22)
#define JIT_CHAIN_ENTRIES 1024U
#define JIT_CHAIN_MASK (JIT_CHAIN_ENTRIES - 1U)
#define JIT_PENDING_BUCKETS 1024U
#define JIT_PENDING_CAPACITY 32768U
#define JIT_CHAIN_PATCH_CAPACITY 8U

typedef uint64_t (*JitBlockFn)(CPU_t *cpu, uint64_t chain_limit);

static void wind_jit_notify_write(CPU_t *cpu, uint64_t address, uint64_t length);

typedef struct JitBlock {
    uint64_t guest_pc;
    uint64_t generation;
    JitBlockFn code;
    uint32_t instruction_count;
    uint32_t body_offset;
} JitBlock;

typedef struct JitPendingPatch {
    uint64_t target_pc;
    uint8_t *disp_location;
    int32_t next;
} JitPendingPatch;

typedef struct JitChainPatch {
    size_t disp_offset;
    uint64_t target_pc;
} JitChainPatch;

typedef struct WindJitState {
    JitBlock blocks[JIT_BLOCK_ENTRIES];
    uint64_t chain_pc[JIT_CHAIN_ENTRIES];
    uint8_t *chain_body[JIT_CHAIN_ENTRIES];
    int32_t pending_heads[JIT_PENDING_BUCKETS];
    JitPendingPatch *pending;
    size_t pending_count;
    uint64_t generation;
    uint8_t *code;
    size_t code_capacity;
    size_t code_used;
    uint8_t *code_pages;
    size_t page_count;
    uint32_t region_version;
    uint8_t scratch[JIT_BLOCK_BUFFER_SIZE];
} WindJitState;

typedef struct JitBuilder {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool overflow;
    size_t exit_patches[JIT_EXIT_PATCH_CAPACITY];
    size_t exit_patch_count;
    JitChainPatch chain_patches[JIT_CHAIN_PATCH_CAPACITY];
    size_t chain_patch_count;
    size_t body_offset;
    uint32_t region_version;
    uint64_t generation;
} JitBuilder;

#define DECL_JIT_TPL(name) \
    extern const uint8_t wind_jit_tpl_##name##_start[]; \
    extern const uint8_t wind_jit_tpl_##name##_end[];

DECL_JIT_TPL(prologue)
DECL_JIT_TPL(epilogue)
DECL_JIT_TPL(inc_r12)
DECL_JIT_TPL(mov_rax_mem)
DECL_JIT_TPL(mov_rcx_mem)
DECL_JIT_TPL(mov_rdx_mem)
DECL_JIT_TPL(mov_r8_mem)
DECL_JIT_TPL(store_rax_mem)
DECL_JIT_TPL(store_byte_1_mem)
DECL_JIT_TPL(mov_rax_imm64)
DECL_JIT_TPL(mov_rax_imm32)
DECL_JIT_TPL(mov_rcx_imm32)
DECL_JIT_TPL(mov_rcx_rdi)
DECL_JIT_TPL(lea_r8_rsp32)
DECL_JIT_TPL(mov_rax_rsp32)
DECL_JIT_TPL(call_rax)
DECL_JIT_TPL(test_rax_rax)
DECL_JIT_TPL(test_al_al)
DECL_JIT_TPL(jz_rel32)
DECL_JIT_TPL(jnz_rel32)
DECL_JIT_TPL(jae_rel32)
DECL_JIT_TPL(jmp_rel32)
DECL_JIT_TPL(add_rax_rcx)
DECL_JIT_TPL(sub_rax_rcx)
DECL_JIT_TPL(and_rax_rcx)
DECL_JIT_TPL(not_rax)
DECL_JIT_TPL(lgr_result)
DECL_JIT_TPL(cmp_rcx_imm8)
DECL_JIT_TPL(shl_rax_cl)
DECL_JIT_TPL(shr_rax_cl)
DECL_JIT_TPL(shl_rax_imm8)
DECL_JIT_TPL(shr_rax_imm8)
DECL_JIT_TPL(xor_eax_eax)
DECL_JIT_TPL(test_dl_imm8)
DECL_JIT_TPL(mov_rax_rdx)
DECL_JIT_TPL(cmp_rax_mem)
DECL_JIT_TPL(test_byte_mem_imm8)
DECL_JIT_TPL(mov_ecx_edx)
DECL_JIT_TPL(and_ecx_imm32)
DECL_JIT_TPL(mov_rax_rax_rcx)
DECL_JIT_TPL(store_rax_r8_rcx)
DECL_JIT_TPL(mov_r8d_imm32)
DECL_JIT_TPL(mov_rcx_rdx)
DECL_JIT_TPL(shr_rcx_imm8)
DECL_JIT_TPL(cmp_r12_r13)
DECL_JIT_TPL(mov_rcx_imm64)
DECL_JIT_TPL(add_rax_imm32)
DECL_JIT_TPL(sub_rax_imm32)
DECL_JIT_TPL(and_rax_imm32)
DECL_JIT_TPL(cmp_dword_mem_imm32)
DECL_JIT_TPL(cmp_eax_imm32)
DECL_JIT_TPL(mov_rcx_rax)
DECL_JIT_TPL(jmp_rdx)
DECL_JIT_TPL(mov_r14_rdi_mem)
DECL_JIT_TPL(mov_r15_r14_mem)
DECL_JIT_TPL(cmp_byte_r15_rcx_imm8)
DECL_JIT_TPL(mov_eax_r14_mem)
DECL_JIT_TPL(cmp_rax_r14_rcx8_off)
DECL_JIT_TPL(mov_rdx_r14_rcx8_off)
DECL_JIT_TPL(add_r12_2)

#undef DECL_JIT_TPL

#define JIT_GUEST_REG_OFFSET(index) ((uint32_t)(offsetof(CPU_t, reg_s) + (size_t)(index) * sizeof(uint64_t)))
#define JIT_NIP_OFFSET JIT_GUEST_REG_OFFSET(NIP)
#define JIT_IS_HALT_OFFSET ((uint32_t)offsetof(CPU_t, is_halt))
#define JIT_CSR_STATUS_OFFSET ((uint32_t)offsetof(CPU_t, csr_status))
#define JIT_DATA_PAGE_KEY_OFFSET ((uint32_t)offsetof(CPU_t, data_page_key))
#define JIT_DATA_PAGE_HOST_OFFSET ((uint32_t)offsetof(CPU_t, data_page_host))
#define JIT_DATA_PAGE_ALLOW_OFFSET ((uint32_t)offsetof(CPU_t, data_page_allow))
#define JIT_MMU_REGION_VERSION_OFFSET \
    ((uint32_t)(offsetof(CPU_t, mmu) + offsetof(MMU_t, region_version)))
#define JIT_JIT_STATE_OFFSET ((uint32_t)offsetof(CPU_t, jit_state))
#define JIT_GENERATION_OFFSET ((uint32_t)offsetof(WindJitState, generation))
#define JIT_CODE_PAGES_OFFSET ((uint32_t)offsetof(WindJitState, code_pages))
#define JIT_CHAIN_PC_OFFSET ((uint32_t)offsetof(WindJitState, chain_pc))
#define JIT_CHAIN_BODY_OFFSET ((uint32_t)offsetof(WindJitState, chain_body))

static void jit_append(JitBuilder *builder, const uint8_t *start, const uint8_t *end) {
    if (builder->overflow) {
        return;
    }
    size_t length = (size_t)((uintptr_t)end - (uintptr_t)start);
    if (length > builder->capacity - builder->length) {
        builder->overflow = true;
        return;
    }
    memcpy(builder->data + builder->length, start, length);
    builder->length += length;
}

static void jit_patch_u8(JitBuilder *builder, size_t offset, uint8_t value) {
    if (!builder->overflow && offset < builder->length) {
        builder->data[offset] = value;
    }
}

static void jit_patch_u32(JitBuilder *builder, size_t offset, uint32_t value) {
    if (!builder->overflow && offset + 4 <= builder->length) {
        memcpy(builder->data + offset, &value, sizeof(value));
    }
}

static void jit_patch_u64(JitBuilder *builder, size_t offset, uint64_t value) {
    if (!builder->overflow && offset + 8 <= builder->length) {
        memcpy(builder->data + offset, &value, sizeof(value));
    }
}

static void jit_patch_rel32(JitBuilder *builder, size_t patch_offset, size_t target_offset) {
    if (!builder->overflow) {
        int64_t delta = (int64_t)target_offset - (int64_t)(patch_offset + 4);
        jit_patch_u32(builder, patch_offset, (uint32_t)(int32_t)delta);
    }
}

static void jit_add_exit_patch(JitBuilder *builder, size_t patch_offset) {
    if (builder->exit_patch_count < JIT_EXIT_PATCH_CAPACITY) {
        builder->exit_patches[builder->exit_patch_count++] = patch_offset;
    } else {
        builder->overflow = true;
    }
}

static void jit_emit_inc_count(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_inc_r12_start, wind_jit_tpl_inc_r12_end);
}

static void jit_emit_mov_rax_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rax_mem_start, wind_jit_tpl_mov_rax_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

static void jit_emit_mov_rcx_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rcx_mem_start, wind_jit_tpl_mov_rcx_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

static void jit_emit_mov_rdx_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rdx_mem_start, wind_jit_tpl_mov_rdx_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

static void jit_emit_mov_r8_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_r8_mem_start, wind_jit_tpl_mov_r8_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

static void jit_emit_store_rax_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_store_rax_mem_start, wind_jit_tpl_store_rax_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

static void jit_emit_store_byte_1_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_store_byte_1_mem_start, wind_jit_tpl_store_byte_1_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 5, offset);
    }
}

static void jit_emit_mov_rax_imm64(JitBuilder *builder, uint64_t value) {
    jit_append(builder, wind_jit_tpl_mov_rax_imm64_start, wind_jit_tpl_mov_rax_imm64_end);
    if (!builder->overflow) {
        jit_patch_u64(builder, builder->length - 8, value);
    }
}

static void jit_emit_mov_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_mov_rax_imm32_start, wind_jit_tpl_mov_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_mov_rcx_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_mov_rcx_imm32_start, wind_jit_tpl_mov_rcx_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_mov_rcx_rdi(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rcx_rdi_start, wind_jit_tpl_mov_rcx_rdi_end);
}

static void jit_emit_lea_r8_rsp32(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_lea_r8_rsp32_start, wind_jit_tpl_lea_r8_rsp32_end);
}

static void jit_emit_mov_rax_rsp32(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rax_rsp32_start, wind_jit_tpl_mov_rax_rsp32_end);
}

static void jit_emit_call_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_call_rax_start, wind_jit_tpl_call_rax_end);
}

static void jit_emit_test_rax_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_test_rax_rax_start, wind_jit_tpl_test_rax_rax_end);
}

static void jit_emit_test_al_al(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_test_al_al_start, wind_jit_tpl_test_al_al_end);
}

static size_t jit_emit_jz(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jz_rel32_start, wind_jit_tpl_jz_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

static size_t jit_emit_jnz(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jnz_rel32_start, wind_jit_tpl_jnz_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

static size_t jit_emit_jae(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jae_rel32_start, wind_jit_tpl_jae_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

static size_t jit_emit_jmp(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jmp_rel32_start, wind_jit_tpl_jmp_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

static void jit_emit_add_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_add_rax_rcx_start, wind_jit_tpl_add_rax_rcx_end);
}

static void jit_emit_sub_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_sub_rax_rcx_start, wind_jit_tpl_sub_rax_rcx_end);
}

static void jit_emit_and_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_and_rax_rcx_start, wind_jit_tpl_and_rax_rcx_end);
}

static void jit_emit_not_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_not_rax_start, wind_jit_tpl_not_rax_end);
}

static void jit_emit_lgr_result(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_lgr_result_start, wind_jit_tpl_lgr_result_end);
}

static void jit_emit_cmp_rcx_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_cmp_rcx_imm8_start, wind_jit_tpl_cmp_rcx_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

static void jit_emit_shl_cl(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_shl_rax_cl_start, wind_jit_tpl_shl_rax_cl_end);
}

static void jit_emit_shr_cl(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_shr_rax_cl_start, wind_jit_tpl_shr_rax_cl_end);
}

static void jit_emit_shl_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_shl_rax_imm8_start, wind_jit_tpl_shl_rax_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

static void jit_emit_shr_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_shr_rax_imm8_start, wind_jit_tpl_shr_rax_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

static void jit_emit_xor_eax_eax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_xor_eax_eax_start, wind_jit_tpl_xor_eax_eax_end);
}

static void jit_emit_test_dl_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_test_dl_imm8_start, wind_jit_tpl_test_dl_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

static void jit_emit_mov_rax_rdx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rax_rdx_start, wind_jit_tpl_mov_rax_rdx_end);
}

static void jit_emit_cmp_rax_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_cmp_rax_mem_start, wind_jit_tpl_cmp_rax_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

static void jit_emit_test_byte_mem_imm8(JitBuilder *builder, uint32_t offset, uint8_t value) {
    jit_append(builder, wind_jit_tpl_test_byte_mem_imm8_start, wind_jit_tpl_test_byte_mem_imm8_end);
    if (!builder->overflow) {
        size_t end = builder->length;
        jit_patch_u32(builder, end - 5, offset);
        jit_patch_u8(builder, end - 1, value);
    }
}

static void jit_emit_mov_ecx_edx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_ecx_edx_start, wind_jit_tpl_mov_ecx_edx_end);
}

static void jit_emit_and_ecx_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_and_ecx_imm32_start, wind_jit_tpl_and_ecx_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_mov_rax_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rax_rax_rcx_start, wind_jit_tpl_mov_rax_rax_rcx_end);
}

static void jit_emit_store_rax_r8_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_store_rax_r8_rcx_start, wind_jit_tpl_store_rax_r8_rcx_end);
}

static void jit_emit_mov_r8d_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_mov_r8d_imm32_start, wind_jit_tpl_mov_r8d_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_mov_rcx_rdx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rcx_rdx_start, wind_jit_tpl_mov_rcx_rdx_end);
}

static void jit_emit_shr_rcx_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_shr_rcx_imm8_start, wind_jit_tpl_shr_rcx_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

static void jit_emit_cmp_r12_r13(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_cmp_r12_r13_start, wind_jit_tpl_cmp_r12_r13_end);
}

static void jit_emit_mov_rcx_imm64(JitBuilder *builder, uint64_t value) {
    jit_append(builder, wind_jit_tpl_mov_rcx_imm64_start, wind_jit_tpl_mov_rcx_imm64_end);
    if (!builder->overflow) {
        jit_patch_u64(builder, builder->length - 8, value);
    }
}

static void jit_emit_add_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_add_rax_imm32_start, wind_jit_tpl_add_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_sub_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_sub_rax_imm32_start, wind_jit_tpl_sub_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_and_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_and_rax_imm32_start, wind_jit_tpl_and_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_cmp_dword_mem_imm32(JitBuilder *builder, uint32_t offset, uint32_t value) {
    jit_append(builder, wind_jit_tpl_cmp_dword_mem_imm32_start, wind_jit_tpl_cmp_dword_mem_imm32_end);
    if (!builder->overflow) {
        size_t end = builder->length;
        jit_patch_u32(builder, end - 8, offset);
        jit_patch_u32(builder, end - 4, value);
    }
}

static void jit_emit_cmp_eax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_cmp_eax_imm32_start, wind_jit_tpl_cmp_eax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

static void jit_emit_mov_rcx_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rcx_rax_start, wind_jit_tpl_mov_rcx_rax_end);
}

static void jit_emit_jmp_rdx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jmp_rdx_start, wind_jit_tpl_jmp_rdx_end);
}

static void jit_emit_mov_r14_rdi_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_r14_rdi_mem_start, wind_jit_tpl_mov_r14_rdi_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

static void jit_emit_mov_r15_r14_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_r15_r14_mem_start, wind_jit_tpl_mov_r15_r14_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

static void jit_emit_cmp_byte_r15_rcx_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_cmp_byte_r15_rcx_imm8_start, wind_jit_tpl_cmp_byte_r15_rcx_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

static void jit_emit_mov_eax_r14_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_eax_r14_mem_start, wind_jit_tpl_mov_eax_r14_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

static void jit_emit_cmp_rax_r14_rcx8_off(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_cmp_rax_r14_rcx8_off_start, wind_jit_tpl_cmp_rax_r14_rcx8_off_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

static void jit_emit_mov_rdx_r14_rcx8_off(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rdx_r14_rcx8_off_start, wind_jit_tpl_mov_rdx_r14_rcx8_off_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

static void jit_emit_add_r12_2(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_add_r12_2_start, wind_jit_tpl_add_r12_2_end);
}

static void jit_emit_mov_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0xFFFFFFFFULL) {
        jit_emit_mov_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rax_imm64(builder, value);
    }
}

static void jit_emit_mov_rcx_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0xFFFFFFFFULL) {
        jit_emit_mov_rcx_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_imm64(builder, value);
    }
}

static void jit_emit_add_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        jit_emit_add_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_const(builder, value);
        jit_emit_add_rax_rcx(builder);
    }
}

static void jit_emit_sub_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        jit_emit_sub_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_const(builder, value);
        jit_emit_sub_rax_rcx(builder);
    }
}

static void jit_emit_and_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        jit_emit_and_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_const(builder, value);
        jit_emit_and_rax_rcx(builder);
    }
}

static void jit_emit_and_rax_mask(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL || value >= 0xFFFFFFFF80000000ULL) {
        jit_emit_and_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_imm64(builder, value);
        jit_emit_and_rax_rcx(builder);
    }
}

static void jit_emit_set_nip_imm(JitBuilder *builder, uint64_t value) {
    jit_emit_mov_rax_const(builder, value);
    jit_emit_store_rax_mem(builder, JIT_NIP_OFFSET);
}

static void jit_emit_call_helper(JitBuilder *builder, uint64_t address) {
    jit_emit_mov_rax_imm64(builder, address);
    jit_emit_call_rax(builder);
}

static bool jit_register_is_nip(uint8_t reg) {
    return reg == (uint8_t)NIP;
}

static void jit_add_chain_patch(JitBuilder *builder, size_t disp_offset, uint64_t target_pc) {
    if (builder->chain_patch_count < JIT_CHAIN_PATCH_CAPACITY) {
        builder->chain_patches[builder->chain_patch_count].disp_offset = disp_offset;
        builder->chain_patches[builder->chain_patch_count].target_pc = target_pc;
        builder->chain_patch_count++;
    } else {
        builder->overflow = true;
    }
}

typedef struct JitOperand {
    bool is_imm;
    uint8_t reg;
    uint32_t imm;
} JitOperand;

static const uint64_t jit_immediate_masks[6] = {
    0x1ULL, 0x3ULL, 0xFULL, 0xFFULL, 0xFFFFULL, 0xFFFFFFFFULL
};

static bool jit_decode_immediate(uint64_t instruction, uint64_t *value) {
    uint64_t immlen = INST_GET_IMMLEN(instruction);
    if (immlen > 5) {
        return false;
    }
    *value = INST_GET_IMM(instruction) & jit_immediate_masks[immlen];
    return true;
}

static bool jit_decode_scalar_operands(uint64_t instruction, JitOperand *left, JitOperand *right) {
    uint64_t tag = INST_GET_IMM_TAG(instruction);
    if (tag == 0) {
        left->is_imm = false;
        left->reg = (uint8_t)INST_GET_S1(instruction);
        right->is_imm = false;
        right->reg = (uint8_t)INST_GET_S2(instruction);
        return true;
    }
    uint64_t immediate = 0;
    if (!jit_decode_immediate(instruction, &immediate)) {
        return false;
    }
    if (tag == IMM_TAG_ALU_HAS_IMMEDIATE) {
        left->is_imm = true;
        left->imm = (uint32_t)immediate;
        right->is_imm = false;
        right->reg = (uint8_t)INST_GET_S2(instruction);
        return true;
    }
    if (tag == (IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2)) {
        left->is_imm = false;
        left->reg = (uint8_t)INST_GET_S1(instruction);
        right->is_imm = true;
        right->imm = (uint32_t)immediate;
        return true;
    }
    return false;
}

static bool jit_decode_jump(
    uint64_t instruction,
    uint64_t pc,
    bool *is_register,
    uint8_t *target_register,
    uint64_t *target_immediate
) {
    uint64_t tag = INST_GET_IMM_TAG(instruction);
    if (tag == IMM_TAG_JUMP_REGISTER) {
        *is_register = true;
        *target_register = (uint8_t)INST_GET_RD(instruction);
        return true;
    }
    if ((tag & ~IMM_TAG_JUMP_BACKWARD) != 0) {
        return false;
    }
    uint64_t offset = 0;
    if (!jit_decode_immediate(instruction, &offset)) {
        return false;
    }
    uint64_t next_nip = pc + 8ULL;
    *is_register = false;
    *target_immediate = (tag & IMM_TAG_JUMP_BACKWARD) != 0 ? next_nip - offset : next_nip + offset;
    return true;
}

static bool jit_operand_constant(const JitOperand *operand, uint64_t pc, uint64_t *value) {
    if (operand->is_imm) {
        *value = operand->imm;
        return true;
    }
    if (jit_register_is_nip(operand->reg)) {
        *value = pc + 8ULL;
        return true;
    }
    return false;
}

static void jit_emit_load_operand_rax(JitBuilder *builder, const JitOperand *operand, uint64_t pc) {
    uint64_t value = 0;
    if (jit_operand_constant(operand, pc, &value)) {
        jit_emit_mov_rax_const(builder, value);
    } else {
        jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(operand->reg));
    }
}

static void jit_emit_load_operand_rcx(JitBuilder *builder, const JitOperand *operand, uint64_t pc) {
    uint64_t value = 0;
    if (jit_operand_constant(operand, pc, &value)) {
        jit_emit_mov_rcx_const(builder, value);
    } else {
        jit_emit_mov_rcx_mem(builder, JIT_GUEST_REG_OFFSET(operand->reg));
    }
}

static bool jit_translate_scalar(
    JitBuilder *builder,
    uint64_t instruction,
    uint64_t pc,
    bool *terminated
) {
    uint64_t op = INST_GET_OP(instruction);
    JitOperand left;
    JitOperand right;
    if (!jit_decode_scalar_operands(instruction, &left, &right)) {
        return false;
    }
    uint8_t rd = (uint8_t)INST_GET_RD(instruction);
    bool writes_nip = jit_register_is_nip(rd);
    uint64_t left_value = 0;
    uint64_t right_value = 0;
    bool left_const = jit_operand_constant(&left, pc, &left_value);
    bool right_const = jit_operand_constant(&right, pc, &right_value);
    bool same_register = !left_const && !right_const && left.reg == right.reg;

    switch (op) {
        case SADD_S:
        case SSUB_S:
        case NANDT_S:
        case LGR_S: {
            jit_emit_inc_count(builder);
            if (left_const && right_const) {
                uint64_t result = 0;
                if (op == SADD_S) {
                    result = left_value + right_value;
                } else if (op == SSUB_S) {
                    result = left_value - right_value;
                } else if (op == NANDT_S) {
                    result = ~(left_value & right_value);
                } else {
                    result = left_value > right_value ? 1ULL : 0ULL;
                }
                jit_emit_mov_rax_const(builder, result);
            } else if (op == SADD_S) {
                if (left_const) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(right.reg));
                    jit_emit_add_rax_const(builder, left_value);
                } else if (right_const) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                    jit_emit_add_rax_const(builder, right_value);
                } else {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                    jit_emit_mov_rcx_mem(builder, JIT_GUEST_REG_OFFSET(right.reg));
                    jit_emit_add_rax_rcx(builder);
                }
            } else if (op == SSUB_S) {
                if (left_const) {
                    jit_emit_mov_rax_const(builder, left_value);
                    jit_emit_mov_rcx_mem(builder, JIT_GUEST_REG_OFFSET(right.reg));
                    jit_emit_sub_rax_rcx(builder);
                } else if (right_const) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                    jit_emit_sub_rax_const(builder, right_value);
                } else if (same_register) {
                    jit_emit_xor_eax_eax(builder);
                } else {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                    jit_emit_mov_rcx_mem(builder, JIT_GUEST_REG_OFFSET(right.reg));
                    jit_emit_sub_rax_rcx(builder);
                }
            } else if (op == NANDT_S) {
                if (left_const) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(right.reg));
                    jit_emit_and_rax_const(builder, left_value);
                } else if (right_const) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                    jit_emit_and_rax_const(builder, right_value);
                } else if (same_register) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                } else {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                    jit_emit_mov_rcx_mem(builder, JIT_GUEST_REG_OFFSET(right.reg));
                    jit_emit_and_rax_rcx(builder);
                }
                jit_emit_not_rax(builder);
            } else {
                jit_emit_load_operand_rax(builder, &left, pc);
                jit_emit_load_operand_rcx(builder, &right, pc);
                jit_emit_lgr_result(builder);
            }
            jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd));
            if (writes_nip) {
                *terminated = true;
            }
            return true;
        }
        case LSFT_S:
        case LRSFT_S: {
            if (right.is_imm) {
                return false;
            }
            jit_emit_inc_count(builder);
            if (left_const && right_const) {
                uint64_t result = 0;
                if (left_value < 64ULL) {
                    result = op == LSFT_S
                        ? (right_value << (unsigned int)left_value)
                        : (right_value >> (unsigned int)left_value);
                }
                jit_emit_mov_rax_const(builder, result);
            } else if (left_const) {
                if (left_value >= 64ULL) {
                    jit_emit_xor_eax_eax(builder);
                } else if (left_value == 0ULL && !right.is_imm && right.reg == rd) {
                    return true;
                } else {
                    jit_emit_load_operand_rax(builder, &right, pc);
                    if (left_value != 0ULL) {
                        if (op == LSFT_S) {
                            jit_emit_shl_imm8(builder, (uint8_t)left_value);
                        } else {
                            jit_emit_shr_imm8(builder, (uint8_t)left_value);
                        }
                    }
                }
            } else {
                jit_emit_mov_rcx_mem(builder, JIT_GUEST_REG_OFFSET(left.reg));
                jit_emit_load_operand_rax(builder, &right, pc);
                jit_emit_cmp_rcx_imm8(builder, 64);
                size_t zero_jump = jit_emit_jae(builder);
                if (op == LSFT_S) {
                    jit_emit_shl_cl(builder);
                } else {
                    jit_emit_shr_cl(builder);
                }
                size_t done_jump = jit_emit_jmp(builder);
                size_t zero_offset = builder->length;
                jit_patch_rel32(builder, zero_jump, zero_offset);
                jit_emit_xor_eax_eax(builder);
                size_t done_offset = builder->length;
                jit_patch_rel32(builder, done_jump, done_offset);
            }
            jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd));
            if (writes_nip) {
                *terminated = true;
            }
            return true;
        }
        default:
            return false;
    }
}

static void jit_emit_data_fast_checks(
    JitBuilder *builder,
    uint8_t required_permission,
    size_t *slow_jumps,
    size_t *slow_jump_count
) {
    size_t count = 0;
    jit_emit_test_dl_imm8(builder, 7);
    slow_jumps[count++] = jit_emit_jnz(builder);
    jit_emit_mov_rax_rdx(builder);
    jit_emit_shr_imm8(builder, (uint8_t)MMU_PAGE_SHIFT);
    jit_emit_cmp_rax_mem(builder, JIT_DATA_PAGE_KEY_OFFSET);
    slow_jumps[count++] = jit_emit_jnz(builder);
    jit_emit_test_byte_mem_imm8(builder, JIT_DATA_PAGE_ALLOW_OFFSET, required_permission);
    slow_jumps[count++] = jit_emit_jz(builder);
    jit_emit_test_byte_mem_imm8(builder, JIT_CSR_STATUS_OFFSET, (uint8_t)CPU_STATUS_MODE);
    slow_jumps[count++] = jit_emit_jz(builder);
    *slow_jump_count = count;
}

static void jit_emit_state_unchanged(JitBuilder *builder) {
    jit_emit_cmp_dword_mem_imm32(builder, JIT_MMU_REGION_VERSION_OFFSET, builder->region_version);
    size_t version_jump = jit_emit_jnz(builder);
    jit_add_exit_patch(builder, version_jump);
    jit_emit_mov_eax_r14_mem(builder, JIT_GENERATION_OFFSET);
    jit_emit_cmp_eax_imm32(builder, (uint32_t)builder->generation);
    size_t generation_jump = jit_emit_jnz(builder);
    jit_add_exit_patch(builder, generation_jump);
}

static bool jit_translate_load(
    JitBuilder *builder,
    uint64_t instruction,
    uint64_t pc,
    bool *terminated
) {
    uint8_t s1 = (uint8_t)INST_GET_S1(instruction);
    uint8_t rd = (uint8_t)INST_GET_RD(instruction);
    bool writes_nip = jit_register_is_nip(rd);
    jit_emit_inc_count(builder);
    jit_emit_mov_rdx_mem(builder, JIT_GUEST_REG_OFFSET(s1));

    size_t slow_jumps[8];
    size_t slow_jump_count = 0;
    jit_emit_data_fast_checks(
        builder, (uint8_t)MMU_PERM_READ, slow_jumps, &slow_jump_count
    );
    jit_emit_mov_ecx_edx(builder);
    jit_emit_and_ecx_imm32(builder, (uint32_t)MMU_PAGE_MASK);
    jit_emit_mov_rax_mem(builder, JIT_DATA_PAGE_HOST_OFFSET);
    jit_emit_mov_rax_rax_rcx(builder);
    jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd));
    size_t fast_done_jump = jit_emit_jmp(builder);

    size_t slow_offset = builder->length;
    for (size_t index = 0; index < slow_jump_count; index++) {
        jit_patch_rel32(builder, slow_jumps[index], slow_offset);
    }
    jit_emit_set_nip_imm(builder, pc + 8ULL);
    jit_emit_mov_rcx_rdi(builder);
    jit_emit_lea_r8_rsp32(builder);
    jit_emit_call_helper(builder, (uint64_t)(uintptr_t)&cpu_guest_read_u64);
    jit_emit_test_al_al(builder);
    size_t failure_jump = jit_emit_jz(builder);
    jit_add_exit_patch(builder, failure_jump);
    jit_emit_mov_rax_rsp32(builder);
    jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd));
    jit_emit_state_unchanged(builder);
    jit_patch_rel32(builder, fast_done_jump, builder->length);
    if (writes_nip) {
        size_t exit_jump = jit_emit_jmp(builder);
        jit_add_exit_patch(builder, exit_jump);
        *terminated = true;
    }
    return true;
}

static bool jit_translate_store(JitBuilder *builder, uint64_t instruction, uint64_t pc) {
    uint8_t rd = (uint8_t)INST_GET_RD(instruction);
    uint8_t s1 = (uint8_t)INST_GET_S1(instruction);
    jit_emit_inc_count(builder);
    jit_emit_mov_rdx_mem(builder, JIT_GUEST_REG_OFFSET(rd));

    size_t slow_jumps[8];
    size_t slow_jump_count = 0;
    jit_emit_data_fast_checks(
        builder, (uint8_t)MMU_PERM_WRITE, slow_jumps, &slow_jump_count
    );
    jit_emit_mov_ecx_edx(builder);
    jit_emit_and_ecx_imm32(builder, (uint32_t)MMU_PAGE_MASK);
    jit_emit_mov_r8_mem(builder, JIT_DATA_PAGE_HOST_OFFSET);
    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(s1));
    jit_emit_store_rax_r8_rcx(builder);
    jit_emit_mov_rcx_rdx(builder);
    jit_emit_shr_rcx_imm8(builder, (uint8_t)MMU_PAGE_SHIFT);
    jit_emit_cmp_byte_r15_rcx_imm8(builder, 0U);
    size_t notify_jump = jit_emit_jnz(builder);
    size_t fast_done_jump = jit_emit_jmp(builder);

    size_t notify_offset = builder->length;
    jit_patch_rel32(builder, notify_jump, notify_offset);
    jit_emit_mov_rcx_rdi(builder);
    jit_emit_mov_r8d_imm32(builder, 8U);
    jit_emit_call_helper(builder, (uint64_t)(uintptr_t)&wind_jit_notify_write);
    jit_emit_set_nip_imm(builder, pc + 8ULL);
    size_t notify_exit = jit_emit_jmp(builder);
    jit_add_exit_patch(builder, notify_exit);

    size_t slow_offset = builder->length;
    for (size_t index = 0; index < slow_jump_count; index++) {
        jit_patch_rel32(builder, slow_jumps[index], slow_offset);
    }
    jit_emit_set_nip_imm(builder, pc + 8ULL);
    jit_emit_mov_rcx_rdi(builder);
    jit_emit_mov_r8_mem(builder, JIT_GUEST_REG_OFFSET(s1));
    jit_emit_call_helper(builder, (uint64_t)(uintptr_t)&cpu_guest_write_u64);
    jit_emit_test_al_al(builder);
    size_t failure_jump = jit_emit_jz(builder);
    jit_add_exit_patch(builder, failure_jump);
    jit_emit_state_unchanged(builder);
    jit_patch_rel32(builder, fast_done_jump, builder->length);
    return true;
}

typedef struct JitExitTarget {
    bool is_register;
    uint8_t reg;
    uint64_t immediate;
} JitExitTarget;

static JitExitTarget jit_make_exit_target(
    bool is_register,
    uint8_t reg,
    uint64_t immediate,
    uint64_t pc
) {
    JitExitTarget target;
    if (is_register && jit_register_is_nip(reg)) {
        target.is_register = false;
        target.reg = 0;
        target.immediate = pc + 8ULL;
        return target;
    }
    target.is_register = is_register;
    target.reg = reg;
    target.immediate = immediate;
    return target;
}

static void jit_emit_chain_exit(JitBuilder *builder, const JitExitTarget *target) {
    if (!target->is_register) {
        jit_emit_cmp_r12_r13(builder);
        size_t exceeded_jump = jit_emit_jae(builder);
        size_t chain_disp = jit_emit_jmp(builder);
        size_t slow_offset = builder->length;
        jit_patch_rel32(builder, exceeded_jump, slow_offset);
        jit_patch_rel32(builder, chain_disp, slow_offset);
        jit_add_chain_patch(builder, chain_disp, target->immediate);
        jit_emit_set_nip_imm(builder, target->immediate);
        size_t exit_jump = jit_emit_jmp(builder);
        jit_add_exit_patch(builder, exit_jump);
        return;
    }
    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(target->reg));
    jit_emit_cmp_r12_r13(builder);
    size_t exceeded_jump = jit_emit_jae(builder);
    jit_emit_mov_rcx_rax(builder);
    jit_emit_shr_rcx_imm8(builder, 3U);
    jit_emit_and_ecx_imm32(builder, JIT_CHAIN_MASK);
    jit_emit_cmp_rax_r14_rcx8_off(builder, JIT_CHAIN_PC_OFFSET);
    size_t miss_jump = jit_emit_jnz(builder);
    jit_emit_mov_rdx_r14_rcx8_off(builder, JIT_CHAIN_BODY_OFFSET);
    jit_emit_jmp_rdx(builder);
    size_t slow_offset = builder->length;
    jit_patch_rel32(builder, exceeded_jump, slow_offset);
    jit_patch_rel32(builder, miss_jump, slow_offset);
    jit_emit_store_rax_mem(builder, JIT_NIP_OFFSET);
    size_t exit_jump = jit_emit_jmp(builder);
    jit_add_exit_patch(builder, exit_jump);
}

static bool jit_translate_conditional_jump(
    JitBuilder *builder,
    uint64_t instruction,
    uint64_t pc,
    bool jump_if_zero,
    bool *terminated
) {
    uint8_t s1 = (uint8_t)INST_GET_S1(instruction);
    bool target_is_register = false;
    uint8_t target_register = 0;
    uint64_t target_immediate = 0;
    if (!jit_decode_jump(instruction, pc, &target_is_register, &target_register, &target_immediate)) {
        return false;
    }
    JitExitTarget taken = jit_make_exit_target(target_is_register, target_register, target_immediate, pc);
    JitExitTarget fallthrough = jit_make_exit_target(false, 0, pc + 8ULL, pc);
    *terminated = true;
    if (jit_register_is_nip(s1)) {
        jit_emit_inc_count(builder);
        JitExitTarget chosen = jump_if_zero ? fallthrough : taken;
        jit_emit_chain_exit(builder, &chosen);
        return true;
    }
    jit_emit_inc_count(builder);
    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(s1));
    jit_emit_test_rax_rax(builder);
    size_t conditional_jump = jump_if_zero ? jit_emit_jz(builder) : jit_emit_jnz(builder);
    jit_emit_chain_exit(builder, &fallthrough);
    size_t taken_offset = builder->length;
    jit_patch_rel32(builder, conditional_jump, taken_offset);
    jit_emit_chain_exit(builder, &taken);
    return true;
}

static bool jit_translate_instruction(
    JitBuilder *builder,
    uint64_t instruction,
    uint64_t pc,
    bool *terminated
) {
    if (GENERAL_GET_KIND(instruction) != NORMAL) {
        return false;
    }
    uint64_t alu = INST_GET_ALU(instruction);
    uint64_t op = INST_GET_OP(instruction);
    if (alu == BASE) {
        switch (op) {
            case HALT:
                jit_emit_inc_count(builder);
                jit_emit_set_nip_imm(builder, pc + 8ULL);
                jit_emit_store_byte_1_mem(builder, JIT_IS_HALT_OFFSET);
                *terminated = true;
                return true;
            case LOAD:
                return jit_translate_load(builder, instruction, pc, terminated);
            case STR:
                return jit_translate_store(builder, instruction, pc);
            case COPY: {
                uint8_t s1 = (uint8_t)INST_GET_S1(instruction);
                uint8_t rd = (uint8_t)INST_GET_RD(instruction);
                jit_emit_inc_count(builder);
                if (jit_register_is_nip(rd)) {
                    if (jit_register_is_nip(s1)) {
                        jit_emit_set_nip_imm(builder, pc + 8ULL);
                    } else {
                        jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(s1));
                        jit_emit_store_rax_mem(builder, JIT_NIP_OFFSET);
                    }
                    *terminated = true;
                    return true;
                }
                if (jit_register_is_nip(s1)) {
                    jit_emit_mov_rax_const(builder, pc + 8ULL);
                    jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd));
                } else if (s1 != rd) {
                    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(s1));
                    jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd));
                }
                return true;
            }
            case JMP: {
                bool target_is_register = false;
                uint8_t target_register = 0;
                uint64_t target_immediate = 0;
                if (!jit_decode_jump(instruction, pc, &target_is_register, &target_register, &target_immediate)) {
                    return false;
                }
                JitExitTarget target = jit_make_exit_target(
                    target_is_register, target_register, target_immediate, pc
                );
                jit_emit_inc_count(builder);
                jit_emit_chain_exit(builder, &target);
                *terminated = true;
                return true;
            }
            case JZ:
                return jit_translate_conditional_jump(builder, instruction, pc, true, terminated);
            case JNZ:
                return jit_translate_conditional_jump(builder, instruction, pc, false, terminated);
            default:
                return false;
        }
    }
    if (alu == SCALAR) {
        if (op > LRSFT_S) {
            return false;
        }
        return jit_translate_scalar(builder, instruction, pc, terminated);
    }
    return false;
}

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

static void jit_try_translate_shift_pair(
    CPU_t *cpu,
    JitBuilder *builder,
    uint64_t first_instruction,
    uint64_t pc,
    uint64_t start_page,
    uint32_t instruction_count,
    bool *handled
) {
    *handled = false;
    if (instruction_count + 1U >= JIT_MAX_BLOCK_INSTRUCTIONS) {
        return;
    }
    if (GENERAL_GET_KIND(first_instruction) != NORMAL || INST_GET_ALU(first_instruction) != SCALAR) {
        return;
    }
    uint64_t op1 = INST_GET_OP(first_instruction);
    if (op1 != LSFT_S && op1 != LRSFT_S) {
        return;
    }
    JitOperand left1;
    JitOperand right1;
    if (!jit_decode_scalar_operands(first_instruction, &left1, &right1)) {
        return;
    }
    if (!left1.is_imm || right1.is_imm || jit_register_is_nip(right1.reg)) {
        return;
    }
    uint8_t rd1 = (uint8_t)INST_GET_RD(first_instruction);
    if (jit_register_is_nip(rd1)) {
        return;
    }
    uint64_t next_pc = pc + 8ULL;
    if ((next_pc >> MMU_PAGE_SHIFT) != start_page) {
        return;
    }
    uint64_t second_instruction = 0;
    if (!cpu_guest_probe_fetch(cpu, next_pc, &second_instruction)) {
        return;
    }
    if (GENERAL_GET_KIND(second_instruction) != NORMAL || INST_GET_ALU(second_instruction) != SCALAR) {
        return;
    }
    uint64_t op2 = INST_GET_OP(second_instruction);
    if ((op2 != LSFT_S && op2 != LRSFT_S) || op2 == op1) {
        return;
    }
    JitOperand left2;
    JitOperand right2;
    if (!jit_decode_scalar_operands(second_instruction, &left2, &right2)) {
        return;
    }
    if (!left2.is_imm || right2.is_imm || left2.imm != left1.imm || right2.reg != rd1) {
        return;
    }
    uint8_t rd2 = (uint8_t)INST_GET_RD(second_instruction);
    if (jit_register_is_nip(rd2) || rd2 != rd1) {
        return;
    }
    uint64_t shift = left1.imm;
    jit_emit_add_r12_2(builder);
    jit_emit_mov_rax_mem(builder, JIT_GUEST_REG_OFFSET(right1.reg));
    if (shift >= 64ULL) {
        jit_emit_xor_eax_eax(builder);
    } else if (shift != 0ULL) {
        uint64_t mask = op1 == LRSFT_S
            ? (UINT64_MAX << (unsigned int)shift)
            : ((1ULL << (64U - (unsigned int)shift)) - 1ULL);
        if (mask != UINT64_MAX) {
            jit_emit_and_rax_mask(builder, mask);
        }
    }
    jit_emit_store_rax_mem(builder, JIT_GUEST_REG_OFFSET(rd2));
    *handled = true;
}

JIT_NOINLINE JitBlock *jit_translate_block(CPU_t *cpu, WindJitState *jit, uint64_t start_pc) {
    if (JIT_BLOCK_BUFFER_SIZE + 64U > jit->code_capacity - jit->code_used) {
        jit_flush(jit);
    }
    JitBuilder builder;
    memset(&builder, 0, sizeof(builder));
    builder.data = jit->scratch;
    builder.capacity = sizeof(jit->scratch);
    builder.region_version = jit->region_version;
    builder.generation = jit->generation;
    jit_append(&builder, wind_jit_tpl_prologue_start, wind_jit_tpl_prologue_end);
    jit_emit_mov_r14_rdi_mem(&builder, JIT_JIT_STATE_OFFSET);
    jit_emit_mov_r15_r14_mem(&builder, JIT_CODE_PAGES_OFFSET);
    builder.body_offset = builder.length;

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
        JitExitTarget fallthrough = jit_make_exit_target(false, 0, pc, pc);
        jit_emit_chain_exit(&builder, &fallthrough);
    }
    size_t exit_offset = builder.length;
    jit_append(&builder, wind_jit_tpl_epilogue_start, wind_jit_tpl_epilogue_end);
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

static void wind_jit_notify_write(CPU_t *cpu, uint64_t address, uint64_t length) {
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
