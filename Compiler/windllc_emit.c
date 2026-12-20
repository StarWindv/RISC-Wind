#include "./windllc_emit.h"

void wind_emit_imm64(Compiler *compiler, int destination, int scratch, uint64_t value) {
    if (value == 0) {
        wind_emit_inst(compiler, "SSUB %s, %s %s",
            wind_reg_name(destination), wind_reg_name(destination), wind_reg_name(destination));
        return;
    }
    if (value <= 0xFFFFFFFFULL) {
        wind_emit_inst(compiler, "SSUB %s, %s %s",
            wind_reg_name(scratch), wind_reg_name(scratch), wind_reg_name(scratch));
        wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", %s %s",
            value, wind_reg_name(scratch), wind_reg_name(destination));
        return;
    }
    uint64_t low = value & 0xFFFFFFFFULL;
    uint64_t high = value >> 32;
    wind_emit_inst(compiler, "SSUB %s, %s %s",
        wind_reg_name(destination), wind_reg_name(destination), wind_reg_name(destination));
    if (low != 0) {
        wind_emit_inst(compiler, "SSUB %s, %s %s",
            wind_reg_name(scratch), wind_reg_name(scratch), wind_reg_name(scratch));
        wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", %s %s",
            low, wind_reg_name(scratch), wind_reg_name(destination));
    }
    wind_emit_inst(compiler, "SSUB %s, %s %s",
        wind_reg_name(scratch), wind_reg_name(scratch), wind_reg_name(scratch));
    wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", %s %s",
        high, wind_reg_name(scratch), wind_reg_name(scratch));
    wind_emit_inst(compiler, "LSFT 32, %s %s", wind_reg_name(scratch), wind_reg_name(scratch));
    wind_emit_inst(compiler, "SADD %s, %s %s",
        wind_reg_name(destination), wind_reg_name(scratch), wind_reg_name(destination));
}

void wind_emit_load_slot(Compiler *compiler, int destination, uint64_t offset) {
    if (offset == 0) {
        wind_emit_inst(compiler, "LOAD FPR %s", wind_reg_name(destination));
        return;
    }
    wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR NR7", offset);
    if (destination == NR7) {
        wind_emit_inst(compiler, "LOAD NR7 NR7");
    } else {
        wind_emit_inst(compiler, "LOAD NR7 %s", wind_reg_name(destination));
    }
}

void wind_emit_store_slot(Compiler *compiler, int source, uint64_t offset) {
    int address_register = source == NR7 ? NR6 : NR7;
    if (offset == 0) {
        wind_emit_inst(compiler, "STR %s FPR", wind_reg_name(source));
        return;
    }
    wind_emit_inst(compiler, "SADD 0x%" PRIx64 ", FPR %s", offset, wind_reg_name(address_register));
    wind_emit_inst(compiler, "STR %s %s", wind_reg_name(source), wind_reg_name(address_register));
}

void wind_emit_mask_width(Compiler *compiler, int reg, int bits) {
    if (bits <= 0 || bits >= 64) {
        return;
    }
    int shift = 64 - bits;
    wind_emit_inst(compiler, "LSFT %d, %s %s", shift, wind_reg_name(reg), wind_reg_name(reg));
    wind_emit_inst(compiler, "LRSFT %d, %s %s", shift, wind_reg_name(reg), wind_reg_name(reg));
}

void wind_emit_or(Compiler *compiler, int destination, int left, int right, int temp1, int temp2) {
    wind_emit_inst(compiler, "NANDT %s, %s %s", wind_reg_name(left), wind_reg_name(left), wind_reg_name(temp1));
    wind_emit_inst(compiler, "NANDT %s, %s %s", wind_reg_name(right), wind_reg_name(right), wind_reg_name(temp2));
    wind_emit_inst(compiler, "NANDT %s, %s %s", wind_reg_name(temp1), wind_reg_name(temp2), wind_reg_name(destination));
}

