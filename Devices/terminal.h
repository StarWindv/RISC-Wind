#ifndef TERMINAL_H
#define TERMINAL_H

#include <stdint.h>
#include <stddef.h>
#include "./mmio.h"

#define TERMINAL_MMIO_REGISTER_TX 0x00ULL
#define TERMINAL_MMIO_REGISTER_STATUS 0x08ULL
#define TERMINAL_MMIO_REGISTER_ROWS 0x10ULL
#define TERMINAL_MMIO_REGISTER_COLUMNS 0x18ULL

#define TERMINAL_DEFAULT_ROWS 24U
#define TERMINAL_DEFAULT_COLUMNS 80U

typedef void (*TerminalWriteFunction)(void *context, const uint8_t *bytes, size_t length);
typedef bool (*TerminalSizeFunction)(void *context, uint16_t *rows, uint16_t *columns);

struct Terminal {
    void *context;
    TerminalWriteFunction write;
    TerminalSizeFunction get_size;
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
void terminal_get_size(const Terminal_t *terminal, uint16_t *rows, uint16_t *columns);

bool terminal_device_init(TerminalDevice_t *device, Terminal_t *terminal);
MMIODevice_t terminal_device_mmio(TerminalDevice_t *device);

#endif
