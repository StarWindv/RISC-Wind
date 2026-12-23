# RISC-Wind I/O 与汇编 I/O 库

本文档说明如何从 WindAssembly 程序向外部终端输出、如何读写 CPU 内存和 MMIO 设备, 
以及如何使用随附的小型汇编库 [`wind_io.asm`](wind_io.asm). 

更底层的设备寄存器定义见 [`../arch-guide.md`](../arch-guide.md) 2.7 节. 

## 1. 外部终端输出 (MMIO) 

终端设备映射在 MMIO 窗口基址的偏移 0 处. MMIO 基址来自 `config.bin` 的 `mmio_base` (默认 `0x10000000`),
由 BooterLoader 写入 guest 物理地址 `0x0000` 的启动信息块: `0x18` 处为 `mmio_base`, `0x10` 处为 `memory_size`.
BootLoader 与 `wind_io.asm` 均从 `0x18` 读取实际基址: 

| 寄存器    | 地址               | 访问 | 说明                                                           |
|-----------|--------------------|------|----------------------------------------------------------------|
| `TX`      | `mmio_base + 0x00` | 写   | 写入 64-bit 值, 低 8-bit 作为一个字符输出到宿主机标准输出      |
| `STATUS`  | `mmio_base + 0x08` | 读   | 当前实现中 bit0 恒为 1, 表示可发送                             |
| `ROWS`    | `mmio_base + 0x10` | 读   | 主机终端可见行数, 每次读取时重新查询; 非控制台时回退 24       |
| `COLUMNS` | `mmio_base + 0x18` | 读   | 主机终端可见列数, 每次读取时重新查询; 非控制台时回退 80       |

终端没有接收寄存器, 读 `TX` 会得到设备错误; 除只读尺寸寄存器外没有其他输入寄存器. CPU 对 MMIO 只支持 64-bit
对齐访存, 因此必须用 `STR`/`STRAI` 进行 64-bit 写入. 

> **权限限制**: 终端 MMIO 只允许 Supervisor 访问. User 态写终端 MMIO 会触发 MMIO 异常 (向量 3) ; 
> User 程序不能直接使用本文的终端输出, 必须通过 `TRAP SOFT` 等 trap 请求内核代为输出. 
> 下面所有终端输出示例以及 `wind_io.asm` 中的函数都假定当前运行在 **Supervisor 态**
>  (独立 Supervisor 程序、内核或内核的系统调用处理代码) . 

从启动信息块读取基址的最简写法: 

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB NR1, NR1 NR1         // NR1 = 0
    SADD 0x18, NR1 NR1        // 启动信息块: mmio_base 字段
    LOAD NR1 NR1              // NR1 = 终端 TX 地址
    STRAI 3, 72 NR1           // 写入 64-bit 值 72 ('H') , 终端取低 8-bit
    HALT
```

说明: 

- `STRAI immlen, imm addr` 中的 `immlen` 是立即数位宽指数; `immlen=3` 表示 8-bit 立即数 `72`. 
- 也可以把字符放在寄存器中再用 `STR reg addr` 输出; 终端忽略高位, 只取低 8-bit. 
- `MR` 复位为 0, 但它是普通寄存器, BootLoader 或函数调用后不要假设它仍为 0; 
  需要构造地址时先清零一个临时寄存器再 `SADD`. 
- 如果要显式检查设备就绪, 可以读取 `mmio_base + 0x08` 并检查 bit0 (先用 `0x18` 取得基址): 

```asm
    SSUB NR2, NR2 NR2
    SADD 0x18, NR2 NR2
    LOAD NR2 NR2              // NR2 = mmio_base
    SADD 8, NR2 NR2
    LOAD NR2 NR3              // NR3 = STATUS
    // 测试 NR3 的 bit0
