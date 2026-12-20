#include "./windllc.h"

#include <llvm-c/IRReader.h>

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

static const char *const register_names[16] = {
    "MR", "NR1", "NR2", "NR3", "NR4", "NR5", "NR6", "NR7",
    "NR8", "NR9", "NRA", "TPR", "BPR", "LR", "NIP", "FPR",
};

const char *wind_reg_name(int reg) {
    if (reg < 0 || reg >= 16) {
        return "MR";
    }
    return register_names[reg];
}

void sb_append(StringBuilder *builder, const char *text) {
    size_t length = strlen(text);
    if (builder->length + length + 1 > builder->capacity) {
        size_t capacity = builder->capacity == 0 ? 4096 : builder->capacity;
        while (capacity < builder->length + length + 1) {
            capacity *= 2;
        }
        char *new_data = realloc(builder->data, capacity);
        if (new_data == NULL) {
            return;
        }
        builder->data = new_data;
        builder->capacity = capacity;
    }
    memcpy(builder->data + builder->length, text, length);
    builder->length += length;
    builder->data[builder->length] = '\0';
}

void sb_appendf(StringBuilder *builder, const char *format, ...) {
    char buffer[1024];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(buffer)) {
        length = (int)(sizeof(buffer) - 1);
    }
    buffer[length] = '\0';
    sb_append(builder, buffer);
}

void wind_error(Compiler *compiler, const char *format, ...) {
    if (compiler->failed) {
        return;
    }
    compiler->failed = true;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(compiler->error, sizeof(compiler->error), format, arguments);
    va_end(arguments);
}

void wind_emit_raw(Compiler *compiler, const char *format, ...) {
    char buffer[1024];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(buffer)) {
        length = (int)(sizeof(buffer) - 1);
    }
    buffer[length] = '\0';
    sb_append(&compiler->code, buffer);
    sb_append(&compiler->code, "\n");
}

void wind_emit_inst(Compiler *compiler, const char *format, ...) {
    char buffer[1024];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(buffer)) {
        length = (int)(sizeof(buffer) - 1);
    }
    buffer[length] = '\0';
    sb_append(&compiler->code, "    ");
    sb_append(&compiler->code, buffer);
    sb_append(&compiler->code, "\n");
    compiler->code_end += 8ULL;
}

uint64_t wind_align_up(uint64_t value, uint64_t alignment) {
    if (alignment <= 1) {
        return value;
    }
    return (value + alignment - 1ULL) & ~(alignment - 1ULL);
}

uint64_t wind_type_abi_size(Compiler *compiler, LLVMTypeRef type) {
    if (type == NULL) {
        return 0;
    }
    return LLVMABISizeOfType(compiler->target_data, type);
}

uint32_t wind_type_abi_alignment(Compiler *compiler, LLVMTypeRef type) {
    if (type == NULL) {
        return 1;
    }
    unsigned alignment = LLVMABIAlignmentOfType(compiler->target_data, type);
    return alignment == 0 ? 1U : alignment;
}

int wind_type_bit_width(LLVMTypeRef type) {
    if (type == NULL) {
        return -1;
    }
    LLVMTypeKind kind = LLVMGetTypeKind(type);
    if (kind == LLVMIntegerTypeKind) {
        return (int)LLVMGetIntTypeWidth(type);
    }
    if (kind == LLVMPointerTypeKind) {
        return 64;
    }
    return -1;
}

LLVMTypeRef wind_array_element_type(LLVMTypeRef type) {
    return LLVMGetElementType(type);
}

static char *copy_name(LLVMValueRef value, size_t *length_out) {
    size_t length = 0;
    const char *name = LLVMGetValueName2(value, &length);
    char *copy = malloc(length + 1);
    if (copy == NULL) {
        return NULL;
    }
    if (name != NULL && length > 0) {
        memcpy(copy, name, length);
    }
    copy[length] = '\0';
    if (length_out != NULL) {
        *length_out = length;
    }
    return copy;
}

static void make_label(char *out, size_t out_size, const char *prefix, size_t index, const char *name) {
    size_t position = (size_t)snprintf(out, out_size, "%s%zu_", prefix, index);
    if (position >= out_size) {
        position = out_size - 1;
    }
    if (name != NULL) {
        for (size_t i = 0; name[i] != '\0' && position + 1 < out_size; i++) {
            char c = name[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
                out[position++] = c;
            } else {
                out[position++] = '_';
            }
        }
    }
    if (position == 0 || out[position - 1] == '_') {
        if (position + 1 < out_size) {
            out[position++] = 'x';
        }
    }
    out[position] = '\0';
}

