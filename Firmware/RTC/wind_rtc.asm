// RISC-Wind RTC guest driver (MMIO registers at mmio_base + 0x5000).
//
// All functions follow the RISC-Wind C ABI; MMIO base is read from the boot
// information block at 0x18 (falling back to 0x10000000 when zero).
// These routines require Supervisor mode.

@[code]

@[export]
wind_rtc_get_dr:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_get_dr_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_get_dr_have_mmio:
    SADD 0x5000, MR MR
    LOAD MR NR1
    JMP LR

@[export]
wind_rtc_now:
    JMP wind_rtc_get_dr

@[export]
wind_rtc_set_lr:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_set_lr_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_set_lr_have_mmio:
    SADD 0x5010, MR MR
    STR NR1 MR
    JMP LR

@[export]
wind_rtc_get_mr:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_get_mr_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_get_mr_have_mmio:
    SADD 0x5008, MR MR
    LOAD MR NR1
    JMP LR

@[export]
wind_rtc_set_mr:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_set_mr_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_set_mr_have_mmio:
    SADD 0x5008, MR MR
    STR NR1 MR
    JMP LR

@[export]
wind_rtc_get_cr:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_get_cr_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_get_cr_have_mmio:
    SADD 0x5018, MR MR
    LOAD MR NR1
    JMP LR

@[export]
wind_rtc_set_enabled:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_set_enabled_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_set_enabled_have_mmio:
    SADD 0x5018, MR MR
    STR NR1 MR
    JMP LR

@[export]
wind_rtc_get_imsc:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_get_imsc_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_get_imsc_have_mmio:
    SADD 0x5020, MR MR
    LOAD MR NR1
    JMP LR

@[export]
wind_rtc_set_imsc:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_set_imsc_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_set_imsc_have_mmio:
    SADD 0x5020, MR MR
    STR NR1 MR
    JMP LR

@[export]
wind_rtc_get_ris:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_get_ris_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_get_ris_have_mmio:
    SADD 0x5028, MR MR
    LOAD MR NR1
    JMP LR

@[export]
wind_rtc_get_mis:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_get_mis_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_get_mis_have_mmio:
    SADD 0x5030, MR MR
    LOAD MR NR1
    JMP LR

@[export]
wind_rtc_clear_ris:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_clear_ris_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_clear_ris_have_mmio:
    SADD 0x5038, MR MR
    SSUB NR1, NR1 NR1
    SADD 1, NR1 NR1
    STR NR1 MR
    JMP LR

// Enable the RTC, clear latched match status and enable INTC RTC line (line 4).
@[export]
wind_rtc_init:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_init_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_init_have_mmio:
    SADD 0x5000, MR NR2
    SSUB NR1, NR1 NR1
    SADD 1, NR1 NR1
    SADD 0x18, NR2 NR3
    STR NR1 NR3
    SADD 0x38, NR2 NR3
    STR NR1 NR3
    SADD 0x3000, MR NR4
    SADD 8, NR4 NR3
    LOAD NR3 NR5
    NANDT NR5, NR5 NR5
    SSUB NR6, NR6 NR6
    SADD 0x10, NR6 NR6
    NANDT NR6, NR6 NR6
    NANDT NR5, NR6 NR5
    STR NR5 NR3
    SADD 0x10, NR4 NR3
    SSUB NR6, NR6 NR6
    SADD 0x10, NR6 NR6
    STR NR6 NR3
    JMP LR

// Program MR, clear RIS and pending INTC line, then unmask the match interrupt.
// NR1 = match second count.
@[export]
wind_rtc_set_alarm:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_set_alarm_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_set_alarm_have_mmio:
    SADD 0x5000, MR NR2
    SADD 0x3000, MR NR4
    SADD 8, NR4 NR3
    LOAD NR3 NR5
    NANDT NR5, NR5 NR5
    SSUB NR6, NR6 NR6
    SADD 0x10, NR6 NR6
    NANDT NR6, NR6 NR6
    NANDT NR5, NR6 NR5
    STR NR5 NR3
    SADD 0x10, NR4 NR3
    SSUB NR6, NR6 NR6
    SADD 0x10, NR6 NR6
    STR NR6 NR3
    SADD 0x38, NR2 NR3
    SSUB NR6, NR6 NR6
    SADD 1, NR6 NR6
    STR NR6 NR3
    SADD 8, NR2 NR3
    STR NR1 NR3
    SADD 0x20, NR2 NR3
    STR NR6 NR3
    JMP LR

@[export]
wind_rtc_disable_alarm:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_disable_alarm_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_disable_alarm_have_mmio:
    SADD 0x5000, MR NR2
    SADD 0x20, NR2 NR3
    SSUB NR1, NR1 NR1
    STR NR1 NR3
    SADD 0x38, NR2 NR3
    SSUB NR4, NR4 NR4
    SADD 1, NR4 NR4
    STR NR4 NR3
    SADD 0x3010, MR NR3
    SSUB NR4, NR4 NR4
    SADD 0x10, NR4 NR4
    STR NR4 NR3
    JMP LR

// Block until the match interrupt fires (TRAP WAIT, IE stays clear), clear the
// latched status, mask the interrupt and return the current DR value.
@[export]
wind_rtc_wait_match:
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR
    JNZ MR wind_rtc_wait_match_have_mmio
    SADD 0x10000000, MR MR
wind_rtc_wait_match_have_mmio:
    SADD 0x3000, MR NR2
    SADD 0x5000, MR NR3
wind_rtc_wait_match_loop:
    LOAD NR2 NR1
    LRSFT 4, NR1 NR4
    LSFT 63, NR4 NR4
    LRSFT 63, NR4 NR4
    JNZ NR4 wind_rtc_wait_match_done
    TRAP WAIT
    JMP wind_rtc_wait_match_loop
wind_rtc_wait_match_done:
    SADD 0x10, NR2 NR4
    SSUB NR1, NR1 NR1
    SADD 0x10, NR1 NR1
    STR NR1 NR4
    SADD 0x38, NR3 NR4
    SSUB NR1, NR1 NR1
    SADD 1, NR1 NR1
    STR NR1 NR4
    SADD 0x20, NR3 NR4
    SSUB NR1, NR1 NR1
    STR NR1 NR4
    LOAD NR3 NR1
    JMP LR