void wind_emit_sext_with_temps(
    Compiler *compiler,
    int reg,
    int from_bits,
    int t1,
    int t2,
    int t3,
    int t4
) {
    if (from_bits < 64) {
        wind_emit_mask_width(compiler, reg, from_bits);
        wind_emit_inst(compiler, "LSFT %d, %s %s", 64 - from_bits, wind_reg_name(reg), wind_reg_name(t1));
        wind_emit_inst(compiler, "LRSFT 63, %s %s", wind_reg_name(t1), wind_reg_name(t1));
        wind_emit_inst(compiler, "SSUB 0, %s %s", wind_reg_name(t1), wind_reg_name(t2));
        wind_emit_inst(compiler, "LSFT %d, %s %s", from_bits, wind_reg_name(t2), wind_reg_name(t2));
        wind_emit_inst(compiler, "NANDT %s, %s %s", wind_reg_name(reg), wind_reg_name(reg), wind_reg_name(t3));
        wind_emit_inst(compiler, "NANDT %s, %s %s", wind_reg_name(t2), wind_reg_name(t2), wind_reg_name(t4));
        wind_emit_inst(compiler, "NANDT %s, %s %s", wind_reg_name(t3), wind_reg_name(t4), wind_reg_name(reg));
    }
}

void wind_emit_sext_in_place(Compiler *compiler, int reg, int from_bits, int to_bits) {
    wind_emit_sext_with_temps(compiler, reg, from_bits, NR2, NR3, NR4, NR5);
    if (to_bits < 64) {
        wind_emit_mask_width(compiler, reg, to_bits);
    }
}

void wind_emit_unsigned_divmod_raw(Compiler *compiler) {
    char loop_label[32];
    char skip_label[32];
    snprintf(loop_label, sizeof(loop_label), "L%d", compiler->label_counter++);
    snprintf(skip_label, sizeof(skip_label), "L%d", compiler->label_counter++);
    wind_emit_inst(compiler, "SSUB NR3, NR3 NR3");
    wind_emit_inst(compiler, "SSUB NR4, NR4 NR4");
    wind_emit_imm64(compiler, NR5, NR6, 64);
    wind_emit_raw(compiler, "%s:", loop_label);
    wind_emit_inst(compiler, "LRSFT 63, NR1 NR6");
    wind_emit_inst(compiler, "LSFT 1, NR4 NR4");
    wind_emit_inst(compiler, "SADD NR4, NR6 NR4");
    wind_emit_inst(compiler, "LSFT 1, NR1 NR1");
    wind_emit_inst(compiler, "LSFT 1, NR3 NR3");
    wind_emit_inst(compiler, "LGR NR2, NR4 NR6");
    wind_emit_inst(compiler, "JNZ NR6 %s", skip_label);
    wind_emit_inst(compiler, "SSUB NR4, NR2 NR4");
    wind_emit_inst(compiler, "SADD NR3, 1 NR3");
    wind_emit_raw(compiler, "%s:", skip_label);
    wind_emit_inst(compiler, "SSUB NR5, 1 NR5");
    wind_emit_inst(compiler, "JNZ NR5 %s", loop_label);
}

void wind_emit_divmod(Compiler *compiler, int width, bool remainder, bool is_signed) {
    if (is_signed) {
        if (width < 64) {
            wind_emit_sext_with_temps(compiler, NR1, width, NR3, NR4, NR5, NR6);
            wind_emit_sext_with_temps(compiler, NR2, width, NR3, NR4, NR5, NR6);
        }
        /* NR7 = signA | (signB << 1) */
        wind_emit_inst(compiler, "LRSFT 63, NR1 NR7");
        wind_emit_inst(compiler, "LRSFT 63, NR2 NR6");
        wind_emit_inst(compiler, "LSFT 1, NR6 NR6");
        wind_emit_inst(compiler, "SADD NR7, NR6 NR7");
        char skip_a[32];
        char skip_b[32];
        snprintf(skip_a, sizeof(skip_a), "L%d", compiler->label_counter++);
        snprintf(skip_b, sizeof(skip_b), "L%d", compiler->label_counter++);
        wind_emit_inst(compiler, "LRSFT 63, NR1 NR6");
        wind_emit_inst(compiler, "JZ NR6 %s", skip_a);
        wind_emit_inst(compiler, "SSUB 0, NR1 NR1");
        wind_emit_raw(compiler, "%s:", skip_a);
        wind_emit_inst(compiler, "LRSFT 63, NR2 NR6");
        wind_emit_inst(compiler, "JZ NR6 %s", skip_b);
        wind_emit_inst(compiler, "SSUB 0, NR2 NR2");
        wind_emit_raw(compiler, "%s:", skip_b);
    }
    wind_emit_unsigned_divmod_raw(compiler);
    if (is_signed) {
        if (!remainder) {
            char no_negate[32];
            snprintf(no_negate, sizeof(no_negate), "L%d", compiler->label_counter++);
            wind_emit_inst(compiler, "LSFT 63, NR7 NR6");
            wind_emit_inst(compiler, "LRSFT 63, NR6 NR6");
            wind_emit_inst(compiler, "COPY NR7 NR5");
            wind_emit_inst(compiler, "LRSFT 1, NR5 NR5");
            wind_emit_inst(compiler, "LSFT 63, NR5 NR5");
            wind_emit_inst(compiler, "LRSFT 63, NR5 NR5");
            wind_emit_inst(compiler, "SSUB NR6, NR5 NR5");
            wind_emit_inst(compiler, "JZ NR5 %s", no_negate);
            wind_emit_inst(compiler, "SSUB 0, NR3 NR3");
            wind_emit_raw(compiler, "%s:", no_negate);
        } else {
            char no_negate[32];
            snprintf(no_negate, sizeof(no_negate), "L%d", compiler->label_counter++);
            wind_emit_inst(compiler, "LSFT 63, NR7 NR6");
            wind_emit_inst(compiler, "LRSFT 63, NR6 NR6");
            wind_emit_inst(compiler, "JZ NR6 %s", no_negate);
            wind_emit_inst(compiler, "SSUB 0, NR4 NR4");
            wind_emit_raw(compiler, "%s:", no_negate);
            wind_emit_inst(compiler, "COPY NR4 NR3");
        }
    } else if (remainder) {
        wind_emit_inst(compiler, "COPY NR4 NR3");
    }
}

