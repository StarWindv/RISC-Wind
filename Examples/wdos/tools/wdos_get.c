#include "wdos_host.h"

#include <stdlib.h>
#include <string.h>

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s <ssd.img> <dos-path> <host-path>\n", program);
    fprintf(stderr, "       extracts a file or directory tree from an existing wdos ext2 volume.\n");
    fprintf(stderr, "       use '/' as <dos-path> to extract the whole volume.\n");
}

int main(int argc, char **argv) {
    if (argc != 4) {
        print_usage(argv[0]);
        return 1;
    }
    const char *disk_path = argv[1];
    const char *dos_path = argv[2];
    const char *host_path = argv[3];
    char error[512];
    WdosHostDisk disk;
    if (!wdos_host_disk_open_readonly(disk_path, &disk, error, sizeof(error))) {
        fprintf(stderr, "wdos_get: %s\n", error);
        return 1;
    }
    uint64_t volume_start = 0;
    if (!wdos_host_image_span_blocks(&disk, &volume_start, error, sizeof(error))) {
        fprintf(stderr, "wdos_get: %s\n", error);
        wdos_host_disk_close(&disk);
        return 1;
    }
    if (volume_start >= disk.data_block_count) {
        fprintf(stderr, "wdos_get: volume starts beyond the end of the disk\n");
        wdos_host_disk_close(&disk);
        return 1;
    }
    Ext2Device device = wdos_host_ext2_device(&disk);
    Ext2Volume *volume = (Ext2Volume *)calloc(1, sizeof(Ext2Volume));
    if (volume == NULL) {
        fprintf(stderr, "wdos_get: out of memory\n");
        wdos_host_disk_close(&disk);
        return 1;
    }
    int mount_result = ext2_mount(volume, &device, volume_start);
    if (mount_result != EXT2_OK) {
        fprintf(stderr, "wdos_get: cannot mount ext2 volume (%d)\n", mount_result);
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    if ((uint64_t)volume->blocks_count > disk.data_block_count - volume_start) {
        fprintf(stderr, "wdos_get: volume metadata exceeds the disk data area\n");
        free(volume);
        wdos_host_disk_close(&disk);
        return 1;
    }
    uint64_t files_extracted = 0;
    bool extracted = wdos_host_extract_path(
        volume,
        dos_path,
        host_path,
        &files_extracted,
        error,
        sizeof(error)
    );
    free(volume);
    wdos_host_disk_close(&disk);
    if (!extracted) {
        fprintf(stderr, "wdos_get: %s\n", error);
        return 1;
    }
    printf("wdos_get: extracted %llu file(s) from %s to %s\n",
        (unsigned long long)files_extracted, dos_path, host_path);
    return 0;
}
