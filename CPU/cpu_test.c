#include "./cpu.h"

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

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void must_write_word(CPU_t *cpu, uint64_t address, uint64_t word) {
    uint8_t bytes[8];
    write_le64(bytes, word);
    if (!cpu_memory_write(cpu, address, bytes, sizeof(bytes))) {
        fprintf(stderr, "[FAIL] cannot write test word at %#llx\n", (unsigned long long)address);
        exit(1);
    }
}

static uint64_t read_word(CPU_t *cpu, uint64_t address) {
    uint8_t bytes[8];
    if (!cpu_memory_read(cpu, address, bytes, sizeof(bytes))) {
        fprintf(stderr, "[FAIL] cannot read test word at %#llx\n", (unsigned long long)address);
        exit(1);
    }
    return read_le64(bytes);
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

static void prepare_instruction(CPU_t *cpu, uint64_t instruction) {
    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, instruction);
}

static void test_copy_and_halt(CPU_t *cpu) {
    prepare_instruction(cpu, base_inst(COPY, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, 0x108, halt_inst());
    cpu->reg_s[NR1] = 0x1122334455667788ULL;
    run_cpu(cpu);
    test_check(cpu->reg_s[NR2] == 0x1122334455667788ULL, "COPY copies register");
    test_check(cpu->is_halt, "HALT stops CPU");
}

static void test_alu(CPU_t *cpu) {
    prepare_instruction(cpu, scalar_inst(SADD_S, NR1, NR2, NR3, 0, 0, 0));
    cpu->reg_s[NR1] = 10;
    cpu->reg_s[NR2] = 32;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 42, "SADD adds two registers");

    prepare_instruction(cpu, scalar_inst(
        SSUB_S, 0, TPR, TPR,
        imm_len(4),
        IMM_TAG_ALU_HAS_IMMEDIATE,
        4
    ));
    cpu->reg_s[TPR] = 10;
    step_cpu(cpu);
    test_check(cpu->reg_s[TPR] == (4ULL - 10ULL), "SSUB immediate first operand computes left minus right");

    prepare_instruction(cpu, scalar_inst(
        SSUB_S, NR1, 0, NR3,
        imm_len(3),
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        3
    ));
    cpu->reg_s[NR1] = 10;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 7, "SSUB immediate second operand computes left minus right");

    prepare_instruction(cpu, scalar_inst(NANDT_S, NR1, NR2, NR3, 0, 0, 0));
    cpu->reg_s[NR1] = 0x0F0F0F0F0F0F0F0FULL;
    cpu->reg_s[NR2] = 0x00FF00FF00FF00FFULL;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == ~(0x0F0F0F0F0F0F0F0FULL & 0x00FF00FF00FF00FFULL), "NANDT computes 64-bit NAND");

    prepare_instruction(cpu, scalar_inst(LGR_S, NR1, NR2, NR3, 0, 0, 0));
    cpu->reg_s[NR1] = 0;
    cpu->reg_s[NR2] = UINT64_MAX;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 0, "LGR compares unsigned values as false");

    prepare_instruction(cpu, scalar_inst(LGR_S, NR1, NR2, NR3, 0, 0, 0));
    cpu->reg_s[NR1] = 100;
    cpu->reg_s[NR2] = 5;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 1, "LGR compares unsigned values as true");

    prepare_instruction(cpu, scalar_inst(LSFT_S, NR1, NR2, NR3, 0, 0, 0));
    cpu->reg_s[NR1] = 4;
    cpu->reg_s[NR2] = 3;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 48, "LSFT shifts register by register count");

    prepare_instruction(cpu, scalar_inst(
        LSFT_S, 0, NR2, NR3,
        imm_len(4),
        IMM_TAG_ALU_HAS_IMMEDIATE,
        4
    ));
    cpu->reg_s[NR2] = 3;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 48, "LSFT shifts register by immediate count");

    prepare_instruction(cpu, scalar_inst(LRSFT_S, NR1, NR2, NR3, 0, 0, 0));
    cpu->reg_s[NR1] = 4;
    cpu->reg_s[NR2] = 0xF0;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 0xF, "LRSFT shifts register logically right");
}

static void test_memory(CPU_t *cpu) {
    must_write_word(cpu, 0x1000, 0x1122334455667788ULL);
    prepare_instruction(cpu, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    cpu->reg_s[NR1] = 0x1000;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR2] == 0x1122334455667788ULL, "LOAD loads 64-bit value from address register");

    prepare_instruction(cpu, base_inst(STR, NR1, 0, NR2, 0, 0, 0));
    cpu->reg_s[NR1] = 0xAABBCCDDEEFF0011ULL;
    cpu->reg_s[NR2] = 0x1008;
    step_cpu(cpu);
    test_check(read_word(cpu, 0x1008) == 0xAABBCCDDEEFF0011ULL, "STR stores register into address register location");

    prepare_instruction(cpu, base_inst(ASTR, NR1, 0, NR2, 0, 0, 0));
    cpu->reg_s[NR1] = 0x1234567890ABCDEFULL;
    cpu->reg_s[NR2] = 0x1010;
    step_cpu(cpu);
    test_check(read_word(cpu, 0x1010) == 0x1234567890ABCDEFULL, "ASTR stores register into register-addressed memory");

    prepare_instruction(cpu, base_inst(STRAI, 0, 0, NR2, 4, 0, 0xABCD));
    cpu->reg_s[NR2] = 0x1018;
    step_cpu(cpu);
    test_check(read_word(cpu, 0x1018) == 0xABCDULL, "STRAI stores immediate into address register location");

    must_write_word(cpu, 0x1020, 0x1040);
    must_write_word(cpu, 0x1040, 0xDEADBEEFCAFEBABEULL);
    prepare_instruction(cpu, base_inst(ALOAD, NR1, 0, NR2, 0, 0, 0));
    cpu->reg_s[NR1] = 0x1020;
    step_cpu(cpu);
    test_check(cpu->reg_s[NR2] == 0xDEADBEEFCAFEBABEULL, "ALOAD dereferences variable value");

    must_write_word(cpu, 0x1060, 0x0F0E0D0C0B0A0908ULL);
    prepare_instruction(cpu, base_inst(STRA, NR1, 0, NR2, 0, 0, 0));
    cpu->reg_s[NR1] = 0x1060;
    cpu->reg_s[NR2] = 0x1068;
    step_cpu(cpu);
    test_check(read_word(cpu, 0x1068) == 0x0F0E0D0C0B0A0908ULL, "STRA performs indirect read into variable");
}

