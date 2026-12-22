// BootLoader: initialize stack/clock/terminal, read a segment-table image from
// SSD logical blocks starting at block 0, load occupied segments, and jump to entry_address.
//
// Stage logs: each stage prints "[BootLoader] Start <Stage>\n" before it begins,
// except the clock-init stage. At the end it prints "[BootLoader] Boot Complete\n"
// and "[BootLoader] Loading Disk Program\n" before jumping to the entry point.
@[set_locate(target=0x200)]
@[code]
start:
    // [BootLoader] Start Stack Init
    ADDR msg_stack_init NR1
    SADD 8, NIP LR
    JMP putstr

    SADD 0x2000, MR TPR
    SADD 0x2000, MR BPR

    // clock frequency = 1000000 Hz, enable (no stage log)
    // boot info at 0x0000: mmio_base at offset 0x18
    SADD 0x18, MR NR1
    LOAD NR1 NR1
    SADD 0x1000, NR1 NR1
    SADD 1000000, MR NR2
    STR NR2 NR1
    SADD NR1, 8 NR1
    SADD 1, MR NR2
    STR NR2 NR1

    // [BootLoader] Start Terminal Init
    ADDR msg_terminal_init NR1
    SADD 8, NIP LR
    JMP putstr

    // [BootLoader] Start Read Header
    ADDR msg_read_header NR1
    SADD 8, NIP LR
    JMP putstr

    // read block 0 of next-stage image into header buffer 0x4000
    COPY MR NR1
    SADD 0x4000, MR NR2
    SADD 0x6000, MR NR3
    STRAI 0, 0 NR3
    TRAP DISK, READ_D, NR1, NR2 NR3
wait_block0:
    LOAD NR3 NR4
    JZ NR4 wait_block0

    // [BootLoader] Start Parse Segment Table
    ADDR msg_parse_table NR1
    SADD 8, NIP LR
    JMP putstr

    // segment_count = high 32 bits at 0x4008 -> slot 0x7000
    SADD 0x4008, MR NR7
    LOAD NR7 NR4
    LRSFT 32, NR4 NR4
    SADD 0x7000, MR NR7
    STR NR4 NR7

    // entry_address at 0x4010 -> slot 0x7010
    SADD 0x4010, MR NR7
    LOAD NR7 NR4
    SADD 0x7010, MR NR7
    STR NR4 NR7

    // table pointer 0x4020 -> slot 0x7008
    SADD 0x4020, MR NR4
    SADD 0x7008, MR NR7
    STR NR4 NR7

    // [BootLoader] Start Load Segments
    ADDR msg_load_segments NR1
    SADD 8, NIP LR
    JMP putstr

segment_loop:
    SADD 0x7000, MR NR7
    LOAD NR7 NR4
    JZ NR4 boot_entry

    SADD 0x7008, MR NR7
    LOAD NR7 NR5

    // start_address [NR5] -> slot 0x7018
    COPY NR5 NR7
    LOAD NR7 NR4
    SADD 0x7018, MR NR7
    STR NR4 NR7

    // length [NR5+8] -> slot 0x7020
    SADD NR5, 8 NR7
    LOAD NR7 NR4
    SADD 0x7020, MR NR7
    STR NR4 NR7

    // file_offset [NR5+16] -> slot 0x7028
    SADD NR5, 16 NR7
    LOAD NR7 NR4
    SADD 0x7028, MR NR7
    STR NR4 NR7

    // flags [NR5+24] -> slot 0x7030
    SADD NR5, 24 NR7
    LOAD NR7 NR4
    SADD 0x7030, MR NR7
    STR NR4 NR7

    // advance table pointer
    SADD 0x7008, MR NR7
    LOAD NR7 NR5
    SADD NR5, 32 NR5
    STR NR5 NR7

    // decrement segment count
    SADD 0x7000, MR NR7
    LOAD NR7 NR4
    SSUB NR4, 1 NR4
    STR NR4 NR7

    // occupy-file bit4 -> copy; BSS bit3 -> protect zero segment; else skip
    SADD 0x7030, MR NR7
    LOAD NR7 NR4
    COPY NR4 NR5
    LSFT 59, NR5 NR5
    LRSFT 63, NR5 NR5
    JNZ NR5 copy_segment
    COPY NR4 NR5
    LSFT 60, NR5 NR5
    LRSFT 63, NR5 NR5
    JNZ NR5 register_segment
    JMP segment_loop

copy_segment:
    // aligned length: ((length + 7) >> 3) << 3 -> slot 0x7060
    SADD 0x7020, MR NR7
    LOAD NR7 NR4
    SADD NR4, 7 NR4
    LRSFT 3, NR4 NR4
    JZ NR4 segment_loop
    LSFT 3, NR4 NR4
    SADD 0x7060, MR NR7
    STR NR4 NR7

    // current file offset -> slot 0x7068
    SADD 0x7028, MR NR7
    LOAD NR7 NR4
    SADD 0x7068, MR NR7
    STR NR4 NR7

    // current destination address -> slot 0x7070
    SADD 0x7018, MR NR7
    LOAD NR7 NR4
    SADD 0x7070, MR NR7
    STR NR4 NR7

