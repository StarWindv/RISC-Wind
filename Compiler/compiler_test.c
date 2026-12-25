#include "../CPU/cpu.h"
#include "../Image/image_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static uint8_t *read_whole_file(const char *path, size_t *size_out) {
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
    uint8_t *image = read_whole_file(path, &image_size);
    if (image == NULL || image_size < IMAGE_HEADER_SIZE) {
        free(image);
        return NULL;
    }
    if (memcmp(image + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8) != 0
        || read_le32(image + IMAGE_HEADER_OFFSET_VERSION) != IMAGE_VERSION) {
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
    if (cpu == NULL || !cpu_init_with_memory(cpu, 0x20000ULL, entry_address)) {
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
        if (!ok) {
            break;
        }
        uint32_t permissions = flags & (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_EXECUTE);
        if ((flags & IMAGE_FLAG_USER) != 0) {
            permissions |= MMU_PERM_USER;
        }
        ok = mmu_add_region(&cpu->mmu, start, length, permissions);
    }
    free(image);
    if (!ok) {
        cpu_destroy(cpu);
        free(cpu);
        return NULL;
    }
    return cpu;
}

int main(int argc, char **argv) {
    const char *image_path = argc > 1 ? argv[1] : ".temp/compiler_test.img";
    CPU_t *cpu = load_image_cpu(image_path);
    if (cpu == NULL) {
        fprintf(stderr, "[FAIL] cannot load compiled image '%s'\n", image_path);
        return 1;
    }
    uint64_t steps = run_cpu_limited(cpu, 500000000ULL);
    const uint64_t expected[10] = {
        6765ULL,
        36ULL,
        37ULL,
        9ULL,
        88ULL,
        55ULL,
        (uint64_t)(-3LL),
        91ULL,
        97ULL,
        110ULL,
    };
    bool ok = cpu->is_halt && !cpu->is_fault;
    for (unsigned int index = 0; index < 10; index++) {
        uint8_t bytes[8];
        if (!cpu_memory_read(cpu, 0xE000ULL + (uint64_t)index * 8ULL, bytes, sizeof(bytes))) {
            ok = false;
            break;
        }
        uint64_t value = read_le64(bytes);
        if (value != expected[index]) {
            fprintf(
                stderr,
                "[FAIL] C result[%u] = %llu, expected %llu\n",
                index,
                (unsigned long long)value,
                (unsigned long long)expected[index]
            );
            ok = false;
        }
    }
    if (ok) {
        printf("[PASS] compiled C program executed and produced expected results in %llu steps\n",
            (unsigned long long)steps);
    }
    cpu_destroy(cpu);
    free(cpu);
    return ok ? 0 : 1;
}