FunctionInfo *wind_find_function(Compiler *compiler, LLVMValueRef value) {
    for (size_t index = 0; index < compiler->function_count; index++) {
        if (compiler->functions[index].value == value) {
            return &compiler->functions[index];
        }
    }
    return NULL;
}

FunctionInfo *wind_find_function_by_name(Compiler *compiler, const char *name) {
    for (size_t index = 0; index < compiler->function_count; index++) {
        if (strcmp(compiler->functions[index].name, name) == 0) {
            return &compiler->functions[index];
        }
    }
    return NULL;
}

GlobalInfo *wind_find_global(Compiler *compiler, LLVMValueRef value) {
    for (size_t index = 0; index < compiler->global_count; index++) {
        if (compiler->globals[index].value == value) {
            return &compiler->globals[index];
        }
    }
    return NULL;
}

static bool add_function(Compiler *compiler, LLVMValueRef function) {
    if (compiler->function_count == compiler->function_capacity) {
        size_t capacity = compiler->function_capacity == 0 ? 16 : compiler->function_capacity * 2;
        FunctionInfo *items = realloc(compiler->functions, capacity * sizeof(FunctionInfo));
        if (items == NULL) {
            wind_error(compiler, "out of memory");
            return false;
        }
        compiler->functions = items;
        compiler->function_capacity = capacity;
    }
    FunctionInfo *info = &compiler->functions[compiler->function_count];
    memset(info, 0, sizeof(*info));
    info->value = function;
    info->name = copy_name(function, NULL);
    if (info->name == NULL) {
        wind_error(compiler, "out of memory");
        return false;
    }
    make_label(info->label, sizeof(info->label), "F", compiler->function_count, info->name);
    compiler->function_count++;
    return true;
}

static bool add_global(Compiler *compiler, LLVMValueRef global) {
    if (compiler->global_count == compiler->global_capacity) {
        size_t capacity = compiler->global_capacity == 0 ? 16 : compiler->global_capacity * 2;
        GlobalInfo *items = realloc(compiler->globals, capacity * sizeof(GlobalInfo));
        if (items == NULL) {
            wind_error(compiler, "out of memory");
            return false;
        }
        compiler->globals = items;
        compiler->global_capacity = capacity;
    }
    GlobalInfo *info = &compiler->globals[compiler->global_count];
    memset(info, 0, sizeof(*info));
    info->value = global;
    info->name = copy_name(global, NULL);
    if (info->name == NULL) {
        wind_error(compiler, "out of memory");
        return false;
    }
    make_label(info->label, sizeof(info->label), "G", compiler->global_count, info->name);
    compiler->global_count++;
    return true;
}

bool wind_collect_module(Compiler *compiler) {
    for (LLVMValueRef fn = LLVMGetFirstFunction(compiler->module); fn != NULL; fn = LLVMGetNextFunction(fn)) {
        if (LLVMGetFirstBasicBlock(fn) == NULL) {
            continue;
        }
        if (!add_function(compiler, fn)) {
            return false;
        }
    }
    for (LLVMValueRef gv = LLVMGetFirstGlobal(compiler->module); gv != NULL; gv = LLVMGetNextGlobal(gv)) {
        if (LLVMIsDeclaration(gv)) {
            continue;
        }
        if (!add_global(compiler, gv)) {
            return false;
        }
    }
    return true;
}

bool wind_layout_data(Compiler *compiler) {
    uint64_t cursor = compiler->data_base;
    for (size_t index = 0; index < compiler->global_count; index++) {
        GlobalInfo *info = &compiler->globals[index];
        LLVMTypeRef type = LLVMGlobalGetValueType(info->value);
        uint64_t size = wind_type_abi_size(compiler, type);
        uint32_t alignment = wind_type_abi_alignment(compiler, type);
        unsigned explicit_alignment = LLVMGetAlignment(info->value);
        if (explicit_alignment > alignment) {
            alignment = explicit_alignment;
        }
        if (alignment == 0) {
            alignment = 1;
        }
        cursor = wind_align_up(cursor, alignment);
        info->address = cursor;
        info->size = size == 0 ? 1 : size;
        info->alignment = alignment;
        cursor += info->size;
    }
    compiler->function_table_base = wind_align_up(cursor, 8);
    cursor = compiler->function_table_base + (uint64_t)compiler->function_count * 8ULL;
    for (size_t index = 0; index < compiler->function_count; index++) {
        compiler->functions[index].table_address = compiler->function_table_base + (uint64_t)index * 8ULL;
    }
    if (cursor > 0xFFFFFFFFULL) {
        wind_error(compiler, "data layout exceeds 32-bit addressable image range");
        return false;
    }
    return true;
}

