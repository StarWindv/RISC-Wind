#include "./assembler.h"

#include <stdio.h>
#include <string.h>

static void print_usage(const char *program) {
    fprintf(stderr, "usage: %s <input.asm> -o <output.img> [-e <entry>]\n", program);
    fprintf(stderr, "       %s -c <input.asm> -o <output.rwo>\n", program);
}

int main(int argc, char **argv) {
    const char *input_path = NULL;
    const char *output_path = NULL;
    const char *entry = NULL;
    bool relocatable = false;
    for (int index = 1; index < argc; index++) {
        if (strcmp(argv[index], "-o") == 0 && index + 1 < argc) {
            output_path = argv[++index];
        } else if (strcmp(argv[index], "-e") == 0 && index + 1 < argc) {
            entry = argv[++index];
        } else if (strcmp(argv[index], "-c") == 0) {
            relocatable = true;
        } else if (argv[index][0] != '-' && input_path == NULL) {
            input_path = argv[index];
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }
    if (input_path == NULL || output_path == NULL) {
        print_usage(argv[0]);
        return 1;
    }
    char error[512];
    bool success = relocatable
        ? assembler_assemble_object_file(input_path, output_path, error, sizeof(error))
        : assembler_assemble_file(input_path, output_path, entry, error, sizeof(error));
    if (!success) {
        fprintf(stderr, "assembler error: %s\n", error[0] != '\0' ? error : "unknown error");
        return 1;
    }
    return 0;
}
