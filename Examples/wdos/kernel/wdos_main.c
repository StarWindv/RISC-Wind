#include "wdos.h"
#include "wdos_lib.h"

#define BOOT_INFO_MAGIC 0x544F4F42444E4957ULL
#define DEFAULT_MMIO_BASE 0x10000000ULL

volatile uint64_t wdos_shell_context[4];
volatile uint64_t wdos_shell_lr;
volatile uint64_t wdos_shell_tpr;
volatile uint64_t wdos_trap_cause;
volatile uint64_t wdos_trap_epc;
volatile uint64_t wdos_trap_fault;
volatile uint64_t wdos_program_active;
volatile uint64_t wdos_program_result;

extern void wdos_trap_entry(void);
extern void wdos_set_vector_base(uint64_t address);
extern void wdos_halt(void);
extern void wind_kbd_init(void);

static Ext2Volume wdos_volume;
static WdosShell wdos_shell;
static uint64_t wdos_vector_table[32];
static uint64_t wdos_memory_size_value;
static uint64_t wdos_mmio_base_value;

uint64_t wdos_memory_size(void) {
    return wdos_memory_size_value;
}

uint64_t wdos_mmio_base(void) {
    return wdos_mmio_base_value;
}

void wdos_kernel_trap_fatal(void) {
    wdos_console_puts("\n[WDOS] fatal kernel trap\n");
    wdos_halt();
}

static uint64_t boot_info_read(uint64_t offset) {
    return *(volatile uint64_t *)(uintptr_t)offset;
}

long entry(void) {
    uint64_t magic = boot_info_read(0);
    if (magic == BOOT_INFO_MAGIC) {
        wdos_mmio_base_value = boot_info_read(0x18);
        wdos_memory_size_value = boot_info_read(0x10);
    } else {
        wdos_mmio_base_value = DEFAULT_MMIO_BASE;
        wdos_memory_size_value = 0;
    }
    wdos_console_init(wdos_mmio_base_value);

    for (uint32_t index = 0; index < 32; index++) {
        wdos_vector_table[index] = (uint64_t)(uintptr_t)&wdos_trap_entry;
    }
    wdos_set_vector_base((uint64_t)(uintptr_t)wdos_vector_table);

    wind_kbd_init();
    wdos_console_puts(WDOS_VERSION_STRING " - type 'help' for commands\n");

    Ext2Device device;
    device.context = NULL;
    device.read_block = wdos_disk_read_adapter;
    device.write_block = wdos_disk_write_adapter;
    device.get_time = wdos_time_adapter;
    device.read_only = false;

    uint64_t volume_start = 0;
    uint64_t volume_blocks = 0;
    uint64_t total_blocks = 0;
    int probe_result = wdos_disk_probe(&volume_start, &volume_blocks, &total_blocks);
    wdos_shell_init(
        &wdos_shell,
        &wdos_volume,
        device,
        volume_start,
        volume_blocks,
        wdos_memory_size_value,
        wdos_mmio_base_value
    );
    if (probe_result != EXT2_OK) {
        wdos_output_puts(&wdos_shell.output, "[WDOS] no usable disk volume (");
        wdos_output_puts(&wdos_shell.output, wdos_result_string(probe_result));
        wdos_output_puts(&wdos_shell.output, ")\n");
    } else {
        int mount_result = ext2_mount(&wdos_volume, &device, volume_start);
        if (mount_result == EXT2_OK) {
            wdos_shell.volume_mounted = true;
            char line[256];
            WdosBuffer buffer;
            wdos_buffer_init(&buffer, line, sizeof(line));
            wdos_buffer_append_str(&buffer, "[WDOS] mounted ext2 volume '");
            wdos_buffer_append_str(&buffer, wdos_volume.volume_name);
            wdos_buffer_append_str(&buffer, "' with ");
            wdos_buffer_append_uint(&buffer, wdos_volume.free_blocks_count);
            wdos_buffer_append_str(&buffer, " free blocks, ");
            wdos_buffer_append_uint(&buffer, wdos_volume.free_inodes_count);
            wdos_buffer_append_str(&buffer, " free inodes\n\n");
            wdos_output_write(&wdos_shell.output, buffer.data, buffer.length);
        } else {
            wdos_output_puts(&wdos_shell.output, "[WDOS] no ext2 filesystem on volume (run 'format' to create one)\n");
        }
    }

    wdos_shell_run(&wdos_shell);
    if (wdos_shell.volume_mounted) {
        ext2_unmount(wdos_shell.volume);
    }
    wdos_halt();
    return 0;
}
