# ISA 与指令

Wind 是 64 位定长指令集, 每条指令 8 字节, 内存小端序. 所有通用寄存器和地址均为 64-bit.
汇编语法、段与链接细节见 [WindAssembly](../programming/windassembly/index.md); 本文说明指令与机器语义.

## 寄存器

共 16 个 64-bit 寄存器, 编号 `0x0..0xF`:

|       编号 | 名称         | 含义                                                    |
|-----------:|--------------|---------------------------------------------------------|
|      `0x0` | `MR`         | Misc Register, 普通具名寄存器; 复位为 0, 不是恒零寄存器 |
| `0x1..0xA` | `NR1`..`NRA` | 10 个通用寄存器; `NRA` 即 NR10                          |
|      `0xB` | `TPR`        | 栈顶指针 (Stack Top), 栈向低地址增长                    |
|      `0xC` | `BPR`        | 栈底指针 (Stack Bottom)                                 |
|      `0xD` | `LR`         | 链接寄存器 (返回地址)                                   |
|      `0xE` | `NIP`        | 下一条指令指针; 读取时得到当前指令地址 + 8              |
|      `0xF` | `FPR`        | 帧指针 / C ABI 保留的地址临时寄存器                     |

C ABI 对寄存器的分工见 [C ABI](../toolchain/c-abi.md).

## 内存与寄存器访问 (L/S)

变量在非对应指令下直接取内容; ALU 指令不能直接操作内存:

| 指令                    | 语义                                                           |
|-------------------------|----------------------------------------------------------------|
| `LOAD var rd`           | `rd = mem64[var]`                                              |
| `ALOAD var rd`          | `rd = mem64[mem64[var]]`                                       |
| `STR reg var`           | `mem64[var] = reg`                                             |
| `STRA reg var`          | `src = mem64[reg]; mem64[var] = src`                           |
| `STRAI immlen, imm var` | `mem64[var] = imm`, 立即数位宽 `2^immlen` (`immlen` 取值 0..5) |
| `ASTR src rd`           | `mem64[reg[rd]] = reg[src]`                                    |
| `COPY src rd`           | 寄存器复制; 不访问内存                                         |

机器级访存约定 (简单 var 形式, `A` 为汇编器选择的临时地址寄存器):

- `LOAD` / `ALOAD`: 有效地址存入 `A`, 目标为 `rd`;
- `STR` / `STRA`: 源寄存器 `s1`, 有效地址寄存器 `rd`;
- `STRAI`: 有效地址寄存器 `rd`, 立即数在指令立即数字段;
- `ASTR`: `s1` 为源, `rd` 为地址;
- 含寄存器运算的地址表达式由汇编器展开为地址计算指令; CPU 的访存指令只接受地址在寄存器中的形式.

## 标量 ALU

ALU 运算不隐含修改标志位或其他寄存器; 操作数顺序为 `s1, s2 rd`:

| 指令                     | 语义                                 |
|--------------------------|--------------------------------------|
| `SADD s1, s2 rd`         | `rd = s1 + s2` (模 2^64)             |
| `SSUB s1, s2 rd`         | `rd = s1 - s2` (模 2^64)             |
| `NANDT s1, s2 rd`        | `rd = ~(s1 & s2)`                    |
| `LSFT amount, value rd`  | 逻辑左移, 移位量 `>= 64` 时结果为 0  |
| `LRSFT amount, value rd` | 逻辑右移, 移位量 `>= 64` 时结果为 0  |
| `LGR s1, s2 rd`          | 无符号比较: `rd = (s1 > s2) ? 1 : 0` |

- 一个源可以是立即数, 不能两个源同时是立即数.
- 立即数按无符号值使用, CPU 不做符号扩展, 溢出按 64-bit 环绕.
- 移位指令的第一操作数是移位量 (寄存器或立即数), 被移位对象必须是寄存器.
- 比较/算术右移等可由上述指令组合实现; 宏库见 [WindAssembly 宏](../programming/windassembly/macros-and-let.md).

## 跳转

| 指令               | 语义                    |
|--------------------|-------------------------|
| `JMP target`       | 无条件跳转              |
| `JZ cond, target`  | `reg[cond] == 0` 时跳转 |
| `JNZ cond, target` | `reg[cond] != 0` 时跳转 |

`JZ`/`JNZ` 的条件值在 `s1` 位置, 必须是寄存器; 目标为立即数或寄存器, 不能使用变量内容作为目标.
立即数目标采用相对下一条指令地址的 32-bit 相对位移.

