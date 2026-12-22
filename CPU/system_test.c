#include "./cpu.h"
#include "./system.h"
#include "./mmu.h"
#include "../Devices/interrupt_controller.h"
#include "../Devices/mmio.h"
#include "../Devices/terminal.h"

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

static CPU_t *new_cpu(void) {
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL || !cpu_init_with_memory(cpu, 0x10000, 0x100)) {
        fprintf(stderr, "[FAIL] cannot allocate CPU for system test\n");
        exit(1);
    }
    return cpu;
}

static void free_cpu(CPU_t *cpu) {
    cpu_destroy(cpu);
    free(cpu);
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
        return UINT64_MAX;
    }
    return read_le64(bytes);
}

static uint64_t imm_len_value(uint64_t value) {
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

static uint64_t scalar_add_imm(uint64_t left_register, uint64_t immediate, uint64_t result_register) {
    return scalar_inst(
        SADD_S,
        left_register,
        0,
        result_register,
        imm_len_value(immediate),
        IMM_TAG_ALU_HAS_IMMEDIATE | IMM_TAG_ALU_IMMEDIATE_S2,
        immediate
    );
}

static uint64_t halt_inst(void) {
    return base_inst(HALT, 0, 0, 0, 0, 0, 0);
}

static uint64_t trap_soft_inst(void) {
    return MK_TRAP(TRAP, SOFT, 0, 0, 0, 0);
}

static uint64_t eret_inst(void) {
    return MK_SYSTEM(SYSTEM_ERET, 0, 0);
}

static uint64_t csr_inst(uint64_t operation, uint64_t csr, uint64_t reg) {
    return MK_SYSTEM(operation, csr, reg);
}

static void set_vector(CPU_t *cpu, uint64_t base, uint64_t vector, uint64_t handler) {
    must_write_word(cpu, base + vector * 8ULL, handler);
}

struct TestSink {
    char text[512];
    size_t length;
};

static void test_sink_write(void *context, const uint8_t *bytes, size_t length) {
    struct TestSink *sink = (struct TestSink *)context;
    for (size_t index = 0; index < length && sink->length + 1 < sizeof(sink->text); index++) {
        sink->text[sink->length++] = (char)bytes[index];
    }
    sink->text[sink->length] = '\0';
}

static void test_csr_instructions(void) {
    CPU_t *cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_SET, CPU_CSR_SCRATCH, NR1));
    must_write_word(cpu, 0x108, csr_inst(SYSTEM_CSR_GET, CPU_CSR_SCRATCH, NR2));
    must_write_word(cpu, 0x110, csr_inst(SYSTEM_CSR_XCHG, CPU_CSR_SCRATCH, NR3));
    must_write_word(cpu, 0x118, csr_inst(SYSTEM_CSR_GET, CPU_CSR_STATUS, NR4));
    must_write_word(cpu, 0x120, halt_inst());
    cpu->reg_s[NR1] = 0x1122334455667788ULL;
    cpu->reg_s[NR3] = 0x99ULL;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_scratch == 0x99ULL
            && cpu->reg_s[NR2] == 0x1122334455667788ULL
            && cpu->reg_s[NR3] == 0x1122334455667788ULL
            && cpu->reg_s[NR4] == (CPU_STATUS_MODE | CPU_STATUS_PMODE),
        "CSR GET/SET/XCHG operate on special registers"
    );

    reset_cpu(cpu, 0x200);
    must_write_word(cpu, 0x200, csr_inst(SYSTEM_CSR_SET, CPU_CSR_SCRATCH, NR1));
    must_write_word(cpu, 0x208, csr_inst(SYSTEM_CSR_XCHG, CPU_CSR_SCRATCH, TPR));
    must_write_word(cpu, 0x210, halt_inst());
    cpu->reg_s[NR1] = 0x8000ULL;
    cpu->reg_s[TPR] = 0x7000ULL;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[TPR] == 0x8000ULL
            && cpu->csr_scratch == 0x7000ULL,
        "CSR XCHG swaps SCRATCH and TPR atomically"
    );

    reset_cpu(cpu, 0x300);
    must_write_word(cpu, 0x300, csr_inst(SYSTEM_CSR_SET, CPU_CSR_STATUS, NR1));
    must_write_word(cpu, 0x308, csr_inst(SYSTEM_CSR_GET, CPU_CSR_STATUS, NR2));
    must_write_word(cpu, 0x310, halt_inst());
    cpu->reg_s[NR1] = UINT64_MAX;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR2] == (CPU_STATUS_MODE | CPU_STATUS_PMODE | CPU_STATUS_PIE | CPU_STATUS_IE),
        "STATUS write preserves MODE and masks writable bits"
    );
    free_cpu(cpu);
}

