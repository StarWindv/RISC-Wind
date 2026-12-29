// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./cpu_memory.h"
#include "./cpu_system.h"

#include <stdlib.h>
#include <string.h>

static const uint64_t cpu_immediate_masks[6] = {
    0x1ULL, 0x3ULL, 0xFULL, 0xFFULL, 0xFFFFULL, 0xFFFFFFFFULL
};

static inline bool decode_immediate_value(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t *value) {
    (void)address;
    uint64_t immlen = INST_GET_IMMLEN(instruction);
    if (CPU_LIKELY(immlen == 5U)) {
        *value = INST_GET_IMM(instruction);
        return true;
    }
    if (CPU_UNLIKELY(immlen > 5U)) {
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

    if (CPU_LIKELY(tag == 0)) {
        *left = cpu->reg_s[s1];
        *right = cpu->reg_s[s2];
        return true;
    }
    if (CPU_LIKELY(tag == IMM_TAG_ALU_HAS_IMMEDIATE)) {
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

static void cpu_decode_instruction(uint64_t instruction, DecodedInst_t *di) {
    uint8_t s1 = (uint8_t)INST_GET_S1(instruction);
    uint8_t s2 = (uint8_t)INST_GET_S2(instruction);
    uint8_t rd = (uint8_t)INST_GET_RD(instruction);
    uint8_t imm_tag = (uint8_t)INST_GET_IMM_TAG(instruction);
    uint64_t immlen = INST_GET_IMMLEN(instruction);
    bool imm_valid = immlen <= 5U;
    uint8_t dispatch = (uint8_t)cpu_decode_dispatch(instruction);

    uint16_t flags = DECODED_OP_VALID | (uint16_t)(dispatch & DECODED_OP_MASK);
    if (imm_valid) {
        flags |= DECODED_FLAG_IMM_VALID;
    }
    if (s1 == NIP || s2 == NIP || rd == NIP) {
        flags |= DECODED_FLAG_USES_NIP;
    }

    switch (dispatch) {
        case DISPATCH_JMP:
        case DISPATCH_JZ:
        case DISPATCH_JNZ:
            if (imm_tag == IMM_TAG_JUMP_REGISTER) {
                flags |= DECODED_FLAG_JUMP_VALID | DECODED_FLAG_JUMP_REG;
            } else if ((imm_tag & ~IMM_TAG_JUMP_BACKWARD) == 0 && imm_valid) {
                flags |= DECODED_FLAG_JUMP_VALID;
                if ((imm_tag & IMM_TAG_JUMP_BACKWARD) != 0) {
                    flags |= DECODED_FLAG_JUMP_BACK;
                }
            }
            break;
        case DISPATCH_SADD:
        case DISPATCH_SSUB:
        case DISPATCH_NANDT:
        case DISPATCH_LGR:
        case DISPATCH_LSFT:
        case DISPATCH_LRSFT:
            if (imm_tag == 0) {
                flags |= DECODED_FLAG_ALU_REG;
            } else if (imm_tag == IMM_TAG_ALU_HAS_IMMEDIATE && imm_valid) {
                flags |= DECODED_FLAG_ALU_IMM_S1;
            } else if (imm_tag == (IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2)
                    && imm_valid
                    && dispatch != DISPATCH_LSFT
                    && dispatch != DISPATCH_LRSFT) {
                flags |= DECODED_FLAG_IMM_S2;
            }
            break;
        case DISPATCH_STRAI:
            if (imm_tag != 0 || !imm_valid) {
                flags &= (uint16_t)~DECODED_FLAG_IMM_VALID;
            }
            break;
        default:
            break;
    }

    di->raw_word = instruction;
    di->imm_val = imm_valid ? (uint32_t)(INST_GET_IMM(instruction) & cpu_immediate_masks[immlen]) : 0U;
    di->op_flags = flags;
    di->regs_pair = (uint8_t)((s1 & 0x0FU) | ((s2 & 0x0FU) << 4));
    di->rd_tag = (uint8_t)((rd & 0x0FU) | ((imm_tag & 0x0FU) << 4));
}

CPU_NOINLINE CPUDecodedPage_t *cpu_get_decoded_page_slow(
    CPU_t *cpu,
    uint64_t page_number,
    uint8_t *host,
    uint32_t perm_version
) {
    size_t slot = (size_t)(page_number & (CPU_DECODED_CACHE_SLOTS - 1U));
    CPUDecodedPage_t *page = &cpu->decoded_cache[slot];
    if (page->entries == NULL) {
        page->entries = calloc(CPU_DECODED_PAGE_ENTRIES, sizeof(DecodedInst_t));
        if (page->entries == NULL) {
            page->page_number = CPU_PAGE_KEY_INVALID;
            page->host = NULL;
            return NULL;
        }
        for (size_t i = 0; i < CPU_DECODED_PAGE_ENTRIES; i++) {
            page->entries[i].raw_word = UINT64_MAX;
        }
    }
    page->page_number = page_number;
    page->host = host;
    page->perm_version = perm_version;
    return page;
}

CPU_ALWAYS_INLINE CPUDecodedPage_t *cpu_get_decoded_page(
    CPU_t *cpu,
    uint64_t page_number,
    uint8_t *host,
    uint32_t perm_version
) {
    size_t slot = (size_t)(page_number & (CPU_DECODED_CACHE_SLOTS - 1U));
    CPUDecodedPage_t *page = &cpu->decoded_cache[slot];
    if (CPU_LIKELY(page->page_number == page_number
            && page->host == host
            && page->perm_version == perm_version
            && page->entries != NULL)) {
        return page;
    }
    return cpu_get_decoded_page_slow(cpu, page_number, host, perm_version);
}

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
    uint64_t step_limit = max_steps == 0 ? UINT64_MAX : max_steps;
    uint64_t steps = 0;
    uint64_t *regs = cpu->reg_s;
    uint64_t pc = regs[NIP];
    MMU_t *mmu = &cpu->mmu;
    uint32_t mmu_ver = mmu->region_version;
    uint64_t exec_page_key = CPU_PAGE_KEY_INVALID;
    uint8_t *exec_page_host = NULL;
    uint32_t exec_page_ver = 0;
    CPUDecodedPage_t *decoded_page = NULL;
    uint64_t data_page_key = cpu->data_page_key;
    uint8_t *data_page_host = cpu->data_page_host;
    uint32_t data_page_version = cpu->data_page_version;
    uint8_t data_page_allow = cpu->data_page_allow;

    if (!cpu_is_user_mode(cpu)
            && cpu->exec_page_host != NULL
            && cpu->exec_page_key != CPU_PAGE_KEY_INVALID
            && cpu->exec_page_version == mmu_ver
            && !cpu_page_overlaps_mmio(cpu, cpu->exec_page_key)) {
        exec_page_key = cpu->exec_page_key;
        exec_page_host = cpu->exec_page_host;
        exec_page_ver = cpu->exec_page_version;
        decoded_page = cpu_get_decoded_page(cpu, exec_page_key, exec_page_host, exec_page_ver);
    }

    uint64_t address = 0;
    uint64_t instruction = 0;
    uint64_t next_nip = 0;
    const DecodedInst_t *decoded = NULL;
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

fetch_first:
    {
        uint64_t status = cpu->csr_status;
        if (CPU_UNLIKELY((status & (CPU_STATUS_IE | CPU_STATUS_MODE)) != CPU_STATUS_MODE)) {
            if ((status & CPU_STATUS_IE) != 0) {
                regs[NIP] = pc;
                if (cpu_deliver_pending_interrupt(cpu) && cpu->is_halt) {
                    return steps;
                }
                pc = regs[NIP];
                exec_page_key = CPU_PAGE_KEY_INVALID;
                exec_page_host = NULL;
                decoded_page = NULL;
            }
            goto slow_fetch;
        }
        if (CPU_LIKELY(exec_page_host != NULL
                && exec_page_key == (pc >> MMU_PAGE_SHIFT)
                && exec_page_ver == mmu_ver
                && (pc & 7ULL) == 0)) {
            uint64_t raw;
            memcpy(&raw, exec_page_host + (pc & MMU_PAGE_MASK), sizeof(raw));
            address = pc;
            next_nip = pc + 8ULL;
            pc = next_nip;
            instruction = raw;
            if (CPU_LIKELY(decoded_page != NULL)) {
                uint64_t slot = ((pc - 8ULL) >> 3) & (CPU_DECODED_PAGE_ENTRIES - 1U);
                DecodedInst_t *di = &decoded_page->entries[slot];
                if (CPU_UNLIKELY(di->raw_word != raw || (di->op_flags & DECODED_OP_VALID) == 0)) {
                    cpu_decode_instruction(raw, di);
                }
                decoded = di;
                if (CPU_UNLIKELY((di->op_flags & DECODED_FLAG_USES_NIP) != 0)) {
                    regs[NIP] = next_nip;
                }
                goto *dispatch_table[di->op_flags & DECODED_OP_MASK];
            }
            regs[NIP] = next_nip;
            decoded = NULL;
            goto *dispatch_table[cpu_decode_dispatch(raw)];
        }
    }
slow_fetch:
    regs[NIP] = pc;
    if (CPU_UNLIKELY(!cpu_next_instruction(cpu, &address, &instruction, &next_nip))) {
        steps++;
        return steps;
    }
    pc = next_nip;
    mmu_ver = mmu->region_version;
    decoded = NULL;
    if (!cpu_is_user_mode(cpu)
            && cpu->exec_page_host != NULL
            && cpu->exec_page_key != CPU_PAGE_KEY_INVALID
            && cpu->exec_page_version == mmu_ver
            && !cpu_page_overlaps_mmio(cpu, cpu->exec_page_key)) {
        exec_page_key = cpu->exec_page_key;
        exec_page_host = cpu->exec_page_host;
        exec_page_ver = cpu->exec_page_version;
        decoded_page = cpu_get_decoded_page(cpu, exec_page_key, exec_page_host, exec_page_ver);
    } else {
        exec_page_key = CPU_PAGE_KEY_INVALID;
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto *dispatch_table[cpu_decode_dispatch(instruction)];

fetch_next:
    steps++;
    if (CPU_UNLIKELY(cpu->is_halt)) {
        regs[NIP] = pc;
        return steps;
    }
    if (CPU_UNLIKELY(cpu->is_waiting)) {
        if (cpu_has_pending_interrupt(cpu)) {
            cpu->is_waiting = false;
        } else {
            regs[NIP] = pc;
            return steps;
        }
    }
    if (CPU_UNLIKELY(steps >= step_limit)) {
        regs[NIP] = pc;
        return steps;
    }
    goto fetch_first;

handle_halt:
    if (CPU_UNLIKELY(decoded == NULL)) {
        op_halt(cpu, address, instruction, next_nip);
    } else {
        cpu->is_halt = true;
    }
    regs[NIP] = pc;
    return steps + 1;

handle_load:
    if (CPU_LIKELY(decoded != NULL)) {
        uint64_t addr = regs[decoded->regs_pair & 0x0FU];
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_READ) != 0
                && (addr & 7ULL) == 0)) {
            uint64_t val;
            memcpy(&val, data_page_host + (addr & MMU_PAGE_MASK), sizeof(val));
            uint8_t rd = decoded->rd_tag & 0x0FU;
            regs[rd] = val;
            if (CPU_UNLIKELY(rd == NIP)) {
                pc = val;
            }
            goto fetch_next;
        }
        regs[NIP] = next_nip;
        uint64_t val = 0;
        if (CPU_LIKELY(cpu_read_u64(cpu, addr, &val))) {
            uint8_t rd = decoded->rd_tag & 0x0FU;
            regs[rd] = val;
            if (CPU_UNLIKELY(rd == NIP)) {
                pc = val;
            }
        } else {
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        pc = regs[NIP];
        mmu_ver = mmu->region_version;
        data_page_key = cpu->data_page_key;
        data_page_host = cpu->data_page_host;
        data_page_version = cpu->data_page_version;
        data_page_allow = cpu->data_page_allow;
        goto fetch_next;
    }
    op_load(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    if (cpu->is_fault) {
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto fetch_next;

handle_aload:
    if (CPU_LIKELY(decoded != NULL)) {
        uint64_t ptr_addr = regs[decoded->regs_pair & 0x0FU];
        uint64_t ptr = 0;
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (ptr_addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_READ) != 0
                && (ptr_addr & 7ULL) == 0)) {
            memcpy(&ptr, data_page_host + (ptr_addr & MMU_PAGE_MASK), sizeof(ptr));
        } else {
            regs[NIP] = next_nip;
            if (!cpu_read_u64(cpu, ptr_addr, &ptr)) {
                pc = regs[NIP];
                exec_page_host = NULL;
                decoded_page = NULL;
                mmu_ver = mmu->region_version;
                data_page_key = cpu->data_page_key;
                data_page_host = cpu->data_page_host;
                data_page_version = cpu->data_page_version;
                data_page_allow = cpu->data_page_allow;
                goto fetch_next;
            }
            pc = regs[NIP];
            mmu_ver = mmu->region_version;
            data_page_key = cpu->data_page_key;
            data_page_host = cpu->data_page_host;
            data_page_version = cpu->data_page_version;
            data_page_allow = cpu->data_page_allow;
        }
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (ptr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_READ) != 0
                && (ptr & 7ULL) == 0)) {
            uint64_t val;
            memcpy(&val, data_page_host + (ptr & MMU_PAGE_MASK), sizeof(val));
            uint8_t rd = decoded->rd_tag & 0x0FU;
            regs[rd] = val;
            if (CPU_UNLIKELY(rd == NIP)) {
                pc = val;
            }
            goto fetch_next;
        }
        regs[NIP] = next_nip;
        uint64_t val = 0;
        if (CPU_LIKELY(cpu_read_u64(cpu, ptr, &val))) {
            uint8_t rd = decoded->rd_tag & 0x0FU;
            regs[rd] = val;
            if (CPU_UNLIKELY(rd == NIP)) {
                pc = val;
            }
        } else {
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        pc = regs[NIP];
        mmu_ver = mmu->region_version;
        data_page_key = cpu->data_page_key;
        data_page_host = cpu->data_page_host;
        data_page_version = cpu->data_page_version;
        data_page_allow = cpu->data_page_allow;
        goto fetch_next;
    }
    op_aload(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    if (cpu->is_fault) {
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto fetch_next;

handle_str:
    if (CPU_LIKELY(decoded != NULL)) {
        uint64_t addr = regs[decoded->rd_tag & 0x0FU];
        uint64_t val = regs[decoded->regs_pair & 0x0FU];
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_WRITE) != 0
                && (addr & 7ULL) == 0)) {
            memcpy(data_page_host + (addr & MMU_PAGE_MASK), &val, sizeof(val));
            if (CPU_UNLIKELY(cpu->jit_ops != NULL && cpu->jit_ops->notify_write != NULL)) {
                cpu->jit_ops->notify_write(cpu, addr, 8ULL);
            }
            goto fetch_next;
        }
        regs[NIP] = next_nip;
        if (CPU_UNLIKELY(!cpu_write_u64(cpu, addr, val) || cpu->mmu.region_version != exec_page_ver)) {
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        pc = regs[NIP];
        mmu_ver = mmu->region_version;
        data_page_key = cpu->data_page_key;
        data_page_host = cpu->data_page_host;
        data_page_version = cpu->data_page_version;
        data_page_allow = cpu->data_page_allow;
        goto fetch_next;
    }
    op_str(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    if (cpu->is_fault) {
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto fetch_next;

handle_astr:
    if (CPU_LIKELY(decoded != NULL)) {
        uint64_t addr = regs[decoded->rd_tag & 0x0FU];
        uint64_t val = regs[decoded->regs_pair & 0x0FU];
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_WRITE) != 0
                && (addr & 7ULL) == 0)) {
            memcpy(data_page_host + (addr & MMU_PAGE_MASK), &val, sizeof(val));
            if (CPU_UNLIKELY(cpu->jit_ops != NULL && cpu->jit_ops->notify_write != NULL)) {
                cpu->jit_ops->notify_write(cpu, addr, 8ULL);
            }
            goto fetch_next;
        }
        regs[NIP] = next_nip;
        if (CPU_UNLIKELY(!cpu_write_u64(cpu, addr, val) || cpu->mmu.region_version != exec_page_ver)) {
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        pc = regs[NIP];
        mmu_ver = mmu->region_version;
        data_page_key = cpu->data_page_key;
        data_page_host = cpu->data_page_host;
        data_page_version = cpu->data_page_version;
        data_page_allow = cpu->data_page_allow;
        goto fetch_next;
    }
    op_astr(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    if (cpu->is_fault) {
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto fetch_next;

handle_strai:
    if (CPU_LIKELY(decoded != NULL)) {
        if (CPU_UNLIKELY((decoded->op_flags & DECODED_FLAG_IMM_VALID) == 0
                || (decoded->rd_tag >> 4) != 0)) {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint64_t addr = regs[decoded->rd_tag & 0x0FU];
        uint64_t val = decoded->imm_val;
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_WRITE) != 0
                && (addr & 7ULL) == 0)) {
            memcpy(data_page_host + (addr & MMU_PAGE_MASK), &val, sizeof(val));
            if (CPU_UNLIKELY(cpu->jit_ops != NULL && cpu->jit_ops->notify_write != NULL)) {
                cpu->jit_ops->notify_write(cpu, addr, 8ULL);
            }
            goto fetch_next;
        }
        regs[NIP] = next_nip;
        if (CPU_UNLIKELY(!cpu_write_u64(cpu, addr, val) || cpu->mmu.region_version != exec_page_ver)) {
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        pc = regs[NIP];
        mmu_ver = mmu->region_version;
        data_page_key = cpu->data_page_key;
        data_page_host = cpu->data_page_host;
        data_page_version = cpu->data_page_version;
        data_page_allow = cpu->data_page_allow;
        goto fetch_next;
    }
    op_strai(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    if (cpu->is_fault) {
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto fetch_next;

handle_stra:
    if (CPU_LIKELY(decoded != NULL)) {
        uint64_t src_addr = regs[decoded->regs_pair & 0x0FU];
        uint64_t val = 0;
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (src_addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_READ) != 0
                && (src_addr & 7ULL) == 0)) {
            memcpy(&val, data_page_host + (src_addr & MMU_PAGE_MASK), sizeof(val));
        } else {
            regs[NIP] = next_nip;
            if (!cpu_read_u64(cpu, src_addr, &val)) {
                pc = regs[NIP];
                exec_page_host = NULL;
                decoded_page = NULL;
                mmu_ver = mmu->region_version;
                data_page_key = cpu->data_page_key;
                data_page_host = cpu->data_page_host;
                data_page_version = cpu->data_page_version;
                data_page_allow = cpu->data_page_allow;
                goto fetch_next;
            }
            pc = regs[NIP];
            mmu_ver = mmu->region_version;
            data_page_key = cpu->data_page_key;
            data_page_host = cpu->data_page_host;
            data_page_version = cpu->data_page_version;
            data_page_allow = cpu->data_page_allow;
        }
        uint64_t dst_addr = regs[decoded->rd_tag & 0x0FU];
        if (CPU_LIKELY(data_page_host != NULL
                && data_page_key == (dst_addr >> MMU_PAGE_SHIFT)
                && data_page_version == mmu_ver
                && (data_page_allow & MMU_PERM_WRITE) != 0
                && (dst_addr & 7ULL) == 0)) {
            memcpy(data_page_host + (dst_addr & MMU_PAGE_MASK), &val, sizeof(val));
            if (CPU_UNLIKELY(cpu->jit_ops != NULL && cpu->jit_ops->notify_write != NULL)) {
                cpu->jit_ops->notify_write(cpu, dst_addr, 8ULL);
            }
            goto fetch_next;
        }
        regs[NIP] = next_nip;
        if (CPU_UNLIKELY(!cpu_write_u64(cpu, dst_addr, val) || cpu->mmu.region_version != exec_page_ver)) {
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        pc = regs[NIP];
        mmu_ver = mmu->region_version;
        data_page_key = cpu->data_page_key;
        data_page_host = cpu->data_page_host;
        data_page_version = cpu->data_page_version;
        data_page_allow = cpu->data_page_allow;
        goto fetch_next;
    }
    op_stra(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    if (cpu->is_fault) {
        exec_page_host = NULL;
        decoded_page = NULL;
    }
    goto fetch_next;

handle_copy:
    if (CPU_LIKELY(decoded != NULL)) {
        uint64_t val = regs[decoded->regs_pair & 0x0FU];
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = val;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = val;
        }
        goto fetch_next;
    }
    op_copy(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_jmp:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        if (CPU_LIKELY((f & DECODED_FLAG_JUMP_VALID) != 0)) {
            if ((f & DECODED_FLAG_JUMP_REG) != 0) {
                pc = regs[decoded->rd_tag & 0x0FU];
            } else if ((f & DECODED_FLAG_JUMP_BACK) != 0) {
                pc = next_nip - decoded->imm_val;
            } else {
                pc = next_nip + decoded->imm_val;
            }
            regs[NIP] = pc;
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
        }
        goto fetch_next;
    }
    op_jmp(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_jz:
    if (CPU_LIKELY(decoded != NULL)) {
        if (regs[decoded->regs_pair & 0x0FU] == 0) {
            uint16_t f = decoded->op_flags;
            if (CPU_LIKELY((f & DECODED_FLAG_JUMP_VALID) != 0)) {
                if ((f & DECODED_FLAG_JUMP_REG) != 0) {
                    pc = regs[decoded->rd_tag & 0x0FU];
                } else if ((f & DECODED_FLAG_JUMP_BACK) != 0) {
                    pc = next_nip - decoded->imm_val;
                } else {
                    pc = next_nip + decoded->imm_val;
                }
                regs[NIP] = pc;
            } else {
                regs[NIP] = next_nip;
                cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
                pc = regs[NIP];
                exec_page_host = NULL;
                decoded_page = NULL;
            }
        }
        goto fetch_next;
    }
    op_jz(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_jnz:
    if (CPU_LIKELY(decoded != NULL)) {
        if (regs[decoded->regs_pair & 0x0FU] != 0) {
            uint16_t f = decoded->op_flags;
            if (CPU_LIKELY((f & DECODED_FLAG_JUMP_VALID) != 0)) {
                if ((f & DECODED_FLAG_JUMP_REG) != 0) {
                    pc = regs[decoded->rd_tag & 0x0FU];
                } else if ((f & DECODED_FLAG_JUMP_BACK) != 0) {
                    pc = next_nip - decoded->imm_val;
                } else {
                    pc = next_nip + decoded->imm_val;
                }
                regs[NIP] = pc;
            } else {
                regs[NIP] = next_nip;
                cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
                pc = regs[NIP];
                exec_page_host = NULL;
                decoded_page = NULL;
            }
        }
        goto fetch_next;
    }
    op_jnz(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_sadd:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        uint8_t rp = decoded->regs_pair;
        uint64_t res;
        if (CPU_LIKELY((f & DECODED_FLAG_ALU_REG) != 0)) {
            res = regs[rp & 0x0FU] + regs[rp >> 4];
        } else if ((f & DECODED_FLAG_IMM_S2) != 0) {
            res = regs[rp & 0x0FU] + decoded->imm_val;
        } else if ((f & DECODED_FLAG_ALU_IMM_S1) != 0) {
            res = decoded->imm_val + regs[rp >> 4];
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = res;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = res;
        }
        goto fetch_next;
    }
    op_sadd(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_ssub:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        uint8_t rp = decoded->regs_pair;
        uint64_t res;
        if (CPU_LIKELY((f & DECODED_FLAG_ALU_REG) != 0)) {
            res = regs[rp & 0x0FU] - regs[rp >> 4];
        } else if ((f & DECODED_FLAG_IMM_S2) != 0) {
            res = regs[rp & 0x0FU] - decoded->imm_val;
        } else if ((f & DECODED_FLAG_ALU_IMM_S1) != 0) {
            res = decoded->imm_val - regs[rp >> 4];
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = res;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = res;
        }
        goto fetch_next;
    }
    op_ssub(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_nandt:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        uint8_t rp = decoded->regs_pair;
        uint64_t res;
        if (CPU_LIKELY((f & DECODED_FLAG_ALU_REG) != 0)) {
            res = ~(regs[rp & 0x0FU] & regs[rp >> 4]);
        } else if ((f & DECODED_FLAG_IMM_S2) != 0) {
            res = ~(regs[rp & 0x0FU] & decoded->imm_val);
        } else if ((f & DECODED_FLAG_ALU_IMM_S1) != 0) {
            res = ~(decoded->imm_val & regs[rp >> 4]);
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = res;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = res;
        }
        goto fetch_next;
    }
    op_nandt(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_lgr:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        uint8_t rp = decoded->regs_pair;
        uint64_t res;
        if (CPU_LIKELY((f & DECODED_FLAG_ALU_REG) != 0)) {
            res = regs[rp & 0x0FU] > regs[rp >> 4] ? 1ULL : 0ULL;
        } else if ((f & DECODED_FLAG_IMM_S2) != 0) {
            res = regs[rp & 0x0FU] > decoded->imm_val ? 1ULL : 0ULL;
        } else if ((f & DECODED_FLAG_ALU_IMM_S1) != 0) {
            res = decoded->imm_val > regs[rp >> 4] ? 1ULL : 0ULL;
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = res;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = res;
        }
        goto fetch_next;
    }
    op_lgr(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_lsft:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        uint8_t rp = decoded->regs_pair;
        uint64_t amount, value;
        if (CPU_LIKELY((f & DECODED_FLAG_ALU_REG) != 0)) {
            amount = regs[rp & 0x0FU];
            value = regs[rp >> 4];
        } else if ((f & DECODED_FLAG_ALU_IMM_S1) != 0) {
            amount = decoded->imm_val;
            value = regs[rp >> 4];
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint64_t res = amount >= 64ULL ? 0ULL : (value << amount);
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = res;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = res;
        }
        goto fetch_next;
    }
    op_lsft(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_lrsft:
    if (CPU_LIKELY(decoded != NULL)) {
        uint16_t f = decoded->op_flags;
        uint8_t rp = decoded->regs_pair;
        uint64_t amount, value;
        if (CPU_LIKELY((f & DECODED_FLAG_ALU_REG) != 0)) {
            amount = regs[rp & 0x0FU];
            value = regs[rp >> 4];
        } else if ((f & DECODED_FLAG_ALU_IMM_S1) != 0) {
            amount = decoded->imm_val;
            value = regs[rp >> 4];
        } else {
            regs[NIP] = next_nip;
            cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
            pc = regs[NIP];
            exec_page_host = NULL;
            decoded_page = NULL;
            goto fetch_next;
        }
        uint64_t res = amount >= 64ULL ? 0ULL : (value >> amount);
        uint8_t rd = decoded->rd_tag & 0x0FU;
        regs[rd] = res;
        if (CPU_UNLIKELY(rd == NIP)) {
            pc = res;
        }
        goto fetch_next;
    }
    op_lrsft(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    goto fetch_next;

handle_trap:
    regs[NIP] = next_nip;
    op_trap(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    exec_page_host = NULL;
    decoded_page = NULL;
    goto fetch_next;

handle_csr:
    regs[NIP] = next_nip;
    op_csr(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    exec_page_host = NULL;
    decoded_page = NULL;
    data_page_key = cpu->data_page_key;
    data_page_host = cpu->data_page_host;
    data_page_version = cpu->data_page_version;
    data_page_allow = cpu->data_page_allow;
    goto fetch_next;

handle_eret:
    regs[NIP] = next_nip;
    op_eret(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    mmu_ver = mmu->region_version;
    exec_page_host = NULL;
    decoded_page = NULL;
    goto fetch_next;

handle_invalid:
    regs[NIP] = next_nip;
    op_invalid(cpu, address, instruction, next_nip);
    pc = regs[NIP];
    exec_page_host = NULL;
    decoded_page = NULL;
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
