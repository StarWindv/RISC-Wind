#include "./assembler.h"
#include "../CPU/cpu.h"
#include "../Image/image_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_INCLUDE_PATH ".temp/asm_test_include.asm"
#define TEST_SOURCE_PATH ".temp/asm_test_main.asm"
#define TEST_OUTPUT_PATH ".temp/asm_test_output.img"

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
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

static bool write_text_file(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    size_t length = strlen(text);
    bool ok = fwrite(text, 1, length, file) == length;
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

static uint8_t *read_whole_file(const char *path, size_t *size) {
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
    *size = (size_t)length;
    return buffer;
}

static uint64_t cpu_read_word(CPU_t *cpu, uint64_t address) {
    uint8_t bytes[8];
    if (!cpu_memory_read(cpu, address, bytes, sizeof(bytes))) {
        return UINT64_MAX;
    }
    return read_le64(bytes);
}

static void expect_assembly_failure(const char *name, const char *source) {
    write_text_file(".temp/asm_test_reject.asm", source);
    remove(".temp/asm_test_reject.img");
    char error[512];
    error[0] = '\0';
    bool assembled = assembler_assemble_file(
        ".temp/asm_test_reject.asm",
        ".temp/asm_test_reject.img",
        NULL,
        error,
        sizeof(error)
    );
    char description[256];
    snprintf(description, sizeof(description), "reject %s", name);
    test_check(!assembled && error[0] != '\0', description);
    remove(".temp/asm_test_reject.asm");
    remove(".temp/asm_test_reject.img");
}

int main(void) {
    remove(TEST_INCLUDE_PATH);
    remove(TEST_SOURCE_PATH);
    remove(TEST_OUTPUT_PATH);

    const char *include_text =
        "#define @[rwdata]\n"
        "    @[data(init=true, permission=\"rw\")]\n"
        "#endef\n"
        "\n"
        "#define @[point]\n"
        "    SADD NR1, NR2 NR3\n"
        "#endef\n";
    const char *source_text =
        "@[include(path=\"asm_test_include.asm\")]\n"
        "\n"
        "// sample with labels, LET lowering and data directives\n"
        "@[code]\n"
        "@[set_locate(target=0x100)]\n"
        "start:\n"
        "    @[point]\n"
        "    LET NR1, FPR-8  original\n"
        "    LET NR2, FPR-16 offset\n"
        "    STRAI 2, 6 original\n"
        "    STRAI 2, 8 offset\n"
        "    LSFT offset, original original\n"
        "    LOAD original NR3\n"
        "    JNZ NR3 done\n"
        "    HALT\n"
        "done:\n"
        "    HALT\n"
        "\n"
        "@[set_locate(target=0x400)]\n"
        "@[rwdata]\n"
        "age:  @[byte(4)] 114514\n"
        "name: @[chars(zero_end=true)] \"Harry Potter\"\n"
        "msg:  @[byte(1)] 0xC4, 0xE3, 0xBA, 0xC3, 0\n"
        "\n"
        "@[set_locate(target=0x500)]\n"
        "@[data(init=false)]\n"
        "buffer: @[byte(1)] 0, 0, 0, 0\n";

    test_check(write_text_file(TEST_INCLUDE_PATH, include_text), "write include source");
    test_check(write_text_file(TEST_SOURCE_PATH, source_text), "write main source");

    char error[512];
    bool assembled = assembler_assemble_file(TEST_SOURCE_PATH, TEST_OUTPUT_PATH, NULL, error, sizeof(error));
    test_check(assembled && error[0] == '\0', "assemble source with macros, include and pseudo directives");
    if (!assembled) {
        fprintf(stderr, "assembler error: %s\n", error);
        return 1;
    }

    size_t image_size = 0;
    uint8_t *image = read_whole_file(TEST_OUTPUT_PATH, &image_size);
    test_check(image != NULL && image_size >= IMAGE_HEADER_SIZE, "read output image");
    if (image == NULL) {
        return 1;
    }

    test_check(memcmp(image + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8) == 0, "image magic matches");
    test_check(read_le32(image + IMAGE_HEADER_OFFSET_VERSION) == IMAGE_VERSION, "image version matches");
    uint32_t segment_count = read_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT);
    test_check(segment_count == 3, "image has three segments");
    test_check(read_le64(image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS) == 0x100ULL, "default entry is first code segment");

    const uint8_t *entry0 = image + IMAGE_HEADER_SIZE;
    const uint8_t *entry1 = entry0 + IMAGE_SEGMENT_ENTRY_SIZE;
    const uint8_t *entry2 = entry1 + IMAGE_SEGMENT_ENTRY_SIZE;
    uint64_t code_start = read_le64(entry0 + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
    uint64_t code_length = read_le64(entry0 + IMAGE_SEGMENT_OFFSET_LENGTH);
    uint64_t code_file_offset = read_le64(entry0 + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
    uint32_t code_flags = read_le32(entry0 + IMAGE_SEGMENT_OFFSET_FLAGS);
    test_check(
        code_start == 0x100ULL && code_length > 0 && code_flags == (IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE | IMAGE_FLAG_OCCUPIES_FILE),
        "code segment metadata"
    );

    uint64_t data_start = read_le64(entry1 + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
    uint64_t data_length = read_le64(entry1 + IMAGE_SEGMENT_OFFSET_LENGTH);
    uint64_t data_file_offset = read_le64(entry1 + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
    uint32_t data_flags = read_le32(entry1 + IMAGE_SEGMENT_OFFSET_FLAGS);
    test_check(
        data_start == 0x400ULL && data_length == 22 && data_flags == (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_OCCUPIES_FILE),
        "initialized data segment metadata"
    );

    uint64_t bss_start = read_le64(entry2 + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
    uint64_t bss_length = read_le64(entry2 + IMAGE_SEGMENT_OFFSET_LENGTH);
    uint64_t bss_file_offset = read_le64(entry2 + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
    uint32_t bss_flags = read_le32(entry2 + IMAGE_SEGMENT_OFFSET_FLAGS);
    test_check(
        bss_start == 0x500ULL && bss_length == 4 && bss_file_offset == 0
            && bss_flags == (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_BSS),
        "BSS segment metadata"
    );

    if (data_file_offset + data_length <= image_size) {
        const uint8_t *data = image + data_file_offset;
        test_check(
            data[0] == 0x52 && data[1] == 0xBF && data[2] == 0x01 && data[3] == 0x00,
            "byte data encodes little-endian 4-byte value"
        );
        test_check(memcmp(data + 4, "Harry Potter\0", 13) == 0, "chars data includes zero terminator");
        test_check(
            data[17] == 0xC4 && data[18] == 0xE3 && data[19] == 0xBA && data[20] == 0xC3 && data[21] == 0,
            "single-byte data list matches"
        );
    } else {
        test_check(false, "data payload within image");
    }

    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        free(image);
        return 1;
    }
    cpu_init(cpu, code_start);
    bool loaded = code_file_offset + code_length <= image_size
        && cpu_memory_write(cpu, code_start, image + code_file_offset, code_length);
    test_check(loaded, "load assembled code segment into CPU memory");

    if (loaded) {
        cpu->reg_s[FPR] = 0x2000;
        cpu->reg_s[TPR] = 0x3000;
        cpu->reg_s[BPR] = 0x3000;
        cpu->reg_s[NRA] = 0x1234;
        bool halted = false;
        for (int step = 0; step < 10000; step++) {
            step_cpu(cpu);
            if (cpu->is_halt) {
                halted = true;
                break;
            }
        }
        test_check(halted, "assembled program halts");
        test_check(cpu->reg_s[NR3] == 1536ULL, "variable ALU lowering computes 6 << 8");
        test_check(cpu_read_word(cpu, 0x2000 - 8) == 1536ULL, "lowered variable result stored back to memory");
        test_check(cpu_read_word(cpu, 0x2000 - 16) == 8ULL, "variable initial value stored at FPR-16");
        test_check(cpu->reg_s[TPR] == 0x3000, "stack pointer restored after temporary pushes");
        test_check(cpu->reg_s[NRA] == 0x1234, "NRA preserved by assembler temporary saves");
    }

    cpu_destroy(cpu);
    free(cpu);
    free(image);
    remove(TEST_INCLUDE_PATH);
    remove(TEST_SOURCE_PATH);
    remove(TEST_OUTPUT_PATH);

    const char *forward_source =
        "@[set_locate(target=0x100)]\n"
        "@[code]\n"
        "entry:\n"
        "    HALT\n"
        "@[set_locate(target=0x200)]\n"
        "@[data(init=true, permission=\"r\")]\n"
        "ptr: @[byte(8)] later\n"
        "@[set_locate(target=0x300)]\n"
        "@[code]\n"
        "later:\n"
        "    HALT\n";
    test_check(write_text_file(".temp/asm_test_forward.asm", forward_source), "write forward reference source");
    error[0] = '\0';
    bool forward_ok = assembler_assemble_file(".temp/asm_test_forward.asm", ".temp/asm_test_forward.img", NULL, error, sizeof(error));
    test_check(forward_ok, "assemble forward data label reference");
    if (forward_ok) {
        size_t forward_size = 0;
        uint8_t *forward_image = read_whole_file(".temp/asm_test_forward.img", &forward_size);
        if (forward_image != NULL && forward_size >= IMAGE_HEADER_SIZE + 3 * IMAGE_SEGMENT_ENTRY_SIZE) {
            const uint8_t *data_entry = forward_image + IMAGE_HEADER_SIZE + IMAGE_SEGMENT_ENTRY_SIZE;
            uint64_t data_offset = read_le64(data_entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
            test_check(
                data_offset + 8 <= forward_size && read_le64(forward_image + data_offset) == 0x300ULL,
                "forward data label patched with final address"
            );
        } else {
            test_check(false, "read forward reference image");
        }
        free(forward_image);
    }
    remove(".temp/asm_test_forward.asm");
    remove(".temp/asm_test_forward.img");

    const char *constant64_source =
        "@[set_locate(target=0x100)]\n"
        "@[code]\n"
        "entry:\n"
        "    SADD 0x100000000, 1 NR1\n"
        "    HALT\n";
    test_check(write_text_file(".temp/asm_test_const64.asm", constant64_source), "write 64-bit constant source");
    error[0] = '\0';
    bool constant64_ok = assembler_assemble_file(".temp/asm_test_const64.asm", ".temp/asm_test_const64.img", NULL, error, sizeof(error));
    test_check(constant64_ok, "assemble 64-bit constant materialization");
    if (constant64_ok) {
        size_t constant_size = 0;
        uint8_t *constant_image = read_whole_file(".temp/asm_test_const64.img", &constant_size);
        CPU_t *constant_cpu = calloc(1, sizeof(CPU_t));
        if (constant_image != NULL && constant_cpu != NULL) {
            cpu_init(constant_cpu, 0x100);
            const uint8_t *code_entry = constant_image + IMAGE_HEADER_SIZE;
            uint64_t const_code_offset = read_le64(code_entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
            uint64_t const_code_length = read_le64(code_entry + IMAGE_SEGMENT_OFFSET_LENGTH);
            bool loaded_constant = const_code_offset + const_code_length <= constant_size
                && cpu_memory_write(constant_cpu, 0x100, constant_image + const_code_offset, const_code_length);
            test_check(loaded_constant, "load 64-bit constant test code");
            if (loaded_constant) {
                constant_cpu->reg_s[TPR] = 0x2000;
                constant_cpu->reg_s[BPR] = 0x2000;
                run_cpu(constant_cpu);
                test_check(
                    constant_cpu->is_halt && constant_cpu->reg_s[NR1] == 0x100000001ULL && constant_cpu->reg_s[TPR] == 0x2000,
                    "64-bit constant materialized into register"
                );
            }
            cpu_destroy(constant_cpu);
            free(constant_cpu);
        } else {
            test_check(false, "allocate resources for 64-bit constant test");
        }
        free(constant_image);
    }
    remove(".temp/asm_test_const64.asm");
    remove(".temp/asm_test_const64.img");

    const char *addr64_source =
        "@[set_locate(target=0x100)]\n"
        "@[code]\n"
        "entry:\n"
        "    ADDR high_symbol NR1\n"
        "    HALT\n"
        "@[set_locate(target=0x200000000)]\n"
        "@[code]\n"
        "high_symbol:\n"
        "    HALT\n";
    test_check(write_text_file(".temp/asm_test_addr64.asm", addr64_source), "write 64-bit ADDR source");
    error[0] = '\0';
    bool addr64_ok = assembler_assemble_file(".temp/asm_test_addr64.asm", ".temp/asm_test_addr64.img", NULL, error, sizeof(error));
    test_check(addr64_ok, "assemble 64-bit ADDR above 4 GiB");
    if (addr64_ok) {
        size_t addr_image_size = 0;
        uint8_t *addr_image = read_whole_file(".temp/asm_test_addr64.img", &addr_image_size);
        CPU_t *addr_cpu = calloc(1, sizeof(CPU_t));
        if (addr_image != NULL && addr_cpu != NULL
            && cpu_init_with_memory(addr_cpu, 0x300000000ULL, 0x100)) {
            const uint8_t *addr_code_entry = addr_image + IMAGE_HEADER_SIZE;
            uint64_t addr_code_offset = read_le64(addr_code_entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
            uint64_t addr_code_length = read_le64(addr_code_entry + IMAGE_SEGMENT_OFFSET_LENGTH);
            bool loaded_addr = addr_code_offset + addr_code_length <= addr_image_size
                && cpu_memory_write(addr_cpu, 0x100, addr_image + addr_code_offset, addr_code_length);
            test_check(loaded_addr, "load 64-bit ADDR test code");
            if (loaded_addr) {
                addr_cpu->reg_s[TPR] = 0x2000;
                addr_cpu->reg_s[BPR] = 0x2000;
                run_cpu(addr_cpu);
                test_check(
                    addr_cpu->is_halt && !addr_cpu->is_fault && addr_cpu->reg_s[NR1] == 0x200000000ULL,
                    "ADDR materializes full 64-bit symbol address"
                );
            }
            cpu_destroy(addr_cpu);
        } else {
            test_check(false, "allocate resources for 64-bit ADDR test");
        }
        free(addr_cpu);
        free(addr_image);
    }
    remove(".temp/asm_test_addr64.asm");
    remove(".temp/asm_test_addr64.img");

    const char *system_source =
        "@[set_locate(target=0x100)]\n"
        "@[code]\n"
        "start:\n"
        "    CSR SET, SCRATCH NR1\n"
        "    CSR GET, SCRATCH NR2\n"
        "    CSR XCHG, SCRATCH TPR\n"
        "    TRAP SOFT\n"
        "    ERET\n"
        "    HALT\n"
        "    TRAP WAIT\n"
        "@[set_locate(target=0x200)]\n"
        "@[code(user=true)]\n"
        "user_start:\n"
        "    HALT\n"
        "@[set_locate(target=0x300)]\n"
        "@[data(init=true, permission=\"urw\")]\n"
        "uvar: @[byte(8)] 7\n"
        "@[set_locate(target=0x400)]\n"
        "@[data(init=false, permission=\"urw\")]\n"
        "ubss: @[byte(1)] 0, 0, 0, 0\n";
    test_check(write_text_file(".temp/asm_test_system.asm", system_source), "write system instruction source");
    error[0] = '\0';
    bool system_ok = assembler_assemble_file(
        ".temp/asm_test_system.asm",
        ".temp/asm_test_system.img",
        "start",
        error,
        sizeof(error)
    );
    test_check(system_ok, "assemble CSR, ERET, TRAP SOFT and user segments");
    if (system_ok) {
        size_t system_size = 0;
        uint8_t *system_image = read_whole_file(".temp/asm_test_system.img", &system_size);
        test_check(
            system_image != NULL && system_size >= IMAGE_HEADER_SIZE + 4 * IMAGE_SEGMENT_ENTRY_SIZE,
            "read system instruction image"
        );
        if (system_image != NULL && system_size >= IMAGE_HEADER_SIZE + 4 * IMAGE_SEGMENT_ENTRY_SIZE) {
            test_check(
                read_le32(system_image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT) == 4
                    && read_le64(system_image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS) == 0x100ULL,
                "system test image has four segments"
            );
            const uint8_t *seg0 = system_image + IMAGE_HEADER_SIZE;
            const uint8_t *seg1 = seg0 + IMAGE_SEGMENT_ENTRY_SIZE;
            const uint8_t *seg2 = seg1 + IMAGE_SEGMENT_ENTRY_SIZE;
            const uint8_t *seg3 = seg2 + IMAGE_SEGMENT_ENTRY_SIZE;
            uint64_t seg0_offset = read_le64(seg0 + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
            uint64_t seg0_length = read_le64(seg0 + IMAGE_SEGMENT_OFFSET_LENGTH);
            test_check(
                read_le32(seg0 + IMAGE_SEGMENT_OFFSET_FLAGS) == (IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE | IMAGE_FLAG_OCCUPIES_FILE)
                    && read_le32(seg1 + IMAGE_SEGMENT_OFFSET_FLAGS) == (IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE | IMAGE_FLAG_USER | IMAGE_FLAG_OCCUPIES_FILE)
                    && read_le32(seg2 + IMAGE_SEGMENT_OFFSET_FLAGS) == (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_USER | IMAGE_FLAG_OCCUPIES_FILE)
                    && read_le32(seg3 + IMAGE_SEGMENT_OFFSET_FLAGS) == (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_USER | IMAGE_FLAG_BSS),
                "code/data user permissions map to image flags"
            );
            if (seg0_offset + seg0_length <= system_size && seg0_length >= 7 * 8) {
                const uint8_t *code = system_image + seg0_offset;
                test_check(
                    read_le64(code + 0x00) == MK_SYSTEM(SYSTEM_CSR_SET, CPU_CSR_SCRATCH, NR1)
                        && read_le64(code + 0x08) == MK_SYSTEM(SYSTEM_CSR_GET, CPU_CSR_SCRATCH, NR2)
                        && read_le64(code + 0x10) == MK_SYSTEM(SYSTEM_CSR_XCHG, CPU_CSR_SCRATCH, TPR)
                        && read_le64(code + 0x18) == MK_TRAP(TRAP, SOFT, 0, 0, 0, 0)
                        && read_le64(code + 0x20) == MK_SYSTEM(SYSTEM_ERET, 0, 0)
                        && read_le64(code + 0x28) == MK_INST(NORMAL, BASE, HALT, 0, 0, 0, 0, 0)
                        && read_le64(code + 0x30) == MK_TRAP(TRAP, WAIT, 0, 0, 0, 0),
                    "assembler encodes CSR, TRAP SOFT, ERET, HALT and TRAP WAIT"
                );
            } else {
                test_check(false, "system test code segment payload within image");
            }
        }
        free(system_image);
    }
    remove(".temp/asm_test_system.asm");
    remove(".temp/asm_test_system.img");

    expect_assembly_failure("unknown instruction", "NOP\n");
    expect_assembly_failure("wrong operand count", "SADD NR1\n");
    expect_assembly_failure("invalid register", "COPY NR1 BADREG\n");
    expect_assembly_failure("duplicate label", "start:\nstart:\nHALT\n");
    expect_assembly_failure("unresolved jump label", "JMP missing_label\n");
    expect_assembly_failure("backward set_locate", "@[set_locate(target=0x200)]\n@[set_locate(target=0x100)]\n");
    expect_assembly_failure("data value out of range", "@[data]\n@[byte(1)] 300\n");
    expect_assembly_failure("STRAI immediate out of width", "STRAI 1, 4 NR1\n");
    expect_assembly_failure("BSS permission not rw", "@[data(init=false, permission=\"r\")]\n");
    expect_assembly_failure("chars missing string", "@[data]\n@[chars(zero_end=true)] 123\n");
    expect_assembly_failure("LET condition not register", "LET 123, FPR-8 x\n");
    expect_assembly_failure("duplicate variable", "LET NR1, FPR-8 x\nLET NR2, FPR-16 x\n");
    expect_assembly_failure("unknown directive", "@[bogus]\n");
    expect_assembly_failure("missing include file", "@[include(path=\"does_not_exist.asm\")]\n");
    expect_assembly_failure("unclosed block comment", "/* unclosed\n");
    expect_assembly_failure("missing endef", "#define FOO\nHALT\n");
    expect_assembly_failure("unsupported trap class", "TRAP OTHER, READ_D, NR1, NR2 NR3\n");
    expect_assembly_failure("jump distance exceeds 32-bit", "JZ NR1 999999999999\n");
    expect_assembly_failure("unknown CSR operation", "CSR BOGUS, SCRATCH NR1\n");
    expect_assembly_failure("unknown CSR name", "CSR GET, BOGUS NR1\n");
    expect_assembly_failure("CSR receiver not register", "CSR GET, SCRATCH 123\n");
    expect_assembly_failure("ERET with operand", "ERET NR1\n");
    expect_assembly_failure("invalid code user value", "@[code(user=maybe)]\nHALT\n");
    expect_assembly_failure("invalid permission letter", "@[data(permission=\"rz\")]\n");
    expect_assembly_failure("SOFT trap with disk operands", "TRAP SOFT, READ_D, NR1, NR2 NR3\n");
    expect_assembly_failure("WAIT trap with operands", "TRAP WAIT, READ_D, NR1, NR2 NR3\n");
    expect_assembly_failure("export not followed by label", "@[export]\nHALT\n");
    expect_assembly_failure("export not immediately above label", "@[export]\n\nstart:\nHALT\n");
    expect_assembly_failure("export at end of file", "HALT\n@[export]\n");
    expect_assembly_failure("macro argument count mismatch", "#define @[pair(a, b)]\nSADD $a, $b $a\n#endef\n@[pair(NR1, NR2, NR3)]\n");
    expect_assembly_failure("unknown macro parameter in body", "#define @[bad(a)]\nSADD $a, $b $a\n#endef\n@[bad(NR1)]\n");
    expect_assembly_failure("macro local label missing identifier", "#define @[bad()]\n%%:\n#endef\n@[bad()]\n");

    if (failures != 0) {
        fprintf(stderr, "%d assembler test(s) failed\n", failures);
        return 1;
    }
    printf("All assembler tests passed\n");
    return 0;
}