static void test_software_trap_and_eret(void) {
    CPU_t *cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    cpu->csr_status = CPU_STATUS_MODE | CPU_STATUS_PMODE | CPU_STATUS_IE;
    cpu->csr_vector_base = 0x2000ULL;
    set_vector(cpu, 0x2000ULL, CPU_VECTOR_SOFTWARE_TRAP, 0x400ULL);

    must_write_word(cpu, 0x100, trap_soft_inst());
    must_write_word(cpu, 0x108, csr_inst(SYSTEM_CSR_SET, CPU_CSR_SCRATCH, NR5));
    must_write_word(cpu, 0x110, halt_inst());

    uint64_t handler = 0x400;
    must_write_word(cpu, handler, csr_inst(SYSTEM_CSR_GET, CPU_CSR_EPC, NR1));
    must_write_word(cpu, handler + 0x08, scalar_add_imm(NR1, 8, NR1));
    must_write_word(cpu, handler + 0x10, csr_inst(SYSTEM_CSR_SET, CPU_CSR_EPC, NR1));
    must_write_word(cpu, handler + 0x18, csr_inst(SYSTEM_CSR_GET, CPU_CSR_CAUSE, NR2));
    must_write_word(cpu, handler + 0x20, csr_inst(SYSTEM_CSR_GET, CPU_CSR_FAULT_ADDR, NR4));
    must_write_word(cpu, handler + 0x28, csr_inst(SYSTEM_CSR_GET, CPU_CSR_STATUS, NR3));
    must_write_word(cpu, handler + 0x30, eret_inst());

    cpu->reg_s[NR5] = 0xBEEFULL;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_scratch == 0xBEEFULL
            && cpu->csr_epc == 0x108ULL
            && cpu->csr_cause == CPU_VECTOR_SOFTWARE_TRAP
            && cpu->csr_fault_addr == 0
            && cpu->reg_s[NR2] == CPU_VECTOR_SOFTWARE_TRAP
            && cpu->reg_s[NR4] == 0
            && cpu->reg_s[NR3] == (CPU_STATUS_MODE | CPU_STATUS_PIE | CPU_STATUS_PMODE)
            && cpu->csr_status == (CPU_STATUS_MODE | CPU_STATUS_PMODE | CPU_STATUS_PIE | CPU_STATUS_IE),
        "software trap saves EPC/CAUSE/STATUS and ERET restores execution"
    );
    free_cpu(cpu);
}

static void test_double_fault_and_invalid_csr(void) {
    CPU_t *cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    must_write_word(cpu, 0x100, trap_soft_inst());

    struct TestSink sink;
    memset(&sink, 0, sizeof(sink));
    Terminal_t terminal;
    terminal.context = &sink;
    terminal.write = test_sink_write;
    cpu_attach_terminal(cpu, &terminal);

    run_cpu(cpu);
    test_check(
        cpu->is_fault && cpu->is_halt
            && cpu->fault == CPU_FAULT_TRAP_VECTOR
            && cpu->fault_address == 0x3000ULL + CPU_VECTOR_SOFTWARE_TRAP * 8ULL
            && cpu->csr_cause == CPU_VECTOR_SOFTWARE_TRAP
            && cpu->csr_epc == 0x100ULL
            && strstr(sink.text, "double fault") != NULL,
        "missing vector entry causes double fault and diagnostic"
    );

    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0x500ULL);
    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_GET, 9, NR1));
    must_write_word(cpu, 0x500, halt_inst());
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_ILLEGAL_INSTRUCTION
            && cpu->csr_epc == 0x100ULL,
        "invalid CSR index raises illegal instruction exception"
    );

    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0x500ULL);
    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_GET, CPU_CSR_SCRATCH, NR1) | (1ULL << IDX_3));
    must_write_word(cpu, 0x500, halt_inst());
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_ILLEGAL_INSTRUCTION
            && cpu->csr_epc == 0x100ULL,
        "nonzero reserved SYSTEM fields raise illegal instruction exception"
    );

    reset_cpu(cpu, 0x100);
    mmu_add_region(&cpu->mmu, 0x2000, 0x100, MMU_PERM_READ | MMU_PERM_WRITE);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_SOFTWARE_TRAP, 0x2000ULL);
    must_write_word(cpu, 0x100, trap_soft_inst());
    run_cpu(cpu);
    test_check(
        cpu->is_fault && cpu->is_halt
            && cpu->fault == CPU_FAULT_TRAP_VECTOR
            && cpu->fault_address == 0x2000ULL
            && cpu->csr_cause == CPU_VECTOR_SOFTWARE_TRAP
            && cpu->csr_epc == 0x100ULL,
        "non-executable vector handler causes double fault"
    );
    free_cpu(cpu);
}

