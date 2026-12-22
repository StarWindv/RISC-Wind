#include "wdos_host.h"

#include <stdlib.h>
#include <string.h>

#define MAX_FILES 256
#define DEFAULT_MEMORY_SIZE 0x4000000ULL
#define DEFAULT_VOLUME_BLOCKS 4096ULL
#define DEFAULT_MMIO_BASE 0ULL
#define BOOTLOADER_PATH_CAPACITY 1024U
#define KEYBOARD_PATH_CAPACITY 512U

struct AddFile {
    const char *host_path;
    const char *dos_path;
};

static void print_usage(const char *program) {
    fprintf(stderr,
        "usage: %s -o <out-dir> --dos <wdos.img> --bootloader <bootloader.img>\n"
        "       [--keyboard <firmware.img>] [--memory-size <bytes>]\n"
        "       [--volume-blocks <blocks>] [--volume-label <name>]\n"
        "       [--mmio-base <address>] [--file <host-file> <dos-path>]...\n",
        program);
}

static bool parse_u64(const char *text, uint64_t *value_out) {
    char *end = NULL;
    unsigned long long value = strtoull(text, &end, 0);
    if (end == NULL || *end != '\0') {
        return false;
    }
    *value_out = (uint64_t)value;
    return true;
}

int main(int argc, char **argv) {
    const char *output_directory = NULL;
    const char *dos_image = NULL;
    const char *bootloader_image = NULL;
    const char *keyboard_image = NULL;
    const char *volume_label = "wdos";
    uint64_t memory_size = DEFAULT_MEMORY_SIZE;
    uint64_t volume_blocks = DEFAULT_VOLUME_BLOCKS;
    uint64_t mmio_base = DEFAULT_MMIO_BASE;
    struct AddFile files[MAX_FILES];
    int file_count = 0;

    for (int index = 1; index < argc; index++) {
        const char *argument = argv[index];
        if (strcmp(argument, "-o") == 0 && index + 1 < argc) {
            output_directory = argv[++index];
        } else if (strcmp(argument, "--dos") == 0 && index + 1 < argc) {
            dos_image = argv[++index];
        } else if (strcmp(argument, "--bootloader") == 0 && index + 1 < argc) {
            bootloader_image = argv[++index];
        } else if (strcmp(argument, "--keyboard") == 0 && index + 1 < argc) {
            keyboard_image = argv[++index];
        } else if (strcmp(argument, "--volume-label") == 0 && index + 1 < argc) {
            volume_label = argv[++index];
        } else if (strcmp(argument, "--memory-size") == 0 && index + 1 < argc) {
            if (!parse_u64(argv[++index], &memory_size)) {
                print_usage(argv[0]);
                return 1;
            }
        } else if (strcmp(argument, "--volume-blocks") == 0 && index + 1 < argc) {
            if (!parse_u64(argv[++index], &volume_blocks)) {
                print_usage(argv[0]);
                return 1;
            }
        } else if (strcmp(argument, "--mmio-base") == 0 && index + 1 < argc) {
            if (!parse_u64(argv[++index], &mmio_base)) {
                print_usage(argv[0]);
                return 1;
            }
        } else if (strcmp(argument, "--file") == 0 && index + 2 < argc) {
            if (file_count >= MAX_FILES) {
                fprintf(stderr, "wdos_mkimage: too many --file entries\n");
                return 1;
            }
            files[file_count].host_path = argv[++index];
            files[file_count].dos_path = argv[++index];
            file_count++;
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }
    if (output_directory == NULL || dos_image == NULL || bootloader_image == NULL || volume_blocks == 0) {
        print_usage(argv[0]);
        return 1;
    }
    if (memory_size == 0 || memory_size > 0xFFFFFFFFFFFFFFFFULL) {
        fprintf(stderr, "wdos_mkimage: invalid memory size\n");
        return 1;
    }

    char error[512];
    if (!wdos_host_make_directory(output_directory, error, sizeof(error))) {
        fprintf(stderr, "wdos_mkimage: %s\n", error);
        return 1;
    }
    char config_path[1024];
    char ssd_path[1024];
    snprintf(config_path, sizeof(config_path), "%s/config.bin", output_directory);
    snprintf(ssd_path, sizeof(ssd_path), "%s/ssd.img", output_directory);

    FILE *dos_file = fopen(dos_image, "rb");
    if (dos_file == NULL) {
        fprintf(stderr, "wdos_mkimage: cannot open DOS image '%s'\n", dos_image);
        return 1;
    }
    if (fseek(dos_file, 0, SEEK_END) != 0) {
        fclose(dos_file);
        fprintf(stderr, "wdos_mkimage: cannot size DOS image\n");
        return 1;
    }
    long dos_size_signed = ftell(dos_file);
    if (dos_size_signed <= 0 || fseek(dos_file, 0, SEEK_SET) != 0) {
        fclose(dos_file);
        fprintf(stderr, "wdos_mkimage: invalid DOS image\n");
        return 1;
    }
    uint64_t dos_size = (uint64_t)dos_size_signed;
    uint64_t dos_blocks = (dos_size + WDOS_HOST_BLOCK_SIZE - 1) / WDOS_HOST_BLOCK_SIZE;
    uint8_t *padded_image = (uint8_t *)calloc(dos_blocks, WDOS_HOST_BLOCK_SIZE);
    if (padded_image == NULL || fread(padded_image, 1, dos_size, dos_file) != dos_size) {
        fclose(dos_file);
        free(padded_image);
        fprintf(stderr, "wdos_mkimage: cannot read DOS image\n");
        return 1;
    }
    fclose(dos_file);

    uint64_t data_block_count = dos_blocks + volume_blocks;
    WdosHostDisk disk;
    bool success = wdos_host_disk_create(ssd_path, data_block_count, &disk, error, sizeof(error));
    if (!success) {
        fprintf(stderr, "wdos_mkimage: %s\n", error);
        free(padded_image);
        return 1;
    }
    for (uint64_t block = 0; block < dos_blocks && success; block++) {
        success = wdos_host_disk_write(&disk, block, padded_image + block * WDOS_HOST_BLOCK_SIZE) == 0;
        if (!success) {
            snprintf(error, sizeof(error), "cannot write DOS image to SSD");
        }
    }
    free(padded_image);
    if (!success) {
        fprintf(stderr, "wdos_mkimage: %s\n", error);
        wdos_host_disk_close(&disk);
        return 1;
    }

    Ext2Device device = wdos_host_ext2_device(&disk);
    Ext2FormatOptions format_options;
    memset(&format_options, 0, sizeof(format_options));
    format_options.first_block = dos_blocks;
    format_options.block_count = volume_blocks;
    format_options.volume_name = volume_label;
    int format_result = ext2_format(&device, &format_options);
    if (format_result != EXT2_OK) {
        fprintf(stderr, "wdos_mkimage: ext2_format failed (%d)\n", format_result);
        wdos_host_disk_close(&disk);
        return 1;
    }

    Ext2Volume *volume = (Ext2Volume *)calloc(1, sizeof(Ext2Volume));
    if (volume == NULL) {
        fprintf(stderr, "wdos_mkimage: out of memory\n");
        wdos_host_disk_close(&disk);
        return 1;
    }
    int mount_result = ext2_mount(volume, &device, dos_blocks);
    if (mount_result != EXT2_OK) {
        fprintf(stderr, "wdos_mkimage: cannot mount new ext2 volume (%d)\n", mount_result);
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    for (int index = 0; index < file_count; index++) {
        if (!wdos_host_add_file(volume, files[index].host_path, files[index].dos_path, error, sizeof(error))) {
            fprintf(stderr, "wdos_mkimage: %s\n", error);
            ext2_unmount(volume);
            free(volume);
            wdos_host_disk_close(&disk);
            return 1;
        }
    }
    int unmount_result = ext2_unmount(volume);
    free(volume);
    wdos_host_disk_close(&disk);
    if (unmount_result != EXT2_OK) {
        fprintf(stderr, "wdos_mkimage: ext2_unmount failed (%d)\n", unmount_result);
        return 1;
    }

    uint8_t config[2048];
    memset(config, 0, sizeof(config));
    wdos_host_write_le64(config + 0x000, memory_size);
    wdos_host_write_le64(config + 0x008, 0x200);
    wdos_host_write_le64(config + 0x010, 0x200);
    size_t bootloader_length = strlen(bootloader_image);
    if (bootloader_length >= BOOTLOADER_PATH_CAPACITY) {
        fprintf(stderr, "wdos_mkimage: bootloader path is too long\n");
        return 1;
    }
    memcpy(config + 0x020, bootloader_image, bootloader_length);
    if (keyboard_image != NULL) {
        size_t keyboard_length = strlen(keyboard_image);
        if (keyboard_length >= KEYBOARD_PATH_CAPACITY) {
            fprintf(stderr, "wdos_mkimage: keyboard firmware path is too long\n");
            return 1;
        }
        memcpy(config + 0x420, keyboard_image, keyboard_length);
    }
    wdos_host_write_le64(config + 0x620, mmio_base);
    FILE *config_file = fopen(config_path, "wb");
    bool config_ok = config_file != NULL && fwrite(config, 1, sizeof(config), config_file) == sizeof(config);
    if (config_file != NULL) {
        if (fclose(config_file) != 0) {
            config_ok = false;
        }
    }
    if (!config_ok) {
        fprintf(stderr, "wdos_mkimage: cannot write '%s'\n", config_path);
        return 1;
    }
    printf("wdos_mkimage: wrote %s and %s\n", config_path, ssd_path);
    printf("  DOS image: %llu blocks, ext2 volume: %llu blocks at block %llu, %d file(s)\n",
        (unsigned long long)dos_blocks,
        (unsigned long long)volume_blocks,
        (unsigned long long)dos_blocks,
        file_count);
    return 0;
}
