#include "./terminal.h"

#include <stdio.h>
#include <string.h>


static void terminal_host_stdout_write(void *context, const uint8_t *bytes, size_t length) {
    (void)context;
    if (length > 0) {
        fwrite(bytes, 1, length, stdout);
        fflush(stdout);
    }
}

Terminal_t terminal_host_stdout(void) {
    Terminal_t terminal;
    terminal.context = NULL;
    terminal.write = terminal_host_stdout_write;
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

static bool terminal_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    (void)context;
    if (offset == TERMINAL_MMIO_REGISTER_STATUS) {
        *value = 1ULL;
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