typedef struct FixupEntry {
    uint64_t offset;
    char label[WIND_LABEL_MAX];
} FixupEntry;

typedef struct FixupList {
    FixupEntry *items;
    size_t count;
    size_t capacity;
} FixupList;

static bool add_fixup(Compiler *compiler, FixupList *fixups, uint64_t offset, const char *label) {
    if (fixups->count == fixups->capacity) {
        size_t capacity = fixups->capacity == 0 ? 8 : fixups->capacity * 2;
        FixupEntry *items = realloc(fixups->items, capacity * sizeof(FixupEntry));
        if (items == NULL) {
            wind_error(compiler, "out of memory");
            return false;
        }
        fixups->items = items;
        fixups->capacity = capacity;
    }
    FixupEntry *entry = &fixups->items[fixups->count++];
    memset(entry, 0, sizeof(*entry));
    entry->offset = offset;
    snprintf(entry->label, sizeof(entry->label), "%s", label);
    return true;
}

static void write_le_value(uint8_t *buffer, uint64_t offset, uint64_t value, size_t bytes) {
    for (size_t index = 0; index < bytes; index++) {
        buffer[offset + index] = (uint8_t)(value >> (index * 8));
    }
}

static bool wind_constant_gep_offset(
    Compiler *compiler,
    LLVMTypeRef source_type,
    LLVMValueRef *indices,
    unsigned count,
    int64_t *offset_out
) {
    LLVMTypeRef current = source_type;
    int64_t total = 0;
    for (unsigned index = 0; index < count; index++) {
        LLVMValueRef value = indices[index];
        if (LLVMGetValueKind(value) != LLVMConstantIntValueKind) {
            wind_error(compiler, "constant GEP contains non-constant index");
            return false;
        }
        int64_t index_value = (int64_t)LLVMConstIntGetSExtValue(value);
        LLVMTypeKind kind = LLVMGetTypeKind(current);
        if (kind == LLVMStructTypeKind) {
            if (index_value < 0) {
                wind_error(compiler, "negative struct field index");
                return false;
            }
            total += (int64_t)LLVMOffsetOfElement(compiler->target_data, current, (unsigned)index_value);
            current = LLVMStructGetTypeAtIndex(current, (unsigned)index_value);
        } else {
            uint64_t stride = wind_type_abi_size(compiler, current);
            total += index_value * (int64_t)stride;
            if (kind == LLVMArrayTypeKind || kind == LLVMVectorTypeKind) {
                current = wind_array_element_type(current);
            }
        }
    }
    *offset_out = total;
    return true;
}

