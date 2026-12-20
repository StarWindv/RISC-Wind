#include "./assembler_internal.h"

bool asm_emit_instruction(struct Assembler *a, uint64_t word) {
    return asm_emit_word(a, word);
}

bool asm_emit_push_register(struct Assembler *a, uint8_t reg) {
    if (reg == TPR) {
        asm_error(a, "cannot use TPR as a temporary register");
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_scalar(SSUB_S, TPR, 0, TPR, 2, IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2, 8))) {
        return false;
    }
    return asm_emit_instruction(a, asm_mk_base(STR, reg, 0, TPR, 0, 0, 0));
}

bool asm_emit_pop_register(struct Assembler *a, uint8_t reg) {
    if (!asm_emit_instruction(a, asm_mk_base(LOAD, TPR, 0, reg, 0, 0, 0))) {
        return false;
    }
    return asm_emit_instruction(a, asm_mk_scalar(SADD_S, TPR, 0, TPR, 2, IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2, 8));
}

bool asm_choose_scratch(struct Assembler *a, uint8_t avoid_a, uint8_t avoid_b, uint8_t *scratch) {
    static const uint8_t candidates[] = { NRA, MR, NR9, NR8, NR7, NR6, NR5, NR4, NR3, NR2, NR1 };
    for (size_t index = 0; index < sizeof(candidates) / sizeof(candidates[0]); index++) {
        uint8_t candidate = candidates[index];
        if (candidate != avoid_a && candidate != avoid_b) {
            *scratch = candidate;
            return true;
        }
    }
    asm_error(a, "no free temporary register");
    return false;
}

static bool asm_emit_load_u32_constant(struct Assembler *a, uint8_t register_index, uint32_t value) {
    if (register_index == TPR) {
        asm_error(a, "cannot materialize a constant into TPR");
        return false;
    }
    int immlen = asm_imm_len(value);
    if (immlen < 0) {
        asm_error(a, "immediate width is invalid");
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_scalar(SSUB_S, TPR, 0, TPR, 2, IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2, 8))) {
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_base(STRAI, 0, 0, TPR, (uint64_t)immlen, 0, value))) {
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_base(LOAD, TPR, 0, register_index, 0, 0, 0))) {
        return false;
    }
    return asm_emit_instruction(a, asm_mk_scalar(SADD_S, TPR, 0, TPR, 2, IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2, 8));
}

bool asm_emit_load_constant(struct Assembler *a, uint8_t register_index, uint64_t value) {
    if (register_index == TPR) {
        asm_error(a, "cannot materialize a constant into TPR");
        return false;
    }
    uint32_t low = (uint32_t)(value & 0xFFFFFFFFULL);
    uint32_t high = (uint32_t)(value >> 32);
    if (!asm_emit_load_u32_constant(a, register_index, low)) {
        return false;
    }
    if (high == 0) {
        return true;
    }
    uint8_t scratch = ASM_SCRATCH_NONE;
    if (!asm_choose_scratch(a, register_index, TPR, &scratch)) {
        return false;
    }
    if (!asm_emit_push_register(a, scratch)) {
        return false;
    }
    if (!asm_emit_load_u32_constant(a, scratch, high)) {
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_scalar(
            LSFT_S, 0, scratch, scratch,
            (uint64_t)asm_imm_len(32),
            IMM_TAG_ALU_HAS_IMMEDIATE,
            32))) {
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_scalar(SADD_S, register_index, scratch, register_index, 0, 0, 0))) {
        return false;
    }
    return asm_emit_pop_register(a, scratch);
}

bool asm_emit_address_expression(
    struct Assembler *a,
    const struct AddressExpression *expression,
    uint8_t target_register
) {
    if (!expression->has_register) {
        if (expression->offset < 0) {
            asm_error(a, "address expression evaluates to a negative constant");
            return false;
        }
        return asm_emit_load_constant(a, target_register, (uint64_t)expression->offset);
    }
    if (expression->offset == 0) {
        if (expression->base_register == target_register) {
            return true;
        }
        return asm_emit_instruction(a, asm_mk_base(COPY, expression->base_register, 0, target_register, 0, 0, 0));
    }
    uint64_t magnitude;
    if (expression->offset < 0) {
        magnitude = (uint64_t)(-(expression->offset + 1)) + 1ULL;
    } else {
        magnitude = (uint64_t)expression->offset;
    }
    if (magnitude > ASM_MAX_IMMEDIATE) {
        asm_error(a, "address offset exceeds 32-bit immediate capacity");
        return false;
    }
    int immlen = asm_imm_len(magnitude);
    if (immlen < 0) {
        asm_error(a, "invalid address offset width");
        return false;
    }
    uint64_t operation = expression->offset < 0 ? SSUB_S : SADD_S;
    uint64_t word = asm_mk_scalar(
        operation,
        expression->base_register,
        0,
        target_register,
        (uint64_t)immlen,
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        magnitude
    );
    return asm_emit_instruction(a, word);
}

