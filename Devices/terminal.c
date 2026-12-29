// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./terminal.h"

#include <stdio.h>
#include <string.h>
#include "../Image/host_platform.h"
#ifndef _WIN32
#include <sys/ioctl.h>
#endif


static void terminal_host_stdout_write(void *context, const uint8_t *bytes, size_t length) {
    (void)context;
    if (length > 0) {
        fwrite(bytes, 1, length, stdout);
        fflush(stdout);
    }
}

static bool terminal_host_stdout_size(void *context, uint16_t *rows, uint16_t *columns) {
    (void)context;
    if (rows == NULL || columns == NULL) {
        return false;
    }
#ifdef _WIN32
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (output == NULL || output == INVALID_HANDLE_VALUE) {
        return false;
    }
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(output, &info)) {
        return false;
    }
    int visible_rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    int visible_columns = info.srWindow.Right - info.srWindow.Left + 1;
    if (visible_rows <= 0 || visible_columns <= 0
        || visible_rows > 0xFFFF || visible_columns > 0xFFFF) {
        return false;
    }
    *rows = (uint16_t)visible_rows;
    *columns = (uint16_t)visible_columns;
    return true;
#else
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 || ws.ws_row == 0 || ws.ws_col == 0) {
        return false;
    }
    *rows = ws.ws_row;
    *columns = ws.ws_col;
    return true;
#endif
}

Terminal_t terminal_host_stdout(void) {
    Terminal_t terminal;
    terminal.context = NULL;
    terminal.write = terminal_host_stdout_write;
    terminal.get_size = terminal_host_stdout_size;
    return terminal;
}

void terminal_write_bytes(Terminal_t *terminal, const uint8_t *bytes, size_t length) {
    if (terminal == NULL || terminal->write == NULL || bytes == NULL || length == 0) {
        return;
    }
    terminal->write(terminal->context, bytes, length);
}

void terminal_write_byte(Terminal_t *terminal, uint8_t byte) {
    terminal_write_bytes(terminal, &byte, 1);
}

void terminal_write_string(Terminal_t *terminal, const char *text) {
    if (text == NULL) {
        return;
    }
    terminal_write_bytes(terminal, (const uint8_t *)text, strlen(text));
}

void terminal_get_size(const Terminal_t *terminal, uint16_t *rows, uint16_t *columns) {
    if (rows == NULL || columns == NULL) {
        return;
    }
    *rows = TERMINAL_DEFAULT_ROWS;
    *columns = TERMINAL_DEFAULT_COLUMNS;
    if (terminal == NULL || terminal->get_size == NULL) {
        return;
    }
    uint16_t current_rows = 0;
    uint16_t current_columns = 0;
    if (!terminal->get_size(terminal->context, &current_rows, &current_columns)) {
        return;
    }
    if (current_rows == 0 || current_columns == 0) {
        return;
    }
    *rows = current_rows;
    *columns = current_columns;
}

static bool terminal_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    TerminalDevice_t *device = (TerminalDevice_t *)context;
    if (offset == TERMINAL_MMIO_REGISTER_STATUS) {
        *value = 1ULL;
        return true;
    }
    if (offset == TERMINAL_MMIO_REGISTER_ROWS || offset == TERMINAL_MMIO_REGISTER_COLUMNS) {
        uint16_t rows = 0;
        uint16_t columns = 0;
        terminal_get_size(device->terminal, &rows, &columns);
        *value = offset == TERMINAL_MMIO_REGISTER_ROWS ? (uint64_t)rows : (uint64_t)columns;
        return true;
    }
    return false;
}

static bool terminal_mmio_write(void *context, uint64_t offset, uint64_t value) {
    TerminalDevice_t *device = (TerminalDevice_t *)context;
    if (offset == TERMINAL_MMIO_REGISTER_TX) {
        terminal_write_byte(device->terminal, (uint8_t)(value & 0xFFULL));
        return true;
    }
    return false;
}

bool terminal_device_init(TerminalDevice_t *device, Terminal_t *terminal) {
    if (device == NULL || terminal == NULL) {
        return false;
    }
    device->terminal = terminal;
    return true;
}

MMIODevice_t terminal_device_mmio(TerminalDevice_t *device) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_TERMINAL_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = terminal_mmio_read;
    mmio.write = terminal_mmio_write;
    return mmio;
}