static void setup_user_memory(CPU_t *cpu) {
    mmu_add_region(&cpu->mmu, 0x100, 0x600, MMU_PERM_READ | MMU_PERM_EXECUTE);
    mmu_add_region(&cpu->mmu, 0x1000, 0x100, MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER);
    mmu_add_region(&cpu->mmu, 0x2000, 0x100, MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER);
}

static void test_privilege_and_user_memory(void) {
    CPU_t *cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    setup_user_memory(cpu);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_SOFTWARE_TRAP, 0x500ULL);

    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_SET, CPU_CSR_EPC, NR1));
    must_write_word(cpu, 0x108, csr_inst(SYSTEM_CSR_SET, CPU_CSR_STATUS, NR2));
    must_write_word(cpu, 0x110, eret_inst());

    must_write_word(cpu, 0x1000, base_inst(LOAD, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x1008, scalar_add_imm(NR4, 1, NR4));
    must_write_word(cpu, 0x1010, base_inst(STR, NR4, 0, NR3, 0, 0, 0));
    must_write_word(cpu, 0x1018, trap_soft_inst());
    must_write_word(cpu, 0x1020, halt_inst());

    must_write_word(cpu, 0x500, csr_inst(SYSTEM_CSR_GET, CPU_CSR_EPC, NR5));
    must_write_word(cpu, 0x508, scalar_add_imm(NR5, 8, NR5));
    must_write_word(cpu, 0x510, csr_inst(SYSTEM_CSR_SET, CPU_CSR_EPC, NR5));
    must_write_word(cpu, 0x518, csr_inst(SYSTEM_CSR_GET, CPU_CSR_CAUSE, NR6));
    must_write_word(cpu, 0x520, csr_inst(SYSTEM_CSR_GET, CPU_CSR_STATUS, NR7));
    must_write_word(cpu, 0x528, eret_inst());

    must_write_word(cpu, 0x2000, 41);
    cpu->reg_s[NR1] = 0x1000ULL;
    cpu->reg_s[NR2] = 0ULL;
    cpu->reg_s[NR3] = 0x2000ULL;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && read_word(cpu, 0x2000) == 42
            && cpu->reg_s[NR6] == CPU_VECTOR_SOFTWARE_TRAP
            && cpu->reg_s[NR7] == CPU_STATUS_MODE
            && (cpu->csr_status & CPU_STATUS_MODE) == 0
            && cpu->csr_epc == 0x1020ULL,
        "ERET enters user mode; user trap switches to supervisor and returns"
    );
    free_cpu(cpu);

    cpu = new_cpu();
    reset_cpu(cpu, 0x1000);
    setup_user_memory(cpu);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_MEMORY_ACCESS, 0x500ULL);
    must_write_word(cpu, 0x1000, base_inst(STR, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, 0x500, halt_inst());
    cpu->csr_status &= ~CPU_STATUS_MODE;
    cpu->reg_s[NR1] = 0x1111ULL;
    cpu->reg_s[NR2] = 0x400ULL;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x1000ULL
            && cpu->csr_fault_addr == 0x400ULL
            && (cpu->csr_status & CPU_STATUS_MODE) != 0
            && (cpu->csr_status & CPU_STATUS_PMODE) == 0,
        "user write to supervisor-only memory faults to supervisor handler"
    );
    free_cpu(cpu);

    cpu = new_cpu();
    reset_cpu(cpu, 0x1000);
    setup_user_memory(cpu);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0x500ULL);
    must_write_word(cpu, 0x1000, csr_inst(SYSTEM_CSR_GET, CPU_CSR_STATUS, NR4));
    must_write_word(cpu, 0x500, halt_inst());
    cpu->csr_status &= ~CPU_STATUS_MODE;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_ILLEGAL_INSTRUCTION
            && cpu->csr_epc == 0x1000ULL,
        "CSR instruction in user mode raises illegal instruction exception"
    );
    free_cpu(cpu);

    cpu = new_cpu();
    reset_cpu(cpu, 0x1000);
    setup_user_memory(cpu);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0x500ULL);
    must_write_word(cpu, 0x1000, eret_inst());
    must_write_word(cpu, 0x500, halt_inst());
    cpu->csr_status &= ~CPU_STATUS_MODE;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_ILLEGAL_INSTRUCTION
            && cpu->csr_epc == 0x1000ULL,
        "ERET in user mode raises illegal instruction exception"
    );
    free_cpu(cpu);

    cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    setup_user_memory(cpu);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_MEMORY_ACCESS, 0x500ULL);
    must_write_word(cpu, 0x500, halt_inst());
    cpu->csr_status &= ~CPU_STATUS_MODE;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && cpu->csr_epc == 0x100ULL
            && cpu->csr_fault_addr == 0x100ULL,
        "user fetch from supervisor-only code faults to supervisor handler"
    );
    free_cpu(cpu);
}

