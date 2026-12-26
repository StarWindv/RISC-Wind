# `Lib/wind_io.asm` 汇编 I/O 库

`Lib/wind_io.asm` 提供四个基于终端 MMIO 的叶子函数, 遵循 RISC-Wind C ABI:
参数放在 `NR1`, 通过 `LR` 返回, 保留 `NR8`/`NR9`/`NRA`/`BPR`, 不破坏调用者的 `TPR`
(`wind_putdec` 临时使用栈后会恢复). 内部已包含 `wind_macros.asm`, 无需重复引入.

这些函数直接写终端 MMIO, 只能在 **Supervisor 态** 使用; User 态直接调用会因访问 MMIO 触发 MMIO 异常 (向量 3).
内核可在系统调用处理路径中复用它们为用户程序输出. 终端寄存器见 [终端](../devices/terminal.md).

## 引入方式

把库放在可执行代码段中 (不要在 BootLoader 镜像的地址 0 处放置):

```asm
@[set_locate(target=0x8000)]
@[code]
@[include(path="../Lib/wind_io.asm")]

_start:
    SSUB TPR, TPR TPR
    SADD 0x1F000, TPR TPR

    ADDR msg NR1
    SADD 8, NIP LR
    JMP wind_puts

    SSUB NR1, NR1 NR1
    SADD 10, NR1 NR1
    SADD 8, NIP LR
    JMP wind_putc

    HALT

@[set_locate(target=0x9000)]
@[data(init=true, permission="r")]
msg: @[chars(zero_end=true)] "Hello, Wind!"
```

`include` 路径相对于当前源文件; 输出为 `Hello, Wind!`.

## API

| 函数            | 输入                     | 行为                                                | 被改写寄存器                             | 保留                                               |
|-----------------|--------------------------|-----------------------------------------------------|------------------------------------------|----------------------------------------------------|
| `wind_putc`     | `NR1` 低 8-bit           | 输出一个字符到终端 `TX`                             | `MR`                                     | 其余寄存器、`LR`、`TPR`                            |
| `wind_puts`     | `NR1` = 字节串地址       | 输出以 `\0` 结尾的紧凑字节串, 支持非 8 字节对齐地址 | `NR1`、`NR2`、`NR3`、`NR4`、`NR7`        | `MR`、`NR5`、`NR6`、`NR8/NR9/NRA/BPR`、`LR`、`TPR` |
| `wind_puthex64` | `NR1` = 64-bit 值        | 输出恰好 16 个大写十六进制数字, 无 `0x` 前缀        | `NR2`、`NR3`、`NR4`、`NR5`、`NR6`、`NR7` | `NR1`、`MR`、`NR8/NR9/NRA/BPR`、`LR`、`TPR`        |
| `wind_putdec`   | `NR1` = 无符号 64-bit 值 | 输出无符号十进制整数, 支持 `0` 到 `2^64-1`          | `NR1`..`NR7`、`MR`                       | `NR8/NR9/NRA/BPR`、`LR`、`TPR`                     |

注意:

- `wind_putdec` 使用 160 字节栈空间保存最多 20 个十进制数字, 调用前必须先初始化 `TPR`.
- `wind_puts` 通过读取包含当前字节的 8 字节对齐字来提取字节, 指针应指向可读普通内存; 遇到 `\0` 停止.
- 写字符直接写终端 `TX`; 当前 `STATUS` bit0 恒为 1, 函数内不轮询状态.
- 四个函数都按 C ABI 导出符号 (`@[export]`), 可从 WindAssembly 直接 `JMP` 调用,
  也可在 C 代码中声明为 `extern` 后链接.
- 字节/半字读取的通用方法见 [内存与 MMU](../architecture/memory.md#子字访问).

## 在 C 语言中使用

```c
// Examples/io_demo.c
extern void wind_putc(int c);
extern void wind_puts(const char *text);
extern void wind_puthex64(unsigned long value);
extern void wind_putdec(unsigned long value);

long entry(void) {
    wind_puts("C -> wind_io\n");
    wind_putc('A');
    wind_putc('\n');
    wind_puthex64(0x123456789ABCDEF0UL);
    wind_putc('\n');
    wind_putdec(42UL);
    wind_putc('\n');
    wind_putdec(18446744073709551615UL);
    wind_putc('\n');
    return 0;
}
```

编译与链接:

```powershell
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples/io_demo.c -o .temp/io_demo.ll
Compiler/llvm/build/windllc-llvm.exe .temp/io_demo.ll -o .temp/io_demo.s --start entry
build/windasm.exe -c .temp/io_demo.s -o .temp/io_demo.rwo
build/windasm.exe -c Lib/wind_io.asm -o .temp/wind_io.rwo
build/windld.exe -T Examples/app.ld -o .temp/io_demo.img -e _start .temp/io_demo.rwo .temp/wind_io.rwo
```

`Examples/app.ld`:

```ld
ENTRY(_start)
SECTIONS {
  .text 0x8000 : { *(.text) }
  .data 0xA000 : { *(.data) }
  .bss  0xB000 : { *(.bss) }
}
```

要点:

- C 字符串字面量存放在 `.data` 段, 以字节数组形式存放, `wind_puts` 可直接处理.
- `--start entry` 生成的 `_start` 先把 `TPR` 设为默认栈顶 `0x1F000`; 不经过 `--start` 时需自行初始化 `TPR`.
- `wind_io.asm` 不依赖 C 运行库, 可作为可重定位目标与 C 代码链接.
- C 调用汇编库时使用 `windasm -c` + `windld`, 而不是单文件汇编 `.s`, 避免从地址 0 布局与 BootLoader 冲突.

## 测试

`Lib/io_test.c` 组装包含 `Lib/wind_io.asm` 的程序并在模拟器终端设备上验证:

- 单字符 `wind_putc`;
- 非对齐字节串 `wind_puts`;
- 64-bit 十六进制 `wind_puthex64`;
- 十进制 `wind_putdec` (含 `0`、`42`、`1234567890`、`18446744073709551615`);
- `TPR` 恢复和被调用者保存寄存器保护.

```powershell
ctest --test-dir build -R io_test --output-on-failure
```
