#include "./wind_jit_emit.h"

#include <string.h>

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
void jit_append(JitBuilder *builder, const uint8_t *start, const uint8_t *end) {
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

void jit_patch_rel32(JitBuilder *builder, size_t patch_offset, size_t target_offset) {
    if (!builder->overflow) {
        int64_t delta = (int64_t)target_offset - (int64_t)(patch_offset + 4);
        jit_patch_u32(builder, patch_offset, (uint32_t)(int32_t)delta);
    }
}

void jit_add_exit_patch(JitBuilder *builder, size_t patch_offset) {
    if (builder->exit_patch_count < JIT_EXIT_PATCH_CAPACITY) {
        builder->exit_patches[builder->exit_patch_count++] = patch_offset;
    } else {
        builder->overflow = true;
    }
}

void jit_emit_inc_count(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_inc_r12_start, wind_jit_tpl_inc_r12_end);
}

void jit_emit_mov_rax_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rax_mem_start, wind_jit_tpl_mov_rax_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

void jit_emit_mov_rcx_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rcx_mem_start, wind_jit_tpl_mov_rcx_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

void jit_emit_mov_rdx_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rdx_mem_start, wind_jit_tpl_mov_rdx_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

void jit_emit_mov_r8_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_r8_mem_start, wind_jit_tpl_mov_r8_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

void jit_emit_store_rax_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_store_rax_mem_start, wind_jit_tpl_store_rax_mem_end);
    jit_patch_u32(builder, builder->length - 4, offset);
}

void jit_emit_store_byte_1_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_store_byte_1_mem_start, wind_jit_tpl_store_byte_1_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 5, offset);
    }
}

void jit_emit_mov_rax_imm64(JitBuilder *builder, uint64_t value) {
    jit_append(builder, wind_jit_tpl_mov_rax_imm64_start, wind_jit_tpl_mov_rax_imm64_end);
    if (!builder->overflow) {
        jit_patch_u64(builder, builder->length - 8, value);
    }
}

void jit_emit_mov_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_mov_rax_imm32_start, wind_jit_tpl_mov_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_mov_rcx_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_mov_rcx_imm32_start, wind_jit_tpl_mov_rcx_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_mov_rcx_rdi(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rcx_rdi_start, wind_jit_tpl_mov_rcx_rdi_end);
}

void jit_emit_lea_r8_rsp32(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_lea_r8_rsp32_start, wind_jit_tpl_lea_r8_rsp32_end);
}

void jit_emit_mov_rax_rsp32(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rax_rsp32_start, wind_jit_tpl_mov_rax_rsp32_end);
}

void jit_emit_call_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_call_rax_start, wind_jit_tpl_call_rax_end);
}

void jit_emit_test_rax_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_test_rax_rax_start, wind_jit_tpl_test_rax_rax_end);
}

void jit_emit_test_al_al(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_test_al_al_start, wind_jit_tpl_test_al_al_end);
}

size_t jit_emit_jz(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jz_rel32_start, wind_jit_tpl_jz_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

size_t jit_emit_jnz(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jnz_rel32_start, wind_jit_tpl_jnz_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

size_t jit_emit_jae(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jae_rel32_start, wind_jit_tpl_jae_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

size_t jit_emit_jmp(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jmp_rel32_start, wind_jit_tpl_jmp_rel32_end);
    return builder->overflow ? 0 : builder->length - 4;
}

void jit_emit_add_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_add_rax_rcx_start, wind_jit_tpl_add_rax_rcx_end);
}

void jit_emit_sub_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_sub_rax_rcx_start, wind_jit_tpl_sub_rax_rcx_end);
}

void jit_emit_and_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_and_rax_rcx_start, wind_jit_tpl_and_rax_rcx_end);
}

void jit_emit_not_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_not_rax_start, wind_jit_tpl_not_rax_end);
}

void jit_emit_lgr_result(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_lgr_result_start, wind_jit_tpl_lgr_result_end);
}

void jit_emit_cmp_rcx_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_cmp_rcx_imm8_start, wind_jit_tpl_cmp_rcx_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

