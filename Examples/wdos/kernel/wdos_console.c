#include "wdos.h"
#include "../include/wdos_abi.h"

#define WDOS_TERMINAL_ROWS_OFFSET 0x10ULL
#define WDOS_TERMINAL_COLUMNS_OFFSET 0x18ULL
#define WDOS_CLOCK_CONTROL_OFFSET 0x1008ULL
#define WDOS_CLOCK_COMPARE_OFFSET 0x1018ULL
#define WDOS_CLOCK_CONTROL_ENABLE 0x1ULL
#define WDOS_CLOCK_CONTROL_IRQ_ENABLE 0x4ULL
#define WDOS_INTC_ENABLE_OFFSET 0x3008ULL
#define WDOS_INTC_CLEAR_OFFSET 0x3010ULL
#define WDOS_INTC_LINE_TIMER (1ULL << 0)
#define WDOS_INTC_LINE_KEYBOARD (1ULL << 3)

extern long wind_kbd_getc(void);
extern long wind_kbd_poll(void);
extern void wdos_trap_wait(void);

static uint64_t console_mmio_base = 0;
static WdosTerminalMode console_terminal_mode;

static uint64_t console_clock_ticks(void) {
    if (console_mmio_base == 0) {
        return 0;
    }
    volatile uint64_t *ticks = (volatile uint64_t *)(uintptr_t)(console_mmio_base + 0x1010ULL);
    return *ticks;
}

static uint64_t console_clock_frequency(void) {
    if (console_mmio_base == 0) {
        return 1000000ULL;
    }
    volatile uint64_t *frequency = (volatile uint64_t *)(uintptr_t)(console_mmio_base + 0x1000ULL);
    uint64_t value = *frequency;
    return value == 0 ? 1000000ULL : value;
}

void wdos_console_reset_terminal(void) {
    console_terminal_mode.flags = WDOS_TTY_FLAG_CANONICAL | WDOS_TTY_FLAG_ECHO;
    console_terminal_mode.vmin = 1;
    console_terminal_mode.vtime = 0;
}

void wdos_console_get_terminal(WdosTerminalMode *mode) {
    if (mode != NULL) {
        *mode = console_terminal_mode;
    }
}

void wdos_console_set_terminal(const WdosTerminalMode *mode) {
    if (mode != NULL) {
        console_terminal_mode = *mode;
    }
}

void wdos_console_get_winsize(uint16_t *rows, uint16_t *columns) {
    uint16_t row_value = WDOS_TTY_ROWS;
    uint16_t column_value = WDOS_TTY_COLUMNS;
    if (console_mmio_base != 0) {
        volatile uint64_t *rows_register =
            (volatile uint64_t *)(uintptr_t)(console_mmio_base + WDOS_TERMINAL_ROWS_OFFSET);
        volatile uint64_t *columns_register =
            (volatile uint64_t *)(uintptr_t)(console_mmio_base + WDOS_TERMINAL_COLUMNS_OFFSET);
        uint64_t reported_rows = *rows_register;
        uint64_t reported_columns = *columns_register;
        if (reported_rows > 0 && reported_rows <= 0xFFFFULL) {
            row_value = (uint16_t)reported_rows;
        }
        if (reported_columns > 0 && reported_columns <= 0xFFFFULL) {
            column_value = (uint16_t)reported_columns;
        }
    }
    if (rows != NULL) {
        *rows = row_value;
    }
    if (columns != NULL) {
        *columns = column_value;
    }
}

