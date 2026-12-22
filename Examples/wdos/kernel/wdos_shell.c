#include "wdos.h"
#include "wdos_lib.h"
#include "wdos_commands.h"

const WdosCommand wdos_commands[] = {
    { "help", "help [command]", "list available commands", wdos_cmd_help },
    { "ls", "ls [path]", "list directory contents", wdos_cmd_ls },
    { "dir", "dir [path]", NULL, wdos_cmd_ls },
    { "cd", "cd [path]", "change current directory", wdos_cmd_cd },
    { "chdir", "cd [path]", NULL, wdos_cmd_cd },
    { "pwd", "pwd", "print current directory", wdos_cmd_pwd },
    { "mkdir", "mkdir [-p] <path>", "create a directory", wdos_cmd_mkdir },
    { "md", "mkdir [-p] <path>", NULL, wdos_cmd_mkdir },
    { "rmdir", "rmdir <path>", "remove an empty directory", wdos_cmd_rmdir },
    { "rd", "rmdir <path>", NULL, wdos_cmd_rmdir },
    { "rm", "rm [-r] <path>...", "delete files or directories", wdos_cmd_rm },
    { "del", "del <path>...", NULL, wdos_cmd_rm },
    { "mv", "mv <src> <dst>", "rename or move a file/directory", wdos_cmd_mv },
    { "rename", "mv <src> <dst>", NULL, wdos_cmd_mv },
    { "cp", "cp <src> <dst>", "copy a file", wdos_cmd_cp },
    { "copy", "cp <src> <dst>", NULL, wdos_cmd_cp },
    { "cat", "cat <file>...", "print file contents", wdos_cmd_cat },
    { "type", "cat <file>...", NULL, wdos_cmd_cat },
    { "write", "write [-a] <file>", "edit a text file (end with a '.' line)", wdos_cmd_write },
    { "edit", "write [-a] <file>", NULL, wdos_cmd_write },
    { "echo", "echo [text]...", "print text", wdos_cmd_echo },
    { "run", "run <image>", "load and run a RWINDIMG program", wdos_cmd_run },
    { "exec", "run <image>", NULL, wdos_cmd_run },
    { "format", "format [-y] [label]", "format the volume as ext2", wdos_cmd_format },
    { "fsck", "fsck [-r]", "check the filesystem (-r repairs)", wdos_cmd_fsck },
    { "check", "fsck [-r]", NULL, wdos_cmd_fsck },
    { "df", "df", "show filesystem and memory information", wdos_cmd_df },
    { "stat", "stat <path>", "show file metadata", wdos_cmd_stat },
    { "history", "history", "show command history", wdos_cmd_history },
    { "cls", "cls", "clear the screen", wdos_cmd_cls },
    { "clear", "cls", NULL, wdos_cmd_cls },
    { "sync", "sync", "flush filesystem caches", wdos_cmd_sync },
    { "ver", "ver", "show version", wdos_cmd_ver },
    { "uname", "ver", NULL, wdos_cmd_ver },
    { "exit", "exit", "stop wdos (HALT)", wdos_cmd_exit },
    { "halt", "exit", NULL, wdos_cmd_exit },
};

const size_t wdos_command_count = sizeof(wdos_commands) / sizeof(wdos_commands[0]);

static const WdosCommand *shell_find_command(const char *name) {
    for (size_t index = 0; index < wdos_command_count; index++) {
        if (wdos_streq(wdos_commands[index].name, name)) {
            return &wdos_commands[index];
        }
    }
    return NULL;
}

static void shell_copy_line(char *destination, size_t capacity, const char *source) {
    if (capacity == 0) {
        return;
    }
    size_t length = wdos_strlen(source);
    if (length >= capacity) {
        length = capacity - 1;
    }
    for (size_t index = 0; index < length; index++) {
        destination[index] = source[index];
    }
    destination[length] = '\0';
}

