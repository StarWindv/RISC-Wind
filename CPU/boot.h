#ifndef BOOT_H
#define BOOT_H

#include <stdint.h>
#include <stdbool.h>
#include "./cpu.h"

#define BOOT_CONFIG_SIZE 2048U
#define BOOTLOADER_MAX_SIZE 4096U
#define BOOTLOADER_PATH_CAPACITY 1024U
#define KEYBOARD_FIRMWARE_PATH_CAPACITY 512U

enum BootConfigOffset {
    BOOT_CONFIG_OFFSET_MEMORY_SIZE = 0x000,
    BOOT_CONFIG_OFFSET_RESET_VECTOR = 0x008,
    BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS = 0x010,
    BOOT_CONFIG_OFFSET_RESERVED = 0x018,
    BOOT_CONFIG_OFFSET_BOOTLOADER_PATH = 0x020,
    BOOT_CONFIG_OFFSET_BOOTLOADER_PATH_END = 0x420,
    BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH = 0x420,
    BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH_END = 0x620,
};

struct BootConfig {
    uint64_t memory_size;
    uint64_t reset_vector;
    uint64_t bootloader_load_address;
    char bootloader_path[BOOTLOADER_PATH_CAPACITY];
    char keyboard_firmware_path[KEYBOARD_FIRMWARE_PATH_CAPACITY];
};
typedef struct BootConfig BootConfig_t;

struct BooterLoader {
    bool is_inited;
    const char *config_path;
    BootConfig_t config;
};
typedef struct BooterLoader BooterLoader_t;

bool booter_load_config(const char *config_path, BootConfig_t *config);
bool booter_init(BooterLoader_t *loader, const char *config_path);
CPU_t *booter_boot(BooterLoader_t *loader);

#endif
