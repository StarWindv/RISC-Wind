#include "./windllc.h"
#include "./windllc_emit.h"
#include "./windllc_internal.h"

#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
static LLVMTypeRef function_type(LLVMValueRef function) {
    LLVMTypeRef type = LLVMGlobalGetValueType(function);
    if (LLVMGetTypeKind(type) == LLVMFunctionTypeKind) {
        return type;
    }
    return LLVMTypeOf(function);
}

static SlotEntry *find_entry(Frame *frame, LLVMValueRef value) {
    for (size_t index = 0; index < frame->entry_count; index++) {
        if (frame->entries[index].value == value) {
            return &frame->entries[index];
        }
    }
    return NULL;
}

SlotEntry *wind_require_entry(Frame *frame, LLVMValueRef value, const char *what) {
    SlotEntry *entry = find_entry(frame, value);
    if (entry == NULL || !entry->has_value_slot) {
        wind_error(frame->compiler, "missing value slot for %s", what);
        return NULL;
    }
    return entry;
}

static SlotEntry *add_entry(Frame *frame, LLVMValueRef value) {
    SlotEntry *existing = find_entry(frame, value);
    if (existing != NULL) {
        return existing;
    }
    if (frame->entry_count == frame->entry_capacity) {
        size_t capacity = frame->entry_capacity == 0 ? 32 : frame->entry_capacity * 2;
        SlotEntry *entries = realloc(frame->entries, capacity * sizeof(SlotEntry));
        if (entries == NULL) {
            wind_error(frame->compiler, "out of memory");
            return NULL;
        }
        frame->entries = entries;
        frame->entry_capacity = capacity;
    }
    SlotEntry *entry = &frame->entries[frame->entry_count++];
    memset(entry, 0, sizeof(*entry));
    entry->value = value;
    return entry;
}

static int find_block_index(Frame *frame, LLVMBasicBlockRef block) {
    for (size_t index = 0; index < frame->block_count; index++) {
        if (frame->blocks[index] == block) {
            return (int)index;
        }
    }
    return -1;
}

static void emit_block_label(Compiler *compiler, Frame *frame, size_t block_index) {
    wind_emit_raw(compiler, "B%zu_%zu:", frame->function_index, block_index);
}

bool wind_type_is_scalar_supported(Compiler *compiler, LLVMTypeRef type, const char *context) {
    LLVMTypeKind kind = LLVMGetTypeKind(type);
    if (kind == LLVMIntegerTypeKind || kind == LLVMPointerTypeKind) {
        return true;
    }
    wind_error(compiler, "unsupported type in %s (only integer/pointer scalars are supported)", context);
    return false;
}