bool asm_emit_variable_load_value(struct Assembler *a, struct VariableSymbol *variable) {
    if (!asm_emit_address_expression(a, &variable->source, variable->condition_register)) {
        return false;
    }
    return asm_emit_instruction(a, asm_mk_base(LOAD, variable->condition_register, 0, variable->condition_register, 0, 0, 0));
}

bool asm_emit_variable_store_value(struct Assembler *a, struct VariableSymbol *variable, uint8_t value_register) {
    uint8_t scratch = ASM_SCRATCH_NONE;
    if (!asm_choose_scratch(a, value_register, ASM_SCRATCH_NONE, &scratch)) {
        return false;
    }
    if (!asm_emit_push_register(a, scratch)) {
        return false;
    }
    if (!asm_emit_address_expression(a, &variable->source, scratch)) {
        return false;
    }
    if (!asm_emit_instruction(a, asm_mk_base(STR, value_register, 0, scratch, 0, 0, 0))) {
        return false;
    }
    return asm_emit_pop_register(a, scratch);
}

bool asm_emit_memory_address_prepare(
    struct Assembler *a,
    const char *operand,
    uint8_t conflict_register,
    uint8_t preserve_register,
    struct MemoryAddressPlan *plan
) {
    plan->address_register = 0;
    plan->borrowed_register = ASM_SCRATCH_NONE;
    uint8_t reg = 0;
    if (asm_parse_register(operand, &reg)) {
        plan->address_register = reg;
        return true;
    }
    struct VariableSymbol *variable = asm_find_variable(a, operand);
    if (variable != NULL && variable->condition_register != conflict_register) {
        if (!asm_emit_address_expression(a, &variable->source, variable->condition_register)) {
            return false;
        }
        plan->address_register = variable->condition_register;
        return true;
    }
    struct AddressExpression expression;
    if (variable == NULL) {
        if (!asm_parse_address_expression(a, operand, true, &expression)) {
            return false;
        }
    } else {
        expression = variable->source;
    }
    uint8_t scratch = ASM_SCRATCH_NONE;
    if (!asm_choose_scratch(a, conflict_register, preserve_register, &scratch)) {
        return false;
    }
    if (!asm_emit_push_register(a, scratch)) {
        return false;
    }
    if (!asm_emit_address_expression(a, &expression, scratch)) {
        return false;
    }
    plan->address_register = scratch;
    plan->borrowed_register = scratch;
    return true;
}

bool asm_emit_memory_address_finish(struct Assembler *a, const struct MemoryAddressPlan *plan) {
    if (plan->borrowed_register != ASM_SCRATCH_NONE) {
        return asm_emit_pop_register(a, plan->borrowed_register);
    }
    return true;
}

bool asm_resolve_operand(struct Assembler *a, const char *text, struct ResolvedOperand *operand) {
    memset(operand, 0, sizeof(*operand));
    uint8_t reg = 0;
    if (asm_parse_register(text, &reg)) {
        operand->kind = OPERAND_REGISTER;
        operand->reg = reg;
        return true;
    }
    struct VariableSymbol *variable = asm_find_variable(a, text);
    if (variable != NULL) {
        operand->kind = OPERAND_VARIABLE;
        operand->reg = variable->condition_register;
        operand->variable = variable;
        return true;
    }
    uint64_t number = 0;
    if (asm_parse_number(text, &number)) {
        operand->kind = OPERAND_IMMEDIATE;
        operand->immediate = number;
        return true;
    }
    asm_error(a, "invalid operand '%s'", text);
    return false;
}

uint8_t asm_operand_register(const struct ResolvedOperand *operand) {
    return operand->reg;
}

