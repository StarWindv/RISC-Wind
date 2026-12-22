#include "wdos.h"

extern long wind_kbd_getc(void);

static uint64_t console_mmio_base = 0;

void wdos_console_init(uint64_t mmio_base) {
    console_mmio_base = mmio_base;
}

void wdos_console_putc(char character) {
    if (console_mmio_base == 0) {
        return;
    }
    volatile uint64_t *tx = (volatile uint64_t *)(uintptr_t)console_mmio_base;
    *tx = (uint64_t)(unsigned char)character;
}

void wdos_console_write(const char *data, size_t length) {
    for (size_t index = 0; index < length; index++) {
        wdos_console_putc(data[index]);
    }
}

void wdos_console_puts(const char *text) {
    while (*text != '\0') {
        wdos_console_putc(*text++);
    }
}

int wdos_console_getc(void) {
    long value = wind_kbd_getc();
    return (int)(value & 0xFF);
}

int wdos_readline_simple(char *buffer, size_t capacity, const char *prompt) {
    if (capacity == 0) {
        return -1;
    }
    size_t length = 0;
    buffer[0] = '\0';
    if (prompt != NULL) {
        wdos_console_puts(prompt);
    }
    for (;;) {
        int character = wdos_console_getc();
        if (character == 0x0D || character == 0x0A) {
            wdos_console_puts("\r\n");
            break;
        }
        if (character == 0x08 || character == 0x7F) {
            if (length > 0) {
                length--;
                buffer[length] = '\0';
                wdos_console_puts("\b \b");
            }
            continue;
        }
        if (character == 0x03) {
            wdos_console_puts("\r\n");
            buffer[0] = '\0';
            return -2;
        }
        if (character == 0x04) {
            if (length == 0) {
                wdos_console_puts("\r\n");
                buffer[0] = '\0';
                return -1;
            }
            continue;
        }
        if (character >= 0x20) {
            if (length + 1 < capacity) {
                buffer[length++] = (char)character;
                buffer[length] = '\0';
                wdos_console_putc((char)character);
            }
        }
    }
    return (int)length;
}

void wdos_output_console(WdosOutput *output) {
    output->to_file = false;
    output->failed = false;
    output->volume = NULL;
    output->offset = 0;
    output->pending_length = 0;
}

int wdos_output_open_file(WdosOutput *output, Ext2Volume *volume, Ext2File *file, uint64_t offset) {
    output->to_file = true;
    output->failed = false;
    output->volume = volume;
    output->file = *file;
    output->offset = offset;
    output->pending_length = 0;
    return EXT2_OK;
}

void wdos_output_flush(WdosOutput *output) {
    if (!output->to_file || output->pending_length == 0) {
        return;
    }
    if (!output->failed) {
        uint64_t written = 0;
        int result = ext2_file_write(
            &output->file,
            output->offset,
            output->pending,
            output->pending_length,
            &written
        );
        if (result != EXT2_OK || written != output->pending_length) {
            output->failed = true;
        } else {
            output->offset += written;
        }
    }
    output->pending_length = 0;
}

void wdos_output_write(WdosOutput *output, const char *data, size_t length) {
    if (length == 0) {
        return;
    }
    if (!output->to_file) {
        wdos_console_write(data, length);
        return;
    }
    while (length > 0) {
        size_t space = sizeof(output->pending) - output->pending_length;
        if (space == 0) {
            wdos_output_flush(output);
            if (output->failed) {
                return;
            }
            space = sizeof(output->pending);
        }
        size_t chunk = length < space ? length : space;
        for (size_t index = 0; index < chunk; index++) {
            output->pending[output->pending_length + index] = data[index];
        }
        output->pending_length += chunk;
        data += chunk;
        length -= chunk;
    }
}

void wdos_output_puts(WdosOutput *output, const char *text) {
    size_t length = 0;
    while (text[length] != '\0') {
        length++;
    }
    wdos_output_write(output, text, length);
}

void wdos_output_putc(WdosOutput *output, char character) {
    wdos_output_write(output, &character, 1);
}

int wdos_output_close(WdosOutput *output) {
    if (!output->to_file) {
        return EXT2_OK;
    }
    wdos_output_flush(output);
    int result = output->failed ? EXT2_ERR_IO : EXT2_OK;
    int close_result = ext2_close(&output->file);
    if (result == EXT2_OK) {
        result = close_result;
    }
    output->to_file = false;
    output->volume = NULL;
    output->pending_length = 0;
    return result;
}
