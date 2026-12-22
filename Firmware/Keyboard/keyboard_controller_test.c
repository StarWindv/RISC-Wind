#include "../../Assembler/assembler.h"
#include "../../Devices/interrupt_controller.h"
#include "../../Devices/keyboard_controller.h"
#include "../../Devices/mmio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FIRMWARE_SOURCE "Firmware/Keyboard/keyboard_firmware.asm"
#define TEST_FIRMWARE_IMAGE ".temp/keyboard_controller_test_firmware.img"

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static void push_event(
    KeyboardController_t *device,
    uint16_t unicode,
    uint8_t virtual_key,
    bool key_up
) {
    HostKeyEvent_t event;
    event.unicode = unicode;
    event.virtual_key = virtual_key;
    event.modifiers = 0;
    event.is_key_up = key_up;
    keyboard_controller_push_host_event(device, &event);
}

static void push_char(KeyboardController_t *device, uint16_t unicode) {
    push_event(device, unicode, 0, false);
}

static void push_special(KeyboardController_t *device, uint8_t virtual_key) {
    push_event(device, 0, virtual_key, false);
}

static uint64_t read_keyboard_register(MMIOBus_t *bus, uint64_t offset) {
    uint64_t value = 0;
    if (mmio_bus_read64(bus, MMIO_KEYBOARD_BASE + offset, &value) != MMIO_RESULT_OK) {
        return UINT64_MAX;
    }
    return value;
}

static size_t drain_fifo(MMIOBus_t *bus, uint8_t *output, size_t capacity) {
    size_t count = 0;
    for (;;) {
        uint64_t status = read_keyboard_register(bus, KEYBOARD_MMIO_REGISTER_STATUS);
        if (status == UINT64_MAX || (status & KEYBOARD_STATUS_DATA_READY) == 0) {
            break;
        }
        uint64_t data = 0;
        if (mmio_bus_read64(bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_DATA, &data) != MMIO_RESULT_OK) {
            break;
        }
        if (count < capacity) {
            output[count] = (uint8_t)(data & 0xFF);
        }
        count++;
    }
    return count;
}

static void test_no_firmware(void) {
    static KeyboardController_t controller;
    test_check(keyboard_controller_init(&controller, NULL) && !keyboard_controller_has_firmware(&controller),
        "controller initializes silently without firmware path");
    keyboard_controller_destroy(&controller);
    test_check(keyboard_controller_init(&controller, "") && !keyboard_controller_has_firmware(&controller),
        "controller initializes silently with empty firmware path");
    keyboard_controller_destroy(&controller);

    test_check(keyboard_controller_init(&controller, TEST_FIRMWARE_IMAGE), "load assembled keyboard firmware");
    keyboard_controller_destroy(&controller);

    static KeyboardController_t silent;
    keyboard_controller_init(&silent, NULL);
    MMIOBus_t bus;
    mmio_bus_init(&bus);
    MMIODevice_t keyboard_mmio = keyboard_controller_mmio(&silent);
    test_check(mmio_bus_register(&bus, &keyboard_mmio), "register keyboard MMIO without firmware");
    test_check(read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS) == 0, "silent controller status is zero");
    uint64_t value = 0;
    test_check(
        mmio_bus_read64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_DATA, &value) == MMIO_RESULT_OK
            && value == 0,
        "empty DATA read returns zero"
    );
    test_check(
        mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_DATA, 1) == MMIO_RESULT_ERROR,
        "DATA register rejects writes"
    );
    test_check(
        mmio_bus_read64(&bus, MMIO_KEYBOARD_BASE + 0x20ULL, &value) == MMIO_RESULT_ERROR,
        "unknown keyboard MMIO offset rejected"
    );
    keyboard_controller_destroy(&silent);

    static KeyboardController_t missing;
    test_check(!keyboard_controller_init(&missing, ".temp/keyboard_firmware_does_not_exist.img"),
        "missing firmware image is rejected");
    keyboard_controller_destroy(&missing);
}

static void step_controller(KeyboardController_t *controller) {
    keyboard_controller_step(controller, 500000ULL);
}

