#include "./windllc_internal.h"
#include "./windllc_emit.h"

#include <string.h>

static LLVMValueRef unwrap_function_constant(LLVMValueRef value) {
    for (int depth = 0; depth < 8 && value != NULL; depth++) {
        LLVMValueKind kind = LLVMGetValueKind(value);
        if (kind == LLVMFunctionValueKind) {
            return value;
        }
        if (kind != LLVMConstantExprValueKind) {
            return NULL;
        }
        LLVMOpcode opcode = LLVMGetConstOpcode(value);
        if (opcode != LLVMBitCast && opcode != LLVMAddrSpaceCast) {
            return NULL;
        }
        value = LLVMGetOperand(value, 0);
    }
    return NULL;
}

static bool emit_memory_intrinsic(Compiler *compiler, Frame *frame, LLVMValueRef inst, bool memset_like) {
    LLVMValueRef destination_value = LLVMGetArgOperand(inst, 0);
    LLVMValueRef second_value = LLVMGetArgOperand(inst, 1);
    LLVMValueRef length_value = LLVMGetArgOperand(inst, 2);
    if (!wind_emit_operand_to_reg(compiler, frame, NR1, destination_value, NR6)) {
        return false;
    }
    wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[0]);
    if (!wind_emit_operand_to_reg(compiler, frame, NR1, second_value, NR6)) {
        return false;
    }
    if (memset_like) {
        wind_emit_mask_width(compiler, NR1, 8);
    }
    wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[1]);
    if (!wind_emit_operand_to_reg(compiler, frame, NR1, length_value, NR6)) {
        return false;
    }
    wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[2]);

    char loop_label[32];
    char end_label[32];
    snprintf(loop_label, sizeof(loop_label), "L%d", compiler->label_counter++);
    snprintf(end_label, sizeof(end_label), "L%d", compiler->label_counter++);
    wind_emit_raw(compiler, "%s:", loop_label);
    wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[2]);
    wind_emit_inst(compiler, "JZ NR1 %s", end_label);
    if (memset_like) {
        wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[0]);
        wind_emit_load_slot(compiler, NR2, frame->scratch_offsets[1]);
        if (!wind_emit_store_memory(compiler, 1, 8)) {
            return false;
        }
    } else {
        wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[1]);
        if (!wind_emit_load_memory(compiler, 1, 8)) {
            return false;
        }
        wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[3]);
        wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[0]);
        wind_emit_load_slot(compiler, NR2, frame->scratch_offsets[3]);
        if (!wind_emit_store_memory(compiler, 1, 8)) {
            return false;
        }
    }
    wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[0]);
    wind_emit_inst(compiler, "SADD NR1, 1 NR1");
    wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[0]);
    if (!memset_like) {
        wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[1]);
        wind_emit_inst(compiler, "SADD NR1, 1 NR1");
        wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[1]);
    }
    wind_emit_load_slot(compiler, NR1, frame->scratch_offsets[2]);
    wind_emit_inst(compiler, "SSUB NR1, 1 NR1");
    wind_emit_store_slot(compiler, NR1, frame->scratch_offsets[2]);
    wind_emit_inst(compiler, "JMP %s", loop_label);
    wind_emit_raw(compiler, "%s:", end_label);
    return true;
}

