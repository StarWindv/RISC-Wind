#include "wdos.h"
#include "wdos_lib.h"
#include "wdos_commands.h"

int wdos_cmd_help(WdosShell *shell, int argc, char **argv) {
    if (argc > 1) {
        for (size_t index = 0; index < wdos_command_count; index++) {
            const WdosCommand *command = &wdos_commands[index];
            if (!wdos_streq(command->name, argv[1])) {
                continue;
            }
            wdos_output_puts(&shell->output, "usage: ");
            wdos_output_puts(&shell->output, command->usage);
            wdos_output_putc(&shell->output, '\n');
            if (command->description != NULL) {
                wdos_output_puts(&shell->output, "  ");
                wdos_output_puts(&shell->output, command->description);
                wdos_output_putc(&shell->output, '\n');
            }
            return 0;
        }
        wdos_output_puts(&shell->output, "help: unknown command '");
        wdos_output_puts(&shell->output, argv[1]);
        wdos_output_puts(&shell->output, "'\n");
        return 1;
    }
    wdos_output_puts(&shell->output, "available commands:\n");
    for (size_t index = 0; index < wdos_command_count; index++) {
        const WdosCommand *command = &wdos_commands[index];
        if (command->description == NULL) {
            continue;
        }
        char line[WDOS_PATH_MAX + 96];
        WdosBuffer buffer;
        wdos_buffer_init(&buffer, line, sizeof(line));
        wdos_buffer_append_str(&buffer, "  ");
        wdos_buffer_append_str(&buffer, command->name);
        size_t name_length = wdos_strlen(command->name);
        if (name_length < 10) {
            wdos_buffer_append_pad(&buffer, ' ', 10 - name_length);
        } else {
            wdos_buffer_append_char(&buffer, ' ');
        }
        wdos_buffer_append_str(&buffer, command->description);
        wdos_buffer_append_char(&buffer, '\n');
        wdos_output_write(&shell->output, buffer.data, buffer.length);
    }
    return 0;
}

int wdos_cmd_echo(WdosShell *shell, int argc, char **argv) {
    for (int index = 1; index < argc; index++) {
        if (index > 1) {
            wdos_output_putc(&shell->output, ' ');
        }
        wdos_output_puts(&shell->output, argv[index]);
    }
    wdos_output_putc(&shell->output, '\n');
    return 0;
}

int wdos_cmd_history(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    uint32_t oldest = 0;
    if (shell->history_count >= WDOS_HISTORY_MAX) {
        oldest = shell->history_next;
    }
    for (uint32_t index = 0; index < shell->history_count; index++) {
        uint32_t slot = (oldest + index) % WDOS_HISTORY_MAX;
        char line[WDOS_LINE_MAX + 16];
        WdosBuffer buffer;
        wdos_buffer_init(&buffer, line, sizeof(line));
        wdos_buffer_append_uint(&buffer, (uint64_t)index + 1U);
        wdos_buffer_append_str(&buffer, ": ");
        wdos_buffer_append_str(&buffer, shell->history[slot]);
        wdos_buffer_append_char(&buffer, '\n');
        wdos_output_write(&shell->output, buffer.data, buffer.length);
    }
    return 0;
}

int wdos_cmd_cls(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    wdos_output_puts(&shell->output, "\x1b[2J\x1b[H\x1b[3J");
    return 0;
}

int wdos_cmd_ver(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    wdos_output_puts(&shell->output, WDOS_VERSION_STRING);
    wdos_output_puts(&shell->output, " - RISC-Wind disk operating system\n");
    return 0;
}

int wdos_cmd_exit(WdosShell *shell, int argc, char **argv) {
    (void)argc;
    (void)argv;
    shell->running = false;
    return 0;
}

int wdos_cmd_run(WdosShell *shell, int argc, char **argv) {
    if (!wdos_shell_require_volume(shell)) {
        return 1;
    }
    if (argc < 2) {
        wdos_output_puts(&shell->output, "usage: run <image> [args...]\n");
        return 1;
    }
    char normalized[WDOS_PATH_MAX];
    if (!wdos_path_normalize(shell->cwd_path, argv[1], normalized, sizeof(normalized))) {
        wdos_shell_error(shell, "run", argv[1], EXT2_ERR_NAMETOOLONG);
        return 1;
    }
    return wdos_run_program(shell, normalized, argc - 1, &argv[1]);
}
