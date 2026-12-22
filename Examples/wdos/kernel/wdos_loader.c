#include "wdos.h"
#include "wdos_lib.h"

#define LOADER_IMAGE_HEADER_SIZE 32U
#define LOADER_IMAGE_SEGMENT_SIZE 32U
#define LOADER_IMAGE_VERSION 1U
#define LOADER_FLAG_BSS 0x8U
#define LOADER_FLAG_OCCUPIES_FILE 0x10U
#define LOADER_MAX_SEGMENTS 4096U

static uint8_t loader_buffer[2048];

static uint32_t loader_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t loader_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void loader_memory_zero(uint64_t address, uint64_t length) {
    uint64_t cursor = address;
    while (length > 0 && (cursor & 7ULL) != 0) {
        *(volatile uint8_t *)(uintptr_t)cursor = 0;
        cursor++;
        length--;
    }
    while (length >= 8) {
        *(volatile uint64_t *)(uintptr_t)cursor = 0;
        cursor += 8;
        length -= 8;
    }
    while (length > 0) {
        *(volatile uint8_t *)(uintptr_t)cursor = 0;
        cursor++;
        length--;
    }
}

static void loader_memory_copy(uint64_t address, const uint8_t *source, uint64_t length) {
    uint64_t cursor = address;
    while (length > 0 && (cursor & 7ULL) != 0) {
        *(volatile uint8_t *)(uintptr_t)cursor = *source++;
        cursor++;
        length--;
    }
    while (length >= 8) {
        uint64_t value = (uint64_t)source[0]
            | ((uint64_t)source[1] << 8)
            | ((uint64_t)source[2] << 16)
            | ((uint64_t)source[3] << 24)
            | ((uint64_t)source[4] << 32)
            | ((uint64_t)source[5] << 40)
            | ((uint64_t)source[6] << 48)
            | ((uint64_t)source[7] << 56);
        *(volatile uint64_t *)(uintptr_t)cursor = value;
        source += 8;
        cursor += 8;
        length -= 8;
    }
    while (length > 0) {
        *(volatile uint8_t *)(uintptr_t)cursor = *source++;
        cursor++;
        length--;
    }
}

static int loader_report_error(WdosShell *shell, const char *message) {
    wdos_output_puts(&shell->output, "run: ");
    wdos_output_puts(&shell->output, message);
    wdos_output_putc(&shell->output, '\n');
    return 1;
}