bool wind_emit_operand_to_reg(
    Compiler *compiler,
    Frame *frame,
    int destination,
    LLVMValueRef value,
    int scratch
) {
    LLVMValueKind kind = LLVMGetValueKind(value);
    if (kind == LLVMInstructionValueKind || kind == LLVMArgumentValueKind) {
        SlotEntry *entry = wind_require_entry(frame, value, "operand");
        if (entry == NULL) {
            return false;
        }
        wind_emit_load_slot(compiler, destination, entry->value_offset);
        return true;
    }
    if (kind == LLVMConstantIntValueKind) {
        uint64_t number = (uint64_t)LLVMConstIntGetZExtValue(value);
        wind_emit_imm64(compiler, destination, scratch, number);
        return true;
    }
    if (kind == LLVMConstantPointerNullValueKind
        || kind == LLVMUndefValueValueKind
        || kind == LLVMPoisonValueValueKind
        || kind == LLVMConstantAggregateZeroValueKind) {
        wind_emit_imm64(compiler, destination, scratch, 0);
        return true;
    }
    if (kind == LLVMGlobalVariableValueKind) {
        GlobalInfo *global = wind_find_global(compiler, value);
        if (global == NULL) {
            wind_error(compiler, "reference to undefined global");
            return false;
        }
        wind_emit_imm64(compiler, destination, scratch, global->address);
        return true;
    }
    if (kind == LLVMFunctionValueKind || kind == LLVMConstantExprValueKind) {
        uint64_t address = 0;
        char label[WIND_LABEL_MAX];
        label[0] = '\0';
        if (!wind_const_pointer_value(compiler, value, &address, label, sizeof(label))) {
            return false;
        }
        if (label[0] != '\0') {
            FunctionInfo *function = NULL;
            for (size_t index = 0; index < compiler->function_count; index++) {
                if (strcmp(compiler->functions[index].label, label) == 0) {
                    function = &compiler->functions[index];
                    break;
                }
            }
            if (function == NULL) {
                wind_error(compiler, "unresolved function label '%s'", label);
                return false;
            }
            if (function->table_address > 0xFFFFFFFFULL) {
                wind_error(compiler, "function table address exceeds 32-bit range");
                return false;
            }
            wind_emit_inst(compiler, "SSUB %s, %s %s",
                wind_reg_name(scratch), wind_reg_name(scratch), wind_reg_name(scratch));
            wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", %s %s",
                function->table_address, wind_reg_name(scratch), wind_reg_name(scratch));
            wind_emit_inst(compiler, "LOAD %s %s", wind_reg_name(scratch), wind_reg_name(destination));
            return true;
        }
        wind_emit_imm64(compiler, destination, scratch, address);
        return true;
    }
    wind_error(compiler, "unsupported operand kind %d", (int)kind);
    return false;
}

static bool build_frame(Compiler *compiler, FunctionInfo *function_info, size_t function_index, Frame *frame) {
    memset(frame, 0, sizeof(*frame));
    frame->compiler = compiler;
    frame->function_info = function_info;
    frame->function = function_info->value;
    frame->function_index = function_index;

    unsigned param_count = LLVMCountParams(frame->function);
    for (unsigned index = 0; index < param_count; index++) {
        LLVMValueRef param = LLVMGetParam(frame->function, index);
        SlotEntry *entry = add_entry(frame, param);
        if (entry == NULL) {
            return false;
        }
        entry->has_value_slot = true;
    }

    for (LLVMBasicBlockRef block = LLVMGetFirstBasicBlock(frame->function);
         block != NULL;
         block = LLVMGetNextBasicBlock(block)) {
        for (LLVMValueRef inst = LLVMGetFirstInstruction(block);
             inst != NULL;
             inst = LLVMGetNextInstruction(inst)) {
            LLVMTypeKind type_kind = LLVMGetTypeKind(LLVMTypeOf(inst));
            if (type_kind != LLVMVoidTypeKind) {
                SlotEntry *entry = add_entry(frame, inst);
                if (entry == NULL) {
                    return false;
                }
                entry->has_value_slot = true;
            }
            LLVMOpcode opcode = LLVMGetInstructionOpcode(inst);
            if (opcode == LLVMPHI) {
                SlotEntry *entry = add_entry(frame, inst);
                if (entry == NULL) {
                    return false;
                }
                entry->has_phi_temp = true;
            } else if (opcode == LLVMAlloca) {
                SlotEntry *entry = add_entry(frame, inst);
                if (entry == NULL) {
                    return false;
                }
                entry->has_alloca = true;
                entry->alloca_type = LLVMGetAllocatedType(inst);
                entry->alloca_size = wind_type_abi_size(compiler, entry->alloca_type);
                if (entry->alloca_size == 0) {
                    entry->alloca_size = 1;
                }
                uint32_t alignment = wind_type_abi_alignment(compiler, entry->alloca_type);
                unsigned explicit_alignment = LLVMGetAlignment(inst);
                if (explicit_alignment > alignment) {
                    alignment = explicit_alignment;
                }
                entry->alloca_alignment = alignment == 0 ? 1 : alignment;
            }
        }
    }

    uint64_t cursor = 16;
    for (size_t index = 0; index < 4; index++) {
        frame->scratch_offsets[index] = cursor;
        cursor += 8;
    }
    for (size_t index = 0; index < frame->entry_count; index++) {
        if (frame->entries[index].has_value_slot) {
            frame->entries[index].value_offset = cursor;
            cursor += 8;
        }
    }
    for (size_t index = 0; index < frame->entry_count; index++) {
        if (frame->entries[index].has_phi_temp) {
            frame->entries[index].phi_temp_offset = cursor;
            cursor += 8;
        }
    }
    for (size_t index = 0; index < frame->entry_count; index++) {
        if (frame->entries[index].has_alloca) {
            cursor = wind_align_up(cursor, frame->entries[index].alloca_alignment);
            frame->entries[index].alloca_offset = cursor;
            cursor += frame->entries[index].alloca_size;
        }
    }
    frame->frame_size = wind_align_up(cursor, 16);

    for (LLVMBasicBlockRef block = LLVMGetFirstBasicBlock(frame->function);
         block != NULL;
         block = LLVMGetNextBasicBlock(block)) {
        frame->block_count++;
    }
    frame->blocks = calloc(frame->block_count == 0 ? 1 : frame->block_count, sizeof(LLVMBasicBlockRef));
    if (frame->blocks == NULL) {
        wind_error(compiler, "out of memory");
        return false;
    }
    size_t block_index = 0;
    for (LLVMBasicBlockRef block = LLVMGetFirstBasicBlock(frame->function);
         block != NULL;
         block = LLVMGetNextBasicBlock(block)) {
        frame->blocks[block_index++] = block;
    }
    return true;
}

