#ifndef LINKER_H
#define LINKER_H

#include <stddef.h>
#include <stdbool.h>

bool windld_link(
    const char *const *object_paths,
    size_t object_count,
    const char *script_path,
    const char *entry_override,
    const char *output_path,
    char *error,
    size_t error_size
);

#endif
