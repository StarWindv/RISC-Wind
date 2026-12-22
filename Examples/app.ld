ENTRY(_start)
SECTIONS {
  .text 0x8000 : { *(.text) }
  .data 0xC000 : { *(.data) }
  .bss  0xE000 : { *(.bss) }
}
