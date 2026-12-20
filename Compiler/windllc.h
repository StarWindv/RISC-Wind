#ifndef WINDLLC_H
#define WINDLLC_H

#include <llvm-c/Core.h>
#include <llvm-c/Target.h>

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "../CPU/register.h"

#define WIND_LABEL_MAX 128U
#define WIND_ERROR_MAX 512U

typedef struct StringBuilder {
    char *data;
    size_t length;
    size_t capacity;
} StringBuilder;

typedef struct FunctionInfo {
    LLVMValueRef value;
    char *name;
    char label[WIND_LABEL_MAX];
    uint64_t table_address;
} FunctionInfo;

typedef struct GlobalInfo {
    LLVMValueRef value;
    char *name;
    char label[WIND_LABEL_MAX];
    uint64_t address;
    uint64_t size;
    uint32_t alignment;
} GlobalInfo;

typedef struct Compiler {
    LLVMModuleRef module;
    LLVMContextRef context;
    LLVMTargetDataRef target_data;
    StringBuilder code;
    StringBuilder data;
    FunctionInfo *functions;
    size_t function_count;
    size_t function_capacity;
    GlobalInfo *globals;
    size_t global_count;
    size_t global_capacity;
    uint64_t code_base;
    uint64_t data_base;
    uint64_t stack_top;
    uint64_t function_table_base;
    uint64_t code_end;
    bool has_start;
    const char *start_symbol;
    int label_counter;
    bool failed;
    char error[WIND_ERROR_MAX];
} Compiler;

void wind_error(Compiler *compiler, const char *format, ...);
void sb_append(StringBuilder *builder, const char *text);
void sb_appendf(StringBuilder *builder, const char *format, ...);
void wind_emit_raw(Compiler *compiler, const char *format, ...);
void wind_emit_inst(Compiler *compiler, const char *format, ...);
const char *wind_reg_name(int reg);

uint64_t wind_align_up(uint64_t value, uint64_t alignment);
uint64_t wind_type_abi_size(Compiler *compiler, LLVMTypeRef type);
uint32_t wind_type_abi_alignment(Compiler *compiler, LLVMTypeRef type);
int wind_type_bit_width(LLVMTypeRef type);
LLVMTypeRef wind_array_element_type(LLVMTypeRef type);

FunctionInfo *wind_find_function(Compiler *compiler, LLVMValueRef value);
FunctionInfo *wind_find_function_by_name(Compiler *compiler, const char *name);
GlobalInfo *wind_find_global(Compiler *compiler, LLVMValueRef value);

bool wind_collect_module(Compiler *compiler);
bool wind_layout_data(Compiler *compiler);
bool wind_emit_data_section(Compiler *compiler);
bool wind_emit_code_section(Compiler *compiler);
bool wind_lower_function(Compiler *compiler, size_t function_index);

bool wind_const_pointer_value(
    Compiler *compiler,
    LLVMValueRef value,
    uint64_t *address,
    char *function_label,
    size_t function_label_size
);

#endif
