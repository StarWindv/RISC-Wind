#ifndef WDOS_H
#define WDOS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../../../Firmware/FileSystem/ext2.h"

#define WDOS_VERSION_STRING "\x1b[96mWind Disk Operating System With GeminiMortal 0.0.1\x1b[0m\n"
#define WDOS_KERNEL_STACK_TOP 0x500000ULL
#define WDOS_PROGRAM_BASE 0x600000ULL
#define WDOS_PROGRAM_STACK_RESERVE 0x100000ULL

#define WDOS_LINE_MAX 512
#define WDOS_PATH_MAX 256
#define WDOS_HISTORY_MAX 32
#define WDOS_MAX_ARGS 32

typedef struct WdosOutput {
    bool to_file;
    bool failed;
    Ext2Volume *volume;
    Ext2File file;
    uint64_t offset;
    size_t pending_length;
    char pending[512];
} WdosOutput;

typedef struct WdosShell {
    Ext2Volume *volume;
    Ext2Device device;
    uint64_t volume_start_block;
    uint64_t volume_block_count;
    bool volume_mounted;
    uint32_t cwd_inode;
    char cwd_path[WDOS_PATH_MAX];
    WdosOutput output;
    char line[WDOS_LINE_MAX];
    char history[WDOS_HISTORY_MAX][WDOS_LINE_MAX];
    uint32_t history_count;
    uint32_t history_next;
    uint64_t memory_size;
    uint64_t mmio_base;
    bool running;
    uint32_t last_status;
} WdosShell;

typedef struct WdosTerminalMode {
    uint32_t flags;
    uint8_t vmin;
    uint8_t vtime;
} WdosTerminalMode;

// Platform and console primitives (wdos_main.c / wdos_console.c).
uint64_t wdos_memory_size(void);
uint64_t wdos_mmio_base(void);
void wdos_console_init(uint64_t mmio_base);
void wdos_console_putc(char character);
void wdos_console_write(const char *data, size_t length);
void wdos_console_puts(const char *text);
int wdos_console_getc(void);
void wdos_console_reset_terminal(void);
void wdos_console_get_terminal(WdosTerminalMode *mode);
void wdos_console_set_terminal(const WdosTerminalMode *mode);
void wdos_console_get_winsize(uint16_t *rows, uint16_t *columns);
int wdos_console_read(char *buffer, size_t capacity);
void wdos_halt(void);
void wdos_set_vector_base(uint64_t address);
void wdos_invoke_program(uint64_t entry, uint64_t stack_top, uint64_t argc, uint64_t argv);

// Trap state shared with the assembly handler (wdos_main.c).
extern volatile uint64_t wdos_shell_context[4];
extern volatile uint64_t wdos_shell_lr;
extern volatile uint64_t wdos_shell_tpr;
extern volatile uint64_t wdos_trap_cause;
extern volatile uint64_t wdos_trap_epc;
extern volatile uint64_t wdos_trap_fault;
extern volatile uint64_t wdos_program_active;
extern volatile uint64_t wdos_program_result;

// Output sinks (wdos_console.c).
void wdos_output_console(WdosOutput *output);
int wdos_output_open_file(WdosOutput *output, Ext2Volume *volume, Ext2File *file, uint64_t offset);
void wdos_output_write(WdosOutput *output, const char *data, size_t length);
void wdos_output_puts(WdosOutput *output, const char *text);
void wdos_output_putc(WdosOutput *output, char character);
void wdos_output_flush(WdosOutput *output);
int wdos_output_close(WdosOutput *output);

// Line input (wdos_console.c / wdos_shell.c).
int wdos_readline_simple(char *buffer, size_t capacity, const char *prompt);
int wdos_shell_readline(WdosShell *shell, const char *prompt, char *buffer, size_t capacity, bool use_history);

// Shell (wdos_shell.c / wdos_fs_util.c).
void wdos_shell_init(
    WdosShell *shell,
    Ext2Volume *volume,
    Ext2Device device,
    uint64_t volume_start_block,
    uint64_t volume_block_count,
    uint64_t memory_size,
    uint64_t mmio_base
);
void wdos_shell_run(WdosShell *shell);
int wdos_shell_execute(WdosShell *shell, char *line);

bool wdos_shell_require_volume(WdosShell *shell);
int wdos_shell_resolve(WdosShell *shell, const char *arg, char *normalized, size_t capacity, uint32_t *inode_out);
int wdos_shell_open_write_path(
    WdosShell *shell,
    const char *normalized,
    bool append,
    Ext2File *file,
    uint64_t *offset_out
);
void wdos_shell_error(WdosShell *shell, const char *command, const char *target, int result);
void wdos_shell_write_uint(WdosShell *shell, uint64_t value);
void wdos_shell_write_hex(WdosShell *shell, uint64_t value);
const char *wdos_result_string(int result);

// Disk access (wdos_disk.c).
int wdos_disk_read_adapter(void *context, uint64_t block, void *buffer);
int wdos_disk_write_adapter(void *context, uint64_t block, const void *buffer);
int wdos_disk_probe(uint64_t *volume_start_block, uint64_t *volume_block_count, uint64_t *total_block_count);

// Program loader (wdos_loader.c): normalized must be an absolute path.
int wdos_run_program(WdosShell *shell, const char *normalized, int argc, char **argv);

// RTC-backed wall clock (wdos_time.c).
void wdos_time_get(uint64_t *seconds, uint64_t *nanoseconds);
uint64_t wdos_time_seconds(void);
uint64_t wdos_time_adapter(void *context);

// Program syscalls (wdos_syscall.c).
void wdos_syscalls_begin(WdosShell *shell, uint64_t heap_base);
void wdos_syscalls_end(void);
long wdos_syscall_dispatch(
    uint64_t number,
    uint64_t argument0,
    uint64_t argument1,
    uint64_t argument2,
    uint64_t argument3,
    uint64_t argument4
);

#endif
