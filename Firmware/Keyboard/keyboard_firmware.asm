// Keyboard controller firmware.
//
// Runs on the keyboard controller's own Wind MCU. The MCU private MMIO window
// is at 0x10000000:
//   0x00 STATUS  (read):  bit0 = host key event available (controller enabled)
//   0x08 EVENT   (read):  pop packed host key event
//                          bits 0..15  unicode (UTF-16 code unit)
//                          bits 16..23 virtual key code
//                          bits 24..31 modifier flags (shift/ctrl/alt)
//                          bit  32     key up (1 = release)
//   0x10 OUTPUT  (write): push one output byte into the guest FIFO
// Reserved registers: NRA = MCU MMIO base, NR9 = OUTPUT register address,
// NR8 = current packed host event.
@[set_locate(target=0x100)]
@[code]
entry:
    SADD 0x3F00, MR TPR
    SADD 0x3F00, MR BPR

    SSUB NRA, NRA NRA
    SADD 0x10000000, NRA NRA
    SADD 0x10, NRA NR9

    // Clear pending high surrogate state.
    ADDR surrogate_state NR7
    SSUB NR2, NR2 NR2
    STR NR2 NR7

firmware_loop:
    LOAD NRA NR1
    LSFT 63, NR1 NR1
    LRSFT 63, NR1 NR1
    JZ NR1 firmware_loop

    SADD 8, NRA NR1
    LOAD NR1 NR8

    // Ignore key-up events (bit 32).
    COPY NR8 NR2
    LSFT 31, NR2 NR2
    LRSFT 63, NR2 NR2
    JNZ NR2 firmware_loop

    // Unicode code unit = bits 0..15.
    COPY NR8 NR1
    LSFT 48, NR1 NR1
    LRSFT 48, NR1 NR1
    JNZ NR1 handle_unicode

    // No unicode character: translate virtual key code (bits 16..23).
    COPY NR8 NR3
    LSFT 40, NR3 NR3
    LRSFT 56, NR3 NR3
    JMP lookup_key

handle_unicode:
    ADDR surrogate_state NR7
    LOAD NR7 NR6
    JZ NR6 check_new_surrogate

    // A high surrogate is pending; the low surrogate must be 0xDC00..0xDFFF.
    LGR NR1, 0xDBFF NR2
    JZ NR2 pending_unpaired
    LGR 0xE000, NR1 NR2
    JZ NR2 pending_unpaired

    // Combine surrogate pair into a supplementary code point.
    SSUB NR6, 0xD800 NR6
    LSFT 10, NR6 NR6
    SSUB NR1, 0xDC00 NR1
    SADD NR6, NR1 NR1
    SADD 0x10000, NR1 NR1
    SSUB NR2, NR2 NR2
    STR NR2 NR7
    SADD 8, NIP LR
    JMP emit_utf8
    JMP firmware_loop

pending_unpaired:
    COPY NR1 NR4
    SSUB NR2, NR2 NR2
    STR NR2 NR7
    SSUB NR1, NR1 NR1
    SADD 0xFFFD, NR1 NR1
    SADD 8, NIP LR
    JMP emit_utf8
    COPY NR4 NR1
    JMP check_new_surrogate

check_new_surrogate:
    // High surrogate range 0xD800..0xDBFF.
    LGR NR1, 0xD7FF NR2
    JZ NR2 emit_plain
    LGR 0xDC00, NR1 NR2
    JZ NR2 emit_plain
    STR NR1 NR7
    JMP firmware_loop

emit_plain:
    // A lone low surrogate (0xDC00..0xDFFF) is replaced by U+FFFD.
    LGR 0xDC00, NR1 NR2
    JNZ NR2 emit_codepoint
    LGR 0xE000, NR1 NR2
    JZ NR2 emit_codepoint
    SSUB NR1, NR1 NR1
    SADD 0xFFFD, NR1 NR1
emit_codepoint:
    SADD 8, NIP LR
    JMP emit_utf8
    JMP firmware_loop

lookup_key:
    ADDR key_table NR4
lookup_key_loop:
    LOAD NR4 NR5
    JZ NR5 firmware_loop
    SSUB NR5, NR3 NR6
    JZ NR6 lookup_key_found
    SADD NR4, 24 NR4
    JMP lookup_key_loop
lookup_key_found:
    SADD NR4, 8 NR5
    LOAD NR5 NR5
    SADD NR4, 16 NR4
    LOAD NR4 NR6
