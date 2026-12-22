// Keyboard line input demo: prompts, reads one line (guest-side echo and line
// editing), echoes the stored line back, and loops.
@[set_locate(target=0x8000)]
@[code]
@[include(path="../Firmware/Keyboard/wind_kbd.asm")]
@[include(path="../Lib/wind_io.asm")]

_start:
    SSUB TPR, TPR TPR
    SADD 0x1F000, TPR TPR
    SADD 8, NIP LR
    JMP wind_kbd_init

prompt_loop:
    ADDR prompt_text NR1
    SADD 8, NIP LR
    JMP wind_puts

    ADDR line_buffer NR1
    SSUB NR2, NR2 NR2
    SADD 128, NR2 NR2
    SADD 8, NIP LR
    JMP wind_kbd_readline

    ADDR reply_text NR1
    SADD 8, NIP LR
    JMP wind_puts

    ADDR line_buffer NR1
    SADD 8, NIP LR
    JMP wind_puts

    SSUB NR1, NR1 NR1
    SADD 10, NR1 NR1
    SADD 8, NIP LR
    JMP wind_putc
    JMP prompt_loop

@[set_locate(target=0x9000)]
@[data(init=false, permission="rw")]
line_buffer: @[byte(8)] 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0

@[set_locate(target=0xA000)]
@[data(init=true, permission="r")]
prompt_text: @[chars(zero_end=true)] "> "
reply_text: @[chars(zero_end=true)] "echo: "
