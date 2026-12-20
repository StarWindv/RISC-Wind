#include "./assembler_internal.h"

bool asm_emit_eret_instruction(
    struct Assembler *a,
    char *group[],
    size_t group_count,
    char *receiver
) {
    (void)group;
    if (group_count != 0 || receiver != NULL) {
        asm_error(a, "ERET takes no operands");
        return false;
    }
    return asm_emit_instruction(a, MK_SYSTEM(SYSTEM_ERET, 0, 0));
}

bool asm_emit_csr_instruction(
    struct Assembler *a,
    char *group[],
    size_t group_count,
    char *receiver
) {
    if (group_count != 2) {
        asm_error(a, "CSR expects: CSR GET|SET|XCHG, csr reg");
        return false;
    }
    uint64_t operation = 0;
    if (asm_equals_ignore_case(group[0], "GET")) {
        operation = SYSTEM_CSR_GET;
    } else if (asm_equals_ignore_case(group[0], "SET")) {
        operation = SYSTEM_CSR_SET;
    } else if (asm_equals_ignore_case(group[0], "XCHG")) {
        operation = SYSTEM_CSR_XCHG;
    } else {
        asm_error(a, "unknown CSR operation '%s'", group[0]);
        return false;
    }
    static const struct {
        const char *name;
        uint64_t id;
    } csr_table[] = {
        { "STATUS", CPU_CSR_STATUS },
        { "EPC", CPU_CSR_EPC },
        { "CAUSE", CPU_CSR_CAUSE },
        { "FAULT_ADDR", CPU_CSR_FAULT_ADDR },
        { "VECTOR_BASE", CPU_CSR_VECTOR_BASE },
        { "SCRATCH", CPU_CSR_SCRATCH },
    };
    uint64_t csr = 0;
    bool found = false;
    for (size_t index = 0; index < sizeof(csr_table) / sizeof(csr_table[0]); index++) {
        if (asm_equals_ignore_case(group[1], csr_table[index].name)) {
            csr = csr_table[index].id;
            found = true;
            break;
        }
    }
    if (!found) {
        asm_error(a, "unknown CSR name '%s'", group[1]);
        return false;
    }
    uint8_t reg = 0;
    if (!asm_parse_register(receiver, &reg)) {
        asm_error(a, "CSR operand must be a register");
        return false;
    }
    return asm_emit_instruction(a, MK_SYSTEM(operation, csr, reg));
}

bool asm_emit_trap_instruction(
    struct Assembler *a,
    char *group[],
    size_t group_count,
    char *receiver
) {
    if (group_count != 4) {
        asm_error(a, "TRAP expects: TRAP DISK, sub_op, addr_reg, mem_reg status_reg");
        return false;
    }
    if (!asm_equals_ignore_case(group[0], "DISK")) {
        asm_error(a, "unsupported trap class '%s'", group[0]);
        return false;
    }
    uint64_t sub_op = 0;
    if (asm_equals_ignore_case(group[1], "SELECT_D")) {
        sub_op = SELECT_D;
    } else if (asm_equals_ignore_case(group[1], "READ_D")) {
        sub_op = READ_D;
    } else if (asm_equals_ignore_case(group[1], "WRITE_D")) {
        sub_op = WRITE_D;
    } else {
        asm_error(a, "unknown disk operation '%s'", group[1]);
        return false;
    }
    uint8_t address_register = 0;
    uint8_t memory_register = 0;
    uint8_t status_register = 0;
    if (!asm_parse_register(group[2], &address_register)
        || !asm_parse_register(group[3], &memory_register)
        || !asm_parse_register(receiver, &status_register)) {
        asm_error(a, "TRAP register operands must be registers");
        return false;
    }
    uint64_t word = MK_TRAP(TRAP, DISK, address_register, sub_op, memory_register, status_register);
    return asm_emit_instruction(a, word);
}
