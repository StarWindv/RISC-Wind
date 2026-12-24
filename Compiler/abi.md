# RISC-Wind C ABI 与编译模型

本文档定义在 RISC-Wind 上编译 C 程序时使用的数据模型、寄存器约定、调用约定和运行时约定. 
它适用于 `Compiler/llvm/` 下的 LLVM 18 后端 `windllc-llvm`、`.repos/QBE/QBE/wind/` 下的
QBE Wind 后端 (由 `.repos/QBE/CProc` 的 `-t wind` 目标驱动), 以及旧的栈机式后端 `windllc`;
这些后端对外遵循同一套寄存器和调用约定, 但内部帧布局不同, 生成的目标不要混合使用. 

C ABI 只约定编译器生成代码与手写汇编之间的接口, 不定义操作系统或 syscall 编号. 

## 1. 数据模型

RISC-Wind 的 C 数据模型为 LP64, 小端序: 

| C 类型                                                     | 字节数 | 对齐 |
|------------------------------------------------------------|-------:|-----:|
| `_Bool`、`char`、`signed char`、`unsigned char`            |      1 |    1 |
| `short`、`unsigned short`                                  |      2 |    2 |
| `int`、`unsigned int`、`enum`                              |      4 |    4 |
| `long`、`unsigned long`、`long long`、`unsigned long long` |      8 |    8 |
| 指针                                                       |      8 |    8 |
| `size_t`、`ptrdiff_t`                                      |      8 |    8 |
| `float`                                                    |      4 |    4 |
| `double`                                                   |      8 |    8 |
| `long double`                                              |     16 |   16 |

- 非聚合类型按自然对齐; 结构体和联合体的字段按自然对齐并插入填充, 整体大小向上取整到最大字段对齐. 
- 所有 64-bit ALU 运算按模 2⁶⁴ 环绕; 硬件不区分有符号/无符号, 符号语义由编译器通过比较、移位等指令序列实现. 
- 宽度小于 64-bit 的整数在寄存器与栈槽中以 64-bit 槽保存, 当前后端使用零扩展; 
  有符号语义由 `sext`、有符号比较、算术右移等操作显式完成. 
- 浮点类型没有硬件指令, 后端把浮点运算和转换降低为运行时调用: 
  `f32`/`f64`/`f128` 的加、减、乘、除、比较、取负、整数/浮点转换分别使用
  `__addsf3`/`__adddf3`/`__addtf3` 等软浮点入口; picolibc 的 Wind 机器层提供了这些实现
   (`libc/machine/wind/softfloat.c`、`softfloat_core.c`) . 
- `float`/`double` 在寄存器与栈中占一个 64-bit 槽; `long double` 为 IEEE binary128, 
  占两个连续的 64-bit 槽并满足 16 字节对齐. 

## 2. 寄存器约定

| 寄存器                     | ABI 用途                                                     | 保存方                                                    |
|----------------------------|--------------------------------------------------------------|-----------------------------------------------------------|
| `MR`                       | 普通可分配通用寄存器 (复位为 0, 但不是恒零寄存器)            | 调用者保存                                                |
| `NR1`                      | 第一个整数/指针参数, 以及 64-bit 返回值                      | 调用者保存                                                |
| `NR2`..`NR6`               | 第 2 至第 6 个整数/指针参数                                  | 调用者保存                                                |
| `NR7`                      | 通用寄存器; 也常作为间接调用目标临时寄存器                   | 调用者保存                                                |
| `NR8`、`NR9`、`NRA`、`BPR` | 通用寄存器                                                   | 被调用者保存                                              |
| `TPR`                      | 栈顶指针 (Stack Top) , 栈向低地址增长                        | 被调用者必须在返回前恢复调用者进入时的值                  |
| `LR`                       | 返回地址 (Link Register)                                     | 非叶子函数必须保存/恢复自己的 `LR`                        |
| `NIP`                      | 指令指针; 只能通过控制流指令修改, 读取时得到当前指令地址 + 8 | 硬件维护                                                  |
| `FPR`                      | 保留给后端作栈地址计算临时寄存器                             | 不保证跨生成的函数调用保留; 手写汇编与 C 混用时应视为易失 |

