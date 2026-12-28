// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "../CPU/cpu.h"
#include "./mmio.h"
#include "./terminal.h"
#include "./clock.h"
#include "./interrupt_controller.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../Image/host_platform.h"

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

struct TestSink {
    uint8_t bytes[256];
    size_t length;
};

struct TestSize {
    uint16_t rows;
    uint16_t columns;
};

static void test_sink_write(void *context, const uint8_t *bytes, size_t length) {
    struct TestSink *sink = (struct TestSink *)context;
    for (size_t index = 0; index < length && sink->length < sizeof(sink->bytes); index++) {
        sink->bytes[sink->length++] = bytes[index];
    }
}

static bool test_sink_size(void *context, uint16_t *rows, uint16_t *columns) {
    struct TestSize *size = (struct TestSize *)context;
    *rows = size->rows;
    *columns = size->columns;
    return true;
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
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

static void must_write_word(CPU_t *cpu, uint64_t address, uint64_t word) {
    uint8_t bytes[8];
    write_le64(bytes, word);
    if (!cpu_memory_write(cpu, address, bytes, sizeof(bytes))) {
        fprintf(stderr, "[FAIL] cannot place instruction at %#llx\n", (unsigned long long)address);
        exit(1);
    }
}

static uint64_t strai_mmio_inst(uint64_t address_register, uint64_t value) {
    return MK_INST(
        NORMAL,
        BASE,
        STRAI,
        0,
        0,
        address_register,
        imm_len(value),
        MK_IMM(0, value)
    );
}

int main(void) {
    struct TestSink sink;
    memset(&sink, 0, sizeof(sink));
    Terminal_t terminal;
    terminal.context = &sink;
    terminal.write = test_sink_write;
    terminal.get_size = NULL;

    TerminalDevice_t terminal_device;
    test_check(terminal_device_init(&terminal_device, &terminal), "init terminal device");

    ClockDevice_t clock_device;
    test_check(clock_device_init(&clock_device), "init clock device");

    InterruptController_t interrupt_controller;
    test_check(intc_init(&interrupt_controller), "init interrupt controller");

    MMIOBus_t bus;
    mmio_bus_init(&bus);
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    MMIODevice_t clock_mmio = clock_device_mmio(&clock_device);
    MMIODevice_t intc_mmio_device = intc_mmio(&interrupt_controller);
    test_check(mmio_bus_register(&bus, &terminal_mmio), "register terminal MMIO");
    test_check(mmio_bus_register(&bus, &clock_mmio), "register clock MMIO");
    test_check(mmio_bus_register(&bus, &intc_mmio_device), "register INTC MMIO");
    test_check(!mmio_bus_register(&bus, &terminal_mmio), "reject overlapping MMIO registration");

    uint64_t value = 0;
    test_check(
        mmio_bus_write64(&bus, MMIO_TERMINAL_BASE + TERMINAL_MMIO_REGISTER_TX, 'Q') == MMIO_RESULT_OK
            && sink.length == 1
            && sink.bytes[0] == 'Q',
        "terminal TX MMIO outputs byte"
    );
    test_check(
        mmio_bus_read64(&bus, MMIO_TERMINAL_BASE + TERMINAL_MMIO_REGISTER_STATUS, &value) == MMIO_RESULT_OK
            && value == 1,
        "terminal STATUS MMIO reads ready"
    );
    test_check(
        mmio_bus_read64(&bus, MMIO_TERMINAL_BASE + TERMINAL_MMIO_REGISTER_ROWS, &value) == MMIO_RESULT_OK
            && value == TERMINAL_DEFAULT_ROWS
            && mmio_bus_read64(&bus, MMIO_TERMINAL_BASE + TERMINAL_MMIO_REGISTER_COLUMNS, &value) == MMIO_RESULT_OK
            && value == TERMINAL_DEFAULT_COLUMNS,
        "terminal size MMIO falls back to defaults"
    );
    struct TestSize size = { 40, 120 };
    Terminal_t sized_terminal;
    sized_terminal.context = &size;
    sized_terminal.write = test_sink_write;
    sized_terminal.get_size = test_sink_size;
    TerminalDevice_t sized_device;
    test_check(
        terminal_device_init(&sized_device, &sized_terminal),
        "init sized terminal device"
    );
    MMIODevice_t sized_mmio = terminal_device_mmio(&sized_device);
    uint64_t rows_value = 0;
    uint64_t columns_value = 0;
    test_check(
        sized_mmio.read(sized_mmio.context, TERMINAL_MMIO_REGISTER_ROWS, &rows_value)
            && sized_mmio.read(sized_mmio.context, TERMINAL_MMIO_REGISTER_COLUMNS, &columns_value)
            && rows_value == 40 && columns_value == 120,
        "terminal size MMIO reads host dimensions"
    );
    size.rows = 31;
    size.columns = 101;
    test_check(
        sized_mmio.read(sized_mmio.context, TERMINAL_MMIO_REGISTER_ROWS, &rows_value)
            && sized_mmio.read(sized_mmio.context, TERMINAL_MMIO_REGISTER_COLUMNS, &columns_value)
            && rows_value == 31 && columns_value == 101,
        "terminal size MMIO refreshes on each read"
    );
    MMIOBus_t custom_bus;
    mmio_bus_init_with_base(&custom_bus, 0x200000000ULL);
    MMIODevice_t custom_terminal_mmio = terminal_device_mmio(&terminal_device);
    test_check(
        mmio_bus_register(&custom_bus, &custom_terminal_mmio)
            && mmio_bus_contains(&custom_bus, 0x200000000ULL, 8)
            && !mmio_bus_contains(&custom_bus, MMIO_TERMINAL_BASE, 8)
            && !mmio_bus_contains(&custom_bus, 0x200010000ULL, 8),
        "MMIO bus supports a custom 64-bit base"
    );
    sink.length = 0;
    test_check(
        mmio_bus_write64(&custom_bus, 0x200000000ULL + TERMINAL_MMIO_REGISTER_TX, 'Z') == MMIO_RESULT_OK
            && sink.length == 1
            && sink.bytes[0] == 'Z',
        "custom-base MMIO bus routes terminal TX"
    );
    test_check(
        mmio_bus_write64(&bus, MMIO_TERMINAL_BASE + 0x20ULL, 0) == MMIO_RESULT_ERROR,
        "terminal rejects unknown MMIO offset"
    );
    test_check(
        mmio_bus_write64(&bus, 0x20000000ULL, 0) == MMIO_RESULT_UNMAPPED,
        "unmapped MMIO address stays unmapped"
    );

    test_check(
        mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_FREQUENCY, 1000000ULL) == MMIO_RESULT_OK
            && mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_FREQUENCY, &value) == MMIO_RESULT_OK
            && value == 1000000ULL,
        "clock frequency register round-trips"
    );
    test_check(
        mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, CLOCK_CONTROL_ENABLE) == MMIO_RESULT_OK,
        "clock enable write"
    );
    host_sleep_ms(5);
    uint64_t ticks_running = 0;
    test_check(
        mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_TICKS, &ticks_running) == MMIO_RESULT_OK
            && ticks_running > 0,
        "clock ticks advance while enabled"
    );
    test_check(
        mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, 0) == MMIO_RESULT_OK,
        "clock disable write"
    );
    uint64_t ticks_stopped_a = 0;
    uint64_t ticks_stopped_b = 0;
    mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_TICKS, &ticks_stopped_a);
    host_sleep_ms(2);
    mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_TICKS, &ticks_stopped_b);
    test_check(ticks_stopped_a == ticks_stopped_b, "clock ticks freeze when disabled");
    test_check(
        mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, CLOCK_CONTROL_ENABLE | CLOCK_CONTROL_RESET) == MMIO_RESULT_OK,
        "clock reset and enable write"
    );
    uint64_t ticks_reset = 0;
    mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_TICKS, &ticks_reset);
    test_check(ticks_reset < ticks_running, "clock reset clears accumulated ticks");
    mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, 0);

    test_check(
        mmio_bus_write64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_ENABLE, INTC_LINE_MASK) == MMIO_RESULT_OK
            && mmio_bus_read64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_ENABLE, &value) == MMIO_RESULT_OK
            && value == INTC_LINE_MASK,
        "INTC enable mask round-trips"
    );
    uint64_t pending = 0;
    test_check(
        mmio_bus_write64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_TRIGGER, 0x6ULL) == MMIO_RESULT_OK
            && mmio_bus_read64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING, &pending) == MMIO_RESULT_OK
            && pending == 0x6ULL,
        "INTC trigger sets pending lines"
    );
    intc_raise(&interrupt_controller, INTC_LINE_TIMER);
    uint32_t selected_line = 99;
    test_check(
        mmio_bus_read64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING, &pending) == MMIO_RESULT_OK
            && pending == 0x7ULL
            && intc_get_pending_line(&interrupt_controller, &selected_line)
            && selected_line == INTC_LINE_TIMER,
        "INTC priority selects lowest pending line"
    );
    test_check(
        mmio_bus_write64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, 0x1ULL) == MMIO_RESULT_OK
            && mmio_bus_read64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING, &pending) == MMIO_RESULT_OK
            && pending == 0x6ULL
            && intc_get_pending_line(&interrupt_controller, &selected_line)
            && selected_line == INTC_LINE_DISK
            && mmio_bus_write64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, 0x6ULL) == MMIO_RESULT_OK,
        "INTC clear removes pending bits and advances priority"
    );
    test_check(
        mmio_bus_read64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, &value) == MMIO_RESULT_ERROR,
        "INTC write-only register rejects read"
    );

    clock_device_attach_interrupt_controller(&clock_device, &interrupt_controller);
    test_check(
        mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, CLOCK_CONTROL_ENABLE | CLOCK_CONTROL_IRQ_ENABLE | CLOCK_CONTROL_RESET) == MMIO_RESULT_OK,
        "clock timer enable write"
    );
    uint64_t ticks_before_compare = 0;
    mmio_bus_read64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_TICKS, &ticks_before_compare);
    test_check(
        mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_COMPARE, ticks_before_compare + 500ULL) == MMIO_RESULT_OK,
        "clock timer compare arm write"
    );
    bool timer_fired = false;
    for (int attempt = 0; attempt < 100; attempt++) {
        mmio_bus_read64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING, &pending);
        if ((pending & (1ULL << INTC_LINE_TIMER)) != 0) {
            timer_fired = true;
            break;
        }
        host_sleep_ms(2);
    }
    test_check(timer_fired, "clock timer compare raises timer interrupt line");
    mmio_bus_write64(&bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, 1ULL << INTC_LINE_TIMER);
    mmio_bus_write64(&bus, MMIO_CLOCK_BASE + CLOCK_MMIO_REGISTER_CONTROL, 0);

    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        clock_device_destroy(&clock_device);
        fprintf(stderr, "cannot allocate CPU\n");
        return 1;
    }
    cpu_init(cpu, 0x100);
    cpu_attach_mmio(cpu, &bus);
    cpu_attach_terminal(cpu, &terminal);

    sink.length = 0;
    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, strai_mmio_inst(NR1, 'H'));
    must_write_word(cpu, 0x108, strai_mmio_inst(NR1, 'i'));
    must_write_word(cpu, 0x110, strai_mmio_inst(NR1, '\n'));
    must_write_word(cpu, 0x118, MK_INST(NORMAL, BASE, HALT, 0, 0, 0, 0, 0));
    cpu->reg_s[NR1] = MMIO_TERMINAL_BASE;
    run_cpu(cpu);
    test_check(
        sink.length == 3 && memcmp(sink.bytes, "Hi\n", 3) == 0,
        "CPU store instructions route to terminal MMIO"
    );

    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, MK_INST(NORMAL, BASE, LOAD, NR2, 0, NR3, 0, 0));
    must_write_word(cpu, 0x108, MK_INST(NORMAL, BASE, HALT, 0, 0, 0, 0, 0));
    cpu->reg_s[NR2] = MMIO_TERMINAL_BASE + TERMINAL_MMIO_REGISTER_STATUS;
    run_cpu(cpu);
    test_check(cpu->reg_s[NR3] == 1, "CPU load instruction routes to terminal MMIO status");

    cpu_attach_mmio(cpu, &custom_bus);
    sink.length = 0;
    reset_cpu(cpu, 0x100);
    must_write_word(cpu, 0x100, strai_mmio_inst(NR1, 'K'));
    must_write_word(cpu, 0x108, MK_INST(NORMAL, BASE, HALT, 0, 0, 0, 0, 0));
    cpu->reg_s[NR1] = 0x200000000ULL;
    run_cpu(cpu);
    test_check(
        !cpu->is_fault && sink.length == 1 && sink.bytes[0] == 'K',
        "CPU store instructions route to terminal on custom MMIO base"
    );

    cpu_destroy(cpu);
    free(cpu);
    clock_device_destroy(&clock_device);

    if (failures != 0) {
        fprintf(stderr, "%d device test(s) failed\n", failures);
        return 1;
    }
    printf("All device tests passed\n");
    return 0;
}
