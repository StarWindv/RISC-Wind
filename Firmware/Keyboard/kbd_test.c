#include "../../Assembler/assembler.h"
#include "../../CPU/boot.h"
#include "../../CPU/cpu.h"
#include "../../Devices/interrupt_controller.h"
#include "../../Devices/keyboard_controller.h"
#include "../../Devices/mmio.h"
#include "../../Devices/terminal.h"
#include "../../Image/image_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FIRMWARE_IMAGE ".temp/kbd_test_firmware.img"
#define TEST_GUEST_SOURCE ".temp/kbd_test_guest.asm"
#define TEST_GUEST_IMAGE ".temp/kbd_test_guest.img"

#define GUEST_POLL_BEFORE 0x4000ULL
#define GUEST_READY 0x4008ULL
#define GUEST_RESULT_LENGTH 0x4010ULL
#define GUEST_POLL_AFTER 0x4018ULL
#define GUEST_SAVED_NR8 0x4020ULL
#define GUEST_SAVED_NR9 0x4028ULL
#define GUEST_SAVED_NRA 0x4030ULL
#define GUEST_SAVED_BPR 0x4038ULL
#define GUEST_SAVED_TPR 0x4040ULL
#define GUEST_LINE_BUFFER 0x5000ULL
#define GUEST_LINE_CAPACITY 8U
#define GUEST_MEMORY_SIZE 0x20000ULL

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static bool write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    bool ok = fwrite(text, 1, strlen(text), file) == strlen(text);
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

static uint32_t read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static uint8_t *read_file(const char *path, size_t *size_out) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    uint8_t *buffer = malloc((size_t)length);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    size_t received = fread(buffer, 1, (size_t)length, file);
    fclose(file);
    if (received != (size_t)length) {
        free(buffer);
        return NULL;
    }
    *size_out = (size_t)length;
    return buffer;
}

struct TestSink {
    uint8_t bytes[512];
    size_t length;
};

static void sink_write(void *context, const uint8_t *bytes, size_t length) {
    struct TestSink *sink = (struct TestSink *)context;
    for (size_t index = 0; index < length && sink->length < sizeof(sink->bytes); index++) {
        sink->bytes[sink->length++] = bytes[index];
    }
}

static uint64_t read_cpu_word(CPU_t *cpu, uint64_t address) {
    uint8_t bytes[8];
    if (!cpu_memory_read(cpu, address, bytes, sizeof(bytes))) {
        return UINT64_MAX;
    }
    return read_le64(bytes);
}

