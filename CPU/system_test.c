#include "./cpu.h"
#include "./system.h"
#include "./mmu.h"
#include "./mmu_io.h"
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

static uint64_t trap_wait_inst(void) {
    return MK_TRAP(TRAP, WAIT, 0, 0, 0, 0);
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
    terminal.get_size = NULL;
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

static void test_trap_wait(void) {
    CPU_t *cpu = new_cpu();
    InterruptController_t controller;
    intc_init(&controller);
    cpu_attach_interrupt_controller(cpu, &controller);
    __atomic_store_n(&controller.enable, 1ULL << INTC_LINE_KEYBOARD, __ATOMIC_RELEASE);
    __atomic_store_n(&controller.pending, 0, __ATOMIC_RELEASE);

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, trap_wait_inst());
    must_write_word(cpu, 0x108, scalar_add_imm(NRA, 1, NRA));
    must_write_word(cpu, 0x110, halt_inst());
    cpu->reg_s[NRA] = 0;
    uint64_t waited = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && !cpu->is_halt && cpu->is_waiting
            && cpu->reg_s[NIP] == 0x108ULL
            && cpu->reg_s[NRA] == 0
            && waited == 1,
        "TRAP WAIT suspends execution without consuming further steps"
    );

    intc_raise(&controller, INTC_LINE_KEYBOARD);
    uint64_t resumed = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt && !cpu->is_waiting
            && cpu->reg_s[NRA] == 1ULL
            && cpu->csr_cause == 0
            && resumed == 2,
        "pending interrupt wakes TRAP WAIT without trap when IE is clear"
    );

    reset_cpu(cpu, 0x100);
    __atomic_store_n(&controller.pending, 0, __ATOMIC_RELEASE);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_KEYBOARD_INTERRUPT, 0x400ULL);
    must_write_word(cpu, 0x100, csr_inst(SYSTEM_CSR_SET, CPU_CSR_STATUS, NR1));
    must_write_word(cpu, 0x108, trap_wait_inst());
    must_write_word(cpu, 0x110, scalar_add_imm(NRA, 1, NRA));
    must_write_word(cpu, 0x118, halt_inst());
    must_write_word(cpu, 0x400, halt_inst());
    cpu->reg_s[NR1] = CPU_STATUS_IE;
    cpu->reg_s[NRA] = 0;
    uint64_t armed = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && !cpu->is_halt && cpu->is_waiting
            && cpu->reg_s[NIP] == 0x110ULL
            && armed == 2,
        "TRAP WAIT waits after enabling global interrupts"
    );
    intc_raise(&controller, INTC_LINE_KEYBOARD);
    uint64_t delivered = run_cpu_limited(cpu, 100);
    test_check(
        !cpu->is_fault && cpu->is_halt && !cpu->is_waiting
            && cpu->reg_s[NRA] == 0
            && cpu->csr_epc == 0x110ULL
            && cpu->csr_cause == (CPU_CAUSE_INTERRUPT | CPU_VECTOR_KEYBOARD_INTERRUPT)
            && delivered == 1,
        "waking TRAP WAIT delivers interrupt when IE is set"
    );

    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_ILLEGAL_INSTRUCTION, 0x400ULL);
    must_write_word(cpu, 0x100, MK_TRAP(TRAP, WAIT, 0, 0, NR1, 0));
    must_write_word(cpu, 0x400, halt_inst());
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_ILLEGAL_INSTRUCTION
            && cpu->csr_epc == 0x100ULL,
        "TRAP WAIT rejects nonzero reserved fields"
    );

    cpu_attach_interrupt_controller(cpu, NULL);
    free_cpu(cpu);
}

