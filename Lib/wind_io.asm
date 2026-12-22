// RISC-Wind small terminal I/O library.
//
// Include this file inside a code section at the address where you want the
// library routines to live, for example:
//     @[set_locate(target=0x1000)]
//     @[code]
//     @[include(path="Lib/wind_io.asm")]
// Avoid placing it at address 0 in images loaded by the BootLoader.
//
// Exported functions follow the RISC-Wind C ABI: argument in NR1, return via
// LR, callee-saved registers NR8/NR9/NRA/BPR and TPR are preserved. All other
// caller-saved registers (including MR) may be clobbered as documented below.
//
// Privilege requirement: these routines write the terminal MMIO window
// directly, which is Supervisor-only. User-mode programs must request output
// through a kernel trap/syscall handler (for example TRAP SOFT) instead of
// calling these routines directly.
//
// Function summary:
//   wind_putc     (NR1 = character)          writes low 8 bits to terminal TX
//   wind_puts     (NR1 = byte pointer)       writes NUL-terminated byte string
//   wind_puthex64 (NR1 = value)              writes 16 uppercase hex digits
//   wind_putdec   (NR1 = unsigned value)     writes unsigned decimal

@[include(path="wind_macros.asm")]

@[code]

// NR1 = character. Clobbers MR. Preserves NR1 and all other registers.
@[export]
wind_putc:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    STR NR1 MR
    JMP LR

// NR1 = pointer to a packed NUL-terminated byte string.
// Clobbers NR1, NR2, NR3, NR4, NR7. Preserves MR, NR5, NR6 and callee-saved.
@[export]
wind_puts:
    SSUB NR7, NR7 NR7
    SADD 0x18, NR7 NR7
    LOAD NR7 NR7
wind_puts_loop:
    LRSFT 3, NR1 NR2          // NR2 = pointer >> 3
    LSFT 3, NR2 NR2           // NR2 = pointer & ~7 (aligned word address)
    LOAD NR2 NR3              // NR3 = 64-bit word containing current byte
    LSFT 61, NR1 NR4          // NR4 = pointer & 7
    LRSFT 61, NR4 NR4
    LSFT 3, NR4 NR4           // bit offset = (pointer & 7) * 8
    LRSFT NR4, NR3 NR3        // move current byte to low bits
    LSFT 56, NR3 NR3          // clear everything above low 8 bits
    LRSFT 56, NR3 NR3
    JZ NR3 wind_puts_done
    STR NR3 NR7               // write character to terminal TX
    SADD NR1, 1 NR1
    JMP wind_puts_loop
wind_puts_done:
    JMP LR

// NR1 = 64-bit value. Writes exactly 16 uppercase hexadecimal digits.
// Clobbers NR2, NR3, NR4, NR5, NR6, NR7. Preserves NR1, MR and callee-saved.
@[export]
wind_puthex64:
    COPY NR1 NR2
    SSUB NR7, NR7 NR7
    SADD 0x18, NR7 NR7
    LOAD NR7 NR7
    SSUB NR3, NR3 NR3
    SADD 16, NR3 NR3
wind_puthex64_loop:
    LRSFT 60, NR2 NR4         // top nibble
    LGR NR4, 9 NR5            // NR5 = (nibble > 9) ? 1 : 0
    LSFT 3, NR5 NR6           // NR6 = flag * 8
    SSUB NR6, NR5 NR5         // NR5 = flag * 8 - flag = flag * 7
    SADD 48, NR4 NR4          // '0' + nibble
    SADD NR5, NR4 NR4         // 'A'..'F' adjustment
    STR NR4 NR7
    LSFT 4, NR2 NR2
    SSUB NR3, 1 NR3
    JNZ NR3 wind_puthex64_loop
    JMP LR

// NR1 = unsigned 64-bit value. Writes its decimal representation.
// Clobbers NR1..NR7 and MR. Preserves NR8/NR9/NRA/BPR, TPR and LR.
// Uses a temporary 160-byte stack buffer for up to 20 decimal digits.
@[export]
wind_putdec:
    SSUB TPR, 160 TPR
    COPY TPR NR7              // digit write pointer
    SSUB NR6, NR6 NR6         // digit count = 0
    SSUB NR2, NR2 NR2
    SADD 10, NR2 NR2          // divisor = 10
wind_putdec_div:
    @[udivmod(NR1, NR2, NR3, NR4, MR, NR5)]
    STR NR4 NR7               // store remainder digit
    SADD NR7, 8 NR7
    SADD NR6, 1 NR6
    COPY NR3 NR1              // next value = quotient
    JNZ NR1 wind_putdec_div

    SSUB NR2, NR2 NR2
    SADD 0x18, NR2 NR2        // boot info: mmio_base
    LOAD NR2 NR2              // terminal TX address (offset 0)
wind_putdec_out:
    SSUB NR7, 8 NR7
    LOAD NR7 NR3              // load digit from buffer
    SADD 48, NR3 NR3
    STR NR3 NR2
    SSUB NR6, 1 NR6
    JNZ NR6 wind_putdec_out

    SADD TPR, 160 TPR
    JMP LR
