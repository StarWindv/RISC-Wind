# CPU 状态与特权

## 术语

| 名称          | 说明                                                                                     |
|---------------|------------------------------------------------------------------------------------------|
| `CSR`         | Control and Status Register, 访问 CPU 特殊寄存器                                         |
| `STATUS`      | `IE` (Interrupt Enable), `PIE` (Previous IE), `MODE` (当前特权), `PMODE` (Previous Mode) |
| `EPC`         | Exception Program Counter, 异常/中断返回地址                                             |
| `CAUSE`       | trap cause, 异常/中断原因                                                                |
| `FAULT_ADDR`  | 内存/MMIO 异常地址                                                                       |
| `VECTOR_BASE` | 异常向量表基址                                                                           |
| `SCRATCH`     | 通用暂存 CSR, 由软件自行使用                                                             |
| `TRAP SOFT`   | 通用显式软件陷阱, 不定义 syscall 编号                                                    |
| `INTC`        | 外部中断控制器外设                                                                       |

## 寄存器

| 编号 | CSR           | 读写              | 说明                                                    |
|-----:|---------------|-------------------|---------------------------------------------------------|
|    0 | `STATUS`      | 读写 (可写位掩码) | bit0 `IE`, bit1 `PIE`, bit2 `MODE` (只读), bit3 `PMODE` |
|    1 | `EPC`         | 读写              | trap 返回地址                                           |
|    2 | `CAUSE`       | 读写              | bit63 中断标志, bit7..0 向量号                          |
|    3 | `FAULT_ADDR`  | 读写              | 访存/MMIO 异常地址                                      |
|    4 | `VECTOR_BASE` | 读写              | 向量表基址                                              |
|    5 | `SCRATCH`     | 读写              | 暂存寄存器                                              |

- 其他 CSR 编号非法; 非法编号、保留位非零或 User 态执行 `CSR`/`ERET` 触发非法指令异常 (向量 1).
- `STATUS` 保留位读 0 写忽略; 写入只影响 `{IE, PIE, PMODE}`; `MODE` 只由 trap 与 `ERET` 改变.
- 复位状态: 16 个寄存器清零, `NIP = reset_vector`, `is_halt = false`,
  `STATUS = MODE(Supervisor) | PMODE(Supervisor)`, `IE = 0`, 其余 CSR 清零; `MR` 只是普通寄存器.
- 特权级: `User=0`, `Supervisor=1`.

### 指令语法

- `CSR GET, csr rd` -> `rd = CSR[csr]`
- `CSR SET, csr rs` -> `CSR[csr] = rs` (`STATUS` 按可写位掩码)
- `CSR XCHG, csr reg` -> 原子交换 `CSR[csr]` 与 `reg`
- `ERET` 无操作数
- `TRAP SOFT` / `TRAP WAIT` 无额外操作数

## 异常与中断向量

| 向量 | CAUSE 含义                                               | FAULT_ADDR |
|-----:|----------------------------------------------------------|------------|
|    0 | 保留                                                     | 0          |
|    1 | 非法指令 (编码/立即数/CSR/特权/User 执行 ERET 等)        | 0          |
|    2 | 内存访问异常 (RAM 越界/MMU 拒绝)                         | 访问地址   |
|    3 | MMIO 访问异常 (设备错误/未映射/User 访问 MMIO/取指 MMIO) | 访问地址   |
|    4 | 磁盘 trap 投递错误                                       | 0          |
|    5 | `TRAP SOFT` 软件陷阱                                     | 0          |
|   16 | Timer 中断 (INTC line 0)                                 | 0          |
|   17 | Disk 完成中断 (line 1)                                   | 0          |
|   18 | Software 中断 (line 2)                                   | 0          |
|   19 | Keyboard 中断 (line 3)                                   | 0          |
|   20 | RTC 中断 (line 4)                                        | 0          |
|   21 | NIC 中断 (line 5)                                        | 0          |

`CAUSE` 布局: bit63=1 为中断, 0 为同步异常; bit7..0 为向量号; 其余位 0.

## Trap 入口与返回

同步异常进入 trap 时:

1. `EPC` = 出错指令地址 (取指异常时为取指地址); 中断时为下一条待执行指令地址;
2. `CAUSE` = 编码后的向量; `FAULT_ADDR` = 上表地址 (其他及中断写 0);
3. `PIE = IE`, `PMODE = MODE`, `IE = 0`, `MODE = Supervisor`;
4. 从 `VECTOR_BASE + vector * 8` 读取 8 字节小端 handler 地址写入 `NIP`.