static void test_memory_cache_paths(void) {
    CPU_t *cpu = new_cpu();
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    set_vector(cpu, 0x3000ULL, CPU_VECTOR_MEMORY_ACCESS, 0x600ULL);
    must_write_word(cpu, 0x600, halt_inst());

    const uint64_t data_address = 0x5000ULL;
    const uint64_t initial_value = 0x1122334455667788ULL;
    must_write_word(cpu, data_address, initial_value);

    must_write_word(cpu, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, 0x108, base_inst(STR, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x110, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    cpu->reg_s[NR1] = data_address;
    cpu->reg_s[NR3] = 0xAAAABBBBULL;
    cpu->reg_s[NR4] = data_address + 8;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR2] == initial_value
            && read_word(cpu, data_address + 8) == 0xAAAABBBBULL,
        "supervisor memory accesses work before region permissions are installed"
    );

    mmu_add_region(&cpu->mmu, data_address, 0x1000ULL, MMU_PERM_READ);
    must_write_word(cpu, 0x100, base_inst(STR, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x108, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    cpu->reg_s[NR3] = 0xCCCCDDDDULL;
    cpu->reg_s[NR4] = data_address;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
            && read_word(cpu, data_address) == initial_value,
        "adding a read-only region denies supervisor writes after the cache was warm"
    );

    must_write_word(cpu, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, 0x108, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    cpu->reg_s[NR1] = data_address;
    cpu->reg_s[NR2] = 0;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt && cpu->reg_s[NR2] == initial_value,
        "supervisor reads remain allowed after region permissions change"
    );

    mmu_clear_regions(&cpu->mmu);
    must_write_word(cpu, 0x100, base_inst(STR, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x108, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    cpu->reg_s[NR3] = 0xEEEEFFFFULL;
    cpu->reg_s[NR4] = data_address;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt && read_word(cpu, data_address) == 0xEEEEFFFFULL,
        "clearing regions restores supervisor write access"
    );

    must_write_word(cpu, 0x100, base_inst(COPY, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, 0x108, base_inst(COPY, NR3, 0, NR4, 0, 0, 0));
    must_write_word(cpu, 0x110, halt_inst());
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    cpu->reg_s[NR1] = 1;
    cpu->reg_s[NR3] = 2;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt && cpu->reg_s[NR2] == 1 && cpu->reg_s[NR4] == 2,
        "cached code page executes original instructions"
    );
    must_write_word(cpu, 0x108, base_inst(COPY, NR5, 0, NR6, 0, 0, 0));
    reset_cpu(cpu, 0x100);
    cpu->csr_vector_base = 0x3000ULL;
    cpu->reg_s[NR1] = 1;
    cpu->reg_s[NR3] = 2;
    cpu->reg_s[NR4] = 0;
    cpu->reg_s[NR5] = 3;
    cpu->reg_s[NR6] = 0;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && cpu->is_halt
            && cpu->reg_s[NR2] == 1
            && cpu->reg_s[NR4] == 0
            && cpu->reg_s[NR6] == 3,
        "modified instructions are observed through the cached code page"
    );
    free_cpu(cpu);

    CPU_t *small = calloc(1, sizeof(CPU_t));
    if (small == NULL || !cpu_init_with_memory(small, 0x1800ULL, 0x100)) {
        fprintf(stderr, "[FAIL] cannot allocate partial-page CPU\n");
        failures++;
        return;
    }
    small->csr_vector_base = 0x200ULL;
    set_vector(small, 0x200ULL, CPU_VECTOR_MEMORY_ACCESS, 0x300ULL);
    must_write_word(small, 0x300, halt_inst());
    must_write_word(small, 0x17F8ULL, 0x123456789ABBCCDULL);
    must_write_word(small, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    must_write_word(small, 0x108, base_inst(STR, NR3, 0, NR4, 0, 0, 0));
    must_write_word(small, 0x110, halt_inst());
    reset_cpu(small, 0x100);
    small->csr_vector_base = 0x200ULL;
    small->reg_s[NR1] = 0x17F8ULL;
    small->reg_s[NR3] = 0x5A5AULL;
    small->reg_s[NR4] = 0x17F8ULL;
    run_cpu(small);
    test_check(
        !small->is_fault && small->is_halt
            && small->reg_s[NR2] == 0x123456789ABBCCDULL
            && read_word(small, 0x17F8ULL) == 0x5A5AULL,
        "partial last page supports loads and stores through the slow path"
    );

    must_write_word(small, 0x100, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    must_write_word(small, 0x108, halt_inst());
    reset_cpu(small, 0x100);
    small->csr_vector_base = 0x200ULL;
    small->reg_s[NR1] = 0x1800ULL;
    small->reg_s[NR2] = 0;
    run_cpu(small);
    test_check(
        !small->is_fault && small->is_halt && small->csr_cause == CPU_VECTOR_MEMORY_ACCESS,
        "access beyond a non-page-aligned memory size still faults"
    );
    free_cpu(small);
}

static uint64_t strai_inst(uint64_t immediate, uint64_t address_register) {
    return base_inst(STRAI, 0, 0, address_register, imm_len_value(immediate), 0, immediate);
}

static bool run_supervisor_load_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t address,
    uint64_t *value_out
) {
    must_write_word(cpu, code_address, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, code_address + 8, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->reg_s[NR1] = address;
    cpu->reg_s[NR2] = 0;
    run_cpu(cpu);
    if (cpu->is_fault || !cpu->is_halt || cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS) {
        return false;
    }
    if (value_out != NULL) {
        *value_out = cpu->reg_s[NR2];
    }
    return true;
}

static bool run_supervisor_store_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t address,
    uint64_t value
) {
    must_write_word(cpu, code_address, base_inst(STR, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, code_address + 8, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->reg_s[NR1] = value;
    cpu->reg_s[NR2] = address;
    run_cpu(cpu);
    return !cpu->is_fault && cpu->is_halt && cpu->csr_cause != CPU_VECTOR_MEMORY_ACCESS;
}

static bool run_supervisor_exec_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t value,
    uint64_t *copied_out
) {
    must_write_word(cpu, code_address, base_inst(COPY, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, code_address + 8, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->reg_s[NR1] = value;
    cpu->reg_s[NR2] = 0;
    run_cpu(cpu);
    if (cpu->is_fault || !cpu->is_halt || cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS) {
        return false;
    }
    if (copied_out != NULL) {
        *copied_out = cpu->reg_s[NR2];
    }
    return true;
}

static bool run_user_load_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t address,
    uint64_t *value_out
) {
    must_write_word(cpu, code_address, base_inst(LOAD, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, code_address + 8, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->csr_status &= ~CPU_STATUS_MODE;
    cpu->reg_s[NR1] = address;
    cpu->reg_s[NR2] = 0;
    run_cpu(cpu);
    if (cpu->is_fault || !cpu->is_halt || cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS) {
        return false;
    }
    if (value_out != NULL) {
        *value_out = cpu->reg_s[NR2];
    }
    return true;
}

static bool run_user_store_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t address,
    uint64_t value
) {
    must_write_word(cpu, code_address, base_inst(STR, NR1, 0, NR2, 0, 0, 0));
    must_write_word(cpu, code_address + 8, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->csr_status &= ~CPU_STATUS_MODE;
    cpu->reg_s[NR1] = value;
    cpu->reg_s[NR2] = address;
    run_cpu(cpu);
    return !cpu->is_fault && cpu->is_halt && cpu->csr_cause != CPU_VECTOR_MEMORY_ACCESS;
}

static void apply_permission_case(CPU_t *cpu, int which) {
    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    switch (which) {
        case 1:
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x1000ULL, MMU_PERM_READ);
            break;
        case 2:
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x1000ULL, MMU_PERM_READ | MMU_PERM_WRITE);
            break;
        case 3:
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x1000ULL, MMU_PERM_WRITE);
            break;
        case 4:
            mmu_add_region(&cpu->mmu, 0x4800ULL, 0x100ULL, MMU_PERM_READ | MMU_PERM_WRITE);
            break;
        case 5:
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x1000ULL, MMU_PERM_READ | MMU_PERM_WRITE);
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x800ULL, MMU_PERM_READ);
            break;
        case 6:
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x800ULL, MMU_PERM_READ | MMU_PERM_WRITE);
            mmu_add_region(&cpu->mmu, 0x4800ULL, 0x100ULL, MMU_PERM_READ);
            break;
        case 7:
            mmu_add_region(&cpu->mmu, 0x3FF8ULL, 0x10ULL, MMU_PERM_READ);
            break;
        case 8:
            mmu_add_region(&cpu->mmu, 0x4000ULL, 0x1000ULL, MMU_PERM_EXECUTE);
            break;
        default:
            break;
    }
}