调用/返回使用两条相邻指令与 `LR`:

```asm
SADD 8, NIP LR      // LR = 当前地址 + 8 + 8 = JMP 的下一条指令地址
JMP target          // 间接调用可用 JMP NRx
```

返回使用 `JMP LR`.

## 设备与系统命令

| 指令                                               | 语义                                                                              |
|----------------------------------------------------|-----------------------------------------------------------------------------------|
| `HALT`                                             | 永久停机, 拦截后续取指; 不因中断唤醒                                              |
| `TRAP DISK, sub_op, addr_reg, mem_reg, status_reg` | 提交 SSD 块命令; `sub_op` 为 `SELECT_D`/`READ_D`/`WRITE_D`; 异步写回完成状态      |
| `TRAP SOFT`                                        | 同步异常向量 5, `EPC` 指向该 `TRAP SOFT` 指令自身; 软件负责跳过时 `EPC += 8`      |
| `TRAP WAIT`                                        | 若已有 `INTC.PENDING & ENABLE` 则立即继续; 否则等待中断唤醒; 保留位非零为非法指令 |
| `CSR GET/SET/XCHG, csr reg`                        | 读/写/原子交换 CSR                                                                |
| `ERET`                                             | 异常返回: `NIP=EPC`, `IE=PIE`, `MODE=PMODE`                                       |

`TRAP WAIT` 在 `STATUS.IE=1` 时于唤醒后在下一条指令边界正常进入中断处理器; `IE=0` 时直接继续执行.
`TRAP SOFT` 不绑定操作系统 syscall 约定, 由上层定义; wdos 的约定见 [wdos syscall](../wdos/syscalls.md).

## 指令集统计

| 类别      | 助记符                                                                    |
|-----------|---------------------------------------------------------------------------|
| 访存/传送 | `LOAD`, `ALOAD`, `STR`, `STRA`, `STRAI`, `ASTR`, `COPY`                   |
| 标量 ALU  | `SADD`, `SSUB`, `NANDT`, `LSFT`, `LRSFT`, `LGR`                           |
| 跳转      | `JMP`, `JZ`, `JNZ`                                                        |
| 系统/设备 | `HALT`, `TRAP DISK`, `TRAP SOFT`, `TRAP WAIT`, `CSR GET/SET/XCHG`, `ERET` |

## 指令编码要点

### 立即数指示位

通用 `imm` 字段为 36-bit: 低 32-bit 为立即数数值, 高 4-bit (bit35..32, imm tag) 指示立即数占哪个操作数位置或跳转寻址方式.

ALU 指令 (`SADD`/`SSUB`/`NANDT`/`LGR`/`LSFT`/`LRSFT`):

- bit35=1 表示存在立即数操作数; bit35=0 时无立即数, bit34..32 必须为 0;
- bit34=0 表示立即数占 `s1`, bit34=1 表示立即数占 `s2`;
- bit33..32 保留为 0;
- 因此不支持 imm-imm; 立即数按无符号值使用.

跳转族 (`JMP`/`JZ`/`JNZ`):

- bit35=0 表示立即数目标, bit35=1 表示寄存器目标 (目标地址为 `rd` 中的完整地址);
- 立即数目标时 bit34=0 表示向前 (`next + imm`), bit34=1 表示向后 (`next - imm`);
- bit33..32 保留为 0; 寄存器目标时 bit34..32 保留为 0;
- 汇编器计算目标偏移并决定方向; CPU 不做符号扩展.

`SYSTEM` 指令布局与 TRAP 类似:

- bit59..56 为 system op: `CSR_GET=0`, `CSR_SET=1`, `CSR_XCHG=2`, `ERET=3`;
- bit55..52 为 CSR 编号;
- bit43..40 为寄存器操作数;
- 其余位保留必须为 0, 非零视为非法指令异常.

## 设计约定

- 内存序为小端序; 所有访存为 64-bit 对齐, 地址和寄存器宽度均为 64-bit.
- CPU 不区分有符号/无符号运算, 只执行操作、访存与立即数; 符号语义由上层指令序列/编译器实现.
- 存储: SSD 通过文件模拟, 数据按块读写; 磁盘操作不阻塞 CPU, 以完成状态字回报.
- 输入/输出使用 MMIO; 实模式/保护模式采用最小两级特权模型 Supervisor / User.
- 需要等待可唤醒中断时使用 `TRAP WAIT`; `HALT` 只用于永久停机.