static void free_frame(Frame *frame) {
    free(frame->entries);
    free(frame->blocks);
}

static bool emit_phi_edge_copies(Compiler *compiler, Frame *frame, LLVMBasicBlockRef from, LLVMBasicBlockRef to) {
    size_t phi_count = 0;
    for (LLVMValueRef inst = LLVMGetFirstInstruction(to);
         inst != NULL && LLVMGetInstructionOpcode(inst) == LLVMPHI;
         inst = LLVMGetNextInstruction(inst)) {
        phi_count++;
    }
    if (phi_count == 0) {
        return true;
    }
    for (LLVMValueRef inst = LLVMGetFirstInstruction(to);
         inst != NULL && LLVMGetInstructionOpcode(inst) == LLVMPHI;
         inst = LLVMGetNextInstruction(inst)) {
        SlotEntry *phi_entry = find_entry(frame, inst);
        if (phi_entry == NULL || !phi_entry->has_phi_temp) {
            wind_error(compiler, "missing phi temp slot");
            return false;
        }
        unsigned incoming_count = LLVMCountIncoming(inst);
        LLVMValueRef incoming_value = NULL;
        for (unsigned index = 0; index < incoming_count; index++) {
            if (LLVMGetIncomingBlock(inst, index) == from) {
                incoming_value = LLVMGetIncomingValue(inst, index);
                break;
            }
        }
        if (incoming_value == NULL) {
            wind_error(compiler, "phi node has no incoming value from predecessor");
            return false;
        }
        if (!wind_emit_operand_to_reg(compiler, frame, NR1, incoming_value, NR6)) {
            return false;
        }
        wind_emit_store_slot(compiler, NR1, phi_entry->phi_temp_offset);
    }
    for (LLVMValueRef inst = LLVMGetFirstInstruction(to);
         inst != NULL && LLVMGetInstructionOpcode(inst) == LLVMPHI;
         inst = LLVMGetNextInstruction(inst)) {
        SlotEntry *phi_entry = find_entry(frame, inst);
        wind_emit_load_slot(compiler, NR1, phi_entry->phi_temp_offset);
        wind_emit_store_slot(compiler, NR1, phi_entry->value_offset);
    }
    return true;
}

static bool emit_jump_with_phis(Compiler *compiler, Frame *frame, LLVMBasicBlockRef from, LLVMBasicBlockRef to) {
    int to_index = find_block_index(frame, to);
    if (to_index < 0) {
        wind_error(compiler, "branch target block not found");
        return false;
    }
    if (!emit_phi_edge_copies(compiler, frame, from, to)) {
        return false;
    }
    wind_emit_inst(compiler, "JMP B%zu_%d", frame->function_index, to_index);
    return true;
}

