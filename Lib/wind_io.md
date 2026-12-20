# RISC-Wind I/O 与汇编 I/O 库

本文档说明如何从 WindAssembly 程序向外部终端输出、如何读写 CPU 内存和 MMIO 设备，
以及如何使用随附的小型汇编库 [`wind_io.asm`](wind_io.asm)。

更底层的设备寄存器定义见 [`../arch-guide.md`](../arch-guide.md) 2.7 节。

## 1. 外部终端输出（MMIO）

终端设备映射在 MMIO 窗口：

| 寄存器 | 地址 | 访问 | 说明 |
|---|---|---|---|
| `TX` | `0x10000000` | 写 | 写入 64-bit 值，低 8-bit 作为一个字符输出到宿主机标准输出 |
| `STATUS` | `0x10000008` | 读 | 当前实现中 bit0 恒为 1，表示可发送 |

终端是 **只写输出设备**：没有接收寄存器，读 `TX` 会得到设备错误。CPU 对 MMIO 只支持 64-bit
对齐访存，因此必须用 `STR`/`STRAI` 进行 64-bit 写入。

不依赖 `MR` 初值的最简写法：

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB NR1, NR1 NR1         // NR1 = 0
    SADD 0x10000000, NR1 NR1  // NR1 = 终端 TX 地址
    STRAI 3, 72 NR1           // 写入 64-bit 值 72（'H'），终端取低 8-bit
    HALT
```

说明：

- `STRAI immlen, imm addr` 中的 `immlen` 是立即数位宽指数；`immlen=3` 表示 8-bit 立即数 `72`。
- 也可以把字符放在寄存器中再用 `STR reg addr` 输出；终端忽略高位，只取低 8-bit。
- `MR` 复位为 0，但它是普通寄存器，BootLoader 或函数调用后不要假设它仍为 0；
  需要构造地址时先清零一个临时寄存器再 `SADD`。
- 如果要显式检查设备就绪，可以读取 `0x10000008` 并检查 bit0：

```asm
    SSUB NR2, NR2 NR2
    SADD 0x10000008, NR2 NR2
    LOAD NR2 NR3              // NR3 = STATUS
    // 测试 NR3 的 bit0
```

## 2. 读写 CPU 内存

CPU 内存为小端序、64-bit 字对齐访问。核心访存指令：

| 指令 | 语义 |
|---|---|
| `LOAD addr rd` | `rd = mem64[addr]`，`addr` 可以是寄存器或地址表达式/变量 |
| `STR src addr` | `mem64[addr] = src` |
| `STRAI immlen, imm addr` | `mem64[addr] = imm` |
| `ALOAD ptraddr rd` | `ptr = mem64[ptraddr]; rd = mem64[ptr]`，双重解引用 |
| `STRA src addr` | `mem64[addr] = mem64[src]`，`src` 寄存器存放源地址 |
| `ASTR src addrd` | `mem64[addrd] = src`，两个操作数都是寄存器 |
| `COPY src rd` | `rd = src`，纯寄存器复制 |

示例：

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB TPR, TPR TPR
    SADD 0x1F000, TPR TPR

    ADDR buffer NR1           // 取得数据段符号地址
    SSUB NR2, NR2 NR2
    SADD 42, NR2 NR2
    STR NR2 NR1               // mem64[buffer] = 42
    LOAD NR1 NR3              // NR3 = mem64[buffer] = 42
    HALT

@[set_locate(target=0x9000)]
@[data(init=true, permission="rw")]
buffer: @[byte(8)] 0
```

### 字节/半字访问

CPU 没有独立的 8-bit/16-bit/32-bit load/store；`LOAD`/`STR` 总是访问 8 字节对齐的 64-bit 字。
如果需要处理 `@[chars]` 生成的紧凑字节数组，可以：

- **读字节**：先读取包含该字节的对齐 64-bit 字，再移位并用掩码取低 8 位：

```text
aligned = ptr & ~7              // LRSFT 3 -> LSFT 3
bitoff  = (ptr & 7) * 8         // LSFT 61 -> LRSFT 61 -> LSFT 3
byte    = (mem64[aligned] >> bitoff) & 0xFF
```

  用 WindAssembly 写出来就是 `wind_puts` 中的循环：

```asm
    LRSFT 3, NR1 NR2
    LSFT 3, NR2 NR2               // NR2 = ptr & ~7
    LOAD NR2 NR3                  // 读对齐字
    LSFT 61, NR1 NR4
    LRSFT 61, NR4 NR4
    LSFT 3, NR4 NR4               // bitoff
    LRSFT NR4, NR3 NR3
    LSFT 56, NR3 NR3
    LRSFT 56, NR3 NR3             // NR3 = 低 8-bit 字节
```