bool asm_emit_alu_instruction(
    struct Assembler *a,
    uint64_t operation,
    const char *left_text,
    const char *right_text,
    const char *receiver_text,
    bool shift_instruction
) {
    struct ResolvedOperand left;
    struct ResolvedOperand right;
    struct ResolvedOperand receiver;
    if (!asm_resolve_operand(a, left_text, &left)
        || !asm_resolve_operand(a, right_text, &right)
        || !asm_resolve_operand(a, receiver_text, &receiver)) {
        return false;
    }
    if (receiver.kind == OPERAND_IMMEDIATE) {
        asm_error(a, "result receiver cannot be an immediate");
        return false;
    }
    if (left.kind == OPERAND_IMMEDIATE && right.kind == OPERAND_IMMEDIATE) {
        uint64_t left_value = left.immediate;
        uint64_t right_value = right.immediate;
        uint64_t result = 0;
        if (operation == SADD_S) {
            result = left_value + right_value;
        } else if (operation == SSUB_S) {
            result = left_value - right_value;
        } else if (operation == NANDT_S) {
            result = ~(left_value & right_value);
        } else if (operation == LGR_S) {
            result = left_value > right_value ? 1ULL : 0ULL;
        } else if (operation == LSFT_S) {
            result = left_value >= 64 ? 0ULL : (right_value << left_value);
        } else if (operation == LRSFT_S) {
            result = left_value >= 64 ? 0ULL : (right_value >> left_value);
        }
        uint8_t result_register = receiver.kind == OPERAND_REGISTER
            ? receiver.reg
            : receiver.variable->condition_register;
        if (!asm_emit_load_constant(a, result_register, result)) {
            return false;
        }
        if (receiver.kind == OPERAND_VARIABLE) {
            return asm_emit_variable_store_value(a, receiver.variable, result_register);
        }
        return true;
    }

    struct VariableSymbol *loaded[2];
    size_t loaded_count = 0;
    struct ResolvedOperand *sources[2] = { &left, &right };
    for (size_t index = 0; index < 2; index++) {
        if (sources[index]->kind != OPERAND_VARIABLE) {
            continue;
        }
        struct VariableSymbol *variable = sources[index]->variable;
        bool already_loaded = false;
        for (size_t loaded_index = 0; loaded_index < loaded_count; loaded_index++) {
            if (loaded[loaded_index] == variable) {
                already_loaded = true;
                break;
            }
            if (loaded[loaded_index]->condition_register == variable->condition_register) {
                asm_error(a, "variables in one instruction share condition register");
                return false;
            }
        }
        if (!already_loaded) {
            loaded[loaded_count++] = variable;
        }
    }
    if (receiver.kind == OPERAND_VARIABLE) {
        for (size_t loaded_index = 0; loaded_index < loaded_count; loaded_index++) {
            if (loaded[loaded_index] != receiver.variable
                && loaded[loaded_index]->condition_register == receiver.variable->condition_register) {
                asm_error(a, "receiver shares condition register with source variable");
                return false;
            }
        }
    }
    for (size_t loaded_index = 0; loaded_index < loaded_count; loaded_index++) {
        if (!asm_emit_variable_load_value(a, loaded[loaded_index])) {
            return false;
        }
    }

    uint8_t result_register = receiver.kind == OPERAND_REGISTER
        ? receiver.reg
        : receiver.variable->condition_register;
    bool result_is_variable = receiver.kind == OPERAND_VARIABLE;

    if (shift_instruction) {
        bool condition_immediate = left.kind == OPERAND_IMMEDIATE;
        uint64_t condition_value = 0;
        uint8_t condition_register = 0;
        if (condition_immediate) {
            condition_value = left.immediate;
        } else {
            condition_register = asm_operand_register(&left);
        }

        if (right.kind == OPERAND_IMMEDIATE) {
            if (condition_immediate) {
                uint64_t result = condition_value >= 64
                    ? 0ULL
                    : (operation == LSFT_S ? (right.immediate << condition_value) : (right.immediate >> condition_value));
                if (!asm_emit_load_constant(a, result_register, result)) {
                    return false;
                }
                if (result_is_variable) {
                    return asm_emit_variable_store_value(a, receiver.variable, result_register);
                }
                return true;
            }
            uint8_t scratch = ASM_SCRATCH_NONE;
            if (!asm_choose_scratch(a, condition_register, result_register, &scratch)) {
                return false;
            }
            if (!asm_emit_push_register(a, scratch)) {
                return false;
            }
            if (!asm_emit_load_constant(a, scratch, right.immediate)) {
                return false;
            }
            if (!asm_emit_instruction(a, asm_mk_scalar(
                    operation, condition_register, scratch, result_register, 0, 0, 0))) {
                return false;
            }
            if (!asm_emit_pop_register(a, scratch)) {
                return false;
            }
            if (result_is_variable) {
                return asm_emit_variable_store_value(a, receiver.variable, result_register);
            }
            return true;
        }

        uint8_t object_register = asm_operand_register(&right);
        if (condition_immediate) {
            if (condition_value > ASM_MAX_IMMEDIATE) {
                asm_error(a, "shift count exceeds 32-bit immediate capacity");
                return false;
            }
            int immlen = asm_imm_len(condition_value);
            if (immlen < 0) {
                asm_error(a, "invalid shift count width");
                return false;
            }
            if (!asm_emit_instruction(a, asm_mk_scalar(
                    operation, 0, object_register, result_register,
                    (uint64_t)immlen, IMM_TAG_ALU_HAS_IMMEDIATE, condition_value))) {
                return false;
            }
        } else {
            if (!asm_emit_instruction(a, asm_mk_scalar(
                    operation, condition_register, object_register, result_register, 0, 0, 0))) {
                return false;
            }
        }
        if (result_is_variable) {
            return asm_emit_variable_store_value(a, receiver.variable, result_register);
        }
        return true;
    }

    bool left_immediate = left.kind == OPERAND_IMMEDIATE;
    bool right_immediate = right.kind == OPERAND_IMMEDIATE;
    uint64_t word;
    if (left_immediate) {
        if (left.immediate > ASM_MAX_IMMEDIATE) {
            asm_error(a, "immediate exceeds 32-bit capacity");
            return false;
        }
        int immlen = asm_imm_len(left.immediate);
        if (immlen < 0) {
            asm_error(a, "invalid immediate width");
            return false;
        }
        word = asm_mk_scalar(
            operation,
            0,
            asm_operand_register(&right),
            result_register,
            (uint64_t)immlen,
            IMM_TAG_ALU_HAS_IMMEDIATE,
            left.immediate
        );
    } else if (right_immediate) {
        if (right.immediate > ASM_MAX_IMMEDIATE) {
            asm_error(a, "immediate exceeds 32-bit capacity");
            return false;
        }
        int immlen = asm_imm_len(right.immediate);
        if (immlen < 0) {
            asm_error(a, "invalid immediate width");
            return false;
        }
        word = asm_mk_scalar(
            operation,
            asm_operand_register(&left),
            0,
            result_register,
            (uint64_t)immlen,
            IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
            right.immediate
        );
    } else {
        word = asm_mk_scalar(
            operation,
            asm_operand_register(&left),
            asm_operand_register(&right),
            result_register,
            0,
            0,
            0
        );
    }
    if (!asm_emit_instruction(a, word)) {
        return false;
    }
    if (result_is_variable) {
        return asm_emit_variable_store_value(a, receiver.variable, result_register);
    }
    return true;
}