static bool eval_constant_pointer_internal(
    Compiler *compiler,
    LLVMValueRef value,
    uint64_t *address,
    char *function_label,
    size_t function_label_size
) {
    if (function_label != NULL && function_label_size > 0) {
        function_label[0] = '\0';
    }
    LLVMValueKind kind = LLVMGetValueKind(value);
    if (kind == LLVMGlobalVariableValueKind) {
        GlobalInfo *global = wind_find_global(compiler, value);
        if (global == NULL) {
            size_t name_length = 0;
            const char *name = LLVMGetValueName2(value, &name_length);
            wind_error(compiler, "reference to undefined global '%.*s'",
                (int)name_length, name != NULL ? name : "?");
            return false;
        }
        *address = global->address;
        return true;
    }
    if (kind == LLVMFunctionValueKind) {
        FunctionInfo *function = wind_find_function(compiler, value);
        if (function == NULL) {
            wind_error(compiler, "reference to undefined function");
            return false;
        }
        if (function_label == NULL || function_label_size == 0) {
            wind_error(compiler, "function address requires a label");
            return false;
        }
        snprintf(function_label, function_label_size, "%s", function->label);
        *address = 0;
        return true;
    }
    if (kind == LLVMConstantPointerNullValueKind
        || kind == LLVMUndefValueValueKind
        || kind == LLVMPoisonValueValueKind
        || kind == LLVMConstantAggregateZeroValueKind) {
        *address = 0;
        return true;
    }
    if (kind == LLVMConstantIntValueKind) {
        *address = (uint64_t)LLVMConstIntGetZExtValue(value);
        return true;
    }
    if (kind == LLVMConstantExprValueKind) {
        LLVMOpcode opcode = LLVMGetConstOpcode(value);
        if (opcode == LLVMBitCast || opcode == LLVMPtrToInt || opcode == LLVMIntToPtr || opcode == LLVMAddrSpaceCast) {
            return eval_constant_pointer_internal(
                compiler,
                LLVMGetOperand(value, 0),
                address,
                function_label,
                function_label_size
            );
        }
        if (opcode == LLVMGetElementPtr) {
            uint64_t base_address = 0;
            char base_label[WIND_LABEL_MAX];
            base_label[0] = '\0';
            if (!eval_constant_pointer_internal(compiler, LLVMGetOperand(value, 0), &base_address, base_label, sizeof(base_label))) {
                return false;
            }
            if (base_label[0] != '\0') {
                wind_error(compiler, "GEP on function address is not supported in constant initializer");
                return false;
            }
            unsigned operand_count = (unsigned)LLVMGetNumOperands(value);
            LLVMValueRef *indices = NULL;
            if (operand_count > 1) {
                indices = malloc((operand_count - 1) * sizeof(LLVMValueRef));
                if (indices == NULL) {
                    wind_error(compiler, "out of memory");
                    return false;
                }
                for (unsigned index = 1; index < operand_count; index++) {
                    indices[index - 1] = LLVMGetOperand(value, index);
                }
            }
            int64_t offset = 0;
            bool ok = wind_constant_gep_offset(
                compiler,
                LLVMGetGEPSourceElementType(value),
                indices,
                operand_count > 0 ? operand_count - 1 : 0,
                &offset
            );
            free(indices);
            if (!ok) {
                return false;
            }
            *address = base_address + (uint64_t)offset;
            return true;
        }
        if (opcode == LLVMAdd || opcode == LLVMSub) {
            uint64_t left = 0;
            uint64_t right = 0;
            if (!eval_constant_pointer_internal(compiler, LLVMGetOperand(value, 0), &left, NULL, 0)
                || !eval_constant_pointer_internal(compiler, LLVMGetOperand(value, 1), &right, NULL, 0)) {
                return false;
            }
            *address = opcode == LLVMAdd ? left + right : left - right;
            return true;
        }
    }
    wind_error(compiler, "unsupported constant pointer/global initializer expression");
    return false;
}

bool wind_const_pointer_value(
    Compiler *compiler,
    LLVMValueRef value,
    uint64_t *address,
    char *function_label,
    size_t function_label_size
) {
    return eval_constant_pointer_internal(compiler, value, address, function_label, function_label_size);
}

