#include "wdos_host.h"

#include <stdlib.h>
#include <string.h>

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s <ssd.img> <new-volume-blocks>\n", program);
    fprintf(stderr, "       grows the ext2 volume inside an existing wdos SSD image in place.\n");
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
    if (argc != 3) {
        print_usage(argv[0]);
        return 1;
    }
    const char *disk_path = argv[1];
    uint64_t new_volume_blocks = 0;
    if (!parse_u64(argv[2], &new_volume_blocks) || new_volume_blocks == 0 || new_volume_blocks > 0xFFFFFFFFULL) {
        fprintf(stderr, "wdos_resize: invalid volume size '%s'\n", argv[2]);
        return 1;
    }

    char error[512];
    WdosHostDisk disk;
    if (!wdos_host_disk_open(disk_path, &disk, error, sizeof(error))) {
        fprintf(stderr, "wdos_resize: %s\n", error);
        return 1;
    }
    uint64_t volume_start = 0;
    if (!wdos_host_image_span_blocks(&disk, &volume_start, error, sizeof(error))) {
        fprintf(stderr, "wdos_resize: %s\n", error);
        wdos_host_disk_close(&disk);
        return 1;
    }
    if (volume_start >= disk.data_block_count) {
        fprintf(stderr, "wdos_resize: volume starts beyond the end of the disk\n");
        wdos_host_disk_close(&disk);
        return 1;
    }

    Ext2Volume *volume = (Ext2Volume *)calloc(1, sizeof(Ext2Volume));
    if (volume == NULL) {
        fprintf(stderr, "wdos_resize: out of memory\n");
        wdos_host_disk_close(&disk);
        return 1;
    }
    Ext2Device device = wdos_host_ext2_device(&disk);
    int mount_result = ext2_mount(volume, &device, volume_start);
    if (mount_result != EXT2_OK) {
        fprintf(stderr, "wdos_resize: cannot mount ext2 volume (%d)\n", mount_result);
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    uint32_t old_blocks = volume->blocks_count;
    uint32_t old_free_blocks = volume->free_blocks_count;
    int unmount_result = ext2_unmount(volume);
    if (unmount_result != EXT2_OK) {
        fprintf(stderr, "wdos_resize: ext2_unmount failed (%d)\n", unmount_result);
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    if (new_volume_blocks <= old_blocks) {
        fprintf(
            stderr,
            "wdos_resize: new volume size %llu blocks must be larger than current %u blocks\n",
            (unsigned long long)new_volume_blocks,
            old_blocks
        );
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    if (volume_start > UINT64_MAX - new_volume_blocks) {
        fprintf(stderr, "wdos_resize: volume size is too large\n");
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    uint64_t required_data_blocks = volume_start + new_volume_blocks;
    if (required_data_blocks > disk.data_block_count) {
        if (!wdos_host_disk_resize(&disk, required_data_blocks, error, sizeof(error))) {
            fprintf(stderr, "wdos_resize: %s\n", error);
            free(volume);
            wdos_host_disk_close(&disk);
            return 1;
        }
    }
    device = wdos_host_ext2_device(&disk);
    int resize_result = ext2_resize(&device, volume_start, new_volume_blocks);
    if (resize_result != EXT2_OK) {
        fprintf(stderr, "wdos_resize: cannot grow ext2 volume (%d)\n", resize_result);
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    mount_result = ext2_mount(volume, &device, volume_start);
    if (mount_result != EXT2_OK) {
        fprintf(stderr, "wdos_resize: resized volume cannot be mounted (%d)\n", mount_result);
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    uint32_t new_free_blocks = volume->free_blocks_count;
    unmount_result = ext2_unmount(volume);
    free(volume);
    wdos_host_disk_close(&disk);
    if (unmount_result != EXT2_OK) {
        fprintf(stderr, "wdos_resize: ext2_unmount failed (%d)\n", unmount_result);
        return 1;
    }
    printf(
        "wdos_resize: resized %s from %u to %u blocks (free blocks %u -> %u)\n",
        disk_path,
        old_blocks,
        (uint32_t)new_volume_blocks,
        old_free_blocks,
        new_free_blocks
    );
    return 0;
}
