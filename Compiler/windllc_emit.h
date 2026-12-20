#ifndef WINDLLC_EMIT_H
#define WINDLLC_EMIT_H

#include "./windllc.h"

void wind_emit_imm64(Compiler *compiler, int destination, int scratch, uint64_t value);
void wind_emit_load_slot(Compiler *compiler, int destination, uint64_t offset);
void wind_emit_store_slot(Compiler *compiler, int source, uint64_t offset);
void wind_emit_mask_width(Compiler *compiler, int reg, int bits);
void wind_emit_or(Compiler *compiler, int destination, int left, int right, int temp1, int temp2);
void wind_emit_sext_with_temps(
    Compiler *compiler,
    int reg,
    int from_bits,
    int t1,
    int t2,
    int t3,
    int t4
);
void wind_emit_sext_in_place(Compiler *compiler, int reg, int from_bits, int to_bits);
void wind_emit_unsigned_divmod_raw(Compiler *compiler);
void wind_emit_divmod(Compiler *compiler, int width, bool remainder, bool is_signed);
void wind_emit_icmp(Compiler *compiler, LLVMIntPredicate predicate, int width, int result_reg);
void wind_emit_mul_regs(Compiler *compiler, int a, int b, int destination, int temp, int count);
bool wind_emit_load_memory(Compiler *compiler, int width_bytes, int value_bits);
bool wind_emit_store_memory(Compiler *compiler, int width_bytes, int value_bits);

#endif
