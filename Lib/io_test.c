#include "../Assembler/assembler.h"
#include "../CPU/boot.h"
#include "../CPU/cpu.h"
#include "../Devices/mmio.h"
#include "../Devices/terminal.h"
#include "../Image/image_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_SOURCE ".temp/lib_io_test.asm"
#define TEST_IMAGE ".temp/lib_io_test.img"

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
    char bytes[256];
    size_t length;
};

static void sink_write(void *context, const uint8_t *bytes, size_t length) {
    struct TestSink *sink = (struct TestSink *)context;
    for (size_t index = 0; index < length && sink->length < sizeof(sink->bytes); index++) {
        sink->bytes[sink->length++] = (char)bytes[index];
    }
}

int main(void) {
    const char *source =
        "@[set_locate(target=0x1000)]\n"
        "@[code]\n"
        "@[include(path=\"../Lib/wind_io.asm\")]\n"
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
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 65, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    ADDR msg NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_puts\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 10, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 0x12345678, NR1 NR1\n"
        "    LSFT 32, NR1 NR1\n"
        "    SADD 0x9ABCDEF0, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_puthex64\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 10, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putdec\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 10, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 42, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putdec\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 10, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 0x499602D2, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putdec\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 10, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SSUB 1, NR1 NR1\n"
        "    SSUB 0, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putdec\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 10, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP wind_putc\n"
        "    HALT\n"
        "@[set_locate(target=0x4000)]\n"
        "@[data(init=true, permission=\"r\")]\n"
        "pad: @[byte(1)] 0\n"
        "msg: @[chars(zero_end=true)] \"Hello, Wind!\"\n";

    test_check(write_text(TEST_SOURCE, source), "write I/O library test source");

    char error[512];
    error[0] = '\0';
    bool assembled = assembler_assemble_file(TEST_SOURCE, TEST_IMAGE, "start", error, sizeof(error));
    test_check(assembled, "assemble program using wind_io library");
    if (!assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    size_t image_size = 0;
    uint8_t *image = read_file(TEST_IMAGE, &image_size);
    test_check(image != NULL && image_size >= IMAGE_HEADER_SIZE, "read I/O test image");
    if (image == NULL) {
        return 1;
    }
    uint32_t segment_count = read_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT);
    uint64_t entry_address = read_le64(image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS);
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL || !cpu_init_with_memory(cpu, 0x20000ULL, entry_address)) {
        free(image);
        free(cpu);
        return 1;
    }
    if (!boot_info_write(cpu, 0x20000ULL, 0x180000000ULL)) {
        free(image);
        cpu_destroy(cpu);
        free(cpu);
        return 1;
    }
    bool loaded = true;
    for (uint32_t index = 0; index < segment_count && loaded; index++) {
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
            loaded = false;
        }
    }
    free(image);
    test_check(loaded, "load I/O test image segments");

    struct TestSink sink;
    memset(&sink, 0, sizeof(sink));
    Terminal_t terminal;
    terminal.context = &sink;
    terminal.write = sink_write;
    TerminalDevice_t terminal_device;
    MMIOBus_t bus;
    mmio_bus_init_with_base(&bus, 0x180000000ULL);
    test_check(terminal_device_init(&terminal_device, &terminal), "init terminal device");
    MMIODevice_t terminal_mmio = terminal_device_mmio(&terminal_device);
    test_check(mmio_bus_register(&bus, &terminal_mmio), "register terminal MMIO");
    cpu_attach_mmio(cpu, &bus);

    uint64_t steps = run_cpu_limited(cpu, 100000000ULL);
    test_check(cpu->is_halt && !cpu->is_fault, "I/O library program halts without fault");
    const char *expected =
        "AHello, Wind!\n"
        "123456789ABCDEF0\n"
        "0\n42\n1234567890\n"
        "18446744073709551615\n";
    test_check(
        sink.length == strlen(expected) && memcmp(sink.bytes, expected, sink.length) == 0,
        "wind_putc/wind_puts/wind_puthex64/wind_putdec output matches"
    );
    if (sink.length != strlen(expected) || memcmp(sink.bytes, expected, sink.length) != 0) {
        fprintf(stderr, "[INFO] captured %zu bytes: '%.*s'\n", sink.length, (int)sink.length, sink.bytes);
    }
    test_check(cpu->reg_s[TPR] == 0x1E000ULL, "wind_putdec restores TPR");
    test_check(
        cpu->reg_s[NR8] == 0x111ULL && cpu->reg_s[NR9] == 0x222ULL
            && cpu->reg_s[NRA] == 0x333ULL && cpu->reg_s[BPR] == 0x444ULL,
        "I/O library preserves callee-saved registers"
    );
    printf("I/O library test executed in %llu steps\n", (unsigned long long)steps);

    cpu_destroy(cpu);
    free(cpu);
    remove(TEST_SOURCE);
    remove(TEST_IMAGE);
    if (failures != 0) {
        fprintf(stderr, "%d I/O library test(s) failed\n", failures);
        return 1;
    }
    printf("All I/O library tests passed\n");
    return 0;
}
