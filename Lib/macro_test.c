#include "../Assembler/assembler.h"
#include "../CPU/cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_SOURCE ".temp/macro_test.asm"
#define TEST_IMAGE ".temp/macro_test.img"
#define TEST_CODE_ADDRESS 0x100ULL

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

static bool read_file(const char *path, uint8_t **data, size_t *size) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    uint8_t *buffer = malloc((size_t)length);
    if (buffer == NULL) {
        fclose(file);
        return false;
    }
    size_t received = fread(buffer, 1, (size_t)length, file);
    fclose(file);
    if (received != (size_t)length) {
        free(buffer);
        return false;
    }
    *data = buffer;
    *size = (size_t)length;
    return true;
}

static uint64_t read_word(CPU_t *cpu, uint64_t address) {
    uint8_t bytes[8];
    if (!cpu_memory_read(cpu, address, bytes, sizeof(bytes))) {
        return UINT64_MAX;
    }
    return read_le64(bytes);
}

int main(void) {
    const char *source =
        "@[include(path=\"../Lib/wind_macros.asm\")]\n"
        "@[set_locate(target=0x100)]\n"
        "@[code]\n"
        "start:\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 7, NR1 NR1\n"
        "    SSUB NR2, NR2 NR2\n"
        "    SADD 3, NR2 NR2\n"
        "    @[mul(NR1, NR2, NR3, NR4, NR5)]\n"
        "    SSUB NR6, NR6 NR6\n"
        "    SADD 0x3000, NR6 NR6\n"
        "    STR NR3 NR6\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 3, NR1 NR1\n"
        "    SSUB NR2, NR2 NR2\n"
        "    SADD 16, NR2 NR2\n"
        "    SSUB 0, NR2 NR2\n"
        "    @[arshift(NR1, NR2, NR3, NR4, NR5)]\n"
        "    SSUB NR6, NR6 NR6\n"
        "    SADD 0x3008, NR6 NR6\n"
        "    STR NR3 NR6\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 100, NR1 NR1\n"
        "    SSUB NR2, NR2 NR2\n"
        "    SADD 7, NR2 NR2\n"
        "    @[udivmod(NR1, NR2, NR3, NR4, NR5, NR6)]\n"
        "    SSUB NR7, NR7 NR7\n"
        "    SADD 0x3010, NR7 NR7\n"
        "    STR NR3 NR7\n"
        "    SADD 8, NR7 NR7\n"
        "    STR NR4 NR7\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 6, NR1 NR1\n"
        "    SSUB NR2, NR2 NR2\n"
        "    SADD 7, NR2 NR2\n"
        "    @[mul(NR1, NR2, NR3, NR4, NR5)]\n"
        "    SSUB NR6, NR6 NR6\n"
        "    SADD 0x3020, NR6 NR6\n"
        "    STR NR3 NR6\n"
        "    HALT\n";
    test_check(write_text(TEST_SOURCE, source), "write macro library test source");

    char error[512];
    error[0] = '\0';
    bool assembled = assembler_assemble_file(TEST_SOURCE, TEST_IMAGE, "start", error, sizeof(error));
    test_check(assembled, "assemble program using macro library");
    if (!assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    uint8_t *image = NULL;
    size_t image_size = 0;
    test_check(read_file(TEST_IMAGE, &image, &image_size), "read macro test image");
    if (image == NULL) {
        return 1;
    }
    uint32_t segment_count = read_le32(image + 12);
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        free(image);
        return 1;
    }
    cpu_init(cpu, 0x100);
    bool loaded = segment_count >= 1 && image_size >= 32 + (size_t)segment_count * 32;
    const uint8_t *entry = image + 32;
    uint64_t code_offset = read_le64(entry + 16);
    uint64_t code_length = read_le64(entry + 8);
    if (loaded && code_offset + code_length <= image_size) {
        uint8_t bytes[8];
        for (uint64_t offset = 0; offset < code_length; offset += 8) {
            for (unsigned int byte = 0; byte < 8; byte++) {
                bytes[byte] = image[code_offset + offset + byte];
            }
            uint64_t word = read_le64(bytes);
            uint8_t encoded[8];
            for (unsigned int byte = 0; byte < 8; byte++) {
                encoded[byte] = (uint8_t)(word >> (byte * 8));
            }
            if (!cpu_memory_write(cpu, TEST_CODE_ADDRESS + offset, encoded, 8)) {
                loaded = false;
                break;
            }
        }
    }
    test_check(loaded, "load assembled code into CPU");
    if (loaded) {
        run_cpu(cpu);
        test_check(cpu->is_halt && !cpu->is_fault, "macro program halts");
        test_check(read_word(cpu, 0x3000) == 21ULL, "mul macro computes 7 * 3");
        test_check(read_word(cpu, 0x3008) == (uint64_t)(-2LL), "arshift macro shifts -16 >> 3");
        test_check(read_word(cpu, 0x3010) == 14ULL, "udivmod macro quotient 100 / 7");
        test_check(read_word(cpu, 0x3018) == 2ULL, "udivmod macro remainder 100 % 7");
        test_check(read_word(cpu, 0x3020) == 42ULL, "second macro expansion has unique local labels");
    }
    cpu_destroy(cpu);
    free(cpu);
    free(image);
    remove(TEST_SOURCE);
    remove(TEST_IMAGE);
    if (failures != 0) {
        fprintf(stderr, "%d macro test(s) failed\n", failures);
        return 1;
    }
    printf("All macro tests passed\n");
    return 0;
}
