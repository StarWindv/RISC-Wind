#include "../cpu.h"
#include "../cpu_jit.h"
#include "./wind_jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static uint64_t imm_len(uint64_t value) {
    uint64_t width = 1;
    while (width < 32 && value >= (1ULL << width)) {
        width <<= 1;
    }
    uint64_t immlen = 0;
    while ((1ULL << immlen) < width) {
        immlen++;
    }
    return immlen;
}

static void put_word(CPU_t *cpu, uint64_t address, uint64_t word) {
    if (!cpu_memory_write(cpu, address, &word, sizeof(word))) {
        fprintf(stderr, "[FAIL] cannot write test word at %#llx\n", (unsigned long long)address);
        exit(1);
    }
}

static uint64_t get_word(CPU_t *cpu, uint64_t address) {
    uint64_t value = 0;
    if (!cpu_memory_read(cpu, address, &value, sizeof(value))) {
        fprintf(stderr, "[FAIL] cannot read test word at %#llx\n", (unsigned long long)address);
        exit(1);
    }
    return value;
}

static uint64_t base_inst(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
) {
    return MK_INST(NORMAL, BASE, op, s1, s2, rd, immlen, MK_IMM(tag, immediate));
}

static uint64_t scalar_inst(
    uint64_t op,
    uint64_t s1,
    uint64_t s2,
    uint64_t rd,
    uint64_t immlen,
    uint64_t tag,
    uint64_t immediate
) {
    return MK_INST(NORMAL, SCALAR, op, s1, s2, rd, immlen, MK_IMM(tag, immediate));
}

static uint64_t halt_inst(void) {
    return base_inst(HALT, 0, 0, 0, 0, 0, 0);
}

static uint64_t add_imm_inst(uint64_t immediate, uint64_t second_source, uint64_t destination) {
    return scalar_inst(
        SADD_S,
        0,
        second_source,
        destination,
        imm_len(immediate),
        IMM_TAG_ALU_HAS_IMMEDIATE,
        immediate
    );
}

static CPU_t *new_jit_cpu(uint64_t memory_size) {
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL || !cpu_init_with_memory(cpu, memory_size, 0x100)) {
        fprintf(stderr, "[FAIL] cannot allocate JIT test CPU\n");
        exit(1);
    }
    if (!wind_jit_attach(cpu)) {
        fprintf(stderr, "[FAIL] cannot attach JIT\n");
        exit(1);
    }
    return cpu;
}

static void free_cpu(CPU_t *cpu) {
    cpu_destroy(cpu);
    free(cpu);
}

static void test_nip_read_and_alu(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, add_imm_inst(8, NIP, LR));
    put_word(cpu, 0x108, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->reg_s[LR] = 0;
    uint64_t steps = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[LR] == 0x110ULL
            && steps == 2,
        "JIT keeps guest NIP current while executing a block"
    );
    free_cpu(cpu);
}

static void test_branch_loop(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, scalar_inst(
        SSUB_S,
        NR1,
        0,
        NR1,
        imm_len(1),
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        1
    ));
    put_word(cpu, 0x108, base_inst(
        JNZ,
        NR1,
        0,
        0,
        imm_len(0x10),
        IMM_TAG_JUMP_BACKWARD,
        0x10
    ));
    put_word(cpu, 0x110, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 5;
    uint64_t steps = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt && cpu->reg_s[NR1] == 0 && steps == 11,
        "JIT handles conditional backward loop"
    );
    free_cpu(cpu);
}

static void test_load_and_store_helpers(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    put_word(cpu, 0x108, base_inst(STR, NR2, 0, NR3, 0, 0, 0));
    put_word(cpu, 0x110, halt_inst());
    put_word(cpu, 0x2000, 0x123456789ABCDEF0ULL);
    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 0x2000;
    cpu->reg_s[NR3] = 0x2008;
    uint64_t steps = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR2] == 0x123456789ABCDEF0ULL
            && get_word(cpu, 0x2008) == 0x123456789ABCDEF0ULL
            && steps == 3,
        "JIT load/store helpers access guest memory"
    );
    free_cpu(cpu);
}