- **写字节**：需要读出 8 字节对齐字，清除目标字节位置，合并新字节，再写回整个 64-bit 字。
  这种读-改-写不是原子的，不应在中断/DMA 并发修改同一字时使用；访问 MMIO 时更不要使用，
  应直接进行 64-bit 设备寄存器读写。

### 内存访问规则

- 所有访问必须 8 字节对齐；访问未映射、越界或权限不足的地址会触发内存访问异常（向量 2）。
- 数据段权限由 `@[data(permission="...")]` 决定；`USER` 标志控制 User 态是否可访问。
- MMIO 窗口不能作为指令获取地址，User 态访问 MMIO 会触发 MMIO 异常（向量 3）。
- `STRAI` 的立即数按无符号值写入 64-bit 字。

## 3. 其他 MMIO 设备

MMIO 基址为 `0x10000000`，每个设备窗口 `0x1000` 字节：

| 基址 | 设备 | 寄存器偏移 |
|---|---|---|
| `0x10000000` | 终端 `Terminal` | `0x00 TX`、`0x08 STATUS` |
| `0x10001000` | 时钟 `Clock` | `0x00 FREQUENCY`、`0x08 CONTROL`、`0x10 TICKS`、`0x18 COMPARE` |
| `0x10002000` | MMU 配置 | `0x00 START`、`0x08 LENGTH`、`0x10 PERMISSIONS`、`0x18 COMMAND`、`0x20 STATUS`、`0x28 REGION_COUNT` |
| `0x10003000` | 中断控制器 `INTC` | `0x00 PENDING`、`0x08 ENABLE`、`0x10 CLEAR`、`0x18 TRIGGER` |

例如初始化时钟并使能：

```asm
    SSUB MR, MR MR
    SADD 0x10001000, MR MR
    SSUB NR1, NR1 NR1
    SADD 1000000, NR1 NR1
    STR NR1 MR                // FREQUENCY = 1000000

    SADD 8, MR MR
    SSUB NR1, NR1 NR1
    SADD 1, NR1 NR1
    STR NR1 MR                // CONTROL.ENABLE = 1
```

所有设备寄存器都按 64-bit 对齐访问；未映射偏移或只写寄存器被读取会触发 MMIO 异常。
完整语义见 `arch-guide.md` 2.7 节。

## 4. 块设备与持久化 I/O

CPU 没有文件系统；外部持久存储通过 SSD 块设备完成：

- 块大小 4096 字节；SSD 文件前 4 KiB 是元数据块，数据块从逻辑块 0 开始存放。
- 程序使用 `TRAP DISK, READ_D, block_reg, mem_reg, status_reg` 和 `WRITE_D` 发起异步块读写，
  `status_reg` 指向的 8 字节内存由设备写回完成状态；程序轮询该状态直到非 0。
- `BootLoader/bootloader.asm` 演示了如何轮询状态、从块设备复制镜像段并登记 MMU 权限；
  主机侧如何构造 SSD 镜像见根目录 `README.md` 的“在完整模拟器上运行程序”。
- 终端没有键盘输入设备；需要输入的程序目前可以从内存常驻数据、BootLoader 预置区域或 SSD 块读取。

## 5. 汇编 I/O 库 `Lib/wind_io.asm`

`Lib/wind_io.asm` 提供四个基于终端 MMIO 的叶子函数，遵循 RISC-Wind C ABI：
参数放在 `NR1`，通过 `LR` 返回，保留 `NR8/NR9/NRA/BPR`，不会破坏调用者的 `TPR`（`wind_putdec` 临时使用栈后会恢复）。
它内部已经包含 `wind_macros.asm`，无需重复引入。

### 引入方式

把库放在一个可执行代码段中（不要在 BootLoader 镜像的地址 0 处放置）。
下面示例假设源文件位于 `Examples/` 子目录：

```asm
@[set_locate(target=0x8000)]
@[code]
@[include(path="../Lib/wind_io.asm")]

_start:
    SSUB TPR, TPR TPR
    SADD 0x1F000, TPR TPR

    ADDR msg NR1
    SADD 8, NIP LR
    JMP wind_puts             // 调用库函数

    SSUB NR1, NR1 NR1
    SADD 10, NR1 NR1
    SADD 8, NIP LR
    JMP wind_putc

    HALT

@[set_locate(target=0x9000)]
@[data(init=true, permission="r")]
msg: @[chars(zero_end=true)] "Hello, Wind!"
```

输出：

```text
Hello, Wind!
```

如果主程序位于 `Examples/` 等子目录，把 `include` 路径改成相对于当前源文件的正确路径。

### API 一览

