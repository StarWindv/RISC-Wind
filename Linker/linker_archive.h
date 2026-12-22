#ifndef LINKER_ARCHIVE_H
#define LINKER_ARCHIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef bool (*LinkerArchiveNeededFn)(void *context, const char *symbol);
typedef bool (*LinkerArchiveLoadFn)(
    void *context,
    const char *member_name,
    const uint8_t *data,
    size_t size
);

/*
 * Select and load archive members that define symbols reported as needed by
 * `needed`.  `load` is invoked for each selected member.  Members are
 * processed to a fixed point so dependencies between archive members are
 * resolved regardless of archive order.
 */
bool linker_archive_link(
    const uint8_t *archive_data,
    size_t archive_size,
    LinkerArchiveNeededFn needed,
    LinkerArchiveLoadFn load,
    void *context,
    char *error,
    size_t error_size
);

#endif