void wind_emit_icmp(
    Compiler *compiler,
    LLVMIntPredicate predicate,
    int width,
    int result_reg
) {
    bool is_signed = predicate == LLVMIntSGT || predicate == LLVMIntSGE
        || predicate == LLVMIntSLT || predicate == LLVMIntSLE;
    if (is_signed) {
        uint64_t bias = width == 64 ? (1ULL << 63) : (1ULL << (width - 1));
        wind_emit_imm64(compiler, NR4, NR5, bias);
        wind_emit_inst(compiler, "SADD NR1, NR4 NR1");
        if (width < 64) {
            wind_emit_mask_width(compiler, NR1, width);
        }
        wind_emit_inst(compiler, "SADD NR2, NR4 NR2");
        if (width < 64) {
            wind_emit_mask_width(compiler, NR2, width);
        }
    }
    switch (predicate) {
        case LLVMIntUGT:
        case LLVMIntSGT:
            wind_emit_inst(compiler, "LGR NR1, NR2 %s", wind_reg_name(result_reg));
            break;
        case LLVMIntULT:
        case LLVMIntSLT:
            wind_emit_inst(compiler, "LGR NR2, NR1 %s", wind_reg_name(result_reg));
            break;
        case LLVMIntUGE:
        case LLVMIntSGE:
            wind_emit_inst(compiler, "LGR NR2, NR1 NR4");
            wind_emit_inst(compiler, "SSUB 1, NR4 %s", wind_reg_name(result_reg));
            break;
        case LLVMIntULE:
        case LLVMIntSLE:
            wind_emit_inst(compiler, "LGR NR1, NR2 NR4");
            wind_emit_inst(compiler, "SSUB 1, NR4 %s", wind_reg_name(result_reg));
            break;
        case LLVMIntEQ:
            wind_emit_inst(compiler, "LGR NR1, NR2 NR4");
            wind_emit_inst(compiler, "LGR NR2, NR1 NR5");
            wind_emit_inst(compiler, "SADD NR4, NR5 %s", wind_reg_name(result_reg));
            wind_emit_inst(compiler, "SSUB 1, %s %s", wind_reg_name(result_reg), wind_reg_name(result_reg));
            break;
        case LLVMIntNE:
            wind_emit_inst(compiler, "LGR NR1, NR2 NR4");
            wind_emit_inst(compiler, "LGR NR2, NR1 NR5");
            wind_emit_inst(compiler, "SADD NR4, NR5 %s", wind_reg_name(result_reg));
            break;
        default:
            wind_error(compiler, "unsupported icmp predicate %d", (int)predicate);
            break;
    }
}

