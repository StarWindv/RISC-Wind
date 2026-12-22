ENTRY(_start)
SECTIONS {
  .text 0x10000 : { *(.text) }
  .data 0x300000 : { *(.data) }
  .bss  0x340000 : { *(.bss) }
}