static void shell_history_add(WdosShell *shell, const char *line) {
    if (line[0] == '\0') {
        return;
    }
    if (shell->history_count > 0) {
        uint32_t last = (shell->history_next + WDOS_HISTORY_MAX - 1U) % WDOS_HISTORY_MAX;
        if (wdos_streq(shell->history[last], line)) {
            return;
        }
    }
    shell_copy_line(shell->history[shell->history_next], WDOS_LINE_MAX, line);
    shell->history_next = (shell->history_next + 1U) % WDOS_HISTORY_MAX;
    if (shell->history_count < WDOS_HISTORY_MAX) {
        shell->history_count++;
    }
}

static uint32_t shell_history_oldest(const WdosShell *shell) {
    return (shell->history_next + WDOS_HISTORY_MAX - shell->history_count) % WDOS_HISTORY_MAX;
}

static void shell_redraw(
    const char *prompt,
    size_t prompt_length,
    const char *buffer,
    size_t length,
    size_t *drawn_length
) {
    size_t total = prompt_length + length;
    wdos_console_putc('\r');
    wdos_console_write(prompt, prompt_length);
    wdos_console_write(buffer, length);
    if (*drawn_length > total) {
        size_t erase = *drawn_length - total;
        for (size_t index = 0; index < erase; index++) {
            wdos_console_putc(' ');
        }
    }
    wdos_console_putc('\r');
    wdos_console_write(prompt, prompt_length);
    wdos_console_write(buffer, length);
    *drawn_length = total;
}

static void shell_complete_command(
    const char *prompt,
    size_t prompt_length,
    char *buffer,
    size_t max_length,
    size_t *length,
    size_t *drawn_length
) {
    if (*length == 0) {
        return;
    }
    for (size_t index = 0; index < *length; index++) {
        if (buffer[index] == ' ' || buffer[index] == '\t') {
            return;
        }
    }
    size_t matches = 0;
    const char *only = NULL;
    size_t common = 0;
    for (size_t index = 0; index < wdos_command_count; index++) {
        const char *name = wdos_commands[index].name;
        if (wdos_strncmp(name, buffer, *length) != 0) {
            continue;
        }
        matches++;
        size_t name_length = wdos_strlen(name);
        if (matches == 1) {
            only = name;
            common = name_length;
        } else {
            size_t shared = 0;
            while (shared < common && shared < name_length && name[shared] == only[shared]) {
                shared++;
            }
            common = shared;
        }
    }
    if (matches == 0) {
        return;
    }
    bool changed = false;
    if (matches == 1) {
        size_t name_length = wdos_strlen(only);
        if (name_length + 1 <= max_length) {
            for (size_t index = 0; index < name_length; index++) {
                buffer[index] = only[index];
            }
            buffer[name_length] = ' ';
            *length = name_length + 1;
            buffer[*length] = '\0';
            changed = true;
        }
    } else if (common > *length && common <= max_length) {
        for (size_t index = 0; index < common; index++) {
            buffer[index] = only[index];
        }
        *length = common;
        buffer[common] = '\0';
        changed = true;
    }
    if (changed) {
        shell_redraw(prompt, prompt_length, buffer, *length, drawn_length);
    }
}

