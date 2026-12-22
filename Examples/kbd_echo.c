extern void wind_kbd_init(void);
extern long wind_kbd_readline(char *buffer, unsigned long capacity);
extern void wind_puts(const char *text);
extern void wind_putc(int c);

static char line_buffer[128];

static int is_exit_command(const char *line) {
    const char *command = "exit";
    unsigned long index = 0;
    while (command[index] != 0) {
        if (line[index] != command[index]) {
            return 0;
        }
        index++;
    }
    return line[index] == 0;
}

long entry(void) {
    wind_kbd_init();
    for (;;) {
        wind_puts("> ");
        wind_kbd_readline(line_buffer, sizeof(line_buffer));
        if (is_exit_command(line_buffer)) {
            wind_puts("bye\n");
            return 0;
        }
        wind_puts("echo: ");
        wind_puts(line_buffer);
        wind_putc('\n');
    }
    return 0;
}
