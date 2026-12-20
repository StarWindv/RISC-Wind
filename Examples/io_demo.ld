ENTRY(_start)
SECTIONS {
  .text 0x8000 : { *(.text) }
  .data 0xA000 : { *(.data) }
  .bss  0xB000 : { *(.bss) }
}
