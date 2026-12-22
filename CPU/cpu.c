#include "./cpu.h"
#include "./cpu_system.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#if defined(__clang__) || defined(__GNUC__)
#define CPU_ALWAYS_INLINE static inline __attribute__((always_inline))
#define CPU_NOINLINE static __attribute__((noinline))
#else
#define CPU_ALWAYS_INLINE static inline
#define CPU_NOINLINE static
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

CPU_ALWAYS_INLINE bool cpu_check_ram_access(
    CPU_t *cpu,
    uint64_t address,
    uint64_t length,
    uint32_t required_permissions,
    const char *operation
) {
    if (mmu_is_initialized(&cpu->mmu) && address <= cpu->mmu.size && length <= cpu->mmu.size - address) {
        if (!cpu_is_user_mode(cpu)) {
            if (mmu_check_access(&cpu->mmu, address, length, required_permissions)) {
                return true;
            }
        } else if (mmu_check_access_user(&cpu->mmu, address, length, required_permissions)) {
            return true;
        }
    }
    return cpu_ram_access_fault(cpu, address, length, required_permissions, operation);
}

CPU_ALWAYS_INLINE bool cpu_fetch_u64(CPU_t *cpu, uint64_t address, uint64_t *value) {
    if (cpu_mmio_contains(cpu, address, 8)) {
        cpu_raise_exception_at(cpu, CPU_VECTOR_MMIO, address, address);
        return false;
    }
    if (!(mmu_is_initialized(&cpu->mmu)
            && address <= cpu->mmu.size
            && 8ULL <= cpu->mmu.size - address
            && mmu_check_access_mode(&cpu->mmu, address, 8ULL, MMU_PERM_EXECUTE, cpu_is_user_mode(cpu)))) {
        cpu_raise_exception_at(cpu, CPU_VECTOR_MEMORY_ACCESS, address, address);
        return false;
    }
    *value = read_64(&cpu->mmu, address);
    return true;
}