void jit_emit_shl_cl(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_shl_rax_cl_start, wind_jit_tpl_shl_rax_cl_end);
}

void jit_emit_shr_cl(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_shr_rax_cl_start, wind_jit_tpl_shr_rax_cl_end);
}

void jit_emit_shl_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_shl_rax_imm8_start, wind_jit_tpl_shl_rax_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

void jit_emit_shr_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_shr_rax_imm8_start, wind_jit_tpl_shr_rax_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

void jit_emit_xor_eax_eax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_xor_eax_eax_start, wind_jit_tpl_xor_eax_eax_end);
}

void jit_emit_test_dl_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_test_dl_imm8_start, wind_jit_tpl_test_dl_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

void jit_emit_mov_rax_rdx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rax_rdx_start, wind_jit_tpl_mov_rax_rdx_end);
}

void jit_emit_cmp_rax_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_cmp_rax_mem_start, wind_jit_tpl_cmp_rax_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

void jit_emit_test_byte_mem_imm8(JitBuilder *builder, uint32_t offset, uint8_t value) {
    jit_append(builder, wind_jit_tpl_test_byte_mem_imm8_start, wind_jit_tpl_test_byte_mem_imm8_end);
    if (!builder->overflow) {
        size_t end = builder->length;
        jit_patch_u32(builder, end - 5, offset);
        jit_patch_u8(builder, end - 1, value);
    }
}

void jit_emit_mov_ecx_edx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_ecx_edx_start, wind_jit_tpl_mov_ecx_edx_end);
}

void jit_emit_and_ecx_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_and_ecx_imm32_start, wind_jit_tpl_and_ecx_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_mov_rax_rax_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rax_rax_rcx_start, wind_jit_tpl_mov_rax_rax_rcx_end);
}

void jit_emit_store_rax_r8_rcx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_store_rax_r8_rcx_start, wind_jit_tpl_store_rax_r8_rcx_end);
}

void jit_emit_mov_r8d_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_mov_r8d_imm32_start, wind_jit_tpl_mov_r8d_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_mov_rcx_rdx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rcx_rdx_start, wind_jit_tpl_mov_rcx_rdx_end);
}

void jit_emit_shr_rcx_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_shr_rcx_imm8_start, wind_jit_tpl_shr_rcx_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

void jit_emit_cmp_r12_r13(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_cmp_r12_r13_start, wind_jit_tpl_cmp_r12_r13_end);
}

void jit_emit_mov_rcx_imm64(JitBuilder *builder, uint64_t value) {
    jit_append(builder, wind_jit_tpl_mov_rcx_imm64_start, wind_jit_tpl_mov_rcx_imm64_end);
    if (!builder->overflow) {
        jit_patch_u64(builder, builder->length - 8, value);
    }
}

void jit_emit_add_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_add_rax_imm32_start, wind_jit_tpl_add_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_sub_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_sub_rax_imm32_start, wind_jit_tpl_sub_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_and_rax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_and_rax_imm32_start, wind_jit_tpl_and_rax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_cmp_dword_mem_imm32(JitBuilder *builder, uint32_t offset, uint32_t value) {
    jit_append(builder, wind_jit_tpl_cmp_dword_mem_imm32_start, wind_jit_tpl_cmp_dword_mem_imm32_end);
    if (!builder->overflow) {
        size_t end = builder->length;
        jit_patch_u32(builder, end - 8, offset);
        jit_patch_u32(builder, end - 4, value);
    }
}

void jit_emit_cmp_eax_imm32(JitBuilder *builder, uint32_t value) {
    jit_append(builder, wind_jit_tpl_cmp_eax_imm32_start, wind_jit_tpl_cmp_eax_imm32_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, value);
    }
}

void jit_emit_mov_rcx_rax(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_mov_rcx_rax_start, wind_jit_tpl_mov_rcx_rax_end);
}

void jit_emit_jmp_rdx(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_jmp_rdx_start, wind_jit_tpl_jmp_rdx_end);
}

void jit_emit_mov_r14_rdi_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_r14_rdi_mem_start, wind_jit_tpl_mov_r14_rdi_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

void jit_emit_mov_r15_r14_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_r15_r14_mem_start, wind_jit_tpl_mov_r15_r14_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