补充说明: 

- `TPR`、`LR`、`NIP`、`FPR` 在 LLVM 后端中是保留寄存器, 不参与通用寄存器分配: 
  `TPR` 作帧基址, `LR` 保存返回地址, `NIP` 是 PC, `FPR` 用于在展开栈访问时计算临时地址. 
- `BPR` 是体系结构中的"栈底指针", 在 C ABI 中作为被调用者保存的通用寄存器使用. 
- 手写汇编与 C 互操作时, 如果修改了 `NR8/NR9/NRA/BPR`, 必须在返回前恢复; 
  如果函数内部会发起调用, 必须保存并恢复 `LR`. 

## 3. 调用约定

### 参数传递

- 普通 (非变参) 函数的前 6 个 64-bit 参数槽依次放入 `NR1`、`NR2`、`NR3`、`NR4`、`NR5`、`NR6`. 
- 第 7 个及之后的参数槽放在栈上, 位于被调用者入口时的 `TPR` 之上: 
  第 `i` 个参数槽 (从 0 开始计数, `i >= 6`) 的地址为 `[入口 TPR + (i - 6) * 8]`. 
- `float`/`double` 各占一个 64-bit 参数槽; `long double` (binary128) 占两个连续槽, 
  即两个 64-bit 字. 返回 `long double` 时使用隐藏结果指针参数 (占用 `NR1`) , 
  实际参数相应后移. 
- 调用者在发起调用前把 `TPR` 临时减去 `align16(栈槽总数 * 8)`, 把栈参数写入新栈顶偏移
  `0, 8, 16, ...`; 被调用者返回后调用者再恢复 `TPR`. 
- 栈槽按 8 字节对齐; `long double` 参数按 16 字节对齐, 需要时插入一个填充槽; 
  栈参数区大小按 16 字节向上取整. 
- 变参函数 (以及调用变参函数时) 统一使用栈传递所有参数槽, 从入口 `TPR` 偏移 0 开始排列; 
  被调用者 `va_start` 指向命名参数之后的第一个偏移, `va_arg` 按类型在其上读取并推进
   (`long double` 先向上对齐到 16 字节, 读取 16 字节后再推进 16 字节; 
  `int`/`double`/指针等推进 8 字节) . `va_list` 是一个指向该参数区域的指针, 
  `va_copy` 复制该指针. 

### 返回值

- 标量/指针/浮点标量返回值放在 `NR1` (`float`/`double` 为其位模式的 64-bit 槽) . 
- 窄整数返回值在 `NR1` 中按 64-bit 槽返回. 
- `long double` 返回值通过隐藏结果指针写回, 隐藏指针占用 `NR1`. 
- `void` 函数不定义返回值寄存器内容. 

### 调用与返回序列

硬件没有自动的 link 动作, 调用者用两条相邻指令建立返回地址: 

```asm
SADD 8, NIP LR      // 读取的 NIP = 当前地址 + 8, 因此 LR = JMP 的下一条指令地址
JMP target          // 间接调用使用 JMP NRx
```

- 两条指令必须相邻, `JMP` 只占一条 8 字节指令. 
- 被调用者通过 `JMP LR` 返回. 
- 函数入口时 `TPR` 指向调用者分配好的栈参数区顶部 (即被调用者的栈顶) . 
- 被调用者通过 `SSUB TPR, frame_size TPR` 分配自己的帧, 返回前用 `SADD TPR, frame_size TPR` 恢复. 

### LLVM 后端的帧布局

- `TPR` 是帧基址; 栈槽位于 `[TPR + offset]`. 
- 非叶子函数保存 `LR`; 如果使用了 `NR8/NR9/NRA/BPR`, 也会在 prologue 中保存并在 epilogue 中恢复. 
- 对栈槽和栈参数的访问在最终发射前展开, 使用 `FPR` 作为临时地址寄存器, 不会临时改变 `TPR`. 
- 调用带有栈参数的函数时, 调用者先把每个栈参数存入自己帧中的临时槽, 再在调用伪指令展开阶段
  一次性把 `TPR` 减去栈参数区大小、逐个复制到新栈顶并调用; 返回后立即恢复 `TPR`. 
  这样寄存器分配器不需要同时保留所有栈参数, 变参调用也不受 GPR 数量限制. 