CPU_ALWAYS_INLINE bool cpu_read_u64(CPU_t *cpu, uint64_t address, uint64_t *value) {
    if (cpu_mmio_contains(cpu, address, 8)) {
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
    if (!cpu_check_ram_access(cpu, address, 8, MMU_PERM_READ, "read")) {
        return false;
    }
    *value = read_64(&cpu->mmu, address);
    return true;
}

CPU_ALWAYS_INLINE bool cpu_write_u64(CPU_t *cpu, uint64_t address, uint64_t value) {
    if (cpu_mmio_contains(cpu, address, 8)) {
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
    if (!cpu_check_ram_access(cpu, address, 8, MMU_PERM_WRITE, "write")) {
        return false;
    }
    if (!write_64(&cpu->mmu, address, value)) {
        cpu_raise_exception(cpu, CPU_VECTOR_MEMORY_ACCESS, address);
        return false;
    }
    return true;
}

static bool decode_immediate_value(CPU_t *cpu, uint64_t address, uint64_t instruction, uint64_t *value) {
    (void)address;
    uint64_t immlen = INST_GET_IMMLEN(instruction);
    if (immlen > 5) {
        cpu_raise_exception(cpu, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0);
        return false;
    }
    uint64_t width = 1ULL << immlen;
    uint64_t mask = (1ULL << width) - 1ULL;
    *value = INST_GET_IMM(instruction) & mask;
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

static inline int cpu_decode_dispatch(uint64_t instruction) {
    uint64_t kind = GENERAL_GET_KIND(instruction);
    if (kind == NORMAL) {
        uint64_t alu = INST_GET_ALU(instruction);
        uint64_t op = INST_GET_OP(instruction);
        if (alu == BASE && op <= (uint64_t)ASTR) {
            return (int)op;
        }
        if (alu == SCALAR && op <= (uint64_t)LRSFT_S) {
            return DISPATCH_SADD + (int)op;
        }
        return DISPATCH_INVALID;
    }
    if (kind == TRAP) {
        uint64_t trap_op = TRAP_GET_OP(instruction);
        if (trap_op == (uint64_t)DISK || trap_op == (uint64_t)SOFT) {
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
    if (!mmu_init(&cpu->mmu, memory_size)) {
        return false;
    }
    cpu->disk_context = NULL;
    cpu->disk_submit = NULL;
    cpu->mmio = NULL;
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
    mmu_destroy(&cpu->mmu);
}

void reset_cpu(CPU_t *cpu, uint64_t reset_vector) {
    for (unsigned int index = 0; index < 16; index++) {
        cpu->reg_s[index] = 0;
    }
    cpu->reg_s[NIP] = reset_vector;
    cpu->is_halt = false;
    cpu->is_fault = false;
    cpu->fault = CPU_FAULT_NONE;
    cpu->fault_address = 0;
    cpu->csr_status = CPU_STATUS_MODE | CPU_STATUS_PMODE;
    cpu->csr_epc = 0;
    cpu->csr_cause = 0;
    cpu->csr_fault_addr = 0;
    cpu->csr_vector_base = 0;
    cpu->csr_scratch = 0;
}

void cpu_attach_disk(CPU_t *cpu, CPUDiskSubmitFunction submit, void *context) {
    cpu->disk_submit = submit;
    cpu->disk_context = context;
}

void cpu_attach_mmio(CPU_t *cpu, MMIOBus_t *bus) {
    cpu->mmio = bus;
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

CPU_NOINLINE bool cpu_next_instruction_slow(
    CPU_t *cpu,
    uint64_t *address,
    uint64_t *instruction,
    uint64_t *next_nip
) {
    for (;;) {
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
    if ((cpu->csr_status & CPU_STATUS_IE) != 0) {
        if (cpu_deliver_pending_interrupt(cpu) && cpu->is_halt) {
            return false;
        }
    }
    uint64_t current = cpu->reg_s[NIP];
    uint64_t fetched = 0;
    if (!cpu_fetch_u64(cpu, current, &fetched)) {
        return cpu_next_instruction_slow(cpu, address, instruction, next_nip);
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

#define CPU_THREAD_NEXT() \
    do { \
        steps++; \
        if (cpu->is_halt) { \
            return steps; \
        } \
        if (max_steps != 0 && steps >= max_steps) { \
            return steps; \
        } \
        if (!cpu_next_instruction(cpu, &address, &instruction, &next_nip)) { \
            steps++; \
            return steps; \
        } \
        goto *dispatch_table[cpu_decode_dispatch(instruction)]; \
    } while (0)

uint64_t run_cpu_limited(CPU_t *cpu, uint64_t max_steps) {
    if (cpu->is_halt) {
        return 0;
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
    goto *dispatch_table[cpu_decode_dispatch(instruction)];

handle_halt:
    op_halt(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_load:
    op_load(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_aload:
    op_aload(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_str:
    op_str(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_strai:
    op_strai(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_stra:
    op_stra(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_copy:
    op_copy(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_jmp:
    op_jmp(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_jz:
    op_jz(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_jnz:
    op_jnz(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_astr:
    op_astr(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_sadd:
    op_sadd(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_ssub:
    op_ssub(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_nandt:
    op_nandt(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_lgr:
    op_lgr(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_lsft:
    op_lsft(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_lrsft:
    op_lrsft(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_trap:
    op_trap(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_csr:
    op_csr(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_eret:
    op_eret(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
handle_invalid:
    op_invalid(cpu, address, instruction, next_nip);
    CPU_THREAD_NEXT();
}
#undef CPU_THREAD_NEXT
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#else
uint64_t run_cpu_limited(CPU_t *cpu, uint64_t max_steps) {
    uint64_t steps = 0;
    while (!cpu->is_halt) {
        step_cpu(cpu);
        steps++;
        if (max_steps != 0 && steps >= max_steps) {
            break;
        }
    }
    return steps;
}
#endif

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
        return write_64(&cpu->mmu, address, value);
    }
    return mmu_write_bytes(&cpu->mmu, address, source, length);
}
