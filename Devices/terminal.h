#ifndef TERMINAL_H
#define TERMINAL_H

#include <stdint.h>
#include <stddef.h>
#include "./mmio.h"

#define TERMINAL_MMIO_REGISTER_TX 0x00ULL
#define TERMINAL_MMIO_REGISTER_STATUS 0x08ULL

typedef void (*TerminalWriteFunction)(void *context, const uint8_t *bytes, size_t length);

struct Terminal {
    void *context;
    TerminalWriteFunction write;
};
typedef struct Terminal Terminal_t;

struct TerminalDevice {
    Terminal_t *terminal;
};
typedef struct TerminalDevice TerminalDevice_t;

Terminal_t terminal_host_stdout(void);
void terminal_write_bytes(Terminal_t *terminal, const uint8_t *bytes, size_t length);
void terminal_write_byte(Terminal_t *terminal, uint8_t byte);
void terminal_write_string(Terminal_t *terminal, const char *text);

bool terminal_device_init(TerminalDevice_t *device, Terminal_t *terminal);
MMIODevice_t terminal_device_mmio(TerminalDevice_t *device);

#endif