```

## 2. 读写 CPU 内存

CPU 内存为小端序、64-bit 字对齐访问. 核心访存指令: 

| 指令                     | 语义                                                     |
|--------------------------|----------------------------------------------------------|
| `LOAD addr rd`           | `rd = mem64[addr]`, `addr` 可以是寄存器或地址表达式/变量 |
| `STR src addr`           | `mem64[addr] = src`                                      |
| `STRAI immlen, imm addr` | `mem64[addr] = imm`                                      |
| `ALOAD ptraddr rd`       | `ptr = mem64[ptraddr]; rd = mem64[ptr]`, 双重解引用      |
| `STRA src addr`          | `mem64[addr] = mem64[src]`, `src` 寄存器存放源地址       |
| `ASTR src addrd`         | `mem64[addrd] = src`, 两个操作数都是寄存器               |
| `COPY src rd`            | `rd = src`, 纯寄存器复制                                 |

示例: 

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

CPU 没有独立的 8-bit/16-bit/32-bit load/store; `LOAD`/`STR` 总是访问 8 字节对齐的 64-bit 字. 
如果需要处理 `@[chars]` 生成的紧凑字节数组, 可以: 

- **读字节**: 先读取包含该字节的对齐 64-bit 字, 再移位并用掩码取低 8 位: 

```text
aligned = ptr & ~7              // LRSFT 3 -> LSFT 3
bitoff  = (ptr & 7) * 8         // LSFT 61 -> LRSFT 61 -> LSFT 3
byte    = (mem64[aligned] >> bitoff) & 0xFF
```

  用 WindAssembly 写出来就是 `wind_puts` 中的循环: 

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

- **写字节**: 需要读出 8 字节对齐字, 清除目标字节位置, 合并新字节, 再写回整个 64-bit 字. 
  这种读-改-写不是原子的, 不应在中断/DMA 并发修改同一字时使用; 访问 MMIO 时更不要使用, 
  应直接进行 64-bit 设备寄存器读写. 

### 内存访问规则

- 所有访问必须 8 字节对齐; 访问未映射、越界或权限不足的地址会触发内存访问异常 (向量 2) . 
- 数据段权限由 `@[data(permission="...")]` 决定; `USER` 标志控制 User 态是否可访问. 
- MMIO 窗口不能作为指令获取地址, User 态访问 MMIO 会触发 MMIO 异常 (向量 3) . 
- `STRAI` 的立即数按无符号值写入 64-bit 字. 

## 3. 其他 MMIO 设备

MMIO 窗口基址为 `mmio_base` (默认 `0x10000000`, 可在 `config.bin` 配置, guest 从启动信息块 `0x18` 读取),
窗口总长 `0x10000` 字节, 每个设备窗口 `0x1000` 字节 (下表偏移均相对于基址):

| 基址 + 偏移   | 设备              | 寄存器偏移                                                                                          |
|---------------|-------------------|-----------------------------------------------------------------------------------------------------|
| `+0x0000`     | 终端 `Terminal`   | `0x00 TX`、`0x08 STATUS`、`0x10 ROWS`、`0x18 COLUMNS`                                              |
| `+0x1000`     | 时钟 `Clock`      | `0x00 FREQUENCY`、`0x08 CONTROL`、`0x10 TICKS`、`0x18 COMPARE`                                      |
| `+0x2000`     | MMU 配置          | `0x00 START`、`0x08 LENGTH`、`0x10 PERMISSIONS`、`0x18 COMMAND`、`0x20 STATUS`、`0x28 REGION_COUNT` |
| `+0x3000`     | 中断控制器 `INTC` | `0x00 PENDING`、`0x08 ENABLE`、`0x10 CLEAR`、`0x18 TRIGGER`                                         |
| `+0x4000`     | 键盘控制器        | `0x00 DATA`、`0x08 STATUS`、`0x10 CONTROL`                                                          |

例如初始化时钟并使能: 

```asm
    SSUB MR, MR MR
    SADD 0x18, MR MR
    LOAD MR MR                // MR = mmio_base
    SADD 0x1000, MR MR
    SSUB NR1, NR1 NR1
    SADD 1000000, NR1 NR1
    STR NR1 MR                // FREQUENCY = 1000000

    SADD 8, MR MR
    SSUB NR1, NR1 NR1
    SADD 1, NR1 NR1
    STR NR1 MR                // CONTROL.ENABLE = 1
