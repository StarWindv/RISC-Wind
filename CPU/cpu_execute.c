#include "./cpu_memory.h"
#include "./cpu_system.h"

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