static bool load_guest_image(CPU_t *cpu, const uint8_t *image, size_t image_size) {
    if (image == NULL || image_size < IMAGE_HEADER_SIZE) {
        return false;
    }
    uint32_t segment_count = read_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT);
    for (uint32_t index = 0; index < segment_count; index++) {
        const uint8_t *segment = image + IMAGE_HEADER_SIZE + (size_t)index * IMAGE_SEGMENT_ENTRY_SIZE;
        uint64_t start = read_le64(segment + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
        uint64_t length = read_le64(segment + IMAGE_SEGMENT_OFFSET_LENGTH);
        uint64_t file_offset = read_le64(segment + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
        uint32_t flags = read_le32(segment + IMAGE_SEGMENT_OFFSET_FLAGS);
        if ((flags & IMAGE_FLAG_OCCUPIES_FILE) == 0 || length == 0) {
            continue;
        }
        if (file_offset > image_size || length > image_size - file_offset
            || !cpu_memory_write(cpu, start, image + file_offset, length)) {
            return false;
        }
    }
    return true;
}

static const char *guest_source =
    "@[set_locate(target=0x1000)]\n"
    "@[code]\n"
    "@[include(path=\"../Firmware/Keyboard/wind_kbd.asm\")]\n"
    "start:\n"
    "    SSUB TPR, TPR TPR\n"
    "    SADD 0x1E000, TPR TPR\n"
    "    SSUB NR8, NR8 NR8\n"
    "    SADD 0x111, NR8 NR8\n"
    "    SSUB NR9, NR9 NR9\n"
    "    SADD 0x222, NR9 NR9\n"
    "    SSUB NRA, NRA NRA\n"
    "    SADD 0x333, NRA NRA\n"
    "    SSUB BPR, BPR BPR\n"
    "    SADD 0x444, BPR BPR\n"
    "    SADD 8, NIP LR\n"
    "    JMP wind_kbd_poll\n"
    "    SSUB MR, MR MR\n"
    "    SADD 0x4000, MR MR\n"
    "    STR NR1 MR\n"
    "    SADD 8, NIP LR\n"
    "    JMP wind_kbd_init\n"
    "    SSUB MR, MR MR\n"
    "    SADD 0x4008, MR MR\n"
    "    SSUB NR1, NR1 NR1\n"
    "    SADD 1, NR1 NR1\n"
    "    STR NR1 MR\n"
    "    ADDR line_buffer NR1\n"
    "    SSUB NR2, NR2 NR2\n"
    "    SADD 8, NR2 NR2\n"
    "    SADD 8, NIP LR\n"
    "    JMP wind_kbd_readline\n"
    "    SSUB MR, MR MR\n"
    "    SADD 0x4010, MR MR\n"
    "    STR NR1 MR\n"
    "    SADD 8, NIP LR\n"
    "    JMP wind_kbd_poll\n"
    "    SSUB MR, MR MR\n"
    "    SADD 0x4018, MR MR\n"
    "    STR NR1 MR\n"
    "    SSUB MR, MR MR\n"
    "    SADD 0x4020, MR MR\n"
    "    STR NR8 MR\n"
    "    SADD 8, MR MR\n"
    "    STR NR9 MR\n"
    "    SADD 8, MR MR\n"
    "    STR NRA MR\n"
    "    SADD 8, MR MR\n"
    "    STR BPR MR\n"
    "    SADD 8, MR MR\n"
    "    STR TPR MR\n"
    "    HALT\n"
    "@[set_locate(target=0x4000)]\n"
    "@[data(init=false, permission=\"rw\")]\n"
    "results: @[byte(8)] 0, 0, 0, 0, 0, 0, 0, 0, 0\n"
    "@[set_locate(target=0x5000)]\n"
    "@[data(init=false, permission=\"rw\")]\n"
    "line_buffer: @[byte(8)] 0\n";

static void run_scenario(
    const uint8_t *guest_image,
    size_t guest_image_size,
    uint64_t mmio_base,
    const HostKeyEvent_t *events,
    size_t event_count,
    const uint8_t *expected_line,
    size_t expected_line_length,
    const uint8_t *expected_output,
    size_t expected_output_length,
    const char *name
) {
    char description[256];
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    uint64_t entry_address = guest_image != NULL && guest_image_size >= IMAGE_HEADER_SIZE
        ? read_le64(guest_image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS)
        : 0;
    if (cpu == NULL || !cpu_init_with_memory(cpu, GUEST_MEMORY_SIZE, entry_address)) {
        fprintf(stderr, "[FAIL] %s: cannot allocate CPU\n", name);
        failures++;
        free(cpu);
        return;
    }
    if (!boot_info_write(cpu, GUEST_MEMORY_SIZE, mmio_base)) {
        fprintf(stderr, "[FAIL] %s: cannot write boot info\n", name);
        failures++;
        cpu_destroy(cpu);
        free(cpu);
        return;
    }
    if (!load_guest_image(cpu, guest_image, guest_image_size)) {
        fprintf(stderr, "[FAIL] %s: cannot load guest image\n", name);
        failures++;
        cpu_destroy(cpu);
        free(cpu);
        return;
    }

    struct TestSink sink;
    memset(&sink, 0, sizeof(sink));
    Terminal_t terminal;
    terminal.context = &sink;
    terminal.write = sink_write;
    terminal.get_size = NULL;
    TerminalDevice_t terminal_device;
    terminal_device_init(&terminal_device, &terminal);

    static KeyboardController_t keyboard_controller;
    InterruptController_t interrupt_controller;
    intc_init(&interrupt_controller);
    bool controller_ready = keyboard_controller_init(&keyboard_controller, TEST_FIRMWARE_IMAGE);
    keyboard_controller_attach_interrupt_controller(&keyboard_controller, &interrupt_controller);

    MMIOBus_t bus;
    mmio_bus_init_with_base(&bus, mmio_base);
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    MMIODevice_t intc_mmio_device = intc_mmio(&interrupt_controller);
    MMIODevice_t keyboard_mmio = keyboard_controller_mmio(&keyboard_controller);
    bool registered = controller_ready
        && mmio_bus_register(&bus, &terminal_mmio)
        && mmio_bus_register(&bus, &intc_mmio_device)
        && mmio_bus_register(&bus, &keyboard_mmio);
    if (!registered) {
        fprintf(stderr, "[FAIL] %s: cannot initialize devices\n", name);
        failures++;
        keyboard_controller_destroy(&keyboard_controller);
        cpu_destroy(cpu);
        free(cpu);
        return;
    }
    cpu_attach_mmio(cpu, &bus);
    cpu_attach_terminal(cpu, &terminal);
    cpu_attach_interrupt_controller(cpu, &interrupt_controller);

    for (size_t index = 0; index < event_count; index++) {
        keyboard_controller_push_host_event(&keyboard_controller, &events[index]);
    }

    uint64_t steps = 0;
    while (!cpu->is_halt && steps < 50000000ULL) {
        step_cpu(cpu);
        steps++;
        if ((steps % KEYBOARD_MCU_STEP_INTERVAL) == 0) {
            keyboard_controller_step(&keyboard_controller, KEYBOARD_MCU_STEP_QUANTUM);
        }
    }
    snprintf(description, sizeof(description), "%s: guest initializes keyboard controller", name);
    test_check(read_cpu_word(cpu, GUEST_READY) == 1 && !cpu->is_fault, description);
    snprintf(description, sizeof(description), "%s: guest halts without fault", name);
    test_check(cpu->is_halt && !cpu->is_fault, description);

    snprintf(description, sizeof(description), "%s: poll returns -1 when FIFO is empty", name);
    test_check(
        read_cpu_word(cpu, GUEST_POLL_BEFORE) == UINT64_MAX && read_cpu_word(cpu, GUEST_POLL_AFTER) == UINT64_MAX,
        description
    );

    snprintf(description, sizeof(description), "%s: readline returns expected length", name);
    test_check(read_cpu_word(cpu, GUEST_RESULT_LENGTH) == (uint64_t)expected_line_length, description);

    uint8_t line_bytes[GUEST_LINE_CAPACITY];
    bool line_read = cpu_memory_read(cpu, GUEST_LINE_BUFFER, line_bytes, sizeof(line_bytes));
    bool line_matches = line_read && expected_line_length < GUEST_LINE_CAPACITY;
    for (size_t index = 0; index < expected_line_length && line_matches; index++) {
        if (line_bytes[index] != expected_line[index]) {
            line_matches = false;
        }
    }
    if (line_matches && line_bytes[expected_line_length] != 0) {
        line_matches = false;
    }
    snprintf(description, sizeof(description), "%s: line buffer matches and is NUL terminated", name);
    test_check(line_matches, description);

    snprintf(description, sizeof(description), "%s: readline echoes stored input", name);
    test_check(
        sink.length == expected_output_length && memcmp(sink.bytes, expected_output, expected_output_length) == 0,
        description
    );
    if (sink.length != expected_output_length || memcmp(sink.bytes, expected_output, expected_output_length) != 0) {
        fprintf(stderr, "[INFO] %s expected %zu output bytes, got %zu: '%.*s'\n",
            name, expected_output_length, sink.length, (int)sink.length, (const char *)sink.bytes);
    }

    snprintf(description, sizeof(description), "%s: callee-saved registers survive library calls", name);
    test_check(
        read_cpu_word(cpu, GUEST_SAVED_NR8) == 0x111ULL
            && read_cpu_word(cpu, GUEST_SAVED_NR9) == 0x222ULL
            && read_cpu_word(cpu, GUEST_SAVED_NRA) == 0x333ULL
            && read_cpu_word(cpu, GUEST_SAVED_BPR) == 0x444ULL
            && read_cpu_word(cpu, GUEST_SAVED_TPR) == 0x1E000ULL,
        description
    );

    keyboard_controller_destroy(&keyboard_controller);
    cpu_destroy(cpu);
    free(cpu);
}

int main(void) {
    remove(TEST_FIRMWARE_IMAGE);
    remove(TEST_GUEST_SOURCE);
    remove(TEST_GUEST_IMAGE);

    char error[512];
    error[0] = '\0';
    bool firmware_assembled = assembler_assemble_file(
        "Firmware/Keyboard/keyboard_firmware.asm",
        TEST_FIRMWARE_IMAGE,
        "entry",
        error,
        sizeof(error)
    );
    test_check(firmware_assembled, "assemble keyboard firmware for guest test");
    if (!firmware_assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    test_check(write_text(TEST_GUEST_SOURCE, guest_source), "write guest keyboard test source");
    error[0] = '\0';
    bool guest_assembled = assembler_assemble_file(TEST_GUEST_SOURCE, TEST_GUEST_IMAGE, "start", error, sizeof(error));
    test_check(guest_assembled, "assemble guest program using wind_kbd library");
    if (!guest_assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    size_t guest_image_size = 0;
    uint8_t *guest_image = read_file(TEST_GUEST_IMAGE, &guest_image_size);
    test_check(guest_image != NULL && guest_image_size >= IMAGE_HEADER_SIZE, "read guest keyboard test image");
    if (guest_image == NULL) {
        return 1;
    }

    HostKeyEvent_t basic_events[] = {
        { 'h', 0x48, 0, false },
        { 'h', 0x48, 0, true },
        { 'i', 0x49, 0, false },
        { 0x08, 0x08, 0, false },
        { '!', 0x21, 0, false },
        { 0x0D, 0x0D, 0, false },
    };
    const uint8_t basic_line[] = { 'h', '!' };
    const uint8_t basic_output[] = { 'h', 'i', 0x08, 0x20, 0x08, '!', 0x0D, 0x0A };
    run_scenario(
        guest_image,
        guest_image_size,
        MMIO_BASE,
        basic_events,
        sizeof(basic_events) / sizeof(basic_events[0]),
        basic_line,
        sizeof(basic_line),
        basic_output,
        sizeof(basic_output),
        "basic line editing"
    );

    HostKeyEvent_t utf8_events[] = {
        { 0x00E9, 0, 0, false },
        { 0x4E2D, 0, 0, false },
        { 'A', 0x41, 0, false },
        { 'B', 0x42, 0, false },
        { 'C', 0x43, 0, false },
        { 0x7F, 0x2E, 0, false },
        { 'C', 0x43, 0, false },
        { 0x0D, 0x0D, 0, false },
    };
    const uint8_t utf8_line[] = { 0xC3, 0xA9, 0xE4, 0xB8, 0xAD, 'A', 'C' };
    const uint8_t utf8_output[] = {
        0xC3, 0xA9, 0xE4, 0xB8, 0xAD, 'A', 'B', 0x08, 0x20, 0x08, 'C', 0x0D, 0x0A,
    };
    run_scenario(
        guest_image,
        guest_image_size,
        0x200000000ULL,
        utf8_events,
        sizeof(utf8_events) / sizeof(utf8_events[0]),
        utf8_line,
        sizeof(utf8_line),
        utf8_output,
        sizeof(utf8_output),
        "UTF-8 input, capacity limit and backspace"
    );

    free(guest_image);
    remove(TEST_FIRMWARE_IMAGE);
    remove(TEST_GUEST_SOURCE);
    remove(TEST_GUEST_IMAGE);

    if (failures != 0) {
        fprintf(stderr, "%d keyboard guest test(s) failed\n", failures);
        return 1;
    }
    printf("All keyboard guest tests passed\n");
    return 0;
}
