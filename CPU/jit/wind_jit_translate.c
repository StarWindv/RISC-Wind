#include "./wind_jit_translate.h"
#include "./wind_jit_emit.h"

static bool jit_register_is_nip(uint8_t reg) {
    return reg == (uint8_t)NIP;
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

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wgnu-label-as-value"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif

bool jit_translate_instruction(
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
        static void *base_dispatch[16] = {
            &&translate_base_halt,
            &&translate_base_load,
            &&translate_base_invalid,
            &&translate_base_str,
            &&translate_base_invalid,
            &&translate_base_invalid,
            &&translate_base_copy,
            &&translate_base_jmp,
            &&translate_base_jz,
            &&translate_base_jnz,
            &&translate_base_invalid,
            &&translate_base_invalid,
            &&translate_base_invalid,
            &&translate_base_invalid,
            &&translate_base_invalid,
            &&translate_base_invalid
        };
        goto *base_dispatch[op];
    translate_base_halt:
        jit_emit_inc_count(builder);
        jit_emit_set_nip_imm(builder, pc + 8ULL);
        jit_emit_store_byte_1_mem(builder, JIT_IS_HALT_OFFSET);
        *terminated = true;
        return true;
    translate_base_load:
        return jit_translate_load(builder, instruction, pc, terminated);
    translate_base_str:
        return jit_translate_store(builder, instruction, pc);
    translate_base_copy: {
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
    translate_base_jmp: {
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
    translate_base_jz:
        return jit_translate_conditional_jump(builder, instruction, pc, true, terminated);
    translate_base_jnz:
        return jit_translate_conditional_jump(builder, instruction, pc, false, terminated);
    translate_base_invalid:
        return false;
    }
    if (alu == SCALAR) {
        if (op > LRSFT_S) {
            return false;
        }
        return jit_translate_scalar(builder, instruction, pc, terminated);
    }
    return false;
}

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif


void jit_try_translate_shift_pair(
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


void jit_emit_fallthrough_exit(JitBuilder *builder, uint64_t pc) {
    JitExitTarget fallthrough = jit_make_exit_target(false, 0, pc, pc);
    jit_emit_chain_exit(builder, &fallthrough);
}
