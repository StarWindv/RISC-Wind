// RISC-Wind keyboard controller guest driver library.
//
// Include this file inside a Supervisor code section:
//     @[set_locate(target=0x8000)]
//     @[code]
//     @[include(path="Firmware/Keyboard/wind_kbd.asm")]
//
// All functions follow the RISC-Wind C ABI: arguments in NR1/NR2, result in
// NR1, return via LR, callee-saved NR8/NR9/NRA/BPR and TPR are preserved.
// MMIO access is Supervisor-only; User-mode programs must request keyboard
// input through a kernel trap/syscall instead.
//
// Function summary:
//   wind_kbd_init     ()                       enable controller, IRQ line and flush FIFO
//   wind_kbd_poll     ()                       non-blocking read: next byte or -1
//   wind_kbd_getc     ()                       blocking read: wait for and return next byte
//   wind_kbd_readline (NR1 = buffer, NR2 = capacity)
//                     read one line with guest-side echo and line editing;
//                     returns length (excluding NUL), buffer NUL-terminated when capacity > 0

@[code]

// NR1 = byte. Clobbers MR only. Preserves NR1.
wind_kbd_put_byte:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    STR NR1 MR
    JMP LR

// NR1 = byte pointer, NR2 = byte value. Stores one byte into memory.
// Clobbers NR2..NR6. Preserves NR1, NR7, NR8/NR9/NRA/BPR, MR and LR.
wind_kbd_store_byte:
    COPY NR1 NR3
    LRSFT 3, NR3 NR3
    LSFT 3, NR3 NR3
    LOAD NR3 NR4
    COPY NR1 NR5
    LSFT 61, NR5 NR5
    LRSFT 61, NR5 NR5
    LSFT 3, NR5 NR5
    SSUB NR6, NR6 NR6
    SADD 0xFF, NR6 NR6
    LSFT NR5, NR6 NR6
    NANDT NR6, NR6 NR6
    NANDT NR4, NR6 NR4
    NANDT NR4, NR4 NR4
    LSFT NR5, NR2 NR2
    NANDT NR4, NR4 NR4
    NANDT NR2, NR2 NR2
    NANDT NR4, NR2 NR4
    STR NR4 NR3
    JMP LR

@[export]
wind_kbd_init:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    SADD 0x4000, MR NR1
    SADD 0x10, NR1 NR1
    SSUB NR2, NR2 NR2
    SADD 7, NR2 NR2
    STR NR2 NR1

    SADD 0x3000, MR NR1
    SADD 8, NR1 NR1
    LOAD NR1 NR2
    NANDT NR2, NR2 NR2
    SSUB NR3, NR3 NR3
    SADD 8, NR3 NR3
    NANDT NR3, NR3 NR3
    NANDT NR2, NR3 NR2
    STR NR2 NR1
    SADD 0x3010, MR NR1
    SSUB NR2, NR2 NR2
    SADD 8, NR2 NR2
    STR NR2 NR1
    JMP LR

@[export]
wind_kbd_poll:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    SADD 0x4000, MR MR
    SADD 8, MR NR2
    LOAD NR2 NR1
    LSFT 63, NR1 NR1
    LRSFT 63, NR1 NR1
    JZ NR1 wind_kbd_poll_empty
    LOAD MR NR1
    SSUB MR, 0xFF0 NR2
    SSUB MR, MR MR
    SADD 8, MR MR
    STR MR NR2
    JMP LR
wind_kbd_poll_empty:
    SSUB NR1, NR1 NR1
    SSUB NR1, 1 NR1
    JMP LR

@[export]
wind_kbd_getc:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    SADD 0x4000, MR MR
wind_kbd_getc_wait:
    SADD 8, MR NR2
    LOAD NR2 NR1
    LSFT 63, NR1 NR1
    LRSFT 63, NR1 NR1
    JNZ NR1 wind_kbd_getc_ready
    TRAP WAIT
    JMP wind_kbd_getc_wait
wind_kbd_getc_ready:
    LOAD MR NR1
    SSUB MR, 0xFF0 NR2
    SSUB MR, MR MR
    SADD 8, MR MR
    STR MR NR2
    JMP LR

@[export]
wind_kbd_readline:
    SSUB TPR, 48 TPR
    STR LR TPR
    SADD 8, TPR MR
    STR NR8 MR
    SADD 16, TPR MR
    STR NR9 MR
    SADD 24, TPR MR
    STR NRA MR
    SADD 32, TPR MR
    STR NR2 MR

    COPY NR1 NR8
    COPY NR2 NR9
    JZ NR2 wind_kbd_readline_zero_capacity
    SSUB NR2, 1 NR9
    JMP wind_kbd_readline_setup_done
wind_kbd_readline_zero_capacity:
    SSUB NR9, NR9 NR9
wind_kbd_readline_setup_done:
    SSUB NRA, NRA NRA

wind_kbd_readline_loop:
    SADD 8, NIP LR
    JMP wind_kbd_getc
    SSUB 0x0D, NR1 NR2
    JZ NR2 wind_kbd_readline_line_end
    SSUB 0x0A, NR1 NR2
    JZ NR2 wind_kbd_readline_line_end
    SSUB 0x08, NR1 NR2
    JZ NR2 wind_kbd_readline_backspace
    SSUB 0x7F, NR1 NR2
    JZ NR2 wind_kbd_readline_backspace
    LGR 0x20, NR1 NR2
    JNZ NR2 wind_kbd_readline_loop
    LGR NR9, NRA NR2
    JZ NR2 wind_kbd_readline_loop
    COPY NR1 NR7
    SADD NR8, NRA NR1
    COPY NR7 NR2
    SADD 8, NIP LR
    JMP wind_kbd_store_byte
    SADD NRA, 1 NRA
    COPY NR7 NR1
    SADD 8, NIP LR
    JMP wind_kbd_put_byte
    JMP wind_kbd_readline_loop

wind_kbd_readline_backspace:
    JZ NRA wind_kbd_readline_loop
    SSUB NRA, 1 NRA
    SSUB NR1, NR1 NR1
    SADD 0x08, NR1 NR1
    SADD 8, NIP LR
    JMP wind_kbd_put_byte
    SSUB NR1, NR1 NR1
    SADD 0x20, NR1 NR1
    SADD 8, NIP LR
    JMP wind_kbd_put_byte
    SSUB NR1, NR1 NR1
    SADD 0x08, NR1 NR1
    SADD 8, NIP LR
    JMP wind_kbd_put_byte
    JMP wind_kbd_readline_loop

wind_kbd_readline_line_end:
    SSUB NR1, NR1 NR1
    SADD 0x0D, NR1 NR1
    SADD 8, NIP LR
    JMP wind_kbd_put_byte
    SSUB NR1, NR1 NR1
    SADD 0x0A, NR1 NR1
    SADD 8, NIP LR
    JMP wind_kbd_put_byte
    SADD 32, TPR MR
    LOAD MR NR1
    JZ NR1 wind_kbd_readline_finish
    SADD NR8, NRA NR1
    SSUB NR2, NR2 NR2
    SADD 8, NIP LR
    JMP wind_kbd_store_byte
wind_kbd_readline_finish:
    COPY NRA NR1
    SADD 24, TPR MR
    LOAD MR NRA
    SADD 16, TPR MR
    LOAD MR NR9
    SADD 8, TPR MR
    LOAD MR NR8
    LOAD TPR LR
    SADD TPR, 48 TPR
    JMP LR