static bool emit_prologue(Compiler *compiler, Frame *frame) {
    wind_emit_inst(compiler, "SSUB TPR, 0x%" PRIx64 " TPR", frame->frame_size);
    wind_emit_inst(compiler, "STR FPR TPR");
    wind_emit_inst(compiler, "SADD 8, TPR NR7");
    wind_emit_inst(compiler, "STR LR NR7");
    wind_emit_inst(compiler, "COPY TPR FPR");

    unsigned param_count = LLVMCountParams(frame->function);
    for (unsigned index = 0; index < param_count && index < 6; index++) {
        SlotEntry *entry = wind_require_entry(frame, LLVMGetParam(frame->function, index), "parameter");
        if (entry == NULL) {
            return false;
        }
        wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR NR7", entry->value_offset);
        wind_emit_inst(compiler, "STR %s NR7", wind_reg_name(NR1 + (int)index));
    }
    for (unsigned index = 6; index < param_count; index++) {
        SlotEntry *entry = wind_require_entry(frame, LLVMGetParam(frame->function, index), "parameter");
        if (entry == NULL) {
            return false;
        }
        uint64_t incoming_offset = frame->frame_size + (uint64_t)(index - 6) * 8ULL;
        wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR NR7", incoming_offset);
        wind_emit_inst(compiler, "LOAD NR7 NR6");
        wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR NR7", entry->value_offset);
        wind_emit_inst(compiler, "STR NR6 NR7");
    }
    return true;
}

static void emit_epilogue(Compiler *compiler, Frame *frame) {
    wind_emit_inst(compiler, "SADD 8, FPR NR7");
    wind_emit_inst(compiler, "LOAD NR7 LR");
    wind_emit_inst(compiler, "LOAD FPR NR6");
    wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR TPR", frame->frame_size);
    wind_emit_inst(compiler, "COPY NR6 FPR");
    wind_emit_inst(compiler, "JMP LR");
}

static bool emit_binary_instruction(Compiler *compiler, Frame *frame, LLVMValueRef inst, LLVMOpcode opcode) {
    LLVMValueRef left = LLVMGetOperand(inst, 0);
    LLVMValueRef right = LLVMGetOperand(inst, 1);
    LLVMTypeRef type = LLVMTypeOf(inst);
    int width = wind_type_bit_width(type);
    if (width <= 0) {
        wind_error(compiler, "unsupported binary operand type");
        return false;
    }
    if (!wind_emit_operand_to_reg(compiler, frame, NR1, left, NR6)
        || !wind_emit_operand_to_reg(compiler, frame, NR2, right, NR6)) {
        return false;
    }
    switch (opcode) {
        case LLVMAdd:
            wind_emit_inst(compiler, "SADD NR1, NR2 NR3");
            break;
        case LLVMSub:
            wind_emit_inst(compiler, "SSUB NR1, NR2 NR3");
            break;
        case LLVMAnd:
            wind_emit_inst(compiler, "NANDT NR1, NR2 NR4");
            wind_emit_inst(compiler, "NANDT NR4, NR4 NR3");
            break;
        case LLVMOr:
            wind_emit_or(compiler, NR3, NR1, NR2, NR4, NR5);
            break;
        case LLVMXor:
            wind_emit_inst(compiler, "NANDT NR1, NR2 NR4");
            wind_emit_inst(compiler, "NANDT NR1, NR4 NR5");
            wind_emit_inst(compiler, "NANDT NR2, NR4 NR2");
            wind_emit_inst(compiler, "NANDT NR5, NR2 NR3");
            break;
        case LLVMShl:
            wind_emit_inst(compiler, "LSFT NR2, NR1 NR3");
            break;
        case LLVMLShr:
            wind_emit_inst(compiler, "LRSFT NR2, NR1 NR3");
            break;
        case LLVMAShr:
            if (width < 64) {
                wind_emit_inst(compiler, "LSFT %d, NR1 NR4", 64 - width);
                wind_emit_inst(compiler, "LRSFT 63, NR4 NR4");
            } else {
                wind_emit_inst(compiler, "LRSFT 63, NR1 NR4");
            }
            wind_emit_inst(compiler, "SSUB 0, NR4 NR4");
            wind_emit_inst(compiler, "LRSFT NR2, NR1 NR3");
            wind_emit_inst(compiler, "SSUB %d, NR2 NR5", width);
            wind_emit_inst(compiler, "LSFT NR5, NR4 NR4");
            wind_emit_inst(compiler, "NANDT NR3, NR3 NR5");
            wind_emit_inst(compiler, "NANDT NR4, NR4 NR6");
            wind_emit_inst(compiler, "NANDT NR5, NR6 NR3");
            break;
        case LLVMMul:
            wind_emit_mul_regs(compiler, NR1, NR2, NR3, NR4, NR5);
            break;
        case LLVMUDiv:
        case LLVMURem:
        case LLVMSDiv:
        case LLVMSRem:
            wind_emit_divmod(
                compiler,
                width,
                opcode == LLVMURem || opcode == LLVMSRem,
                opcode == LLVMSDiv || opcode == LLVMSRem
            );
            break;
        default:
            wind_error(compiler, "unsupported binary opcode %d", (int)opcode);
            return false;
    }
    if (width < 64) {
        wind_emit_mask_width(compiler, NR3, width);
    }
    SlotEntry *entry = wind_require_entry(frame, inst, "binary result");
    if (entry == NULL) {
        return false;
    }
    wind_emit_store_slot(compiler, NR3, entry->value_offset);
    return true;
}