向量表规则:

- 向量表必须位于 RAM 且 Supervisor 具有 READ 权限; 不经过 MMIO.
- 地址越界、无读权限、项值为 0, 或 handler 地址落在 RAM 外/MMIO 窗口/无 Supervisor EXECUTE 权限时,
  进入 double fault: 停机并置 `is_fault/is_halt`, 记录 `fault=CPU_FAULT_TRAP_VECTOR`
  (读向量失败时 `fault_address` 为向量项地址, handler 不可执行时为 handler 地址), 通过 Terminal 输出诊断.

精确异常与中断:

- 指令在提交架构状态前完成所有检查; 异常发生时该指令不留下部分寄存器/内存修改.
- `TRAP SOFT` 的 `EPC` 指向 TRAP 指令自身, 软件需 `EPC += 8` 才跳过.
- 中断在指令边界 (取下一条指令前) 采样: 仅当 `STATUS.IE=1` 且 INTC `pending & enable` 有对应线,
  选择最低线号对应的向量; CPU 不自动清 pending.
- 指令执行中产生的同步异常优先于待处理中断.

`ERET` 原子执行: `NIP = EPC`, `IE = PIE`, `MODE = PMODE`; `PIE`/`PMODE` 本身保持不变.
`ERET` 后的下一条边界重新采样中断. `HALT` 永久停止 CPU, 不因中断唤醒.

硬件不自动压栈、不自动切换栈, 只维护一份 trap CSR 状态. 嵌套需要软件在重新开中断前自行保存/恢复
trap CSR 状态与全部通用寄存器. 常用换栈方式: `CSR XCHG, SCRATCH TPR` (需先从 User 进入 Supervisor 后由 stub 执行).

## 进入 User 态与从 Trap 返回

内核启动用户程序时需要设置用户代码/数据/栈区域为带 `USER` 权限, 准备异常向量表, 设置 `EPC`、`STATUS.PMODE=0`、
`STATUS.PIE` (期望的 IE), 然后执行 `ERET`:

```asm
// 当前为 Supervisor; NR1 = user_entry, NR2 = user_sp, NR3 = kernel_stack_top
CSR SET, EPC NR1
CSR SET, SCRATCH NR3       // 保存内核栈顶, 供下次 trap 入口换栈
COPY NR2 TPR               // 用户栈指针
SSUB NR4, NR4 NR4
SADD 2, NR4 NR4            // PIE=1, PMODE=0(User), IE=0
CSR SET, STATUS NR4
ERET                       // NIP=user_entry, MODE=User, IE=PIE=1
```

从 User 返回内核只能通过 trap. 进入 trap 时硬件只保存 CSR 并跳到向量 handler, 不会自动压栈或保存通用寄存器.
内核需自行完成:

1. 在 trap 入口用 `CSR XCHG, SCRATCH TPR` 切换到内核栈, 保存用户通用寄存器到 trap frame;
2. 处理异常/中断/系统调用;
3. 恢复目标上下文, 设置 `EPC`/`STATUS` 并 `ERET`.

`EPC` 语义: 中断的 `EPC` 是下一条待执行指令, 可直接恢复; 同步异常 (含 `TRAP SOFT`) 的 `EPC` 指向当前指令,
系统调用返回前通常要把保存的 `EPC += 8`.

## 中断与设备交互

- INTC 寄存器语义见 [中断控制器](../devices/interrupt-controller.md): 读取无副作用; 边沿事件置 pending 锁存位;
  软件通过 `CLEAR` 写 1 清除; CPU 进入中断不清 pending; `TRIGGER` 可软件置位任意线 (测试/软件中断);
  `ENABLE` 与 `STATUS.IE` 是两层显式屏蔽; 固定优先级为线号小者优先.
- Timer 线来自时钟 `COMPARE` one-shot 事件; Disk 线来自 SSD 完成回调 (先写完成状态再置 pending);
  Software 线用于纯软件触发; Keyboard 线来自键盘控制器输出 FIFO 入队; RTC/NIC 线语义见对应设备文档.
- 权限矩阵与 MMU 检查规则见 [内存与 MMU](memory.md); MMIO 访问限制见 [MMIO](mmio.md).