void jit_emit_cmp_byte_r15_rcx_imm8(JitBuilder *builder, uint8_t value) {
    jit_append(builder, wind_jit_tpl_cmp_byte_r15_rcx_imm8_start, wind_jit_tpl_cmp_byte_r15_rcx_imm8_end);
    if (!builder->overflow) {
        jit_patch_u8(builder, builder->length - 1, value);
    }
}

void jit_emit_mov_eax_r14_mem(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_eax_r14_mem_start, wind_jit_tpl_mov_eax_r14_mem_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

void jit_emit_cmp_rax_r14_rcx8_off(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_cmp_rax_r14_rcx8_off_start, wind_jit_tpl_cmp_rax_r14_rcx8_off_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

void jit_emit_mov_rdx_r14_rcx8_off(JitBuilder *builder, uint32_t offset) {
    jit_append(builder, wind_jit_tpl_mov_rdx_r14_rcx8_off_start, wind_jit_tpl_mov_rdx_r14_rcx8_off_end);
    if (!builder->overflow) {
        jit_patch_u32(builder, builder->length - 4, offset);
    }
}

void jit_emit_add_r12_2(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_add_r12_2_start, wind_jit_tpl_add_r12_2_end);
}

void jit_emit_mov_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0xFFFFFFFFULL) {
        jit_emit_mov_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rax_imm64(builder, value);
    }
}

void jit_emit_mov_rcx_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0xFFFFFFFFULL) {
        jit_emit_mov_rcx_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_imm64(builder, value);
    }
}

void jit_emit_add_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        jit_emit_add_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_const(builder, value);
        jit_emit_add_rax_rcx(builder);
    }
}

void jit_emit_sub_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        jit_emit_sub_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_const(builder, value);
        jit_emit_sub_rax_rcx(builder);
    }
}

void jit_emit_and_rax_const(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL) {
        jit_emit_and_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_const(builder, value);
        jit_emit_and_rax_rcx(builder);
    }
}

void jit_emit_and_rax_mask(JitBuilder *builder, uint64_t value) {
    if (value <= 0x7FFFFFFFULL || value >= 0xFFFFFFFF80000000ULL) {
        jit_emit_and_rax_imm32(builder, (uint32_t)value);
    } else {
        jit_emit_mov_rcx_imm64(builder, value);
        jit_emit_and_rax_rcx(builder);
    }
}

void jit_emit_set_nip_imm(JitBuilder *builder, uint64_t value) {
    jit_emit_mov_rax_const(builder, value);
    jit_emit_store_rax_mem(builder, JIT_NIP_OFFSET);
}

void jit_emit_call_helper(JitBuilder *builder, uint64_t address) {
    jit_emit_mov_rax_imm64(builder, address);
    jit_emit_call_rax(builder);
}

void jit_add_chain_patch(JitBuilder *builder, size_t disp_offset, uint64_t target_pc) {
    if (builder->chain_patch_count < JIT_CHAIN_PATCH_CAPACITY) {
        builder->chain_patches[builder->chain_patch_count].disp_offset = disp_offset;
        builder->chain_patches[builder->chain_patch_count].target_pc = target_pc;
        builder->chain_patch_count++;
    } else {
        builder->overflow = true;
    }
}


void jit_builder_init(
    JitBuilder *builder,
    uint8_t *data,
    size_t capacity,
    uint32_t region_version,
    uint64_t generation
) {
    memset(builder, 0, sizeof(*builder));
    builder->data = data;
    builder->capacity = capacity;
    builder->region_version = region_version;
    builder->generation = generation;
}

void jit_emit_block_prologue(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_prologue_start, wind_jit_tpl_prologue_end);
    jit_emit_mov_r14_rdi_mem(builder, JIT_JIT_STATE_OFFSET);
    jit_emit_mov_r15_r14_mem(builder, JIT_CODE_PAGES_OFFSET);
    builder->body_offset = builder->length;
}

void jit_emit_block_epilogue(JitBuilder *builder) {
    jit_append(builder, wind_jit_tpl_epilogue_start, wind_jit_tpl_epilogue_end);
}
