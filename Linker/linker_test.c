#include "../Assembler/assembler.h"
#include "../CPU/cpu.h"
#include "../Image/image_format.h"
#include "../Linker/linker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_A_PATH ".temp/linker_test_a.asm"
#define TEST_B_PATH ".temp/linker_test_b.asm"
#define TEST_OBJECT_A ".temp/linker_test_a.rwo"
#define TEST_OBJECT_B ".temp/linker_test_b.rwo"
#define TEST_SCRIPT ".temp/linker_test.ld"
#define TEST_IMAGE ".temp/linker_test.img"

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

static CPU_t *load_image_cpu(const char *path) {
    size_t image_size = 0;
    uint8_t *image = read_file(path, &image_size);
    if (image == NULL || image_size < IMAGE_HEADER_SIZE) {
        free(image);
        return NULL;
    }
    if (memcmp(image + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8) != 0) {
        free(image);
        return NULL;
    }
    uint32_t segment_count = read_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT);
    uint64_t entry_address = read_le64(image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS);
    if (IMAGE_HEADER_SIZE + (uint64_t)segment_count * IMAGE_SEGMENT_ENTRY_SIZE > image_size) {
        free(image);
        return NULL;
    }
    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL || !cpu_init_with_memory(cpu, 0x10000ULL, entry_address)) {
        free(cpu);
        free(image);
        return NULL;
    }
    bool ok = true;
    for (uint32_t index = 0; index < segment_count && ok; index++) {
        const uint8_t *segment = image + IMAGE_HEADER_SIZE + (size_t)index * IMAGE_SEGMENT_ENTRY_SIZE;
        uint64_t start = read_le64(segment + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
        uint64_t length = read_le64(segment + IMAGE_SEGMENT_OFFSET_LENGTH);
        uint64_t file_offset = read_le64(segment + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
        uint32_t flags = read_le32(segment + IMAGE_SEGMENT_OFFSET_FLAGS);
        if (length == 0) {
            continue;
        }
        if ((flags & IMAGE_FLAG_OCCUPIES_FILE) != 0) {
            if (file_offset > image_size || length > image_size - file_offset) {
                ok = false;
                break;
            }
            ok = cpu_memory_write(cpu, start, image + file_offset, length);
        } else {
            uint8_t zeros[64];
            memset(zeros, 0, sizeof(zeros));
            uint64_t remaining = length;
            uint64_t address = start;
            while (remaining > 0 && ok) {
                uint64_t chunk = remaining > sizeof(zeros) ? sizeof(zeros) : remaining;
                ok = cpu_memory_write(cpu, address, zeros, chunk);
                address += chunk;
                remaining -= chunk;
            }
        }
        if (ok) {
            uint32_t permissions = flags & (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_EXECUTE);
            if ((flags & IMAGE_FLAG_USER) != 0) {
                permissions |= MMU_PERM_USER;
            }
            ok = mmu_add_region(&cpu->mmu, start, length, permissions);
        }
    }
    free(image);
    if (!ok) {
        cpu_destroy(cpu);
        free(cpu);
        return NULL;
    }
    return cpu;
}

int main(void) {
    remove(TEST_OBJECT_A);
    remove(TEST_OBJECT_B);
    remove(TEST_IMAGE);

    const char *source_a =
        "@[code]\n"
        "@[export]\n"
        "start:\n"
        "    SSUB NR1, NR1 NR1\n"
        "    SADD 40, NR1 NR1\n"
        "    SADD 8, NIP LR\n"
        "    JMP add_two\n"
        "    SSUB NR2, NR2 NR2\n"
        "    SADD 0x8000, NR2 NR2\n"
        "    LOAD NR2 NR3\n"
        "    SADD 8, NIP LR\n"
        "    JMP NR3\n"
        "    HALT\n"
        "@[data]\n"
        "@[export]\n"
        "fnptr: @[byte(8)] add_four\n";
    const char *source_b =
        "@[code]\n"
        "@[export]\n"
        "add_two:\n"
        "    SADD NR1, 2 NR1\n"
        "    JMP LR\n"
        "@[export]\n"
        "add_four:\n"
        "    SADD NR1, 4 NR1\n"
        "    JMP LR\n";
    const char *script_text =
        "ENTRY(start)\n"
        "SECTIONS {\n"
        "  .text 0x1000 : { *(.text) }\n"
        "  .data 0x8000 : { *(.data) }\n"
        "}\n";

    test_check(write_text(TEST_A_PATH, source_a), "write linker source A");
    test_check(write_text(TEST_B_PATH, source_b), "write linker source B");
    test_check(write_text(TEST_SCRIPT, script_text), "write linker script");

    char error[512];
    error[0] = '\0';
    bool assembled_a = assembler_assemble_object_file(TEST_A_PATH, TEST_OBJECT_A, error, sizeof(error));
    test_check(assembled_a, "assemble object A");
    if (!assembled_a) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }
    error[0] = '\0';
    bool assembled_b = assembler_assemble_object_file(TEST_B_PATH, TEST_OBJECT_B, error, sizeof(error));
    test_check(assembled_b, "assemble object B with @[export]");
    if (!assembled_b) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    const char *objects[2] = { TEST_OBJECT_A, TEST_OBJECT_B };
    error[0] = '\0';
    bool linked = windld_link(objects, 2, TEST_SCRIPT, NULL, TEST_IMAGE, error, sizeof(error));
    test_check(linked, "link objects with windld");
    if (!linked) {
        fprintf(stderr, "linker error: %s\n", error);
        return 1;
    }

    CPU_t *cpu = load_image_cpu(TEST_IMAGE);
    test_check(cpu != NULL, "load linked image");
    if (cpu != NULL) {
        run_cpu(cpu);
        test_check(cpu->is_halt && !cpu->is_fault, "linked program halts");
        test_check(cpu->reg_s[NR1] == 46ULL, "cross-module calls and absolute function pointer relocation work");
        cpu_destroy(cpu);
        free(cpu);
    }

    remove(TEST_A_PATH);
    remove(TEST_B_PATH);
    remove(TEST_OBJECT_A);
    remove(TEST_OBJECT_B);
    remove(TEST_SCRIPT);
    remove(TEST_IMAGE);

    if (failures != 0) {
        fprintf(stderr, "%d linker test(s) failed\n", failures);
        return 1;
    }
    printf("All linker tests passed\n");
    return 0;
}