block_loop:
    // NR8 = current file offset, NR1 = block index, NR7 = offset in block
    SADD 0x7068, MR NR7
    LOAD NR7 NR8
    COPY NR8 NR1
    LRSFT 12, NR1 NR1
    COPY NR8 NR7
    LSFT 52, NR7 NR7
    LRSFT 52, NR7 NR7

    JZ NR1 source_header_block
    SADD 0x5000, MR NR2
    SADD 0x6000, MR NR3
    STRAI 0, 0 NR3
    TRAP DISK, READ_D, NR1, NR2 NR3
wait_data_block:
    LOAD NR3 NR4
    JZ NR4 wait_data_block
    SADD 0x5000, MR NR5
    JMP source_ready

source_header_block:
    SADD 0x4000, MR NR5
source_ready:
    SADD NR5, NR7 NR5
    SADD 4096, MR NR8
    SSUB NR8, NR7 NR8

    // remaining bytes -> NR4
    SADD 0x7060, MR NR7
    LOAD NR7 NR4

    // chunk = min(remaining, bytes_to_block_end) -> LR
    LGR NR4, NR8 LR
    JZ LR chunk_is_remaining
    COPY NR8 LR
    JMP chunk_ready
chunk_is_remaining:
    COPY NR4 LR
chunk_ready:
    LRSFT 3, LR NR9

    // destination pointer -> NR6
    SADD 0x7070, MR NR7
    LOAD NR7 NR6
copy_words:
    LOAD NR5 NRA
    STR NRA NR6
    SADD NR5, 8 NR5
    SADD NR6, 8 NR6
    SSUB NR9, 1 NR9
    JNZ NR9 copy_words

    // remaining -= chunk
    SSUB NR4, LR NR4
    SADD 0x7060, MR NR7
    STR NR4 NR7

    // current file offset += chunk
    SADD 0x7068, MR NR7
    LOAD NR7 NR8
    SADD NR8, LR NR8
    STR NR8 NR7

    // current destination += chunk
    SADD 0x7070, MR NR7
    LOAD NR7 NR8
    SADD NR8, LR NR8
    STR NR8 NR7

    JNZ NR4 block_loop
    JMP register_segment

register_segment:
    // MMU IO at mmio_base + 0x2000: START, LENGTH, PERMISSIONS, COMMAND ADD
    SADD 0x18, MR NRA
    LOAD NRA NRA
    SADD 0x2000, NRA NRA
    SADD 0x7018, MR NR7
    LOAD NR7 NR4
    COPY NRA NR7
    STR NR4 NR7
    SADD 0x7020, MR NR7
    LOAD NR7 NR4
    SADD NRA, 8 NR7
    STR NR4 NR7
    SADD 0x7030, MR NR7
    LOAD NR7 NR4
    COPY NR4 NR5
    LSFT 61, NR5 NR5
    LRSFT 61, NR5 NR5
    // image USER flag bit5 -> MMU permission bit3
    COPY NR4 NR6
    LSFT 58, NR6 NR6
    LRSFT 63, NR6 NR6
    LSFT 3, NR6 NR6
    SADD NR5, NR6 NR5
    SADD NRA, 0x10 NR7
    STR NR5 NR7
    SADD 1, MR NR4
    SADD NRA, 0x18 NR7
    STR NR4 NR7
    JMP segment_loop

boot_entry:
    // [BootLoader] Boot Complete
    ADDR msg_boot_complete NR1
    SADD 8, NIP LR
    JMP putstr

    // [BootLoader] Loading Disk Program
    ADDR msg_loading_disk NR1
    SADD 8, NIP LR
    JMP putstr

    // Do not leak putstr's link address into the next stage's LR.
    SSUB LR, LR LR
    SADD 0x7010, MR NR7
    LOAD NR7 NR1
    JMP NR1

// putstr: NR1 = compact byte string address (zero-terminated)
// clobbers NR1, NR2, NR3, NR4; preserves LR and other registers
putstr:
    SADD 0x18, MR NR3
    LOAD NR3 NR3
putstr_loop:
    LRSFT 3, NR1 NR2
    LSFT 3, NR2 NR2
    LOAD NR2 NR4
    LSFT 61, NR1 NR2
    LRSFT 61, NR2 NR2
    LSFT 3, NR2 NR2
    LRSFT NR2, NR4 NR4
    LSFT 56, NR4 NR4
    LRSFT 56, NR4 NR4
    JZ NR4 putstr_done
    STR NR4 NR3
    SADD 1, NR1 NR1
    JMP putstr_loop
putstr_done:
    JMP LR

@[set_locate(target=0x1000)]
@[data(init=true, permission="r")]
msg_stack_init:    @[chars(zero_end=true)] "[BootLoader] Start Stack Init\n"
msg_terminal_init: @[chars(zero_end=true)] "[BootLoader] Start Terminal Init\n"
msg_read_header:   @[chars(zero_end=true)] "[BootLoader] Start Read Header\n"
msg_parse_table:   @[chars(zero_end=true)] "[BootLoader] Start Parse Segment Table\n"
msg_load_segments: @[chars(zero_end=true)] "[BootLoader] Start Load Segments\n"
msg_boot_complete: @[chars(zero_end=true)] "[BootLoader] Boot Complete\n"
msg_loading_disk:  @[chars(zero_end=true)] "[BootLoader] Loading Disk Program\n"