int wdos_shell_readline(WdosShell *shell, const char *prompt, char *buffer, size_t capacity, bool use_history) {
    if (capacity == 0) {
        return -1;
    }
    size_t max_length = capacity - 1;
    size_t prompt_length = wdos_strlen(prompt);
    size_t length = 0;
    buffer[0] = '\0';
    size_t drawn_length = 0;
    wdos_console_write(prompt, prompt_length);
    drawn_length = prompt_length;
    uint32_t history_position = use_history ? shell->history_count : 0;

    for (;;) {
        int character = wdos_console_getc();
        if (character == 0x1B) {
            int next = wdos_console_getc();
            if (next == '[') {
                int final = 0;
                for (int guard = 0; guard < 16; guard++) {
                    final = wdos_console_getc();
                    if (final >= 0x40 && final <= 0x7E) {
                        break;
                    }
                }
                if (use_history && (final == 'A' || final == 'B')) {
                    if (final == 'A' && history_position > 0) {
                        history_position--;
                    } else if (final == 'B' && history_position < shell->history_count) {
                        history_position++;
                    }
                    if (history_position < shell->history_count) {
                        uint32_t index = (shell_history_oldest(shell) + history_position) % WDOS_HISTORY_MAX;
                        shell_copy_line(buffer, capacity, shell->history[index]);
                        length = wdos_strlen(buffer);
                    } else {
                        length = 0;
                        buffer[0] = '\0';
                    }
                    shell_redraw(prompt, prompt_length, buffer, length, &drawn_length);
                }
            }
            continue;
        }
        if (character == 0x0D || character == 0x0A) {
            wdos_console_puts("\r\n");
            buffer[length] = '\0';
            if (use_history) {
                shell_history_add(shell, buffer);
            }
            return (int)length;
        }
        if (character == 0x08 || character == 0x7F) {
            if (length > 0) {
                length--;
                buffer[length] = '\0';
                wdos_console_puts("\b \b");
                if (drawn_length > 0) {
                    drawn_length--;
                }
            }
            continue;
        }
        if (character == 0x09) {
            if (use_history) {
                shell_complete_command(prompt, prompt_length, buffer, max_length, &length, &drawn_length);
            }
            continue;
        }
        if (character == 0x03) {
            wdos_console_puts("\r\n");
            buffer[0] = '\0';
            return -2;
        }
        if (character == 0x04) {
            if (length == 0) {
                wdos_console_puts("\r\n");
                return -1;
            }
            continue;
        }
        if (character == 0x0C) {
            wdos_console_puts("\x1b[2J\x1b[H");
            wdos_console_write(prompt, prompt_length);
            wdos_console_write(buffer, length);
            drawn_length = prompt_length + length;
            continue;
        }
        if (character >= 0x20) {
            if (length < max_length) {
                buffer[length++] = (char)character;
                buffer[length] = '\0';
                wdos_console_putc((char)character);
                drawn_length++;
            }
            continue;
        }
    }
}

static int shell_tokenize(
    const char *line,
    char *storage,
    size_t storage_capacity,
    char **arguments,
    int max_arguments,
    int *count_out
) {
    int count = 0;
    size_t input = 0;
    size_t output = 0;
    for (;;) {
        while (line[input] == ' ' || line[input] == '\t') {
            input++;
        }
        if (line[input] == '\0') {
            break;
        }
        if (count >= max_arguments) {
            return -1;
        }
        if (line[input] == '>') {
            if (output + 3 > storage_capacity) {
                return -1;
            }
            arguments[count++] = storage + output;
            storage[output++] = '>';
            input++;
            if (line[input] == '>') {
                storage[output++] = '>';
                input++;
            }
            storage[output++] = '\0';
            continue;
        }
        char *token_start = storage + output;
        bool in_quotes = false;
        for (;;) {
            char character = line[input];
            if (character == '\0') {
                break;
            }
            if (in_quotes) {
                if (character == '"') {
                    in_quotes = false;
                    input++;
                    continue;
                }
                if (output + 1 >= storage_capacity) {
                    return -1;
                }
                storage[output++] = character;
                input++;
                continue;
            }
            if (character == '"') {
                in_quotes = true;
                input++;
                continue;
            }
            if (character == ' ' || character == '\t' || character == '>') {
                break;
            }
            if (output + 1 >= storage_capacity) {
                return -1;
            }
            storage[output++] = character;
            input++;
        }
        if (output + 1 > storage_capacity) {
            return -1;
        }
        storage[output++] = '\0';
        arguments[count++] = token_start;
    }
    *count_out = count;
    return 0;
}

void wdos_shell_init(
    WdosShell *shell,
    Ext2Volume *volume,
    Ext2Device device,
    uint64_t volume_start_block,
    uint64_t volume_block_count,
    uint64_t memory_size,
    uint64_t mmio_base
) {
    wdos_memset(shell, 0, sizeof(*shell));
    shell->volume = volume;
    shell->device = device;
    shell->volume_start_block = volume_start_block;
    shell->volume_block_count = volume_block_count;
    shell->volume_mounted = false;
    shell->cwd_inode = EXT2_ROOT_INODE;
    wdos_strcpy(shell->cwd_path, "/");
    wdos_output_console(&shell->output);
    shell->memory_size = memory_size;
    shell->mmio_base = mmio_base;
    shell->running = true;
}