static bool fill_initializer(
    Compiler *compiler,
    uint8_t *buffer,
    uint64_t buffer_size,
    uint64_t base_offset,
    LLVMTypeRef type,
    LLVMValueRef initializer,
    FixupList *fixups
) {
    if (initializer == NULL) {
        return true;
    }
    LLVMValueKind kind = LLVMGetValueKind(initializer);
    if (kind == LLVMUndefValueValueKind
        || kind == LLVMPoisonValueValueKind
        || kind == LLVMConstantAggregateZeroValueKind
        || kind == LLVMConstantPointerNullValueKind) {
        return true;
    }
    LLVMTypeKind type_kind = LLVMGetTypeKind(type);
    if (type_kind == LLVMIntegerTypeKind) {
        if (kind == LLVMConstantIntValueKind) {
            unsigned bits = LLVMGetIntTypeWidth(type);
            size_t bytes = bits == 0 ? 1 : (bits + 7) / 8;
            if (base_offset + bytes <= buffer_size) {
                uint64_t value = (uint64_t)LLVMConstIntGetZExtValue(initializer);
                write_le_value(buffer, base_offset, value, bytes);
            }
            return true;
        }
        wind_error(compiler, "unsupported integer global initializer");
        return false;
    }
    if (type_kind == LLVMPointerTypeKind) {
        uint64_t address = 0;
        char function_label[WIND_LABEL_MAX];
        function_label[0] = '\0';
        if (!eval_constant_pointer_internal(compiler, initializer, &address, function_label, sizeof(function_label))) {
            return false;
        }
        if (function_label[0] != '\0') {
            return add_fixup(compiler, fixups, base_offset, function_label);
        }
        if (base_offset + 8 <= buffer_size) {
            write_le_value(buffer, base_offset, address, 8);
        }
        return true;
    }
    if (type_kind == LLVMArrayTypeKind || type_kind == LLVMVectorTypeKind) {
        LLVMTypeRef element_type = wind_array_element_type(type);
        uint64_t count = type_kind == LLVMArrayTypeKind ? LLVMGetArrayLength2(type) : 0;
        uint64_t stride = wind_type_abi_size(compiler, element_type);
        if (kind == LLVMConstantDataArrayValueKind && LLVMIsConstantString(initializer)) {
            size_t length = 0;
            const char *string = LLVMGetAsString(initializer, &length);
            if (string != NULL && base_offset + length <= buffer_size) {
                memcpy(buffer + base_offset, string, length);
            }
            return true;
        }
        if (kind == LLVMConstantAggregateZeroValueKind) {
            return true;
        }
        for (uint64_t index = 0; index < count; index++) {
            LLVMValueRef element = LLVMGetAggregateElement(initializer, (unsigned)index);
            if (element == NULL) {
                wind_error(compiler, "cannot extract constant array element");
                return false;
            }
            if (!fill_initializer(compiler, buffer, buffer_size, base_offset + index * stride, element_type, element, fixups)) {
                return false;
            }
        }
        return true;
    }
    if (type_kind == LLVMStructTypeKind) {
        unsigned count = LLVMCountStructElementTypes(type);
        for (unsigned index = 0; index < count; index++) {
            LLVMValueRef element = LLVMGetAggregateElement(initializer, index);
            if (element == NULL) {
                wind_error(compiler, "cannot extract constant struct element");
                return false;
            }
            LLVMTypeRef element_type = LLVMStructGetTypeAtIndex(type, index);
            uint64_t offset = LLVMOffsetOfElement(compiler->target_data, type, index);
            if (!fill_initializer(compiler, buffer, buffer_size, base_offset + offset, element_type, element, fixups)) {
                return false;
            }
        }
        return true;
    }
    wind_error(compiler, "unsupported global initializer type kind");
    return false;
}

static int compare_fixups(const void *left, const void *right) {
    const FixupEntry *a = (const FixupEntry *)left;
    const FixupEntry *b = (const FixupEntry *)right;
    if (a->offset < b->offset) {
        return -1;
    }
    if (a->offset > b->offset) {
        return 1;
    }
    return 0;
}

static void emit_zero_data(Compiler *compiler, uint64_t count) {
    while (count > 0) {
        uint64_t chunk = count > 16 ? 16 : count;
        sb_append(&compiler->data, "@[byte(1)] ");
        for (uint64_t index = 0; index < chunk; index++) {
            if (index > 0) {
                sb_append(&compiler->data, ", ");
            }
            sb_append(&compiler->data, "0");
        }
        sb_append(&compiler->data, "\n");
        count -= chunk;
    }
}

static void emit_initializer_bytes(Compiler *compiler, const uint8_t *bytes, uint64_t size, FixupList *fixups) {
    if (fixups->count > 1) {
        qsort(fixups->items, fixups->count, sizeof(FixupEntry), compare_fixups);
    }
    uint64_t cursor = 0;
    size_t fixup_index = 0;
    while (cursor < size) {
        if (fixup_index < fixups->count && fixups->items[fixup_index].offset == cursor) {
            sb_appendf(&compiler->data, "@[byte(8)] %s\n", fixups->items[fixup_index].label);
            cursor += 8;
            fixup_index++;
            continue;
        }
        uint64_t run_end = size;
        if (fixup_index < fixups->count && fixups->items[fixup_index].offset < run_end) {
            run_end = fixups->items[fixup_index].offset;
        }
        while (cursor < run_end) {
            uint64_t chunk = run_end - cursor;
            if (chunk > 16) {
                chunk = 16;
            }
            sb_append(&compiler->data, "@[byte(1)] ");
            for (uint64_t index = 0; index < chunk; index++) {
                if (index > 0) {
                    sb_append(&compiler->data, ", ");
                }
                sb_appendf(&compiler->data, "%u", (unsigned)bytes[cursor + index]);
            }
            sb_append(&compiler->data, "\n");
            cursor += chunk;
        }
    }
}