void wind_emit_mul_regs(Compiler *compiler, int a, int b, int destination, int temp, int count) {
    char loop_label[32];
    char skip_label[32];
    snprintf(loop_label, sizeof(loop_label), "L%d", compiler->label_counter++);
    snprintf(skip_label, sizeof(skip_label), "L%d", compiler->label_counter++);
    wind_emit_inst(compiler, "SSUB %s, %s %s",
        wind_reg_name(destination), wind_reg_name(destination), wind_reg_name(destination));
    wind_emit_imm64(compiler, count, temp, 64);
    wind_emit_raw(compiler, "%s:", loop_label);
    wind_emit_inst(compiler, "LSFT 63, %s %s", wind_reg_name(b), wind_reg_name(temp));
    wind_emit_inst(compiler, "LRSFT 63, %s %s", wind_reg_name(temp), wind_reg_name(temp));
    wind_emit_inst(compiler, "JZ %s %s", wind_reg_name(temp), skip_label);
    wind_emit_inst(compiler, "SADD %s, %s %s",
        wind_reg_name(destination), wind_reg_name(a), wind_reg_name(destination));
    wind_emit_raw(compiler, "%s:", skip_label);
    wind_emit_inst(compiler, "LSFT 1, %s %s", wind_reg_name(a), wind_reg_name(a));
    wind_emit_inst(compiler, "LRSFT 1, %s %s", wind_reg_name(b), wind_reg_name(b));
    wind_emit_inst(compiler, "SSUB %s, 1 %s", wind_reg_name(count), wind_reg_name(count));
    wind_emit_inst(compiler, "JNZ %s %s", wind_reg_name(count), loop_label);
}

bool wind_emit_load_memory(Compiler *compiler, int width_bytes, int value_bits) {
    if (width_bytes == 8) {
        wind_emit_inst(compiler, "LOAD NR1 NR1");
    } else {
        wind_emit_inst(compiler, "LRSFT 3, NR1 NR2");
        wind_emit_inst(compiler, "LSFT 3, NR2 NR2");
        wind_emit_inst(compiler, "LSFT 61, NR1 NR3");
        wind_emit_inst(compiler, "LRSFT 61, NR3 NR3");
        wind_emit_inst(compiler, "LOAD NR2 NR4");
        wind_emit_inst(compiler, "LSFT 3, NR3 NR3");
        wind_emit_inst(compiler, "LRSFT NR3, NR4 NR4");
        wind_emit_mask_width(compiler, NR4, width_bytes * 8);
        wind_emit_inst(compiler, "COPY NR4 NR1");
    }
    if (value_bits < width_bytes * 8) {
        wind_emit_mask_width(compiler, NR1, value_bits);
    }
    return true;
}

bool wind_emit_store_memory(Compiler *compiler, int width_bytes, int value_bits) {
    if (value_bits < width_bytes * 8) {
        wind_emit_mask_width(compiler, NR2, value_bits);
    }
    if (width_bytes == 8) {
        wind_emit_inst(compiler, "STR NR2 NR1");
        return true;
    }
    wind_emit_mask_width(compiler, NR2, width_bytes * 8);
    uint64_t low_mask = (1ULL << (width_bytes * 8)) - 1ULL;
    wind_emit_inst(compiler, "LRSFT 3, NR1 NR3");
    wind_emit_inst(compiler, "LSFT 3, NR3 NR3");
    wind_emit_inst(compiler, "LSFT 61, NR1 NR4");
    wind_emit_inst(compiler, "LRSFT 61, NR4 NR4");
    wind_emit_inst(compiler, "LOAD NR3 NR5");
    wind_emit_inst(compiler, "LSFT 3, NR4 NR4");
    wind_emit_imm64(compiler, NR6, NR7, low_mask);
    wind_emit_inst(compiler, "LSFT NR4, NR6 NR6");
    wind_emit_inst(compiler, "NANDT NR6, NR6 NR7");
    wind_emit_inst(compiler, "NANDT NR5, NR7 NR1");
    wind_emit_inst(compiler, "NANDT NR1, NR1 NR5");
    wind_emit_inst(compiler, "LSFT NR4, NR2 NR2");
    wind_emit_inst(compiler, "NANDT NR5, NR5 NR1");
    wind_emit_inst(compiler, "NANDT NR2, NR2 NR7");
    wind_emit_inst(compiler, "NANDT NR1, NR7 NR5");
    wind_emit_inst(compiler, "STR NR5 NR3");
    return true;
}
