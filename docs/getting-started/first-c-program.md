# 第一个 C 程序

C 语言通过两条命令编译到 WindAssembly: `clang -O2 -S -emit-llvm` 完成 LLVM IR 优化,
`windllc-llvm` 负责指令选择、寄存器分配和 WindAssembly 输出.

```c
// Examples/fib30.c
long fib(long n) {
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

long entry(void) {
    return fib(30);
}
```

```powershell
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples/fib30.c -o .temp/fib30.ll

Compiler/llvm/build/windllc-llvm.exe .temp/fib30.ll `
  -o .temp/fib30.s --start entry

build/windasm.exe .temp/fib30.s -o .temp/fib30.img -e _start
```

`--start entry` 生成 `_start` 包装: 设置栈顶 (默认 `0x1F000`, `--stack-top` 可改), 调用 `entry`, 返回后执行 `HALT`.
如果已有 `.ll`, 可先用 `opt -O2` 再交给 `windllc-llvm`.

## 调用汇编 I/O 库与多文件链接

C 代码可声明并调用遵循 C ABI 的汇编库函数, 例如 [`Lib/wind_io.asm`](../../Lib/wind_io.asm):
完整示例与寄存器/栈约定见 [wind_io 库](../programming/wind-io.md) 与 [C ABI](../toolchain/c-abi.md).

多文件构建流程 (以 `Examples/io_demo.c` 为例):

```powershell
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples/io_demo.c -o .temp/io_demo.ll
Compiler/llvm/build/windllc-llvm.exe .temp/io_demo.ll -o .temp/io_demo.s --start entry
build/windasm.exe -c .temp/io_demo.s -o .temp/io_demo.rwo
build/windasm.exe -c Lib/wind_io.asm -o .temp/wind_io.rwo
build/windld.exe -T Examples/app.ld -o .temp/io_demo.img -e _start .temp/io_demo.rwo .temp/wind_io.rwo
```

`windllc-llvm` 生成可重定位风格的 WindAssembly, 没有 `@[set_locate]`; 需要经过 `windasm -c` + `windld` 指定段地址,
不能与 BootLoader 的代码区冲突. linker script 示例:

```ld
ENTRY(_start)
SECTIONS {
  .text 0x8000 : { *(.text) }
  .data 0xA000 : { *(.data) }
  .bss  0xB000 : { *(.bss) }
}
```

可重定位模式下不能用 `@[set_locate]`; 跨模块符号与入口符号要用 `@[export]` 导出.
`@[code(name="...")]` / `@[data(..., name="...")]` 可自定义输入节名供脚本匹配.

## 其他编译器后端

仓库还维护 QBE 的 Wind 后端 (`.repos/QBE/QBE/wind/`) 与 CProc 的 Wind 目标 (`.repos/QBE/CProc/`).
wdos 的 `build.py` 会把 CProc 与 QBE 编译为镜像内的 `/cproc.img` 与 `/qbe.img`, 配合 picolibc 头文件与
`/windasm.img`、`/windld.img` 在 wdos 内直接完成 C → QBE IR → WindAssembly → `.rwo` → picolibc  executable
流程, 详见 [wdos 工具链](../wdos/toolchain.md).

## 下一步

- [C ABI 与调用约定](../toolchain/c-abi.md)
- [LLVM 18 后端](../toolchain/llvm-backend.md)
- [在完整模拟器上运行程序](first-program.md)