int wdos_run_program(WdosShell *shell, const char *normalized, int argc, char **argv) {
    uint32_t inode = 0;
    int result = ext2_resolve(shell->volume, EXT2_ROOT_INODE, normalized, &inode);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "run", normalized, result);
        return 1;
    }
    Ext2Stat stat;
    result = ext2_get_stat(shell->volume, inode, &stat);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "run", normalized, result);
        return 1;
    }
    if ((stat.mode & EXT2_MODE_TYPE_MASK) == EXT2_MODE_DIR) {
        wdos_shell_error(shell, "run", normalized, EXT2_ERR_ISDIR);
        return 1;
    }
    Ext2File file;
    result = ext2_open(shell->volume, inode, &file);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "run", normalized, result);
        return 1;
    }
    uint64_t image_size = ext2_file_size(&file);
    if (image_size < LOADER_IMAGE_HEADER_SIZE) {
        ext2_close(&file);
        return loader_report_error(shell, "image is too small");
    }
    uint8_t header[LOADER_IMAGE_HEADER_SIZE];
    uint64_t received = 0;
    result = ext2_file_read(&file, 0, header, sizeof(header), &received);
    if (result != EXT2_OK || received != sizeof(header)
        || wdos_memcmp(header, "RWINDIMG", 8) != 0
        || loader_le32(header + 8) != LOADER_IMAGE_VERSION) {
        ext2_close(&file);
        return loader_report_error(shell, "not a valid RWINDIMG image");
    }
    uint32_t segment_count = loader_le32(header + 12);
    uint64_t entry_address = loader_le64(header + 16);
    if (segment_count > LOADER_MAX_SEGMENTS
        || LOADER_IMAGE_HEADER_SIZE + (uint64_t)segment_count * LOADER_IMAGE_SEGMENT_SIZE > image_size) {
        ext2_close(&file);
        return loader_report_error(shell, "image segment table is out of range");
    }

    uint64_t memory_size = wdos_memory_size();
    if (memory_size <= WDOS_PROGRAM_BASE + WDOS_PROGRAM_STACK_RESERVE) {
        ext2_close(&file);
        return loader_report_error(shell, "not enough memory to run programs");
    }
    uint64_t limit = memory_size - WDOS_PROGRAM_STACK_RESERVE;
    if (entry_address < WDOS_PROGRAM_BASE || entry_address >= limit) {
        ext2_close(&file);
        return loader_report_error(shell, "entry address is outside the program area");
    }
    uint64_t loaded_end = WDOS_PROGRAM_BASE;
    for (uint32_t index = 0; index < segment_count; index++) {
        uint8_t segment[LOADER_IMAGE_SEGMENT_SIZE];
        received = 0;
        result = ext2_file_read(
            &file,
            LOADER_IMAGE_HEADER_SIZE + (uint64_t)index * LOADER_IMAGE_SEGMENT_SIZE,
            segment,
            sizeof(segment),
            &received
        );
        if (result != EXT2_OK || received != sizeof(segment)) {
            ext2_close(&file);
            return loader_report_error(shell, "failed to read image segment table");
        }
        uint64_t start = loader_le64(segment + 0);
        uint64_t length = loader_le64(segment + 8);
        uint64_t file_offset = loader_le64(segment + 16);
        uint32_t flags = loader_le32(segment + 24);
        if (length == 0) {
            continue;
        }
        if (start < WDOS_PROGRAM_BASE || start >= limit || length > limit - start) {
            ext2_close(&file);
            return loader_report_error(shell, "segment is outside the program area");
        }
        if (start + length > loaded_end) {
            loaded_end = start + length;
        }
        if ((flags & LOADER_FLAG_OCCUPIES_FILE) != 0) {
            if (file_offset > image_size || length > image_size - file_offset) {
                ext2_close(&file);
                return loader_report_error(shell, "segment exceeds image size");
            }
            uint64_t offset = file_offset;
            uint64_t destination = start;
            uint64_t remaining = length;
            while (remaining > 0) {
                uint64_t chunk = remaining > sizeof(loader_buffer) ? sizeof(loader_buffer) : remaining;
                uint64_t count = 0;
                result = ext2_file_read(&file, offset, loader_buffer, chunk, &count);
                if (result != EXT2_OK || count != chunk) {
                    ext2_close(&file);
                    return loader_report_error(shell, "failed to read segment data");
                }
                loader_memory_copy(destination, loader_buffer, chunk);
                offset += chunk;
                destination += chunk;
                remaining -= chunk;
            }
        } else if ((flags & LOADER_FLAG_BSS) != 0 || (flags & LOADER_FLAG_OCCUPIES_FILE) == 0) {
            loader_memory_zero(start, length);
        }
    }
    result = ext2_close(&file);
    if (result != EXT2_OK) {
        wdos_shell_error(shell, "run", normalized, result);
        return 1;
    }

    uint64_t stack_top = (memory_size - 16ULL) & ~15ULL;
    uint64_t heap_base = (loaded_end + 15ULL) & ~15ULL;
    if (heap_base < WDOS_PROGRAM_BASE) {
        heap_base = WDOS_PROGRAM_BASE;
    }
    wdos_syscalls_begin(shell, heap_base);
    wdos_invoke_program(entry_address, stack_top, (uint64_t)argc, (uint64_t)(uintptr_t)argv);
    wdos_syscalls_end();

    uint64_t cause = wdos_trap_cause;
    uint64_t epc = wdos_trap_epc;
    uint64_t fault = wdos_trap_fault;
    uint64_t program_result = wdos_program_result;
    if (cause == 5) {
        if ((int64_t)program_result != 0) {
            char line[128];
            WdosBuffer buffer;
            wdos_buffer_init(&buffer, line, sizeof(line));
            wdos_buffer_append_str(&buffer, "run: program exited with status ");
            wdos_buffer_append_uint(&buffer, program_result);
            wdos_buffer_append_char(&buffer, '\n');
            wdos_output_write(&shell->output, buffer.data, buffer.length);
        }
        return 0;
    }
    char line[192];
    WdosBuffer buffer;
    wdos_buffer_init(&buffer, line, sizeof(line));
    wdos_buffer_append_str(&buffer, "run: program fault: cause ");
    wdos_buffer_append_uint(&buffer, cause);
    wdos_buffer_append_str(&buffer, " at epc 0x");
    wdos_buffer_append_hex(&buffer, epc, 16);
    wdos_buffer_append_str(&buffer, " fault 0x");
    wdos_buffer_append_hex(&buffer, fault, 16);
    wdos_buffer_append_char(&buffer, '\n');
    wdos_output_write(&shell->output, buffer.data, buffer.length);
    return 1;
}