void wdos_console_init(uint64_t mmio_base) {
    console_mmio_base = mmio_base;
    wdos_console_reset_terminal();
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

static int console_read_canonical(char *buffer, size_t capacity) {
    size_t length = 0;
    while (length < capacity) {
        int character = wdos_console_getc();
        if (character == 0x0A || character == 0x0D) {
            if ((console_terminal_mode.flags & WDOS_TTY_FLAG_ECHO) != 0) {
                wdos_console_puts("\r\n");
            }
            buffer[length++] = '\n';
            break;
        }
        if (character == 0x08 || character == 0x7F) {
            if (length > 0) {
                length--;
                if ((console_terminal_mode.flags & WDOS_TTY_FLAG_ECHO) != 0) {
                    wdos_console_puts("\b \b");
                }
            }
            continue;
        }
        if (character == 0x04 && length == 0) {
            break;
        }
        if (character >= 0x20) {
            buffer[length++] = (char)character;
            if ((console_terminal_mode.flags & WDOS_TTY_FLAG_ECHO) != 0) {
                wdos_console_putc((char)character);
            }
        }
    }
    return (int)length;
}

static int console_raw_store(char *buffer, size_t capacity, size_t *length, int character) {
    if (*length >= capacity) {
        return 0;
    }
    if ((console_terminal_mode.flags & WDOS_TTY_FLAG_ECHO) != 0) {
        wdos_console_putc((char)character);
    }
    buffer[(*length)++] = (char)character;
    return 1;
}

static bool console_raw_wait_event(bool timed, uint64_t deadline) {
    if (console_mmio_base == 0) {
        wdos_trap_wait();
        return false;
    }
    volatile uint64_t *clock_control =
        (volatile uint64_t *)(uintptr_t)(console_mmio_base + WDOS_CLOCK_CONTROL_OFFSET);
    volatile uint64_t *clock_compare =
        (volatile uint64_t *)(uintptr_t)(console_mmio_base + WDOS_CLOCK_COMPARE_OFFSET);
    volatile uint64_t *intc_enable =
        (volatile uint64_t *)(uintptr_t)(console_mmio_base + WDOS_INTC_ENABLE_OFFSET);
    volatile uint64_t *intc_clear =
        (volatile uint64_t *)(uintptr_t)(console_mmio_base + WDOS_INTC_CLEAR_OFFSET);
    if (!timed) {
        wdos_trap_wait();
        return false;
    }

    uint64_t saved_control = *clock_control;
    uint64_t saved_enable = *intc_enable;
    *clock_control = saved_control & ~WDOS_CLOCK_CONTROL_IRQ_ENABLE;
    *intc_clear = WDOS_INTC_LINE_TIMER;
    *clock_compare = deadline;
    *intc_enable = saved_enable | WDOS_INTC_LINE_TIMER | WDOS_INTC_LINE_KEYBOARD;
    *clock_control = saved_control | WDOS_CLOCK_CONTROL_ENABLE | WDOS_CLOCK_CONTROL_IRQ_ENABLE;
    wdos_trap_wait();
    uint64_t control_now = *clock_control;
    *clock_control = control_now & ~WDOS_CLOCK_CONTROL_IRQ_ENABLE;
    *clock_compare = UINT64_MAX;
    *intc_clear = WDOS_INTC_LINE_TIMER;
    *intc_enable = saved_enable;
    *intc_clear = WDOS_INTC_LINE_TIMER;
    *clock_control = saved_control;
    return console_clock_ticks() >= deadline;
}

static int console_read_raw(char *buffer, size_t capacity) {
    WdosTerminalMode mode = console_terminal_mode;
    size_t length = 0;
    uint64_t frequency = console_clock_frequency();
    uint64_t timeout_ticks = ((uint64_t)mode.vtime * frequency) / 10U;
    if (mode.vtime > 0 && timeout_ticks == 0) {
        timeout_ticks = 1;
    }

    if (mode.vmin == 0 && mode.vtime == 0) {
        while (length < capacity) {
            long value = wind_kbd_poll();
            if (value < 0) {
                break;
            }
            console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
        }
        return (int)length;
    }

    uint64_t first_deadline = 0;
    bool first_timed = mode.vmin == 0 && mode.vtime > 0;
    if (first_timed) {
        first_deadline = console_clock_ticks() + timeout_ticks;
    }
    while (length == 0) {
        long value = wind_kbd_poll();
        if (value >= 0) {
            console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
            break;
        }
        if (first_timed) {
            if (console_clock_ticks() >= first_deadline) {
                return 0;
            }
            bool timed_out = console_raw_wait_event(true, first_deadline);
            value = wind_kbd_poll();
            if (value >= 0) {
                console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
                break;
            }
            if (timed_out) {
                return 0;
            }
        } else {
            console_raw_wait_event(false, 0);
        }
    }

    if (mode.vmin == 0) {
        while (length < capacity) {
            long value = wind_kbd_poll();
            if (value < 0) {
                break;
            }
            console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
        }
        return (int)length;
    }

    uint64_t deadline = 0;
    bool have_deadline = false;
    while (length < capacity) {
        if (length >= mode.vmin) {
            long value = wind_kbd_poll();
            if (value < 0) {
                break;
            }
            console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
            continue;
        }
        long value = wind_kbd_poll();
        if (value >= 0) {
            console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
            if (mode.vtime > 0) {
                deadline = console_clock_ticks() + timeout_ticks;
                have_deadline = true;
            }
            continue;
        }
        if (mode.vtime > 0) {
            if (!have_deadline) {
                deadline = console_clock_ticks() + timeout_ticks;
                have_deadline = true;
            }
            if (console_clock_ticks() >= deadline) {
                break;
            }
            bool timed_out = console_raw_wait_event(true, deadline);
            value = wind_kbd_poll();
            if (value >= 0) {
                console_raw_store(buffer, capacity, &length, (int)(value & 0xFF));
                deadline = console_clock_ticks() + timeout_ticks;
                continue;
            }
            if (timed_out) {
                break;
            }
        } else {
            console_raw_wait_event(false, 0);
        }
    }
    return (int)length;
}

int wdos_console_read(char *buffer, size_t capacity) {
    if (buffer == NULL || capacity == 0) {
        return 0;
    }
    if ((console_terminal_mode.flags & WDOS_TTY_FLAG_CANONICAL) != 0) {
        return console_read_canonical(buffer, capacity);
    }
    return console_read_raw(buffer, capacity);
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
