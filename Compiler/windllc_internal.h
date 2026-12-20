#ifndef WINDLLC_INTERNAL_H
#define WINDLLC_INTERNAL_H

#include "./windllc.h"

typedef struct SlotEntry {
    LLVMValueRef value;
    bool has_value_slot;
    uint64_t value_offset;
    bool has_phi_temp;
    uint64_t phi_temp_offset;
    bool has_alloca;
    uint64_t alloca_offset;
    uint64_t alloca_size;
    uint32_t alloca_alignment;
    LLVMTypeRef alloca_type;
} SlotEntry;

typedef struct Frame {
    Compiler *compiler;
    FunctionInfo *function_info;
    LLVMValueRef function;
    size_t function_index;
    SlotEntry *entries;
    size_t entry_count;
    size_t entry_capacity;
    LLVMBasicBlockRef *blocks;
    size_t block_count;
    uint64_t scratch_offsets[4];
    uint64_t frame_size;
} Frame;

bool wind_type_is_scalar_supported(Compiler *compiler, LLVMTypeRef type, const char *context);
SlotEntry *wind_require_entry(Frame *frame, LLVMValueRef value, const char *what);
bool wind_emit_operand_to_reg(
    Compiler *compiler,
    Frame *frame,
    int destination,
    LLVMValueRef value,
    int scratch
);
bool wind_emit_call_instruction(Compiler *compiler, Frame *frame, LLVMValueRef inst);

#endif
