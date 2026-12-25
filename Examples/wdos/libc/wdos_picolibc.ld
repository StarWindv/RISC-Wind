// Linker script for Wind C ABI programs linked against picolibc and run by wdos.
// Mirrors picolibc's scripts/wind.ld symbol expectations, placed in the wdos
// program area (see Examples/wdos/wdos.md). The default addresses leave a
// 10 MiB .text region and a 2 MiB .data/.rodata region for large programs.
ENTRY(_start)
SECTIONS {
    .text 0x600000 : {
        *(.text)
        *(.text.*)
        *(.init)
        *(.fini)
    }
    .init_array : {
        *(.preinit_array)
        *(.init_array)
        *(.init_array.*)
        *(.ctors)
    }
    .fini_array : {
        *(.fini_array)
        *(.fini_array.*)
        *(.fini_array_onexit)
        *(.dtors)
    }
    .data 0x1000000 : {
        *(.rodata)
        *(.rodata.*)
        *(.data)
        *(.data.*)
    }
    .bss 0x1200000 : {
        *(.bss)
        *(.bss.*)
        *(.sbss)
        *(.sbss.*)
    }
    __preinit_array_start = ADDR(.init_array);
    __preinit_array_end = ADDR(.init_array);
    __bothinit_array_start = ADDR(.init_array);
    __init_array_start = ADDR(.init_array);
    __init_array_end = ADDR(.init_array) + SIZEOF(.init_array);
    __bothinit_array_end = ADDR(.init_array) + SIZEOF(.init_array);
    __fini_array_start = ADDR(.fini_array);
    __fini_array_end = ADDR(.fini_array) + SIZEOF(.fini_array);
    __data_start = ADDR(.data);
    __data_end = ADDR(.data) + SIZEOF(.data);
    __data_size = SIZEOF(.data);
    __data_source = ADDR(.data);
    __data_source_end = ADDR(.data) + SIZEOF(.data);
    __data_source_size = SIZEOF(.data);
    __edata = ADDR(.data) + SIZEOF(.data);
    _edata = ADDR(.data) + SIZEOF(.data);
    edata = ADDR(.data) + SIZEOF(.data);
    __bss_start = ADDR(.bss);
    __bss_end = ADDR(.bss) + SIZEOF(.bss);
    __bss_size = SIZEOF(.bss);
    _end = ADDR(.bss) + SIZEOF(.bss);
    end = ADDR(.bss) + SIZEOF(.bss);
    __heap_start = ADDR(.bss) + SIZEOF(.bss);
    __heap_end = 0x3F00000;
    __heap_size = 0x3F00000 - ADDR(.bss) - SIZEOF(.bss);
    __stack_top = 0x4000000;
}