- `windllc-llvm --start <symbol>` 会生成 `_start` 包装: 把 `TPR` 设为 `--stack-top`
   (默认 `0x1F000`) , 调用指定函数, 返回后执行 `HALT`. 

## 4. 内存访问规则

- 所有 CPU 访存为 64-bit 对齐访问, 小端序; MMIO 设备寄存器只保证 64-bit 对齐访问. 
- C 代码中的 `i8/i16/i32` load/store 由后端用 64-bit load/store 加移位/掩码/RMW 合成: 
  - 按 C 的自然对齐保证, `i16` 不跨 8 字节字, `i32` 位于 8 字节字的偏移 0 或 4; 
  - 子字写入是读-改-写序列, 不保证与中断/并发访问的原子性; 
  - 访问 MMIO 时应使用 64-bit 类型/指针. 
- 访问未映射、越界、无权限或未对齐地址会触发 CPU 异常, 具体向量和特权检查见
  [`../arch-guide.md`](../arch-guide.md) 2.8–2.10 节. 

### 特权级、MMIO 与输出限制

- 编译器生成的函数不包含特权级切换逻辑, 也不决定自己运行在哪个态: BootLoader 以 Supervisor 态进入
  下一阶段程序; 内核设置 `EPC`、`STATUS.PMODE=0` 后执行 `ERET` 才会进入 User 态. 
- 全部 MMIO 访问 (包括终端 TX) 只允许 Supervisor 态; User 态 C 程序访问会触发 MMIO 异常
   (向量 3) . `Lib/wind_io.asm` 的 `wind_puts`/`wind_putc` 等函数直接写终端 MMIO, 因此只能由 Supervisor
   (内核或内核的 trap 处理代码) 调用; User 态 C 程序必须通过 `TRAP SOFT` 等 trap 由内核代为输出, 
  系统调用编号和调用约定由内核自行定义, 不属于本 ABI. 
- 当前硬件 MMU 是物理区间的权限检查器 (类似 MPU) : 访存直接使用物理地址, 没有页表基址寄存器、
  TLB 或页表遍历; C 程序的全局符号和字符串因此按物理地址链接. 按页映射的虚拟内存需要先扩展硬件 MMU: 
  标准分页系统中硬件负责每次访存的地址翻译/权限检查/TLB 与页表遍历, 内核负责虚拟地址空间布局、
  物理页分配、页表维护、缺页异常处理和页表基址切换, 而不是由内核或系统调用逐次翻译访存. 
- User 程序需要确保其代码/数据/栈区域带 `USER` 权限, 内核代码、数据和栈保持 Supervisor-only; 
  当前多用户进程只能通过不重叠的物理区域 (或内核加载/重定位) 隔离, 尚无按进程虚拟地址空间. 

## 5. 编译流水线与生成物

```text
C 源文件
  |  clang --target=riscv64-unknown-elf -O2 -S -emit-llvm
  v
LLVM IR (.ll)            <- clang -O2/-O3 在此阶段完成 LLVM IR 优化
  |  Compiler/llvm/build/windllc-llvm.exe
  v
WindAssembly (.s)
  |  build/windasm.exe
  v
RWINDIMG (.img)          <- 或 windasm -c 生成 RWINDOBJ 后由 windld 链接
```

- LLVM IR 优化 (`-O2`、`-O3`、`opt -O2`) 发生在 `clang`/`opt` 阶段; `windllc-llvm` 负责目标相关
  指令选择、寄存器分配和 WindAssembly 文本发射. 
