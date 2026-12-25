ENTRY(_start)
SECTIONS {
  .text 0x600000 : { *(.text) }
  .data 0x1000000 : { *(.data) }
  .bss  0x1200000 : { *(.bss) }
}
