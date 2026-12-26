ENTRY(_start)
SECTIONS {
  .text 0x8000 : {
    *(.text)
    *(.text.*)
  }
  .data 0x80000 : {
    *(.rodata)
    *(.rodata.*)
    *(.data)
    *(.data.*)
  }
  .bss 0x90000 : {
    *(.bss)
    *(.bss.*)
  }
}