static void test_fault_epc(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000;
    put_word(cpu, 0x3000 + CPU_VECTOR_MEMORY_ACCESS * 8ULL, 0x400);
    put_word(cpu, 0x400, halt_inst());
    put_word(cpu, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    cpu->reg_s[NIP] = 0x100;
    cpu->reg_s[NR1] = 0x4000;
    run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x100
            && cpu->csr_fault_addr == 0x4000,
        "JIT reports exact fault EPC from memory helper"
    );
    free_cpu(cpu);
}

static void test_permission_invalidation(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000;
    put_word(cpu, 0x3000 + CPU_VECTOR_MEMORY_ACCESS * 8ULL, 0x400);
    put_word(cpu, 0x400, halt_inst());
    put_word(cpu, 0x100, base_inst(STR, NR1, 0, NR2, 0, 0, 0));
    put_word(cpu, 0x108, halt_inst());

    cpu->reg_s[NIP] = 0x100;
    cpu->reg_s[NR1] = 0x1111;
    cpu->reg_s[NR2] = 0x2000;
    run_cpu_limited(cpu, 100);
    bool first_ok = !cpu->is_fault && cpu->is_halt && get_word(cpu, 0x2000) == 0x1111ULL;

    mmu_add_region(&cpu->mmu, 0x2000, 0x1000, MMU_PERM_READ);
    cpu->is_halt = false;
    cpu->reg_s[NIP] = 0x100;
    cpu->reg_s[NR1] = 0x2222;
    cpu->reg_s[NR2] = 0x2000;
    run_cpu_limited(cpu, 100);
    test_check(
        first_ok && !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x100
            && get_word(cpu, 0x2000) == 0x1111ULL,
        "JIT flushes cached blocks when MMU region version changes"
    );
    free_cpu(cpu);
}

static void test_self_modifying_code(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    reset_cpu(cpu, 0x100);
    put_word(cpu, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    put_word(cpu, 0x108, base_inst(STR, NR2, 0, NR4, 0, 0, 0));
    put_word(cpu, 0x110, halt_inst());
    put_word(cpu, 0x118, halt_inst());
    put_word(cpu, 0x120, halt_inst());
    put_word(cpu, 0x2000, base_inst(COPY, NR3, 0, NR5, 0, 0, 0));

    cpu->reg_s[NIP] = 0x100;
    cpu->reg_s[NR1] = 0x2000;
    cpu->reg_s[NR4] = 0x118;
    run_cpu_limited(cpu, 100);
    bool first_ok = !cpu->is_fault && cpu->is_halt;

    cpu->is_halt = false;
    cpu->reg_s[NIP] = 0x118;
    cpu->reg_s[NR3] = 0x7777;
    cpu->reg_s[NR5] = 0;
    run_cpu_limited(cpu, 100);
    test_check(
        first_ok && !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR5] == 0x7777ULL,
        "JIT flushes translated blocks when guest writes code memory"
    );
    free_cpu(cpu);
}

static void test_unsupported_instruction_fallback(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    reset_cpu(cpu, 0x100);
    put_word(cpu, 0x100, scalar_inst(
        SADD_S,
        NR1,
        0,
        NR1,
        imm_len(1),
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        1
    ));
    put_word(cpu, 0x108, base_inst(STRAI, 0, 0, NR2, imm_len(0x42), 0, 0x42));
    put_word(cpu, 0x110, halt_inst());
    cpu->reg_s[NIP] = 0x100;
    cpu->reg_s[NR1] = 41;
    cpu->reg_s[NR2] = 0x2000;
    run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR1] == 42
            && get_word(cpu, 0x2000) == 0x42ULL,
        "JIT falls back to interpreter for unsupported instructions"
    );
    free_cpu(cpu);
}

static uint64_t shift_imm_inst(uint64_t op, uint64_t shift, uint64_t source, uint64_t destination) {
    return scalar_inst(
        op,
        0,
        source,
        destination,
        imm_len(shift),
        IMM_TAG_ALU_HAS_IMMEDIATE,
        shift
    );
}