- QBE Wind 后端采用软浮点/GPR 模型: `float`/`double` 也保存在通用寄存器与 64-bit 栈槽中,
  浮点运算调用 picolibc 的 `__adddf3` 等软浮点辅助函数; 聚合参数按指针传递并使用隐藏返回指针
  (`NR1`), 变参全部通过栈传递, 与本文档的 C ABI 及 picolibc 一致. QBE 目标 `wind` 可直接由
  CProc (`-t wind`) 生成 QBE IR 后编译, 也可在 wdos 内使用 guest `/cproc.img` 与 `/qbe.img` 完成. 
- `windllc-llvm` 生成的是 WindAssembly 文本, 不是 ELF; 需要再经 `windasm` 汇编为 `RWINDIMG`. 
- 全局变量和字符串常量由后端输出到 `@[code]`/`@[data]` 段; 全局地址通过 `ADDR` 伪指令和 64-bit 绝对地址重定位解析
   (高低 32 位分别重定位, 支持完整 64-bit 镜像地址空间) . 
- 后端自动输出若干模块内辅助函数: 
  - `__wind_rt_mul64`、`__wind_rt_udiv64`、`__wind_rt_umod64`、`__wind_rt_sdiv64`、`__wind_rt_smod64`、`__wind_rt_ashr64`
    用于 64-bit 乘、除、取余和算术右移; 
  - `__wind_memcpy`、`__wind_memmove`、`__wind_memset` 用于 `llvm.memcpy`/`memmove`/`memset` 内建函数; 
  - 指定 `--start` 时输出 `_start` 入口包装. 

## 6. 已支持范围与限制

当前 LLVM 18 后端支持: 

- 标量整数与指针运算: `add`、`sub`、`mul`、`udiv`、`sdiv`、`urem`、`srem`、位运算、移位、旋转/漏斗移位与位计数; 
- 比较与条件选择、`select`、`switch`、跳转、`phi`、函数调用、递归、间接调用和函数指针; 
- 可变参数函数: `va_start`/`va_arg`/`va_copy`/`va_end` (含整数、指针、`double`、`long double` 参数) ; 
- `float`/`double`/`long double` 运算与转换 (软浮点运行时调用) ; 
- `i8/i16/i32/i64` 与指针的 load/store、全局变量、字符串、结构体和数组的 `getelementptr`; 
- 全局数据初始化、标签地址、`llvm.memcpy`/`llvm.memmove`/`llvm.memset`; 
- 全局别名 (`__strong_reference`) 与弱引用声明; 
- 单模块汇编, 以及经 `windasm -c` + `windld` 的跨模块链接. 

当前不支持或有限制: 

- 向量类型、`i128`、原子操作; 
- 按值传递/返回结构体或联合体、聚合类型的 `byval`/`sret`; 
- 非空内联汇编、异常处理、调试信息; 
- 子字访问依赖自然对齐, 非对齐 packed 访问未实现跨字慢路径; 
- `ADDR`/全局地址重定位支持完整 64-bit 镜像地址空间, 不支持 PIC、线程局部存储. 

## 7. 手写汇编与 C 互操作要点

如果手写 WindAssembly 函数要被 C 代码调用, 或者要调用 C 函数, 需要遵守: 

1. 参数和返回值按第 3 节的寄存器/栈规则传递; 
2. 保持 `NR8/NR9/NRA/BPR` 不变 (用到就保存恢复) ; 
3. 如果函数内部会调用其他函数, 保存并恢复 `LR`; 
4. 进入和返回时保持 `TPR` 平衡, 不能破坏调用者的帧; 
5. 不依赖 `FPR` 在调用前后保持不变; 
6. 所有共享数据访问满足 8 字节对齐; 访问 MMIO 使用 64-bit 对齐访问; 
7. 全局/导出符号通过 `@[export]` 导出, 并在链接脚本中安排到匹配的段. 

`Lib/wind_io.asm` 中的 `wind_putc`、`wind_puts`、`wind_puthex64`、`wind_putdec` 遵循本 ABI, 
可以在手写汇编或 C 代码中调用; 各寄存器的 clobber 列表见 [`../Lib/wind_io.md`](../Lib/wind_io.md). 