bool wind_emit_data_section(Compiler *compiler) {
    bool has_data = compiler->global_count > 0 || compiler->function_count > 0;
    if (!has_data) {
        return true;
    }
    sb_appendf(&compiler->data, "@[set_locate(target=0x%" PRIx64 ")]\n", compiler->data_base);
    sb_append(&compiler->data, "@[data(init=true, permission=\"rw\")]\n");
    uint64_t cursor = compiler->data_base;
    for (size_t index = 0; index < compiler->global_count; index++) {
        GlobalInfo *global = &compiler->globals[index];
        if (global->address < cursor) {
            wind_error(compiler, "global layout is not monotonic");
            return false;
        }
        if (global->address > cursor) {
            emit_zero_data(compiler, global->address - cursor);
            cursor = global->address;
        }
        sb_appendf(&compiler->data, "%s:\n", global->label);
        uint8_t *buffer = calloc(1, (size_t)global->size);
        if (buffer == NULL) {
            wind_error(compiler, "out of memory");
            return false;
        }
        FixupList fixups;
        memset(&fixups, 0, sizeof(fixups));
        LLVMTypeRef type = LLVMGlobalGetValueType(global->value);
        LLVMValueRef initializer = LLVMGetInitializer(global->value);
        bool ok = fill_initializer(compiler, buffer, global->size, 0, type, initializer, &fixups);
        if (ok) {
            emit_initializer_bytes(compiler, buffer, global->size, &fixups);
        }
        free(fixups.items);
        free(buffer);
        if (!ok) {
            return false;
        }
        cursor += global->size;
    }
    if (compiler->function_table_base < cursor) {
        wind_error(compiler, "function table overlaps global data");
        return false;
    }
    if (compiler->function_table_base > cursor) {
        emit_zero_data(compiler, compiler->function_table_base - cursor);
        cursor = compiler->function_table_base;
    }
    for (size_t index = 0; index < compiler->function_count; index++) {
        sb_appendf(&compiler->data, "@[byte(8)] %s\n", compiler->functions[index].label);
        cursor += 8;
    }
    return true;
}

bool wind_emit_code_section(Compiler *compiler) {
    compiler->code_end = compiler->code_base;
    sb_appendf(&compiler->code, "@[set_locate(target=0x%" PRIx64 ")]\n", compiler->code_base);
    sb_append(&compiler->code, "@[code]\n");
    if (compiler->has_start) {
        FunctionInfo *entry = wind_find_function_by_name(compiler, compiler->start_symbol);
        if (entry == NULL) {
            wind_error(compiler, "start function '%s' is not defined", compiler->start_symbol);
            return false;
        }
        sb_append(&compiler->code, "_start:\n");
        wind_emit_inst(compiler, "SSUB TPR, TPR TPR");
        wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", TPR TPR", compiler->stack_top);
        wind_emit_inst(compiler, "SADD 8, NIP LR");
        wind_emit_inst(compiler, "JMP %s", entry->label);
        wind_emit_inst(compiler, "HALT");
    }
    for (size_t index = 0; index < compiler->function_count; index++) {
        if (!wind_lower_function(compiler, index)) {
            return false;
        }
    }
    if (compiler->code_end > compiler->data_base) {
        wind_error(compiler, "generated code overlaps data base (%#" PRIx64 " > %#" PRIx64 ")",
            compiler->code_end, compiler->data_base);
        return false;
    }
    return true;
}

static void compiler_cleanup(Compiler *compiler) {
    for (size_t index = 0; index < compiler->function_count; index++) {
        free(compiler->functions[index].name);
    }
    for (size_t index = 0; index < compiler->global_count; index++) {
        free(compiler->globals[index].name);
    }
    free(compiler->functions);
    free(compiler->globals);
    free(compiler->code.data);
    free(compiler->data.data);
    if (compiler->module != NULL) {
        LLVMDisposeModule(compiler->module);
    }
    if (compiler->context != NULL) {
        LLVMContextDispose(compiler->context);
    }
}

static bool parse_u64(const char *text, uint64_t *value) {
    if (text == NULL || text[0] == '\0') {
        return false;
    }
    char *end = NULL;
    unsigned long long parsed = strtoull(text, &end, 0);
    if (end == NULL || *end != '\0') {
        return false;
    }
    *value = (uint64_t)parsed;
    return true;
}

