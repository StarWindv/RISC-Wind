ENTRY(_start)
SECTIONS {
  .text 0x8000 : {
    *(.text)
    *(.text.*)
  }
  .data 0x40000 : {
    *(.rodata)
    *(.rodata.*)
    *(.data)
    *(.data.*)
  }
  .bss 0x60000 : {
    *(.bss)
    *(.bss.*)
  }
}