static void expect_output(
    KeyboardController_t *controller,
    MMIOBus_t *bus,
    const uint8_t *expected,
    size_t expected_length,
    const char *description
) {
    step_controller(controller);
    uint8_t output[256];
    memset(output, 0, sizeof(output));
    size_t count = drain_fifo(bus, output, sizeof(output));
    test_check(
        count == expected_length && memcmp(output, expected, expected_length) == 0,
        description
    );
    if (count != expected_length || memcmp(output, expected, expected_length) != 0) {
        fprintf(stderr, "[INFO] expected %zu bytes, got %zu bytes\n", expected_length, count);
    }
}

int main(void) {
    remove(TEST_FIRMWARE_IMAGE);
    char error[512];
    error[0] = '\0';
    bool assembled = assembler_assemble_file(
        TEST_FIRMWARE_SOURCE,
        TEST_FIRMWARE_IMAGE,
        "entry",
        error,
        sizeof(error)
    );
    test_check(assembled, "assemble keyboard firmware source");
    if (!assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    test_no_firmware();

    static KeyboardController_t controller;
    test_check(keyboard_controller_init(&controller, TEST_FIRMWARE_IMAGE) && keyboard_controller_has_firmware(&controller),
        "controller loads firmware image into MCU");
    InterruptController_t interrupt_controller;
    test_check(intc_init(&interrupt_controller), "init interrupt controller for keyboard test");
    keyboard_controller_attach_interrupt_controller(&controller, &interrupt_controller);

    MMIOBus_t bus;
    mmio_bus_init(&bus);
    MMIODevice_t keyboard_mmio = keyboard_controller_mmio(&controller);
    test_check(mmio_bus_register(&bus, &keyboard_mmio), "register keyboard controller MMIO");

    test_check(read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS) == 0, "controller starts disabled with empty FIFO");
    test_check(
        mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL, KEYBOARD_CONTROL_ENABLE) == MMIO_RESULT_OK
            && read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_CONTROL) == KEYBOARD_CONTROL_ENABLE
            && (read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS) & KEYBOARD_STATUS_ENABLED) != 0,
        "CONTROL enable bit round-trips"
    );

    push_event(&controller, 'A', 0x41, false);
    push_event(&controller, 'A', 0x41, true);
    push_event(&controller, 'B', 0x42, false);
    uint8_t ascii_expected[] = { 'A', 'B' };
    expect_output(&controller, &bus, ascii_expected, sizeof(ascii_expected),
        "firmware passes characters in FIFO order and ignores key-up events");

    push_char(&controller, 0x00E9);
    uint8_t two_byte_expected[] = { 0xC3, 0xA9 };
    expect_output(&controller, &bus, two_byte_expected, sizeof(two_byte_expected),
        "firmware encodes two-byte UTF-8 character");

    push_char(&controller, 0x4E2D);
    uint8_t three_byte_expected[] = { 0xE4, 0xB8, 0xAD };
    expect_output(&controller, &bus, three_byte_expected, sizeof(three_byte_expected),
        "firmware encodes three-byte UTF-8 character");

    push_char(&controller, 0xD83D);
    push_char(&controller, 0xDE00);
    uint8_t four_byte_expected[] = { 0xF0, 0x9F, 0x98, 0x80 };
    expect_output(&controller, &bus, four_byte_expected, sizeof(four_byte_expected),
        "firmware combines UTF-16 surrogate pair into four-byte UTF-8");

    push_char(&controller, 0xD800);
    push_char(&controller, 'A');
    push_char(&controller, 0xDC00);
    uint8_t replacement_expected[] = { 0xEF, 0xBF, 0xBD, 'A', 0xEF, 0xBF, 0xBD };
    expect_output(&controller, &bus, replacement_expected, sizeof(replacement_expected),
        "firmware replaces unpaired surrogates with U+FFFD");

    push_special(&controller, 0x25);
    push_special(&controller, 0x74);
    push_special(&controller, 0x0D);
    push_special(&controller, 0x99);
    uint8_t special_expected[] = { 0x1B, '[', 'D', 0x1B, '[', '1', '5', '~', 0x0D };
    expect_output(&controller, &bus, special_expected, sizeof(special_expected),
        "firmware maps special keys and ignores unknown key codes");

    __atomic_store_n(&interrupt_controller.pending, 0, __ATOMIC_RELEASE);
    mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL, KEYBOARD_CONTROL_ENABLE | KEYBOARD_CONTROL_FLUSH);
    push_char(&controller, 'N');
    step_controller(&controller);
    test_check(
        (__atomic_load_n(&interrupt_controller.pending, __ATOMIC_ACQUIRE) & (1ULL << INTC_LINE_KEYBOARD)) == 0,
        "keyboard interrupt is not raised while IRQ_ENABLE is clear"
    );

    mmio_bus_write64(
        &bus,
        MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL,
        KEYBOARD_CONTROL_ENABLE | KEYBOARD_CONTROL_IRQ_ENABLE | KEYBOARD_CONTROL_FLUSH
    );
    push_char(&controller, 'Z');
    step_controller(&controller);
    test_check(
        (__atomic_load_n(&interrupt_controller.pending, __ATOMIC_ACQUIRE) & (1ULL << INTC_LINE_KEYBOARD)) != 0,
        "keyboard interrupt raises INTC keyboard line"
    );
    uint8_t z_expected[] = { 'Z' };
    expect_output(&controller, &bus, z_expected, sizeof(z_expected),
        "character buffered after IRQ enable is readable");
    __atomic_store_n(&interrupt_controller.pending, 0, __ATOMIC_RELEASE);

    mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL, KEYBOARD_CONTROL_ENABLE | KEYBOARD_CONTROL_FLUSH);
    unsigned int pushed = 0;
    while (pushed < KEYBOARD_OUTPUT_FIFO_CAPACITY) {
        unsigned int batch = 12000;
        if (pushed + batch > KEYBOARD_OUTPUT_FIFO_CAPACITY) {
            batch = KEYBOARD_OUTPUT_FIFO_CAPACITY - pushed;
        }
        for (unsigned int index = 0; index < batch; index++) {
            push_char(&controller, 'x');
        }
        pushed += batch;
        step_controller(&controller);
    }
    for (unsigned int index = 0; index < 10; index++) {
        push_char(&controller, 'y');
    }
    step_controller(&controller);
    uint64_t status = read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS);
    test_check(
        (status & KEYBOARD_STATUS_DATA_READY) != 0 && (status & KEYBOARD_STATUS_OVERRUN) != 0,
        "output FIFO overflow sets overrun and keeps FIFO full"
    );
    uint8_t *fifo_output = (uint8_t *)malloc(KEYBOARD_OUTPUT_FIFO_CAPACITY + 4);
    test_check(fifo_output != NULL, "allocate FIFO output buffer");
    size_t fifo_count = fifo_output != NULL ? drain_fifo(&bus, fifo_output, KEYBOARD_OUTPUT_FIFO_CAPACITY + 4) : 0;
    bool all_x = fifo_count == KEYBOARD_OUTPUT_FIFO_CAPACITY;
    for (size_t index = 0; index < fifo_count && all_x; index++) {
        if (fifo_output[index] != 'x') {
            all_x = false;
        }
    }
    free(fifo_output);
    test_check(all_x, "overrun drops new characters and preserves FIFO content");
    status = read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS);
    test_check(
        (status & KEYBOARD_STATUS_DATA_READY) == 0 && (status & KEYBOARD_STATUS_OVERRUN) != 0,
        "reading FIFO clears DATA_READY but keeps overrun sticky"
    );
    mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL, KEYBOARD_CONTROL_ENABLE | KEYBOARD_CONTROL_FLUSH);
    status = read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS);
    test_check(status == KEYBOARD_STATUS_ENABLED, "FLUSH clears FIFO and overrun");

    mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL, 0);
    push_char(&controller, 'Q');
    step_controller(&controller);
    test_check(
        (read_keyboard_register(&bus, KEYBOARD_MMIO_REGISTER_STATUS) & KEYBOARD_STATUS_DATA_READY) == 0,
        "disabled controller does not deliver buffered host events"
    );
    mmio_bus_write64(&bus, MMIO_KEYBOARD_BASE + KEYBOARD_MMIO_REGISTER_CONTROL, KEYBOARD_CONTROL_ENABLE);
    step_controller(&controller);
    uint8_t q_expected[] = { 'Q' };
    expect_output(&controller, &bus, q_expected, sizeof(q_expected),
        "host events buffered while disabled are delivered after enable");

    keyboard_controller_destroy(&controller);
    remove(TEST_FIRMWARE_IMAGE);

    if (failures != 0) {
        fprintf(stderr, "%d keyboard controller test(s) failed\n", failures);
        return 1;
    }
    printf("All keyboard controller tests passed\n");
    return 0;
}