```

所有设备寄存器都按 64-bit 对齐访问; 未映射偏移或只写寄存器被读取会触发 MMIO 异常. 
完整语义见 `arch-guide.md` 2.7 节. 键盘控制器寄存器、固件替换与 guest 键盘驱动见 [`../Firmware/Keyboard/wind_kbd.md`](../Firmware/Keyboard/wind_kbd.md). 

## 4. 块设备与持久化 I/O

CPU 没有文件系统; 外部持久存储通过 SSD 块设备完成: 

- 块大小 4096 字节; SSD 文件前 4 KiB 是元数据块, 数据块从逻辑块 0 开始存放. 
- 程序使用 `TRAP DISK, READ_D, block_reg, mem_reg, status_reg` 和 `WRITE_D` 发起异步块读写, 
  `status_reg` 指向的 8 字节内存由设备写回完成状态; 程序轮询该状态直到非 0. 
- `Firmware/BootLoader/bootloader.asm` 演示了如何轮询状态、从块设备复制镜像段并登记 MMU 权限; 
  主机侧如何构造 SSD 镜像见根目录 `README.md` 的“在完整模拟器上运行程序”. 
- 键盘输入通过独立的键盘控制器 (`mmio_base + 0x4000`) 完成, 见 [`../Firmware/Keyboard/wind_kbd.md`](../Firmware/Keyboard/wind_kbd.md) ;
  其他输入仍可从内存常驻数据、BootLoader 预置区域或 SSD 块读取. 

## 5. 汇编 I/O 库 `Lib/wind_io.asm`

`Lib/wind_io.asm` 提供四个基于终端 MMIO 的叶子函数, 遵循 RISC-Wind C ABI: 
参数放在 `NR1`, 通过 `LR` 返回, 保留 `NR8/NR9/NRA/BPR`, 不会破坏调用者的 `TPR` (`wind_putdec` 临时使用栈后会恢复) . 
它内部已经包含 `wind_macros.asm`, 无需重复引入. 

这些函数直接写终端 MMIO, 因此只能在 **Supervisor 态** 使用; 在 User 态直接调用会因访问 MMIO
触发 MMIO 异常 (向量 3) . 内核可以在自己的系统调用处理路径里复用这些函数为用户程序输出. 

### 引入方式

把库放在一个可执行代码段中 (不要在 BootLoader 镜像的地址 0 处放置) . 
下面示例假设源文件位于 `Examples/` 子目录: 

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

输出: 

```text
Hello, Wind!
```

如果主程序位于 `Examples/` 等子目录, 把 `include` 路径改成相对于当前源文件的正确路径. 

### API 一览

| 函数            | 输入                     | 行为                                                | 被改写寄存器                             | 保留                                               |
|-----------------|--------------------------|-----------------------------------------------------|------------------------------------------|----------------------------------------------------|
| `wind_putc`     | `NR1` 低 8-bit           | 输出一个字符到终端 `TX`                             | `MR`                                     | 其余寄存器、`LR`、`TPR`                            |
| `wind_puts`     | `NR1` = 字节串地址       | 输出以 `\0` 结尾的紧凑字节串, 支持非 8 字节对齐地址 | `NR1`、`NR2`、`NR3`、`NR4`、`NR7`        | `MR`、`NR5`、`NR6`、`NR8/NR9/NRA/BPR`、`LR`、`TPR` |
| `wind_puthex64` | `NR1` = 64-bit 值        | 输出恰好 16 个大写十六进制数字, 无 `0x` 前缀        | `NR2`、`NR3`、`NR4`、`NR5`、`NR6`、`NR7` | `NR1`、`MR`、`NR8/NR9/NRA/BPR`、`LR`、`TPR`        |
| `wind_putdec`   | `NR1` = 无符号 64-bit 值 | 输出无符号十进制整数, 支持 `0` 到 `2^64-1`          | `NR1`..`NR7`、`MR`                       | `NR8/NR9/NRA/BPR`、`LR`、`TPR`                     |

注意: 

- `wind_putdec` 使用 160 字节栈空间保存最多 20 个十进制数字, 调用前必须先初始化 `TPR`. 
- `wind_puts` 通过读取包含当前字节的 8 字节对齐字来提取字节, 因此指针应指向可读的普通内存数据; 
  遇到 `\0` 停止, 空字符串可以正常输出. 
- 写字符直接使用 `STR char, TX地址寄存器`; 当前终端 `STATUS` bit0 恒为 1, 所以函数内没有轮询状态. 
- 四个函数都按 C ABI 导出符号 (`@[export]`) , 可以从 WindAssembly 直接 `JMP` 调用; 
  也可以在 C 代码中声明为 `extern` 函数, 经 `windasm -c` + `windld` 与 C 目标文件链接使用. 

### 库的实现测试

`Lib/io_test.c` 会组装一个包含 `Lib/wind_io.asm` 的程序, 并在模拟器的终端设备上验证: 

- 单字符 `wind_putc`; 
- 非对齐字节串 `wind_puts`; 
- 64-bit 十六进制 `wind_puthex64`; 
- 十进制 `wind_putdec` (包括 `0`、`42`、`1234567890`、`18446744073709551615`) ; 
- `TPR` 恢复和被调用者保存寄存器保护. 

运行: 

```powershell
ctest --test-dir build -R io_test --output-on-failure
```

## 6. 在 C 语言中使用 `wind_io.asm`

库函数遵循 C ABI, 因此 C 代码只需用 `extern` 声明即可调用: 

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

编译与链接流程: 

```powershell
# 1. C -> LLVM IR
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples\io_demo.c -o .temp\io_demo.ll

