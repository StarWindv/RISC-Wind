#ifndef ASSEMBLER_INTERNAL_H
#define ASSEMBLER_INTERNAL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <inttypes.h>

#include "../CPU/opcode.h"
#include "../CPU/register.h"
#include "../CPU/inst.h"
#include "../CPU/system.h"
#include "../Image/image_format.h"

#define ASM_NAME_MAX 64U
#define ASM_MAX_OPERANDS 8U
#define ASM_SCRATCH_NONE 0xFFU
#define ASM_MAX_IMMEDIATE 0xFFFFFFFFULL
#define ASM_FIXUP_JUMP 0U
#define ASM_FIXUP_DATA 1U
#define ASM_FIXUP_DATA_LOW 2U
#define ASM_FIXUP_DATA_HIGH 3U

enum AssemblerSectionKind {
    SECTION_CODE = 0,
    SECTION_DATA = 1,
};

struct AddressExpression {
    bool has_register;
    uint8_t base_register;
    int64_t offset;
};

struct VariableSymbol {
    char name[ASM_NAME_MAX];
    uint8_t condition_register;
    struct AddressExpression source;
};

struct Segment;

struct LabelSymbol {
    char name[ASM_NAME_MAX];
    uint64_t address;
    struct Segment *segment;
    uint64_t offset;
    bool exported;
};

struct Segment {
    char name[ASM_NAME_MAX];
    uint64_t start_address;
    uint64_t size;
    uint64_t capacity;
    uint8_t *bytes;
    uint32_t flags;
    uint32_t alignment;
    bool initialized;
    struct Segment *next;
};

struct JumpFixup {
    struct Segment *segment;
    uint64_t byte_offset;
    uint64_t instruction_address;
    char label[ASM_NAME_MAX];
    uint64_t base_word;
    int64_t addend;
    uint32_t kind;
    uint32_t width;
};

struct Assembler {
    char *error;
    size_t error_size;
    bool failed;
    int line_number;

    struct VariableSymbol *variables;
    size_t variable_count;
    size_t variable_capacity;

    struct LabelSymbol *labels;
    size_t label_count;
    size_t label_capacity;

    struct Segment *segments_head;
    struct Segment *segments_tail;
    struct Segment *current_segment;

    struct JumpFixup *fixups;
    size_t fixup_count;
    size_t fixup_capacity;

    char **weak_imports;
    size_t weak_import_count;
    size_t weak_import_capacity;

    uint64_t location;
    enum AssemblerSectionKind current_kind;
    uint32_t current_permission;
    bool current_initialized;
    char current_section_name[ASM_NAME_MAX];
    bool relocatable;
    bool pending_export;
    int pending_export_line;
};

struct ResolvedOperand {
    enum {
        OPERAND_REGISTER = 0,
        OPERAND_IMMEDIATE = 1,
        OPERAND_VARIABLE = 2,
    } kind;
    uint8_t reg;
    uint64_t immediate;
    struct VariableSymbol *variable;
};

struct MemoryAddressPlan {
    uint8_t address_register;
    uint8_t borrowed_register;
};

void asm_error(struct Assembler *a, const char *format, ...);
char *asm_trim(char *text);
bool asm_equals_ignore_case(const char *left, const char *right);
bool asm_is_identifier(const char *text);
void asm_write_le32(uint8_t *destination, uint32_t value);
void asm_write_le64(uint8_t *destination, uint64_t value);
bool asm_parse_number(const char *text, uint64_t *value);
bool asm_parse_register(const char *text, uint8_t *reg);
struct VariableSymbol *asm_find_variable(struct Assembler *a, const char *name);
bool asm_add_variable(
    struct Assembler *a,
    const char *name,
    uint8_t condition_register,
    struct AddressExpression source
);
struct LabelSymbol *asm_find_label(struct Assembler *a, const char *name);
bool asm_define_label(struct Assembler *a, const char *name, uint64_t address);
int asm_imm_len(uint64_t value);
uint64_t asm_mk_base(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
);
uint64_t asm_mk_scalar(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
);
bool asm_emit_bytes(struct Assembler *a, const uint8_t *bytes, uint64_t length);
bool asm_emit_zeros(struct Assembler *a, uint64_t length);
bool asm_ensure_segment(struct Assembler *a);
bool asm_add_fixup(
    struct Assembler *a,
    uint32_t kind,
    struct Segment *segment,
    uint64_t byte_offset,
    uint64_t instruction_address,
    const char *label,
    uint64_t base_word,
    int64_t addend,
    uint32_t width
);
bool asm_emit_word_capture(
    struct Assembler *a,
    uint64_t word,
    struct Segment **out_segment,
    uint64_t *out_offset
);
bool asm_emit_word(struct Assembler *a, uint64_t word);
void asm_close_segment(struct Assembler *a);
bool asm_parse_address_expression(
    struct Assembler *a,
    const char *text,
    bool allow_variable,
    struct AddressExpression *expression
);
bool asm_emit_instruction(struct Assembler *a, uint64_t word);
bool asm_emit_memory_address_prepare(
    struct Assembler *a,
    const char *operand,
    uint8_t conflict_register,
    uint8_t preserve_register,
    struct MemoryAddressPlan *plan
);
bool asm_emit_memory_address_finish(struct Assembler *a, const struct MemoryAddressPlan *plan);
bool asm_emit_alu_instruction(
    struct Assembler *a,
    uint64_t operation,
    const char *left_text,
    const char *right_text,
    const char *receiver_text,
    bool shift_instruction
);
bool asm_emit_jump_instruction(
    struct Assembler *a,
    uint64_t operation,
    const char *condition_text,
    const char *target_text
);
bool asm_emit_eret_instruction(
    struct Assembler *a,
    char *group[],
    size_t group_count,
    char *receiver
);
bool asm_emit_csr_instruction(
    struct Assembler *a,
    char *group[],
    size_t group_count,
    char *receiver
);
bool asm_emit_trap_instruction(
    struct Assembler *a,
    char *group[],
    size_t group_count,
    char *receiver
);
bool asm_process_directive(struct Assembler *a, char *line);
bool asm_write_object(struct Assembler *a, const char *output_path);
bool asm_assemble_line(struct Assembler *a, char *line_text);
void asm_free(struct Assembler *a);

#endif
