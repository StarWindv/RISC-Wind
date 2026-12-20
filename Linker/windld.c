#include "./linker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s -T <script.ld> -o <output.img> [-e <entry>] <object1.rwo> [object2.rwo ...]\n", program);
}

int main(int argc, char **argv) {
    const char *script_path = NULL;
    const char *output_path = NULL;
    const char *entry = NULL;
    const char **object_paths = calloc(argc == 0 ? 1 : (size_t)argc, sizeof(const char *));
    if (object_paths == NULL) {
        fprintf(stderr, "windld: out of memory\n");
        return 1;
    }
    size_t object_count = 0;
    for (int index = 1; index < argc; index++) {
        if (strcmp(argv[index], "-T") == 0 && index + 1 < argc) {
            script_path = argv[++index];
        } else if (strcmp(argv[index], "-o") == 0 && index + 1 < argc) {
            output_path = argv[++index];
        } else if (strcmp(argv[index], "-e") == 0 && index + 1 < argc) {
            entry = argv[++index];
        } else if (argv[index][0] == '-') {
            print_usage(argv[0]);
            free(object_paths);
            return 1;
        } else {
            object_paths[object_count++] = argv[index];
        }
    }
    if (script_path == NULL || output_path == NULL || object_count == 0) {
        print_usage(argv[0]);
        free(object_paths);
        return 1;
    }
    char error[512];
    bool ok = windld_link(object_paths, object_count, script_path, entry, output_path, error, sizeof(error));
    free(object_paths);
    if (!ok) {
        fprintf(stderr, "windld error: %s\n", error[0] != '\0' ? error : "unknown error");
        return 1;
    }
    return 0;
}
