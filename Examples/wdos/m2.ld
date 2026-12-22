ENTRY(_start)
SECTIONS {
  .text 0x600000 : { *(.text) }
  .data 0x900000 : { *(.data) }
  .bss  0x980000 : { *(.bss) }
}