static bool emit_gep_instruction(Compiler *compiler, Frame *frame, LLVMValueRef inst) {
    if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
        return false;
    }
    LLVMTypeRef current_type = LLVMGetGEPSourceElementType(inst);
    unsigned operands = (unsigned)LLVMGetNumOperands(inst);
    int64_t constant_offset = 0;
    for (unsigned index = 1; index < operands; index++) {
        LLVMValueRef index_value = LLVMGetOperand(inst, index);
        LLVMTypeKind type_kind = LLVMGetTypeKind(current_type);
        if (type_kind == LLVMStructTypeKind) {
            if (LLVMGetValueKind(index_value) != LLVMConstantIntValueKind) {
                wind_error(compiler, "dynamic struct index in GEP is not allowed");
                return false;
            }
            int64_t field = (int64_t)LLVMConstIntGetSExtValue(index_value);
            if (field < 0) {
                wind_error(compiler, "negative struct field index in GEP");
                return false;
            }
            constant_offset += (int64_t)LLVMOffsetOfElement(compiler->target_data, current_type, (unsigned)field);
            current_type = LLVMStructGetTypeAtIndex(current_type, (unsigned)field);
            continue;
        }
        uint64_t stride = wind_type_abi_size(compiler, current_type);
        LLVMTypeRef index_type = LLVMTypeOf(index_value);
        int index_bits = wind_type_bit_width(index_type);
        if (index_bits <= 0) {
            wind_error(compiler, "invalid GEP index type");
            return false;
        }
        if (LLVMGetValueKind(index_value) == LLVMConstantIntValueKind) {
            int64_t index_number = (int64_t)LLVMConstIntGetSExtValue(index_value);
            constant_offset += index_number * (int64_t)stride;
        } else {
            if (!wind_emit_operand_to_reg(compiler, frame, NR2, index_value, NR6)) {
                return false;
            }
            if (index_bits < 64) {
                wind_emit_mask_width(compiler, NR2, index_bits);
                wind_emit_inst(compiler, "LSFT %d, NR2 NR4", 64 - index_bits);
                wind_emit_inst(compiler, "LRSFT 63, NR4 NR4");
                wind_emit_inst(compiler, "SSUB 0, NR4 NR5");
                wind_emit_inst(compiler, "LSFT %d, NR5 NR5", index_bits);
                wind_emit_inst(compiler, "NANDT NR2, NR2 NR6");
                wind_emit_inst(compiler, "NANDT NR5, NR5 NR3");
                wind_emit_inst(compiler, "NANDT NR6, NR3 NR2");
            }
            wind_emit_imm64(compiler, NR3, NR4, stride);
            wind_emit_mul_regs(compiler, NR2, NR3, NR4, NR5, NR6);
            wind_emit_inst(compiler, "SADD NR1, NR4 NR1");
        }
        if (type_kind == LLVMArrayTypeKind || type_kind == LLVMVectorTypeKind) {
            current_type = wind_array_element_type(current_type);
        }
    }
    if (constant_offset != 0) {
        if (constant_offset > 0 && (uint64_t)constant_offset <= 0xFFFFFFFFULL) {
            wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", NR1 NR1", (uint64_t)constant_offset);
        } else if (constant_offset < 0 && (uint64_t)(-constant_offset) <= 0xFFFFFFFFULL) {
            wind_emit_inst(compiler, "SSUB NR1, 0x%" PRIx64 " NR1", (uint64_t)(-constant_offset));
        } else {
            wind_emit_imm64(compiler, NR2, NR3, (uint64_t)constant_offset);
            wind_emit_inst(compiler, "SADD NR1, NR2 NR1");
        }
    }
    SlotEntry *entry = wind_require_entry(frame, inst, "gep result");
    if (entry == NULL) {
        return false;
    }
    wind_emit_store_slot(compiler, NR1, entry->value_offset);
    return true;
}