| 函数 | 输入 | 行为 | 被改写寄存器 | 保留 |
|---|---|---|---|---|
| `wind_putc` | `NR1` 低 8-bit | 输出一个字符到终端 `TX` | `MR` | 其余寄存器、`LR`、`TPR` |
| `wind_puts` | `NR1` = 字节串地址 | 输出以 `\0` 结尾的紧凑字节串，支持非 8 字节对齐地址 | `NR1`、`NR2`、`NR3`、`NR4`、`NR7` | `MR`、`NR5`、`NR6`、`NR8/NR9/NRA/BPR`、`LR`、`TPR` |
| `wind_puthex64` | `NR1` = 64-bit 值 | 输出恰好 16 个大写十六进制数字，无 `0x` 前缀 | `NR2`、`NR3`、`NR4`、`NR5`、`NR6`、`NR7` | `NR1`、`MR`、`NR8/NR9/NRA/BPR`、`LR`、`TPR` |
| `wind_putdec` | `NR1` = 无符号 64-bit 值 | 输出无符号十进制整数，支持 `0` 到 `2^64-1` | `NR1`..`NR7`、`MR` | `NR8/NR9/NRA/BPR`、`LR`、`TPR` |

注意：

- `wind_putdec` 使用 160 字节栈空间保存最多 20 个十进制数字，调用前必须先初始化 `TPR`。
- `wind_puts` 通过读取包含当前字节的 8 字节对齐字来提取字节，因此指针应指向可读的普通内存数据；
  遇到 `\0` 停止，空字符串可以正常输出。
- 写字符直接使用 `STR char, TX地址寄存器`；当前终端 `STATUS` bit0 恒为 1，所以函数内没有轮询状态。
- 四个函数都按 C ABI 导出符号（`@[export]`），可以从 WindAssembly 直接 `JMP` 调用；
  也可以在 C 代码中声明为 `extern` 函数，经 `windasm -c` + `windld` 与 C 目标文件链接使用。

### 库的实现测试

`Lib/io_test.c` 会组装一个包含 `Lib/wind_io.asm` 的程序，并在模拟器的终端设备上验证：

- 单字符 `wind_putc`；
- 非对齐字节串 `wind_puts`；
- 64-bit 十六进制 `wind_puthex64`；
- 十进制 `wind_putdec`（包括 `0`、`42`、`1234567890`、`18446744073709551615`）；
- `TPR` 恢复和被调用者保存寄存器保护。

运行：

```powershell
ctest --test-dir build -R io_test --output-on-failure
```

## 6. 在 C 语言中使用 `wind_io.asm`

库函数遵循 C ABI，因此 C 代码只需用 `extern` 声明即可调用：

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

编译与链接流程：

```powershell
# 1. C -> LLVM IR
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples\io_demo.c -o .temp\io_demo.ll

# 2. LLVM IR -> WindAssembly，并由 --start 生成 _start 包装
Compiler\llvm\build\windllc-llvm.exe .temp\io_demo.ll `
  -o .temp\io_demo.s --start entry

# 3. C 输出和汇编库分别生成可重定位目标
build\windasm.exe -c .temp\io_demo.s -o .temp\io_demo.rwo
build\windasm.exe -c Lib\wind_io.asm -o .temp\wind_io.rwo

# 4. 按 linker script 链接
build\windld.exe -T Examples\io_demo.ld `
  -o .temp\io_demo.img -e _start .temp\io_demo.rwo .temp\wind_io.rwo
```

`Examples/io_demo.ld` 内容：

```ld
ENTRY(_start)
SECTIONS {
  .text 0x8000 : { *(.text) }
  .data 0xA000 : { *(.data) }
  .bss  0xB000 : { *(.bss) }
}
```

为什么 C 调用汇编库时使用 `windasm -c` + `windld`，而不是直接对 `.s` 单文件汇编？
因为 `windllc-llvm` 生成的是可重定位风格的 WindAssembly，文件里没有 `@[set_locate]`；
直接单文件汇编会从地址 0 开始布局，在完整模拟器上与 BootLoader 的代码区（`0x200` 附近）冲突。
链接器脚本把 `.text` 放到 `0x8000`、`.data` 放到 `0xA000` 后即可安全地由 BootLoader 加载运行。

在完整模拟器中运行（按根目录 `README.md` 的步骤准备 `config.bin` 和 SSD 镜像）时，输出为：

```text
BOOT
C -> wind_io
A
123456789ABCDEF0
42
18446744073709551615
```

要点：

- C 字符串字面量在 `.data` 段中，以普通字节数组形式存放，`wind_puts` 可直接处理；
- C 编译器负责按 ABI 把参数放进 `NR1` 并通过 `LR` 调用，库函数负责保留 `NR8/NR9/NRA/BPR` 和 `TPR`；
- `wind_putdec` 会使用 160 字节栈空间，`--start entry` 生成的 `_start` 会先把 `TPR` 设为默认栈顶 `0x1F000`；
  如果 C 入口不是由 `--start` 包装调用，需要自行先初始化 `TPR`；
- `wind_io.asm` 本身不依赖 C 运行库，也不需要浮点或可变参数，因此可以作为可重定位目标直接与 C 代码链接。
