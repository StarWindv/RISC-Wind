#ifndef WIND_JIT_EMIT_H
#define WIND_JIT_EMIT_H

#include "./wind_jit_internal.h"

void jit_builder_init(
    JitBuilder *builder,
    uint8_t *data,
    size_t capacity,
    uint32_t region_version,
    uint64_t generation
);
void jit_append(JitBuilder *builder, const uint8_t *start, const uint8_t *end);
void jit_patch_rel32(JitBuilder *builder, size_t patch_offset, size_t target_offset);
void jit_add_exit_patch(JitBuilder *builder, size_t patch_offset);
void jit_add_chain_patch(JitBuilder *builder, size_t disp_offset, uint64_t target_pc);
void jit_emit_block_prologue(JitBuilder *builder);
void jit_emit_block_epilogue(JitBuilder *builder);

void jit_emit_inc_count(JitBuilder *builder);
void jit_emit_mov_rax_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_mov_rcx_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_mov_rdx_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_mov_r8_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_store_rax_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_store_byte_1_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_mov_rax_imm64(JitBuilder *builder, uint64_t value);
void jit_emit_mov_rax_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_mov_rcx_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_mov_rcx_rdi(JitBuilder *builder);
void jit_emit_lea_r8_rsp32(JitBuilder *builder);
void jit_emit_mov_rax_rsp32(JitBuilder *builder);
void jit_emit_call_rax(JitBuilder *builder);
void jit_emit_test_rax_rax(JitBuilder *builder);
void jit_emit_test_al_al(JitBuilder *builder);
size_t jit_emit_jz(JitBuilder *builder);
size_t jit_emit_jnz(JitBuilder *builder);
size_t jit_emit_jae(JitBuilder *builder);
size_t jit_emit_jmp(JitBuilder *builder);
void jit_emit_add_rax_rcx(JitBuilder *builder);
void jit_emit_sub_rax_rcx(JitBuilder *builder);
void jit_emit_and_rax_rcx(JitBuilder *builder);
void jit_emit_not_rax(JitBuilder *builder);
void jit_emit_lgr_result(JitBuilder *builder);
void jit_emit_cmp_rcx_imm8(JitBuilder *builder, uint8_t value);
void jit_emit_shl_cl(JitBuilder *builder);
void jit_emit_shr_cl(JitBuilder *builder);
void jit_emit_shl_imm8(JitBuilder *builder, uint8_t value);
void jit_emit_shr_imm8(JitBuilder *builder, uint8_t value);
void jit_emit_xor_eax_eax(JitBuilder *builder);
void jit_emit_test_dl_imm8(JitBuilder *builder, uint8_t value);
void jit_emit_mov_rax_rdx(JitBuilder *builder);
void jit_emit_cmp_rax_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_test_byte_mem_imm8(JitBuilder *builder, uint32_t offset, uint8_t value);
void jit_emit_mov_ecx_edx(JitBuilder *builder);
void jit_emit_and_ecx_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_mov_rax_rax_rcx(JitBuilder *builder);
void jit_emit_store_rax_r8_rcx(JitBuilder *builder);
void jit_emit_mov_r8d_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_mov_rcx_rdx(JitBuilder *builder);
void jit_emit_shr_rcx_imm8(JitBuilder *builder, uint8_t value);
void jit_emit_cmp_r12_r13(JitBuilder *builder);
void jit_emit_mov_rcx_imm64(JitBuilder *builder, uint64_t value);
void jit_emit_add_rax_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_sub_rax_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_and_rax_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_cmp_dword_mem_imm32(JitBuilder *builder, uint32_t offset, uint32_t value);
void jit_emit_cmp_eax_imm32(JitBuilder *builder, uint32_t value);
void jit_emit_mov_rcx_rax(JitBuilder *builder);
void jit_emit_jmp_rdx(JitBuilder *builder);
void jit_emit_mov_r14_rdi_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_mov_r15_r14_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_cmp_byte_r15_rcx_imm8(JitBuilder *builder, uint8_t value);
void jit_emit_mov_eax_r14_mem(JitBuilder *builder, uint32_t offset);
void jit_emit_cmp_rax_r14_rcx8_off(JitBuilder *builder, uint32_t offset);
void jit_emit_mov_rdx_r14_rcx8_off(JitBuilder *builder, uint32_t offset);
void jit_emit_add_r12_2(JitBuilder *builder);
void jit_emit_mov_rax_const(JitBuilder *builder, uint64_t value);
void jit_emit_mov_rcx_const(JitBuilder *builder, uint64_t value);
void jit_emit_add_rax_const(JitBuilder *builder, uint64_t value);
void jit_emit_sub_rax_const(JitBuilder *builder, uint64_t value);
void jit_emit_and_rax_const(JitBuilder *builder, uint64_t value);
void jit_emit_and_rax_mask(JitBuilder *builder, uint64_t value);
void jit_emit_set_nip_imm(JitBuilder *builder, uint64_t value);
void jit_emit_call_helper(JitBuilder *builder, uint64_t address);

#endif
