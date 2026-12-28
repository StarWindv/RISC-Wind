// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./image_file.h"

#include <stdio.h>
#include <stdlib.h>
#include "../Image/host_platform.h"

#ifdef _WIN32
static wchar_t *image_file_utf8_to_wide(const char *text) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (length <= 0) {
        return NULL;
    }
    wchar_t *wide = malloc((size_t)length * sizeof(wchar_t));
    if (wide == NULL) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, length) == 0) {
        free(wide);
        return NULL;
    }
    return wide;
}
#endif

enum ImageFileResult image_file_read(
    const char *path,
    uint8_t *destination,
    uint64_t maximum_size,
    uint64_t *actual_size
) {
    if (actual_size != NULL) {
        *actual_size = 0;
    }
    if (path == NULL || destination == NULL || actual_size == NULL) {
        return IMAGE_FILE_INVALID_PATH;
    }
    FILE *file = NULL;
#ifdef _WIN32
    wchar_t *wide_path = image_file_utf8_to_wide(path);
    if (wide_path == NULL) {
        return IMAGE_FILE_INVALID_PATH;
    }
    file = _wfopen(wide_path, L"rb");
    free(wide_path);
#else
    file = fopen(path, "rb");
#endif
    if (file == NULL) {
        return IMAGE_FILE_OPEN_FAILED;
    }
#ifdef _WIN32
    if (_fseeki64(file, 0, SEEK_END) != 0) {
        fclose(file);
        return IMAGE_FILE_SEEK_FAILED;
    }
    int64_t file_size = _ftelli64(file);
    if (file_size < 0 || (uint64_t)file_size > maximum_size) {
        fclose(file);
        return IMAGE_FILE_TOO_LARGE;
    }
    if (_fseeki64(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return IMAGE_FILE_SEEK_FAILED;
    }
#else
    if (fseeko(file, 0, SEEK_END) != 0) {
        fclose(file);
        return IMAGE_FILE_SEEK_FAILED;
    }
    off_t file_size = ftello(file);
    if (file_size < 0 || (uint64_t)file_size > maximum_size) {
        fclose(file);
        return IMAGE_FILE_TOO_LARGE;
    }
    if (fseeko(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return IMAGE_FILE_SEEK_FAILED;
    }
#endif
    size_t expected = (size_t)file_size;
    size_t received = fread(destination, 1, expected, file);
    fclose(file);
    if (received != expected) {
        return IMAGE_FILE_READ_FAILED;
    }
    *actual_size = (uint64_t)file_size;
    return IMAGE_FILE_OK;
}