int wdos_shell_execute(WdosShell *shell, char *line) {
    wdos_output_console(&shell->output);
    static char token_storage[WDOS_LINE_MAX];
    char *arguments[WDOS_MAX_ARGS + 1];
    int argument_count = 0;
    if (shell_tokenize(line, token_storage, sizeof(token_storage), arguments, WDOS_MAX_ARGS, &argument_count) != 0) {
        wdos_output_puts(&shell->output, "shell: too many arguments\n");
        return 1;
    }
    if (argument_count == 0) {
        return 0;
    }

    const char *redirect_path = NULL;
    bool redirect_append = false;
    for (int index = 1; index < argument_count; index++) {
        if (wdos_streq(arguments[index], ">") || wdos_streq(arguments[index], ">>")) {
            if (index + 1 >= argument_count) {
                wdos_output_puts(&shell->output, "shell: missing output file after redirection\n");
                return 1;
            }
            if (redirect_path != NULL) {
                wdos_output_puts(&shell->output, "shell: multiple output redirections\n");
                return 1;
            }
            redirect_append = wdos_streq(arguments[index], ">>");
            redirect_path = arguments[index + 1];
            for (int shift = index; shift + 2 < argument_count; shift++) {
                arguments[shift] = arguments[shift + 2];
            }
            argument_count -= 2;
            index--;
        }
    }

    if (redirect_path != NULL) {
        if (!wdos_shell_require_volume(shell)) {
            return 1;
        }
        char normalized[WDOS_PATH_MAX];
        if (!wdos_path_normalize(shell->cwd_path, redirect_path, normalized, sizeof(normalized))) {
            wdos_shell_error(shell, arguments[0], redirect_path, EXT2_ERR_NAMETOOLONG);
            return 1;
        }
        Ext2File file;
        uint64_t offset = 0;
        int result = wdos_shell_open_write_path(shell, normalized, redirect_append, &file, &offset);
        if (result != EXT2_OK) {
            wdos_shell_error(shell, arguments[0], redirect_path, result);
            return 1;
        }
        wdos_output_open_file(&shell->output, shell->volume, &file, offset);
    }

    arguments[argument_count] = NULL;
    int status = 1;
    const WdosCommand *command = shell_find_command(arguments[0]);
    if (command == NULL) {
        char message[WDOS_PATH_MAX + 64];
        WdosBuffer buffer;
        wdos_buffer_init(&buffer, message, sizeof(message));
        wdos_buffer_append_str(&buffer, "shell: unknown command '");
        wdos_buffer_append_str(&buffer, arguments[0]);
        wdos_buffer_append_str(&buffer, "' (try 'help')\n");
        wdos_output_write(&shell->output, buffer.data, buffer.length);
        status = 1;
    } else {
        status = command->handler(shell, argument_count, arguments);
    }

    if (redirect_path != NULL) {
        int close_result = wdos_output_close(&shell->output);
        wdos_output_console(&shell->output);
        if (close_result != EXT2_OK) {
            wdos_shell_error(shell, arguments[0], redirect_path, close_result);
            if (status == 0) {
                status = 1;
            }
        }
    }
    if (shell->volume_mounted) {
        int sync_result = ext2_sync(shell->volume);
        if (sync_result != EXT2_OK && status == 0) {
            status = 1;
        }
    }
    shell->last_status = (uint32_t)status;
    return status;
}

void wdos_shell_run(WdosShell *shell) {
    char prompt[WDOS_PATH_MAX + 16];
    while (shell->running) {
        WdosBuffer buffer;
        wdos_buffer_init(&buffer, prompt, sizeof(prompt));
        wdos_buffer_append_str(&buffer, "wdos:");
        wdos_buffer_append_str(&buffer, shell->cwd_path);
        wdos_buffer_append_str(&buffer, "> ");
        int length = wdos_shell_readline(shell, prompt, shell->line, WDOS_LINE_MAX, true);
        if (length == -1) {
            shell->running = false;
            break;
        }
        if (length <= 0) {
            continue;
        }
        wdos_shell_execute(shell, shell->line);
    }
    if (shell->volume_mounted) {
        ext2_sync(shell->volume);
    }
}