static void test_jumps(CPU_t *cpu) {
    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, base_inst(JMP, 0, 0, 0, imm_len(8), 0, 8));
    must_write_word(cpu, 0x108, base_inst(COPY, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, 0x110, base_inst(COPY, NR1, 0, NR3, 0, 0, 0));
    must_write_word(cpu, 0x118, halt_inst());
    cpu->reg_s[NR1] = 77;
    run_cpu(cpu);
    test_check(cpu->reg_s[NR2] == 0 && cpu->reg_s[NR3] == 77, "JMP relative forward skips instruction");

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, scalar_inst(
        SSUB_S, NR1, 0, NR1,
        imm_len(1),
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        1
    ));
    must_write_word(cpu, 0x108, base_inst(JNZ, NR1, 0, 0, imm_len(0x10), IMM_TAG_JUMP_BACKWARD, 0x10));
    must_write_word(cpu, 0x110, halt_inst());
    cpu->reg_s[NR1] = 3;
    run_cpu(cpu);
    test_check(cpu->reg_s[NR1] == 0, "JNZ relative backward loop terminates");

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, base_inst(JZ, NR1, 0, NR2, 0, IMM_TAG_JUMP_REGISTER, 0));
    must_write_word(cpu, 0x108, base_inst(COPY, NR3, 0, NR5, 0, 0, 0));
    must_write_word(cpu, 0x130, base_inst(COPY, NR3, 0, NR6, 0, 0, 0));
    must_write_word(cpu, 0x138, halt_inst());
    cpu->reg_s[NR1] = 0;
    cpu->reg_s[NR2] = 0x130;
    cpu->reg_s[NR3] = 42;
    run_cpu(cpu);
    test_check(cpu->reg_s[NR5] == 0 && cpu->reg_s[NR6] == 42, "JZ jumps to register target");

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, base_inst(JMP, 0, 0, NR2, 0, IMM_TAG_JUMP_REGISTER, 0));
    must_write_word(cpu, 0x108, halt_inst());
    must_write_word(cpu, 0x120, base_inst(COPY, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x128, halt_inst());
    cpu->reg_s[NR2] = 0x120;
    cpu->reg_s[NR3] = 99;
    run_cpu(cpu);
    test_check(cpu->reg_s[NR4] == 99, "JMP jumps to register target");
}

struct FakeDisk {
    int calls;
    enum DiskOp operation;
    uint64_t block_address;
    uint64_t block_count;
    uint64_t memory_address;
    uint64_t status_address;
};

static bool fake_disk_submit(
    void *context,
    enum DiskOp operation,
    uint64_t block_address,
    uint64_t block_count,
    uint64_t memory_address,
    uint64_t status_address
) {
    struct FakeDisk *disk = (struct FakeDisk *)context;
    disk->calls++;
    disk->operation = operation;
    disk->block_address = block_address;
    disk->block_count = block_count;
    disk->memory_address = memory_address;
    disk->status_address = status_address;
    return true;
}

static void test_disk_trap(CPU_t *cpu) {
    struct FakeDisk disk;
    memset(&disk, 0, sizeof(disk));
    cpu_attach_disk(cpu, fake_disk_submit, &disk);

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, MK_TRAP(TRAP, DISK, NR1, READ_D, NR2, NR3));
    cpu->reg_s[NR1] = 0x1234;
    cpu->reg_s[NR2] = 0x2000;
    cpu->reg_s[NR3] = 0x3000;
    step_cpu(cpu);
    test_check(
        disk.calls == 1
            && disk.operation == READ_D
            && disk.block_address == 0x1234
            && disk.block_count == 1
            && disk.memory_address == 0x2000
            && disk.status_address == 0x3000
            && cpu->reg_s[NIP] == 0x108
            && !cpu->is_halt,
        "disk trap submits READ request without blocking"
    );

    memset(&disk, 0, sizeof(disk));
    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, MK_TRAP(TRAP, DISK, NR1, SELECT_D, NR2, NR3));
    cpu->reg_s[NR1] = 0;
    cpu->reg_s[NR2] = 0x4000;
    cpu->reg_s[NR3] = 0x5000;
    step_cpu(cpu);
    test_check(
        disk.calls == 1
            && disk.operation == SELECT_D
            && disk.block_count == 0
            && disk.memory_address == 0x4000
            && disk.status_address == 0x5000,
        "disk trap submits SELECT request without blocking"
    );
}

int main(void) {
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        fprintf(stderr, "cannot allocate CPU\n");
        return 1;
    }
    cpu_init(cpu, 0);

    test_copy_and_halt(cpu);
    test_alu(cpu);
    test_memory(cpu);
    test_jumps(cpu);
    test_disk_trap(cpu);

    cpu_destroy(cpu);
    free(cpu);

    if (failures != 0) {
        fprintf(stderr, "%d CPU test(s) failed\n", failures);
        return 1;
    }
    printf("All CPU tests passed\n");
    return 0;
}