# 2. LLVM IR -> WindAssembly, 并由 --start 生成 _start 包装
Compiler\llvm\build\windllc-llvm.exe .temp\io_demo.ll `
  -o .temp\io_demo.s --start entry

# 3. C 输出和汇编库分别生成可重定位目标
build\windasm.exe -c .temp\io_demo.s -o .temp\io_demo.rwo
build\windasm.exe -c Lib\wind_io.asm -o .temp\wind_io.rwo

# 4. 按 linker script 链接
build\windld.exe -T Examples\app.ld `
  -o .temp\io_demo.img -e _start .temp\io_demo.rwo .temp\wind_io.rwo
```

`Examples/app.ld` 内容: 

```ld
ENTRY(_start)
SECTIONS {
  .text 0x8000 : { *(.text) }
  .data 0xA000 : { *(.data) }
  .bss  0xB000 : { *(.bss) }
}
```

为什么 C 调用汇编库时使用 `windasm -c` + `windld`, 而不是直接对 `.s` 单文件汇编？
 - 因为 `windllc-llvm` 生成的是可重定位风格的 WindAssembly, 文件里没有 `@[set_locate]`; 
直接单文件汇编会从地址 0 开始布局, 在完整模拟器上与 BootLoader 的代码区 (`0x200` 附近) 冲突. 
链接器脚本把 `.text` 放到 `0x8000`、`.data` 放到 `0xA000` 后即可安全地由 BootLoader 加载运行. 

在完整模拟器中运行 (按根目录 `README.md` 的步骤准备 `config.bin` 和 SSD 镜像) 时, 输出为: 

```text
BOOT
C -> wind_io
A
123456789ABCDEF0
42
18446744073709551615
```

要点: 

- C 字符串字面量在 `.data` 段中, 以普通字节数组形式存放, `wind_puts` 可直接处理; 
- C 编译器负责按 ABI 把参数放进 `NR1` 并通过 `LR` 调用, 库函数负责保留 `NR8/NR9/NRA/BPR` 和 `TPR`; 
- `wind_putdec` 会使用 160 字节栈空间, `--start entry` 生成的 `_start` 会先把 `TPR` 设为默认栈顶 `0x1F000`; 
  如果 C 入口不是由 `--start` 包装调用, 需要自行先初始化 `TPR`; 
- `wind_io.asm` 本身不依赖 C 运行库, 也不需要浮点或可变参数, 因此可以作为可重定位目标直接与 C 代码链接; 
- 上面的 C 示例是 Supervisor 程序, 可以直接输出终端. 如果把它作为 User 态程序运行, 不能直接调用
  `wind_io.asm`, 需要内核通过 trap/系统调用代为输出. 

## 7. 权限切换、硬件 MMU 范围与输出限制

### 7.1 BootLoader 交接后的默认特权级

- CPU 复位状态是 `STATUS.MODE = Supervisor`、`PMODE = Supervisor`. 
- `Firmware/BootLoader/bootloader.asm` 只负责装载镜像、登记段权限并跳转到 `entry_address`, 不会写 `CSR`, 
  也不会执行 `ERET`. 因此 BootLoader 拉起的下一阶段程序**始终以 Supervisor 态开始**, 通常是内核或加载器. 
- 镜像段的 `USER` 标志 (`@[code(user=true)]`、`@[data(..., permission="urw")]`) 只映射为 MMU 的
  `USER` 权限位, **不改变 CPU 当前特权级**. Supervisor 访问已登记区域只检查 R/W/X; User 访问才要求
  区域带 `USER` 且具有所需权限. 
- 当前 `RWINDIMG` 头部只有 `entry_address`, 没有“入口运行模式”字段; 由内核决定何时启动用户程序. 

### 7.2 进入 User 态与返回内核

特权级是 `STATUS.MODE` 的一个 bit, 硬件只在两处改变它: 

1. 进入 trap: `PIE=IE`、`PMODE=MODE`、`IE=0`、`MODE=Supervisor`, 并跳转到异常/中断向量; 
2. 执行 `ERET`: `NIP=EPC`、`IE=PIE`、`MODE=PMODE`. 

因此内核要启动用户程序时, 需要自己准备好运行环境并执行 `ERET`: 

```asm
// 当前为 Supervisor; NR1 = user_entry, NR2 = user_sp, NR3 = kernel_stack_top
// 前提: 用户代码/数据/栈区域已登记为带 USER 权限, 异常向量表已设置
CSR SET, EPC NR1
CSR SET, SCRATCH NR3       // 保存内核栈顶, 供下次 trap 入口换栈
COPY NR2 TPR               // 用户栈指针
SSUB NR4, NR4 NR4
SADD 2, NR4 NR4            // PIE=1, PMODE=0(User), IE=0
CSR SET, STATUS NR4
ERET                       // NIP=user_entry, MODE=User, IE=PIE=1
```

`STATUS` 可写位只有 `{IE, PIE, PMODE}`, `MODE` 由硬件维护. 若用户程序不应被中断抢占, 
把 `PIE` 设为 0 即可. 

从 User 返回内核只能通过 trap: 

- `TRAP SOFT` (向量 5, 软件陷阱/系统调用) ; 
- 非法指令 (1) 、内存/MMU 异常 (2) 、MMIO 异常 (3) 、磁盘错误 (4) ; 
- 外部中断 (Timer 16、Disk 17、Software 18) . 

进入 trap 时硬件只保存 CSR (`EPC`/`CAUSE`/`FAULT_ADDR`/`STATUS`) 并跳到向量 handler, 
**不会自动压栈、不会切换栈、也不会保存通用寄存器**. 内核需要自己完成: 

1. 在 trap 入口用 `CSR XCHG, SCRATCH TPR` 把 `TPR` (用户栈) 与 `SCRATCH` (内核栈顶) 交换, 
   切到内核栈; 然后逐个把用户通用寄存器保存到 trap frame; 
2. 处理异常/中断/系统调用后, 选择要恢复的进程; 
3. 恢复目标进程的上下文, 把它的用户栈放回 `SCRATCH`、内核栈顶放回 `TPR`, 再 `CSR XCHG, SCRATCH TPR`
   还原用户 `TPR` / 内核 `SCRATCH`, 设置 `EPC` 与 `STATUS` (`PMODE=0`) , 最后 `ERET`. 

`EPC` 的语义需要注意: 

- 中断的 `EPC` 是下一条待执行指令地址, `ERET` 可直接恢复; 
- 同步异常 (含 `TRAP SOFT`) 的 `EPC` 指向出错/陷阱指令本身, 系统调用返回前通常需要把保存的
  `EPC += 8` 才能跳过 `TRAP SOFT`、继续执行下一条指令. 

单核时间调度建立在同一机制上: 时钟设备通过 INTC Timer 线产生中断, 内核在中断 handler 中保存当前
用户上下文、清除 pending 并重新武装定时器、选择下一个可运行进程, 再恢复其上下文并 `ERET` 回用户态. 

### 7.3 硬件 MMU 的职责范围 (当前实现与标准分页 MMU 的区别) 

当前 RISC-Wind 硬件提供的是一个**基于物理区间的权限检查器 (类似 MPU) **: 

- 访存和取指直接使用物理地址; 
- CPU 在访存前检查地址范围是否落在已登记区间内, 以及 R/W/X/USER 权限是否满足; 
- 区间表通过 MMU 配置 MMIO 设备 (Supervisor-only) 添加或清空, 最多 64 个区间; 
- 硬件没有页表基址寄存器、TLB、页表遍历器, 也没有单独的缺页异常; 权限拒绝统一进入内存访问异常 (向量 2) . 

因此, **当前硬件上不能透明实现按页映射的虚拟内存**. 内核不能代替硬件在每次访存时翻译地址; 
如果把地址翻译做成系统调用或纯软件模拟, 每次访存都要陷入内核, 性能不可接受. 当前内核能利用的是: 

- 给用户代码、数据、栈分配物理区间并设置 `USER` 权限; 
- 通过 MMU 配置设备在进程/任务切换时调整区间权限; 
- 多个用户进程需使用不重叠的物理区域, 或者由内核做加载/重定位. 

标准分页 MMU 架构中硬件与内核的分工如下: 

| 角色     | 负责内容                                                                                                                                                                                                                                             |
|----------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| 硬件 MMU | 每次取指/load/store 进行虚拟地址到物理地址翻译 (TLB 命中为快速路径, TLB miss 时硬件页表遍历; 采用软件管理 TLB 时则触发 refill 异常) 、权限检查 (R/W/X/U) 、维护 Accessed/Dirty、翻译或权限失败产生缺页异常; 上下文切换后使用内核写入的页表基址寄存器 |
| 内核     | 决定虚拟地址空间布局、分配物理页、建立/修改/销毁页表项、处理缺页异常 (按需分页、COW、非法访问终止等) 、进程切换时切换页表基址寄存器、按需刷新 TLB; 内核代码与映射保持 Supervisor-only                                                                |

若要让 RISC-Wind 支持真正的虚拟内存/分页, 需要先在**硬件**上扩展分页 MMU 能力, 例如: 

- 增加页表基址 CSR (Supervisor-only, 类似 SATP/TTBR0) ; 
- 定义页大小与多级页表格式、PTE 位 (Valid/R/W/X/User/Accessed/Dirty 等) ; 
- 加入 TLB 与硬件页表遍历, 或在 TLB miss/缺页时进入 Supervisor 的 refill/fault handler; 
- 增加缺页异常原因/虚拟地址报告 (可复用 `FAULT_ADDR` 并扩展 `CAUSE` 或新增向量) 以及 TLB 刷新指令或 CSR; 
- 再由内核实现页表管理、缺页处理和地址空间切换. 

在此之前, 本文档把当前 MMU 称为“基础物理区间权限检查 MMU”, 而不是完整的虚拟内存 MMU; 
不能把逐次访存翻译归给内核或系统调用. 

### 7.4 终端/MMIO 限制总结

| 项目                           | Supervisor      | User                                         |
|--------------------------------|-----------------|----------------------------------------------|
| 终端 `TX` 输出 (`mmio_base+0x00`) | 允许         | **拒绝**, 触发 MMIO 异常 (向量 3)            |
| 其他 MMIO (时钟/MMU/INTC/键盘) | 允许            | **拒绝**, 触发 MMIO 异常                     |
| `CSR GET/SET/XCHG`、`ERET`     | 允许            | **非法指令异常** (向量 1)                    |
| 访问带 `USER` 且权限匹配的 RAM | 允许            | 允许                                         |
| 访问未带 `USER` 的 RAM 区域    | 允许 (按 R/W/X) | **拒绝**, 内存访问异常 (向量 2)              |
| 使用 `wind_io.asm` 直接输出    | 可直接使用      | 不能直接使用, 需经内核 trap/syscall 代为输出 |

其他限制: 

- 终端提供输出 (`TX`/`STATUS`) 和只读尺寸 (`ROWS`/`COLUMNS`) , 没有输入寄存器; 键盘输入走 `mmio_base+0x4000` 的键盘控制器 (`Firmware/Keyboard/wind_kbd.asm`) ;
- MMIO 必须 64-bit 对齐访问, 终端只使用写入值的低 8-bit; 
- 当前系统没有实现内核、`VECTOR_BASE` 初始化、系统调用编号约定和进程调度器; 
  现有示例程序都直接以 Supervisor 态运行, 后续内核可基于上述 `ERET`/trap/上下文保存机制实现
  User 态程序启动与时间调度.
  (反正这个项目是做裸金属的, OS 就不是我应该考虑的东西了)