bool wind_emit_call_instruction(Compiler *compiler, Frame *frame, LLVMValueRef inst) {
    LLVMValueRef callee = LLVMGetCalledValue(inst);
    LLVMValueRef direct_function = unwrap_function_constant(callee);
    if (direct_function != NULL) {
        size_t name_length = 0;
        const char *name = LLVMGetValueName2(direct_function, &name_length);
        if (name != NULL && name_length >= 5 && strncmp(name, "llvm.", 5) == 0) {
            if (strncmp(name, "llvm.lifetime", 13) == 0
                || strncmp(name, "llvm.dbg", 8) == 0
                || strncmp(name, "llvm.assume", 11) == 0) {
                return true;
            }
            if (name_length >= 11 && strncmp(name, "llvm.expect", 11) == 0) {
                SlotEntry *entry = wind_require_entry(frame, inst, "llvm.expect result");
                if (entry == NULL) {
                    return false;
                }
                if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetArgOperand(inst, 0), NR6)) {
                    return false;
                }
                wind_emit_store_slot(compiler, NR1, entry->value_offset);
                return true;
            }
            if (name_length >= 11 && strncmp(name, "llvm.memcpy", 11) == 0) {
                return emit_memory_intrinsic(compiler, frame, inst, false);
            }
            if (name_length >= 12 && strncmp(name, "llvm.memmove", 12) == 0) {
                return emit_memory_intrinsic(compiler, frame, inst, false);
            }
            if (name_length >= 11 && strncmp(name, "llvm.memset", 11) == 0) {
                return emit_memory_intrinsic(compiler, frame, inst, true);
            }
            wind_error(compiler, "unsupported LLVM intrinsic '%.*s'", (int)name_length, name);
            return false;
        }
    }

    LLVMTypeRef call_type = LLVMGetCalledFunctionType(inst);
    LLVMTypeRef return_type = LLVMGetReturnType(call_type);
    unsigned arg_count = LLVMGetNumArgOperands(inst);
    for (unsigned index = 0; index < arg_count; index++) {
        LLVMTypeRef arg_type = LLVMTypeOf(LLVMGetArgOperand(inst, index));
        if (!wind_type_is_scalar_supported(compiler, arg_type, "call argument")) {
            return false;
        }
    }
    if (LLVMGetTypeKind(return_type) != LLVMVoidTypeKind && !wind_type_is_scalar_supported(compiler, return_type, "call return")) {
        return false;
    }

    unsigned stack_arg_count = arg_count > 6 ? arg_count - 6 : 0;
    uint64_t stack_bytes = wind_align_up((uint64_t)stack_arg_count * 8ULL, 16);
    if (stack_bytes > 0) {
        wind_emit_inst(compiler, "SSUB TPR, 0x%" PRIx64 " TPR", stack_bytes);
        for (unsigned index = 6; index < arg_count; index++) {
            if (!wind_emit_operand_to_reg(compiler, frame, NR1, LLVMGetArgOperand(inst, index), NR6)) {
                return false;
            }
            uint64_t offset = (uint64_t)(index - 6) * 8ULL;
            if (offset == 0) {
                wind_emit_inst(compiler, "STR NR1 TPR");
            } else {
                wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", TPR NR7", offset);
                wind_emit_inst(compiler, "STR NR1 NR7");
            }
        }
    }
    for (unsigned index = 0; index < arg_count && index < 6; index++) {
        int destination = NR1 + (int)index;
        int scratch = destination == NR6 ? NR7 : NR6;
        if (!wind_emit_operand_to_reg(compiler, frame, destination, LLVMGetArgOperand(inst, index), scratch)) {
            return false;
        }
    }

    FunctionInfo *callee_info = NULL;
    if (direct_function != NULL) {
        callee_info = wind_find_function(compiler, direct_function);
        if (callee_info == NULL) {
            size_t name_length = 0;
            const char *callee_name = LLVMGetValueName2(direct_function, &name_length);
            wind_error(compiler, "call to undefined function '%.*s'",
                (int)name_length, callee_name != NULL ? callee_name : "?");
            return false;
        }
        wind_emit_inst(compiler, "SADD 8, NIP LR");
        wind_emit_inst(compiler, "JMP %s", callee_info->label);
    } else {
        LLVMValueKind callee_kind = LLVMGetValueKind(callee);
        if (callee_kind == LLVMInstructionValueKind || callee_kind == LLVMArgumentValueKind) {
            SlotEntry *entry = wind_require_entry(frame, callee, "indirect call target");
            if (entry == NULL) {
                return false;
            }
            wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR NR7", entry->value_offset);
            wind_emit_inst(compiler, "LOAD NR7 NR7");
        } else {
            uint64_t address = 0;
            char label[WIND_LABEL_MAX];
            label[0] = '\0';
            if (!wind_const_pointer_value(compiler, callee, &address, label, sizeof(label))) {
                return false;
            }
            if (label[0] != '\0') {
                wind_error(compiler, "unexpected function label in indirect call");
                return false;
            }
            if (address > 0xFFFFFFFFULL) {
                wind_error(compiler, "indirect call constant address exceeds 32-bit range");
                return false;
            }
            wind_emit_inst(compiler, "SSUB NR7, NR7 NR7");
            wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", NR7 NR7", address);
        }
        wind_emit_inst(compiler, "SADD 8, NIP LR");
        wind_emit_inst(compiler, "JMP NR7");
    }

    if (stack_bytes > 0) {
        wind_emit_inst(compiler, "SADD TPR, 0x%" PRIx64 " TPR", stack_bytes);
    }
    if (LLVMGetTypeKind(return_type) != LLVMVoidTypeKind) {
        SlotEntry *entry = wind_require_entry(frame, inst, "call result");
        if (entry == NULL) {
            return false;
        }
        int bits = wind_type_bit_width(return_type);
        if (bits > 0 && bits < 64) {
            wind_emit_mask_width(compiler, NR1, bits);
        }
        wind_emit_store_slot(compiler, NR1, entry->value_offset);
    }
    return true;
}