static void print_usage(void) {
    fprintf(stderr,
        "usage: windllc <input.ll> -o <output.s> [--code-base <addr>] [--data-base <addr>]"
        " [--stack-top <addr>] [--start <entry-symbol>]\n");
}

int main(int argc, char **argv) {
    const char *input_path = NULL;
    const char *output_path = NULL;
    Compiler compiler;
    memset(&compiler, 0, sizeof(compiler));
    compiler.code_base = 0x1000ULL;
    compiler.data_base = 0x8000ULL;
    compiler.stack_top = 0x1F000ULL;

    for (int index = 1; index < argc; index++) {
        if (strcmp(argv[index], "-o") == 0 && index + 1 < argc) {
            output_path = argv[++index];
        } else if (strcmp(argv[index], "--code-base") == 0 && index + 1 < argc) {
            if (!parse_u64(argv[++index], &compiler.code_base)) {
                print_usage();
                return 1;
            }
        } else if (strcmp(argv[index], "--data-base") == 0 && index + 1 < argc) {
            if (!parse_u64(argv[++index], &compiler.data_base)) {
                print_usage();
                return 1;
            }
        } else if (strcmp(argv[index], "--stack-top") == 0 && index + 1 < argc) {
            if (!parse_u64(argv[++index], &compiler.stack_top)) {
                print_usage();
                return 1;
            }
        } else if (strcmp(argv[index], "--start") == 0 && index + 1 < argc) {
            compiler.has_start = true;
            compiler.start_symbol = argv[++index];
        } else if (argv[index][0] != '-' && input_path == NULL) {
            input_path = argv[index];
        } else {
            print_usage();
            return 1;
        }
    }
    if (input_path == NULL || output_path == NULL) {
        print_usage();
        return 1;
    }
    if (compiler.data_base < compiler.code_base) {
        fprintf(stderr, "windllc: data base must not be below code base\n");
        return 1;
    }
    if (compiler.code_base > 0xFFFFFFFFULL || compiler.data_base > 0xFFFFFFFFULL || compiler.stack_top > 0xFFFFFFFFULL) {
        fprintf(stderr, "windllc: addresses above 32 bits are not supported yet\n");
        return 1;
    }

    LLVMMemoryBufferRef buffer = NULL;
    char *message = NULL;
    if (LLVMCreateMemoryBufferWithContentsOfFile(input_path, &buffer, &message) != 0) {
        fprintf(stderr, "windllc: cannot read '%s': %s\n", input_path, message != NULL ? message : "unknown error");
        if (message != NULL) {
            LLVMDisposeMessage(message);
        }
        return 1;
    }
    compiler.context = LLVMContextCreate();
    if (LLVMParseIRInContext(compiler.context, buffer, &compiler.module, &message) != 0) {
        fprintf(stderr, "windllc: failed to parse IR: %s\n", message != NULL ? message : "unknown error");
        if (message != NULL) {
            LLVMDisposeMessage(message);
        }
        LLVMContextDispose(compiler.context);
        return 1;
    }
    compiler.target_data = LLVMGetModuleDataLayout(compiler.module);

    bool success = wind_collect_module(&compiler)
        && wind_layout_data(&compiler)
        && wind_emit_code_section(&compiler)
        && wind_emit_data_section(&compiler);
    if (!success) {
        fprintf(stderr, "windllc: %s\n", compiler.error[0] != '\0' ? compiler.error : "compilation failed");
        compiler_cleanup(&compiler);
        return 1;
    }
    FILE *output = fopen(output_path, "wb");
    if (output == NULL) {
        fprintf(stderr, "windllc: cannot open output '%s'\n", output_path);
        compiler_cleanup(&compiler);
        return 1;
    }
    bool write_ok = true;
    if (compiler.code.length > 0) {
        write_ok = fwrite(compiler.code.data, 1, compiler.code.length, output) == compiler.code.length;
    }
    if (write_ok && compiler.data.length > 0) {
        write_ok = fwrite(compiler.data.data, 1, compiler.data.length, output) == compiler.data.length;
    }
    if (fclose(output) != 0) {
        write_ok = false;
    }
    if (!write_ok) {
        fprintf(stderr, "windllc: failed to write output '%s'\n", output_path);
        compiler_cleanup(&compiler);
        return 1;
    }
    compiler_cleanup(&compiler);
    return 0;
}