lookup_key_emit:
    LSFT 56, NR6 NR7
    LRSFT 56, NR7 NR7
    STR NR7 NR9
    LRSFT 8, NR6 NR6
    SSUB NR5, 1 NR5
    JNZ NR5 lookup_key_emit
    JMP firmware_loop

// emit_utf8: NR1 = Unicode code point (0..0x10FFFF).
// Writes UTF-8 bytes to the OUTPUT register. Clobbers NR2, NR3 only.
emit_utf8:
    LGR NR1, 0x7F NR2
    JNZ NR2 emit_utf8_two
    STR NR1 NR9
    JMP LR

emit_utf8_two:
    LGR NR1, 0x7FF NR2
    JNZ NR2 emit_utf8_three
    LRSFT 6, NR1 NR2
    SADD 0xC0, NR2 NR2
    STR NR2 NR9
    COPY NR1 NR3
    LSFT 58, NR3 NR3
    LRSFT 58, NR3 NR3
    SADD 0x80, NR3 NR3
    STR NR3 NR9
    JMP LR

emit_utf8_three:
    LGR NR1, 0xFFFF NR2
    JNZ NR2 emit_utf8_four
    LRSFT 12, NR1 NR2
    SADD 0xE0, NR2 NR2
    STR NR2 NR9
    LRSFT 6, NR1 NR2
    LSFT 58, NR2 NR2
    LRSFT 58, NR2 NR2
    SADD 0x80, NR2 NR2
    STR NR2 NR9
    COPY NR1 NR3
    LSFT 58, NR3 NR3
    LRSFT 58, NR3 NR3
    SADD 0x80, NR3 NR3
    STR NR3 NR9
    JMP LR

emit_utf8_four:
    LRSFT 18, NR1 NR2
    SADD 0xF0, NR2 NR2
    STR NR2 NR9
    LRSFT 12, NR1 NR2
    LSFT 58, NR2 NR2
    LRSFT 58, NR2 NR2
    SADD 0x80, NR2 NR2
    STR NR2 NR9
    LRSFT 6, NR1 NR2
    LSFT 58, NR2 NR2
    LRSFT 58, NR2 NR2
    SADD 0x80, NR2 NR2
    STR NR2 NR9
    COPY NR1 NR3
    LSFT 58, NR3 NR3
    LRSFT 58, NR3 NR3
    SADD 0x80, NR3 NR3
    STR NR3 NR9
    JMP LR

// Key table entries: 3 words each: virtual key, byte count, packed bytes
// (low byte emitted first). Terminated by a zero virtual key.
@[set_locate(target=0x2000)]
@[data(init=true, permission="r")]
key_table:
    @[byte(8)] 0x08, 1, 0x0000000000000008
    @[byte(8)] 0x09, 1, 0x0000000000000009
    @[byte(8)] 0x0D, 1, 0x000000000000000D
    @[byte(8)] 0x1B, 1, 0x000000000000001B
    @[byte(8)] 0x21, 4, 0x000000007E355B1B
    @[byte(8)] 0x22, 4, 0x000000007E365B1B
    @[byte(8)] 0x23, 3, 0x0000000000465B1B
    @[byte(8)] 0x24, 3, 0x0000000000485B1B
    @[byte(8)] 0x25, 3, 0x0000000000445B1B
    @[byte(8)] 0x26, 3, 0x0000000000415B1B
    @[byte(8)] 0x27, 3, 0x0000000000435B1B
    @[byte(8)] 0x28, 3, 0x0000000000425B1B
    @[byte(8)] 0x2D, 4, 0x000000007E325B1B
    @[byte(8)] 0x2E, 4, 0x000000007E335B1B
    @[byte(8)] 0x70, 3, 0x0000000000504F1B
    @[byte(8)] 0x71, 3, 0x0000000000514F1B
    @[byte(8)] 0x72, 3, 0x0000000000524F1B
    @[byte(8)] 0x73, 3, 0x0000000000534F1B
    @[byte(8)] 0x74, 5, 0x0000007E35315B1B
    @[byte(8)] 0x75, 5, 0x0000007E37315B1B
    @[byte(8)] 0x76, 5, 0x0000007E38315B1B
    @[byte(8)] 0x77, 5, 0x0000007E39315B1B
    @[byte(8)] 0x78, 5, 0x0000007E30325B1B
    @[byte(8)] 0x79, 5, 0x0000007E31325B1B
    @[byte(8)] 0x7A, 5, 0x0000007E33325B1B
    @[byte(8)] 0x7B, 5, 0x0000007E34325B1B
    @[byte(8)] 0, 0, 0

@[set_locate(target=0x3000)]
@[data(init=true, permission="rw")]
surrogate_state: @[byte(8)] 0