bool asm_emit_jump_instruction(
    struct Assembler *a,
    uint64_t operation,
    const char *condition_text,
    const char *target_text
) {
    uint8_t condition_register = 0;
    if (condition_text != NULL) {
        if (!asm_parse_register(condition_text, &condition_register)) {
            asm_error(a, "jump condition must be a register");
            return false;
        }
    }
    uint8_t target_register = 0;
    if (asm_parse_register(target_text, &target_register)) {
        uint64_t tag = IMM_TAG_JUMP_REGISTER;
        uint64_t s1 = condition_text != NULL ? condition_register : 0;
        uint64_t word = asm_mk_base(operation, s1, 0, target_register, 0, tag, 0);
        return asm_emit_instruction(a, word);
    }
    uint64_t numeric_target = 0;
    if (asm_parse_number(target_text, &numeric_target)) {
        uint64_t instruction_address = a->location;
        uint64_t next_address = instruction_address + 8;
        bool backward = numeric_target < next_address;
        uint64_t magnitude = backward ? (next_address - numeric_target) : (numeric_target - next_address);
        if (magnitude > ASM_MAX_IMMEDIATE) {
            asm_error(a, "jump distance exceeds 32-bit immediate capacity");
            return false;
        }
        int immlen = asm_imm_len(magnitude);
        if (immlen < 0) {
            asm_error(a, "invalid jump distance width");
            return false;
        }
        uint64_t tag = backward ? IMM_TAG_JUMP_BACKWARD : 0;
        uint64_t s1 = condition_text != NULL ? condition_register : 0;
        uint64_t word = asm_mk_base(
            operation, s1, 0, 0, (uint64_t)immlen, tag, magnitude);
        return asm_emit_instruction(a, word);
    }
    if (!asm_is_identifier(target_text)) {
        asm_error(a, "invalid jump target '%s'", target_text);
        return false;
    }
    uint64_t s1 = condition_text != NULL ? condition_register : 0;
    uint64_t base_word = asm_mk_base(operation, s1, 0, 0, 0, 0, 0);
    uint64_t instruction_address = a->location;
    struct Segment *segment = NULL;
    uint64_t byte_offset = 0;
    if (!asm_emit_word_capture(a, base_word, &segment, &byte_offset)) {
        return false;
    }
    return asm_add_fixup(
        a,
        ASM_FIXUP_JUMP,
        segment,
        byte_offset,
        instruction_address,
        target_text,
        base_word,
        0,
        0
    );
}