static bool emit_instruction(Compiler *compiler, Frame *frame, LLVMValueRef inst, LLVMBasicBlockRef block) {
    LLVMOpcode opcode = LLVMGetInstructionOpcode(inst);
    LLVMTypeRef result_type = LLVMTypeOf(inst);
    switch (opcode) {
        case LLVMPHI:
            return true;
        case LLVMRet: {
            unsigned operands = (unsigned)LLVMGetNumOperands(inst);
            if (operands > 0) {
                if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                    return false;
                }
                LLVMTypeRef function_ty = function_type(frame->function);
                LLVMTypeRef return_type = LLVMGetReturnType(function_ty);
                int return_bits = wind_type_bit_width(return_type);
                if (return_bits > 0 && return_bits < 64) {
                    wind_emit_mask_width(compiler, NR1, return_bits);
                }
            }
            emit_epilogue(compiler, frame);
            return true;
        }
        case LLVMBr: {
            if (LLVMIsConditional(inst)) {
                if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetCondition(inst), NR6)) {
                    return false;
                }
                char false_label[32];
                snprintf(false_label, sizeof(false_label), "L%d", compiler->label_counter++);
                wind_emit_inst(compiler, "JZ NR1 %s", false_label);
                LLVMBasicBlockRef true_block = LLVMGetSuccessor(inst, 0);
                LLVMBasicBlockRef false_block = LLVMGetSuccessor(inst, 1);
                if (!emit_jump_with_phis(compiler, frame, block, true_block)) {
                    return false;
                }
                wind_emit_raw(compiler, "%s:", false_label);
                return emit_jump_with_phis(compiler, frame, block, false_block);
            }
            return emit_jump_with_phis(compiler, frame, block, LLVMGetSuccessor(inst, 0));
        }
        case LLVMUnreachable:
            wind_emit_inst(compiler, "HALT");
            return true;
        case LLVMSwitch: {
            LLVMValueRef condition = LLVMGetOperand(inst, 0);
            int width = wind_type_bit_width(LLVMTypeOf(condition));
            if (width <= 0) {
                wind_error(compiler, "unsupported switch condition type");
                return false;
            }
            unsigned successor_count = LLVMGetNumSuccessors(inst);
            for (unsigned index = 1; index < successor_count; index++) {
                LLVMValueRef case_value = LLVMGetOperand(inst, 2U * (index - 1U) + 2U);
                if (case_value == NULL || LLVMGetValueKind(case_value) != LLVMConstantIntValueKind) {
                    wind_error(compiler, "switch case is not a constant integer");
                    return false;
                }
                if (!wind_emit_operand_to_reg(compiler, frame, NR1, condition, NR6)) {
                    return false;
                }
                wind_emit_imm64(compiler, NR2, NR6, (uint64_t)LLVMConstIntGetZExtValue(case_value));
                if (width < 64) {
                    wind_emit_mask_width(compiler, NR2, width);
                }
                wind_emit_inst(compiler, "LGR NR1, NR2 NR4");
                wind_emit_inst(compiler, "LGR NR2, NR1 NR5");
                wind_emit_inst(compiler, "SADD NR4, NR5 NR4");
                char next_label[32];
                snprintf(next_label, sizeof(next_label), "L%d", compiler->label_counter++);
                wind_emit_inst(compiler, "JNZ NR4 %s", next_label);
                if (!emit_jump_with_phis(compiler, frame, block, LLVMGetSuccessor(inst, index))) {
                    return false;
                }
                wind_emit_raw(compiler, "%s:", next_label);
            }
            return emit_jump_with_phis(compiler, frame, block, LLVMGetSuccessor(inst, 0));
        }
        case LLVMAdd:
        case LLVMSub:
        case LLVMMul:
        case LLVMUDiv:
        case LLVMSDiv:
        case LLVMURem:
        case LLVMSRem:
        case LLVMAnd:
        case LLVMOr:
        case LLVMXor:
        case LLVMShl:
        case LLVMLShr:
        case LLVMAShr:
            return emit_binary_instruction(compiler, frame, inst, opcode);
        case LLVMICmp: {
            LLVMValueRef left = LLVMGetOperand(inst, 0);
            LLVMTypeRef operand_type = LLVMTypeOf(left);
            int width = wind_type_bit_width(operand_type);
            if (width <= 0) {
                wind_error(compiler, "unsupported icmp operand type");
                return false;
            }
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, left, NR6)
                || !wind_emit_operand_to_reg(compiler, frame, NR2, LLVMGetOperand(inst, 1), NR6)) {
                return false;
            }
            wind_emit_icmp(compiler, LLVMGetICmpPredicate(inst), width, NR3);
            SlotEntry *entry = wind_require_entry(frame, inst, "icmp result");
            if (entry == NULL) {
                return false;
            }
            wind_emit_store_slot(compiler, NR3, entry->value_offset);
            return true;
        }
        case LLVMAlloca: {
            SlotEntry *entry = wind_require_entry(frame, inst, "alloca result");
            if (entry == NULL) {
                return false;
            }
            SlotEntry *storage = find_entry(frame, inst);
            wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR NR1", storage->alloca_offset);
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            return true;
        }
        case LLVMLoad: {
            LLVMTypeRef loaded_type = result_type;
            if (!wind_type_is_scalar_supported(compiler, loaded_type, "load")) {
                return false;
            }
            int bits = wind_type_bit_width(loaded_type);
            int width_bytes = (bits + 7) / 8;
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                return false;
            }
            if (!wind_emit_load_memory(compiler, width_bytes, bits)) {
                return false;
            }
            SlotEntry *entry = wind_require_entry(frame, inst, "load result");
            if (entry == NULL) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            return true;
        }
        case LLVMStore: {
            LLVMValueRef value = LLVMGetOperand(inst, 0);
            LLVMValueRef pointer = LLVMGetOperand(inst, 1);
            LLVMTypeRef value_type = LLVMTypeOf(value);
            if (!wind_type_is_scalar_supported(compiler, value_type, "store")) {
                return false;
            }
            int bits = wind_type_bit_width(value_type);
            int width_bytes = (bits + 7) / 8;
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, pointer, NR6)) {
                return false;
            }
            if (!wind_emit_operand_to_reg(compiler, frame, NR2, value, NR6)) {
                return false;
            }
            return wind_emit_store_memory(compiler, width_bytes, bits);
        }
        case LLVMGetElementPtr:
            return emit_gep_instruction(compiler, frame, inst);
        case LLVMCall:
            return wind_emit_call_instruction(compiler, frame, inst);
        case LLVMTrunc:
        case LLVMZExt: {
            int destination_bits = wind_type_bit_width(result_type);
            if (destination_bits <= 0 || !wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                return false;
            }
            if (destination_bits < 64) {
                wind_emit_mask_width(compiler, NR1, destination_bits);
            }
            SlotEntry *entry = wind_require_entry(frame, inst, "cast result");
            if (entry == NULL) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            return true;
        }
        case LLVMSExt: {
            int source_bits = wind_type_bit_width(LLVMTypeOf(LLVMGetOperand(inst, 0)));
            int destination_bits = wind_type_bit_width(result_type);
            if (source_bits <= 0 || destination_bits <= 0
                || !wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                return false;
            }
            wind_emit_sext_in_place(compiler, NR1, source_bits, destination_bits);
            SlotEntry *entry = wind_require_entry(frame, inst, "sext result");
            if (entry == NULL) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            return true;
        }
        case LLVMBitCast:
        case LLVMPtrToInt:
        case LLVMIntToPtr:
        case LLVMAddrSpaceCast: {
            int destination_bits = wind_type_bit_width(result_type);
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                return false;
            }
            if (destination_bits > 0 && destination_bits < 64) {
                wind_emit_mask_width(compiler, NR1, destination_bits);
            }
            SlotEntry *entry = wind_require_entry(frame, inst, "cast result");
            if (entry == NULL) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            return true;
        }
        case LLVMSelect: {
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                return false;
            }
            char false_label[32];
            char end_label[32];
            snprintf(false_label, sizeof(false_label), "L%d", compiler->label_counter++);
            snprintf(end_label, sizeof(end_label), "L%d", compiler->label_counter++);
            SlotEntry *entry = wind_require_entry(frame, inst, "select result");
            if (entry == NULL) {
                return false;
            }
            wind_emit_inst(compiler, "JZ NR1 %s", false_label);
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 1), NR6)) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            wind_emit_inst(compiler, "JMP %s", end_label);
            wind_emit_raw(compiler, "%s:", false_label);
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 2), NR6)) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            wind_emit_raw(compiler, "%s:", end_label);
            return true;
        }
        case LLVMFreeze: {
            SlotEntry *entry = wind_require_entry(frame, inst, "freeze result");
            if (entry == NULL) {
                return false;
            }
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetOperand(inst, 0), NR6)) {
                return false;
            }
            wind_emit_store_slot(compiler, NR1, entry->value_offset);
            return true;
        }
        default:
            wind_error(compiler, "unsupported LLVM opcode %d", (int)opcode);
            return false;
    }
}

bool wind_lower_function(Compiler *compiler, size_t function_index) {
    FunctionInfo *function_info = &compiler->functions[function_index];
    Frame frame;
    if (!build_frame(compiler, function_info, function_index, &frame)) {
        free_frame(&frame);
        return false;
    }
    wind_emit_raw(compiler, "%s:", function_info->label);
    if (!emit_prologue(compiler, &frame)) {
        free_frame(&frame);
        return false;
    }
    for (size_t block_index = 0; block_index < frame.block_count; block_index++) {
        LLVMBasicBlockRef block = frame.blocks[block_index];
        emit_block_label(compiler, &frame, block_index);
        for (LLVMValueRef inst = LLVMGetFirstInstruction(block);
             inst != NULL;
             inst = LLVMGetNextInstruction(inst)) {
            if (!emit_instruction(compiler, &frame, inst, block)) {
                free_frame(&frame);
                return false;
            }
            if (compiler->failed) {
                free_frame(&frame);
                return false;
            }
        }
    }
    free_frame(&frame);
    return true;
}
