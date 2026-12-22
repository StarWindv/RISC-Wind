ENTRY(_start)
SECTIONS {
  .text 0x600000 : { *(.text) }
  .data 0x680000 : { *(.data) }
  .bss  0x700000 : { *(.bss) }
}
