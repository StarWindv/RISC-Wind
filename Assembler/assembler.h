#ifndef ASSEMBLER_H
#define ASSEMBLER_H

#include <stddef.h>
#include <stdbool.h>

bool assembler_assemble_file(
    const char *source_path,
    const char *output_path,
    const char *entry_label,
    char *error,
    size_t error_size
);
bool assembler_assemble_object_file(
    const char *source_path,
    const char *output_path,
    char *error,
    size_t error_size
);

#endif