static void test_interrupt_delivery(void) {
    CPU_t *cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_TIMER_INTERRUPT, 0x500ULL);

    InterruptController_t controller;
    intc_init(&controller);
    __atomic_store_n(&controller.enable, 1ULL << INTC_LINE_TIMER, __ATOMIC_RELEASE);
    intc_raise(&controller, INTC_LINE_TIMER);

    MMIOBus_t bus;
    mmio_bus_init(&bus);
    MMIODevice_t intc_mmio_device = intc_mmio(&controller);
    if (!mmio_bus_register(&bus, &intc_mmio_device)) {
        test_check(false, "register INTC device for CPU interrupt test");
        exit(1);
    }
    cpu_attach_mmio(cpu, &bus);
    cpu_attach_interrupt_controller(cpu, &controller);

    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_SET, CPU_CSR_STATUS, NR1));
    must_write_word(cpu, 0x108, scalar_add_imm(NRA, 1, NRA));
    must_write_word(cpu, 0x110, halt_inst());

    must_write_word(cpu, 0x500, csr_inst(SYSTEM_CSR_GET, CPU_CSR_EPC, NR3));
    must_write_word(cpu, 0x508, csr_inst(SYSTEM_CSR_GET, CPU_CSR_CAUSE, NR4));
    must_write_word(cpu, 0x510, csr_inst(SYSTEM_CSR_GET, CPU_CSR_STATUS, NR5));
    must_write_word(cpu, 0x518, base_inst(LOAD, NR6, 0, NR9, 0, 0, 0));
    must_write_word(cpu, 0x520, base_inst(STR, NR8, 0, NR7, 0, 0, 0));
    must_write_word(cpu, 0x528, eret_inst());

    cpu->reg_s[NR1] = CPU_STATUS_IE;
    cpu->reg_s[NR6] = MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING;
    cpu->reg_s[NR7] = MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR;
    cpu->reg_s[NR8] = 1ULL << INTC_LINE_TIMER;
    cpu->reg_s[NRA] = 0;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR3] == 0x108ULL
            && cpu->reg_s[NR4] == (CPU_CAUSE_INTERRUPT | CPU_VECTOR_TIMER_INTERRUPT)
            && cpu->reg_s[NR5] == (CPU_STATUS_MODE | CPU_STATUS_PIE | CPU_STATUS_PMODE)
            && cpu->reg_s[NR9] == (1ULL << INTC_LINE_TIMER)
            && cpu->reg_s[NRA] == 1ULL
            && (__atomic_load_n(&controller.pending, __ATOMIC_ACQUIRE) & INTC_LINE_MASK) == 0
            && cpu->csr_epc == 0x108ULL
            && cpu->csr_cause == (CPU_CAUSE_INTERRUPT | CPU_VECTOR_TIMER_INTERRUPT)
            && (cpu->csr_status & CPU_STATUS_IE) != 0,
        "timer interrupt is delivered at boundary, leaves pending for software clear"
    );

    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_KEYBOARD_INTERRUPT, 0x500ULL);
    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_SET, CPU_CSR_STATUS, NR1));
    must_write_word(cpu, 0x108, scalar_add_imm(NRA, 1, NRA));
    must_write_word(cpu, 0x110, halt_inst());
    must_write_word(cpu, 0x500, csr_inst(SYSTEM_CSR_GET, CPU_CSR_EPC, NR3));
    must_write_word(cpu, 0x508, csr_inst(SYSTEM_CSR_GET, CPU_CSR_CAUSE, NR4));
    must_write_word(cpu, 0x510, base_inst(LOAD, NR6, 0, NR9, 0, 0, 0));
    must_write_word(cpu, 0x518, base_inst(STR, NR8, 0, NR7, 0, 0, 0));
    must_write_word(cpu, 0x520, eret_inst());
    cpu->reg_s[NR1] = CPU_STATUS_IE;
    cpu->reg_s[NR6] = MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING;
    cpu->reg_s[NR7] = MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR;
    cpu->reg_s[NR8] = 1ULL << INTC_LINE_KEYBOARD;
    cpu->reg_s[NRA] = 0;
    __atomic_store_n(&controller.pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&controller.enable, 1ULL << INTC_LINE_KEYBOARD, __ATOMIC_RELEASE);
    intc_raise(&controller, INTC_LINE_KEYBOARD);
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR3] == 0x108ULL
            && cpu->reg_s[NR4] == (CPU_CAUSE_INTERRUPT | CPU_VECTOR_KEYBOARD_INTERRUPT)
            && cpu->reg_s[NR9] == (1ULL << INTC_LINE_KEYBOARD)
            && cpu->reg_s[NRA] == 1ULL
            && (__atomic_load_n(&controller.pending, __ATOMIC_ACQUIRE) & INTC_LINE_MASK) == 0
            && cpu->csr_cause == (CPU_CAUSE_INTERRUPT | CPU_VECTOR_KEYBOARD_INTERRUPT),
        "keyboard interrupt maps INTC line 3 to vector 19"
    );

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, halt_inst());
    __atomic_store_n(&controller.pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&controller.enable, 1ULL << INTC_LINE_SOFTWARE, __ATOMIC_RELEASE);
    intc_raise(&controller, INTC_LINE_SOFTWARE);
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && (__atomic_load_n(&controller.pending, __ATOMIC_ACQUIRE) & (1ULL << INTC_LINE_SOFTWARE)) != 0
            && cpu->csr_cause == 0
            && cpu->csr_epc == 0,
        "pending interrupt is kept while global IE is disabled"
    );

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_SET, CPU_CSR_STATUS, NR1));
    must_write_word(cpu, 0x108, halt_inst());
    __atomic_store_n(&controller.pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&controller.enable, 1ULL << INTC_LINE_TIMER, __ATOMIC_RELEASE);
    intc_raise(&controller, INTC_LINE_DISK);
    cpu->reg_s[NR1] = CPU_STATUS_IE;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && (__atomic_load_n(&controller.pending, __ATOMIC_ACQUIRE) & (1ULL << INTC_LINE_DISK)) != 0
            && cpu->csr_cause == 0,
        "disabled INTC line is not delivered even when global IE is enabled"
    );

    cpu_attach_interrupt_controller(cpu, NULL);
    cpu_attach_mmio(cpu, NULL);
    free_cpu(cpu);
}

int main(void) {
    test_csr_instructions();
    test_software_trap_and_eret();
    test_double_fault_and_invalid_csr();
    test_privilege_and_user_memory();
    test_interrupt_delivery();

    if (failures != 0) {
        fprintf(stderr, "%d system test(s) failed\n", failures);
        return 1;
    }
    printf("All system tests passed\n");
    return 0;
}
