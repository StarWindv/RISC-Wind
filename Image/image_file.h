#ifndef IMAGE_FILE_H
#define IMAGE_FILE_H

#include <stdint.h>
#include <stdbool.h>

enum ImageFileResult {
    IMAGE_FILE_OK = 0,
    IMAGE_FILE_INVALID_PATH,
    IMAGE_FILE_OPEN_FAILED,
    IMAGE_FILE_SEEK_FAILED,
    IMAGE_FILE_TOO_LARGE,
    IMAGE_FILE_READ_FAILED,
};

enum ImageFileResult image_file_read(
    const char *path,
    uint8_t *destination,
    uint64_t maximum_size,
    uint64_t *actual_size
);

#endif