static bool run_mmio_readonly_region_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t data_address,
    uint64_t value
) {
    must_write_word(cpu, code_address + 0x00, strai_inst(0x4000ULL, NR1));
    must_write_word(cpu, code_address + 0x08, strai_inst(0x1000ULL, NR2));
    must_write_word(cpu, code_address + 0x10, strai_inst(MMU_PERM_READ, NR3));
    must_write_word(cpu, code_address + 0x18, strai_inst(MMU_IO_COMMAND_ADD_REGION, NR4));
    must_write_word(cpu, code_address + 0x20, base_inst(STR, NR6, 0, NR5, 0, 0, 0));
    must_write_word(cpu, code_address + 0x28, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->reg_s[NR1] = MMIO_MMU_BASE + MMU_IO_REGISTER_START;
    cpu->reg_s[NR2] = MMIO_MMU_BASE + MMU_IO_REGISTER_LENGTH;
    cpu->reg_s[NR3] = MMIO_MMU_BASE + MMU_IO_REGISTER_PERMISSIONS;
    cpu->reg_s[NR4] = MMIO_MMU_BASE + MMU_IO_REGISTER_COMMAND;
    cpu->reg_s[NR5] = data_address;
    cpu->reg_s[NR6] = value;
    run_cpu(cpu);
    return cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
}

static bool run_mmio_clear_regions_probe(
    CPU_t *cpu,
    uint64_t code_address,
    uint64_t vector_base,
    uint64_t data_address,
    uint64_t value
) {
    must_write_word(cpu, code_address + 0x00, strai_inst(MMU_IO_COMMAND_CLEAR_REGIONS, NR1));
    must_write_word(cpu, code_address + 0x08, base_inst(STR, NR6, 0, NR5, 0, 0, 0));
    must_write_word(cpu, code_address + 0x10, halt_inst());
    reset_cpu(cpu, code_address);
    cpu->csr_vector_base = vector_base;
    cpu->reg_s[NR1] = MMIO_MMU_BASE + MMU_IO_REGISTER_COMMAND;
    cpu->reg_s[NR5] = data_address;
    cpu->reg_s[NR6] = value;
    run_cpu(cpu);
    return !cpu->is_fault && cpu->is_halt && cpu->csr_cause == 0;
}

static void test_cache_permission_consistency(void) {
    CPU_t *cpu = new_cpu();
    const uint64_t vector_base = 0x3000ULL;
    const uint64_t handler = 0x3100ULL;
    const uint64_t probe_code = 0x7000ULL;
    const uint64_t data_page = 0x4000ULL;

    must_write_word(cpu, handler, halt_inst());
    set_vector(cpu, vector_base, CPU_VECTOR_MEMORY_ACCESS, handler);

    const uint64_t addresses[] = {
        0x3FF8ULL, 0x4000ULL, 0x4008ULL, 0x47F8ULL,
        0x4800ULL, 0x4808ULL, 0x4FF8ULL, 0x5000ULL,
    };
    bool oracle_ok = true;
    for (int which = 0; which <= 8; which++) {
        apply_permission_case(cpu, which);
        for (size_t index = 0; index < sizeof(addresses) / sizeof(addresses[0]); index++) {
            uint64_t address = addresses[index];
            uint64_t memory_value = read_word(cpu, address);
            uint64_t loaded = 0;
            bool expected_read = mmu_check_access_mode(
                &cpu->mmu, address, 8ULL, MMU_PERM_READ, false
            );
            bool actual_read = run_supervisor_load_probe(
                cpu, probe_code, vector_base, address, &loaded
            );
            if (actual_read != expected_read || (actual_read && loaded != memory_value)) {
                oracle_ok = false;
                fprintf(
                    stderr,
                    "[INFO] read mismatch case=%d address=%#llx expected=%d actual=%d loaded=%#llx memory=%#llx\n",
                    which,
                    (unsigned long long)address,
                    (int)expected_read,
                    (int)actual_read,
                    (unsigned long long)loaded,
                    (unsigned long long)memory_value
                );
            }
            uint64_t before_store = read_word(cpu, address);
            uint64_t marker = 0xA5A5000000000000ULL | address;
            bool expected_write = mmu_check_access_mode(
                &cpu->mmu, address, 8ULL, MMU_PERM_WRITE, false
            );
            bool actual_write = run_supervisor_store_probe(
                cpu, probe_code, vector_base, address, marker
            );
            uint64_t after_store = read_word(cpu, address);
            if (actual_write != expected_write
                || (expected_write && after_store != marker)
                || (!expected_write && after_store != before_store)) {
                oracle_ok = false;
                fprintf(
                    stderr,
                    "[INFO] write mismatch case=%d address=%#llx expected=%d actual=%d before=%#llx after=%#llx\n",
                    which,
                    (unsigned long long)address,
                    (int)expected_write,
                    (int)actual_write,
                    (unsigned long long)before_store,
                    (unsigned long long)after_store
                );
            }
        }
    }
    test_check(oracle_ok, "page and permission caches match MMU access results across region layouts");

    bool user_oracle_ok = true;
    for (int which = 0; which <= 8; which++) {
        apply_permission_case(cpu, which);
        for (size_t index = 0; index < sizeof(addresses) / sizeof(addresses[0]); index++) {
            uint64_t address = addresses[index];
            uint64_t memory_value = read_word(cpu, address);
            uint64_t loaded = 0;
            bool expected_read = mmu_check_access_mode(
                &cpu->mmu, address, 8ULL, MMU_PERM_READ, true
            );
            bool actual_read = run_user_load_probe(
                cpu, 0x1000ULL, vector_base, address, &loaded
            );
            if (actual_read != expected_read || (actual_read && loaded != memory_value)) {
                user_oracle_ok = false;
                fprintf(
                    stderr,
                    "[INFO] user read mismatch case=%d address=%#llx expected=%d actual=%d loaded=%#llx memory=%#llx\n",
                    which,
                    (unsigned long long)address,
                    (int)expected_read,
                    (int)actual_read,
                    (unsigned long long)loaded,
                    (unsigned long long)memory_value
                );
            }
            uint64_t before_store = read_word(cpu, address);
            uint64_t marker = 0x5A5A000000000000ULL | address;
            bool expected_write = mmu_check_access_mode(
                &cpu->mmu, address, 8ULL, MMU_PERM_WRITE, true
            );
            bool actual_write = run_user_store_probe(
                cpu, 0x1000ULL, vector_base, address, marker
            );
            uint64_t after_store = read_word(cpu, address);
            if (actual_write != expected_write
                || (expected_write && after_store != marker)
                || (!expected_write && after_store != before_store)) {
                user_oracle_ok = false;
                fprintf(
                    stderr,
                    "[INFO] user write mismatch case=%d address=%#llx expected=%d actual=%d before=%#llx after=%#llx\n",
                    which,
                    (unsigned long long)address,
                    (int)expected_write,
                    (int)actual_write,
                    (unsigned long long)before_store,
                    (unsigned long long)after_store
                );
            }
        }
    }
    test_check(
        user_oracle_ok,
        "user permission cache matches MMU user access results across region layouts"
    );

    mmu_clear_regions(&cpu->mmu);
    uint64_t copied = 0;
    bool exec_ok = run_supervisor_exec_probe(cpu, 0x6000ULL, vector_base, 0x1234ULL, &copied)
        && copied == 0x1234ULL;
    test_check(exec_ok, "execution cache works with no regions");

    mmu_add_region(&cpu->mmu, 0x6000ULL, 0x1000ULL, MMU_PERM_READ);
    copied = 0;
    bool exec_denied = !run_supervisor_exec_probe(cpu, 0x6000ULL, vector_base, 0x5678ULL, &copied)
        && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    test_check(exec_denied, "removing execute permission invalidates cached code page");

    mmu_clear_regions(&cpu->mmu);
    copied = 0;
    bool exec_restored = run_supervisor_exec_probe(cpu, 0x6000ULL, vector_base, 0x9ABCULL, &copied)
        && copied == 0x9ABCULL;
    test_check(exec_restored, "clearing regions restores cached code page execution");

    mmu_add_region(&cpu->mmu, 0x6000ULL, 8ULL, MMU_PERM_READ);
    bool partial_denied = !run_supervisor_exec_probe(cpu, 0x6000ULL, vector_base, 1ULL, NULL);
    bool partial_allowed = run_supervisor_exec_probe(cpu, 0x6100ULL, vector_base, 0x2468ULL, &copied)
        && copied == 0x2468ULL;
    test_check(
        partial_denied && partial_allowed,
        "partially denied code page follows exact address permissions"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, 0x3000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE
    );
    bool supervisor_warm = run_supervisor_load_probe(
        cpu, probe_code, vector_base, data_page, NULL
    ) && run_supervisor_store_probe(
        cpu, probe_code, vector_base, data_page + 8, 0x1111ULL
    );
    uint64_t user_value = 0;
    bool user_denied = !run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    bool user_store_denied = !run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 8, 0x2222ULL
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    test_check(
        supervisor_warm && user_denied && user_store_denied,
        "supervisor cache entries do not grant user mode access"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, 0x3000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    must_write_word(cpu, data_page, 0x3333ULL);
    bool user_loaded = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    ) && user_value == 0x3333ULL;
    bool user_stored = run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 8, 0x4444ULL
    ) && read_word(cpu, data_page + 8) == 0x4444ULL;
    bool user_gap_denied = !run_user_load_probe(
        cpu, 0x1000ULL, vector_base, 0x6000ULL, NULL
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    test_check(
        user_loaded && user_stored && user_gap_denied,
        "user access uses user permissions and rejects uncovered addresses"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x3000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE
    );
    mmu_add_region(&cpu->mmu, 0x1000ULL, 0x1000ULL, MMU_PERM_READ | MMU_PERM_EXECUTE);
    bool supervisor_code_ok = run_supervisor_exec_probe(
        cpu, 0x1000ULL, vector_base, 0x7777ULL, NULL
    );
    bool user_code_denied = !run_user_load_probe(
        cpu, 0x1000ULL, vector_base, 0x1000ULL, NULL
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    test_check(
        supervisor_code_ok && user_code_denied,
        "user instruction fetch does not use cached supervisor execute permission"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x3000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE
    );
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    bool user_code_allowed = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, 0x1000ULL, NULL
    );
    test_check(user_code_allowed, "user instruction fetch works on user-executable region");

    MMUIODevice_t mmu_io;
    MMIOBus_t bus;
    mmu_io_device_init(&mmu_io, &cpu->mmu);
    mmio_bus_init(&bus);
    MMIODevice_t mmu_io_mmio = mmu_io_device_mmio(&mmu_io);
    mmio_bus_register(&bus, &mmu_io_mmio);
    cpu_attach_mmio(cpu, &bus);

    mmu_clear_regions(&cpu->mmu);
    must_write_word(cpu, data_page, 0x5555ULL);
    bool mmio_warm = run_supervisor_load_probe(
        cpu, probe_code, vector_base, data_page, NULL
    ) && run_supervisor_store_probe(
        cpu, probe_code, vector_base, data_page + 8, 0x6666ULL
    );
    bool mmio_denied = run_mmio_readonly_region_probe(
        cpu, 0x6000ULL, vector_base, data_page, 0xDEADBEEFULL
    );
    uint64_t status = 1;
    uint64_t region_count = 0;
    bool mmio_status_ok = mmio_bus_read64(
        &bus, MMIO_MMU_BASE + MMU_IO_REGISTER_STATUS, &status
    ) == MMIO_RESULT_OK && status == MMU_IO_STATUS_OK
        && mmio_bus_read64(
            &bus, MMIO_MMU_BASE + MMU_IO_REGISTER_REGION_COUNT, &region_count
        ) == MMIO_RESULT_OK && region_count == 1;
    test_check(
        mmio_warm && mmio_denied && mmio_status_ok
            && read_word(cpu, data_page) == 0x5555ULL,
        "MMIO region add invalidates cached write permission"
    );

    bool mmio_allowed = run_mmio_clear_regions_probe(
        cpu, 0x6000ULL, vector_base, data_page, 0xCAFEBABEULL
    );
    region_count = 1;
    mmio_bus_read64(
        &bus, MMIO_MMU_BASE + MMU_IO_REGISTER_REGION_COUNT, &region_count
    );
    test_check(
        mmio_allowed && region_count == 0 && read_word(cpu, data_page) == 0xCAFEBABEULL,
        "MMIO region clear invalidates cached permission state"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    must_write_word(cpu, data_page, 0x7777ULL);
    user_value = 0;
    bool user_warm = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    ) && user_value == 0x7777ULL
        && run_user_store_probe(cpu, 0x1000ULL, vector_base, data_page + 8, 0x8888ULL);
    mmu_add_region(&cpu->mmu, data_page, 0x1000ULL, MMU_PERM_READ | MMU_PERM_USER);
    bool user_revoked = !run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 8, 0x9999ULL
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS
        && read_word(cpu, data_page + 8) == 0x8888ULL;
    bool user_read_ok = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    ) && user_value == 0x7777ULL;
    test_check(
        user_warm && user_revoked && user_read_ok,
        "user permission cache invalidates when regions are tightened"
    );

    mmu_clear_regions(&cpu->mmu);
    bool user_cleared_denied = !run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    );
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    bool user_regranted = run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 16, 0xAAAAULL
    ) && read_word(cpu, data_page + 16) == 0xAAAAULL;
    test_check(
        user_cleared_denied && user_regranted,
        "clearing regions invalidates cached user permissions and regranting restores access"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x10ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    bool partial_user_read = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    );
    bool partial_user_write = run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 8, 0xBBBBULL
    );
    bool partial_user_denied = !run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page + 0x100ULL, &user_value
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    test_check(
        partial_user_read && partial_user_write && partial_user_denied,
        "user cache falls back to exact checks on partially covered pages"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x100ULL,
        MMU_PERM_READ | MMU_PERM_USER
    );
    must_write_word(cpu, data_page + 0x200ULL, 0xCCCCULL);
    bool overlap_outside_write = run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 0x200ULL, 0xDDDDULL
    ) && read_word(cpu, data_page + 0x200ULL) == 0xDDDDULL;
    bool overlap_inside_write_denied = !run_user_store_probe(
        cpu, 0x1000ULL, vector_base, data_page + 8, 0xEEEEULL
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    bool overlap_inside_read = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, &user_value
    );
    test_check(
        overlap_outside_write && overlap_inside_write_denied && overlap_inside_read,
        "user cache preserves overlapping region intersections"
    );

    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x3000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE
    );
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    bool user_exec_warm = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, NULL
    );
    mmu_add_region(&cpu->mmu, 0x1000ULL, 0x1000ULL, MMU_PERM_READ | MMU_PERM_USER);
    bool user_exec_revoked = !run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, NULL
    ) && cpu->csr_cause == CPU_VECTOR_MEMORY_ACCESS;
    mmu_clear_regions(&cpu->mmu);
    mmu_add_region(
        &cpu->mmu, 0x3000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE
    );
    mmu_add_region(
        &cpu->mmu, 0x1000ULL, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_EXECUTE | MMU_PERM_USER
    );
    mmu_add_region(
        &cpu->mmu, data_page, 0x1000ULL,
        MMU_PERM_READ | MMU_PERM_WRITE | MMU_PERM_USER
    );
    bool user_exec_restored = run_user_load_probe(
        cpu, 0x1000ULL, vector_base, data_page, NULL
    );
    test_check(
        user_exec_warm && user_exec_revoked && user_exec_restored,
        "user execute permission cache invalidates with region changes"
    );

    cpu_attach_mmio(cpu, NULL);
    free_cpu(cpu);
}

int main(void) {
    test_csr_instructions();
    test_software_trap_and_eret();
    test_double_fault_and_invalid_csr();
    test_privilege_and_user_memory();
    test_interrupt_delivery();
    test_trap_wait();
    test_memory_cache_paths();
    test_cache_permission_consistency();

    if (failures != 0) {
        fprintf(stderr, "%d system test(s) failed\n", failures);
        return 1;
    }
    printf("All system tests passed\n");
    return 0;
}
