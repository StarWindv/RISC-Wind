#ifndef WIND_JIT_TRANSLATE_H
#define WIND_JIT_TRANSLATE_H

#include "./wind_jit_internal.h"

bool jit_translate_instruction(
    JitBuilder *builder,
    uint64_t instruction,
    uint64_t pc,
    bool *terminated
);
void jit_try_translate_shift_pair(
    CPU_t *cpu,
    JitBuilder *builder,
    uint64_t first_instruction,
    uint64_t pc,
    uint64_t start_page,
    uint32_t instruction_count,
    bool *handled
);
void jit_emit_fallthrough_exit(JitBuilder *builder, uint64_t pc);

#endif