static void test_shift_pair_peephole(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, shift_imm_inst(LSFT_S, 61, NR1, NR2));
    put_word(cpu, 0x108, shift_imm_inst(LRSFT_S, 61, NR2, NR2));
    put_word(cpu, 0x110, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 0x123456789ABCDEF5ULL;
    uint64_t steps = run_cpu_limited(cpu, 0);
    bool fused_ok = !cpu->is_fault && cpu->is_halt
        && cpu->reg_s[NR2] == 5ULL && steps == 3;

    CPU_t *separate = new_jit_cpu(0x4000);
    put_word(separate, 0x100, shift_imm_inst(LSFT_S, 3, NR1, NR2));
    put_word(separate, 0x108, shift_imm_inst(LRSFT_S, 3, NR2, NR3));
    put_word(separate, 0x110, halt_inst());
    reset_cpu(separate, 0x100);
    separate->reg_s[NR1] = 0x10;
    uint64_t separate_steps = run_cpu_limited(separate, 0);
    bool separate_ok = !separate->is_fault && separate->is_halt
        && separate->reg_s[NR2] == 0x80ULL
        && separate->reg_s[NR3] == 0x10ULL
        && separate_steps == 3;
    test_check(
        fused_ok && separate_ok,
        "JIT shift pair peephole preserves results and step count"
    );
    free_cpu(cpu);
    free_cpu(separate);
}

static void test_chained_loop_and_budget(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, scalar_inst(
        SSUB_S,
        NR1,
        0,
        NR1,
        imm_len(1),
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        1
    ));
    put_word(cpu, 0x108, base_inst(
        JNZ,
        NR1,
        0,
        0,
        imm_len(0x10),
        IMM_TAG_JUMP_BACKWARD,
        0x10
    ));
    put_word(cpu, 0x110, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 20;
    uint64_t first = run_cpu_slice(cpu, 5);
    bool bounded = first >= 5 && first <= 7 && cpu->reg_s[NR1] == 17 && !cpu->is_halt;
    uint64_t rest = run_cpu_limited(cpu, 0);
    test_check(
        bounded && !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR1] == 0
            && first + rest == 41,
        "JIT chains loop blocks within slice budget"
    );
    free_cpu(cpu);
}

static void test_chained_register_jump(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, base_inst(JMP, 0, 0, LR, 0, IMM_TAG_JUMP_REGISTER, 0));
    put_word(cpu, 0x120, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->reg_s[LR] = 0x120;
    uint64_t first = run_cpu_limited(cpu, 0);
    bool first_ok = !cpu->is_fault && cpu->is_halt && first == 2;
    cpu->is_halt = false;
    cpu->reg_s[NIP] = 0x100;
    cpu->reg_s[LR] = 0x120;
    uint64_t second = run_cpu_limited(cpu, 0);
    test_check(
        first_ok && !cpu->is_fault && cpu->is_halt && second == 2,
        "JIT chains register-target jumps"
    );
    free_cpu(cpu);
}

static void test_chained_self_modifying_jump(void) {
    CPU_t *cpu = new_jit_cpu(0x4000);
    put_word(cpu, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    put_word(cpu, 0x108, base_inst(STR, NR2, 0, NR4, 0, 0, 0));
    put_word(cpu, 0x110, base_inst(JMP, 0, 0, 0, 0, 0, 0));
    put_word(cpu, 0x118, halt_inst());
    put_word(cpu, 0x120, halt_inst());
    put_word(cpu, 0x2000, base_inst(COPY, NR3, 0, NR5, 0, 0, 0));

    reset_cpu(cpu, 0x100);
    cpu->reg_s[NR1] = 0x2000;
    cpu->reg_s[NR3] = 0x7777;
    cpu->reg_s[NR4] = 0x118;
    cpu->reg_s[NR5] = 0;
    uint64_t steps = run_cpu_limited(cpu, 0);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR5] == 0x7777ULL
            && steps == 5,
        "JIT exits chain after self-modifying store"
    );
    free_cpu(cpu);
}

int main(void) {
    test_nip_read_and_alu();
    test_branch_loop();
    test_load_and_store_helpers();
    test_fault_epc();
    test_permission_invalidation();
    test_self_modifying_code();
    test_unsupported_instruction_fallback();
    test_shift_pair_peephole();
    test_chained_loop_and_budget();
    test_chained_register_jump();
    test_chained_self_modifying_jump();

    if (failures != 0) {
        fprintf(stderr, "%d JIT test(s) failed\n", failures);
        return 1;
    }
    printf("All JIT tests passed\n");
    return 0;
}
