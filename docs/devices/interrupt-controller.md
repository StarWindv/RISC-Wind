# 中断控制器 `INTC`

位于 `mmio_base + 0x3000`, 寄存器为 64-bit 对齐访问, 仅 Supervisor 可访问.

|   偏移 | 寄存器    | 访问 | 说明                                           |
|-------:|-----------|------|------------------------------------------------|
| `0x00` | `PENDING` | 只读 | 锁存的待处理中断线位图                         |
| `0x08` | `ENABLE`  | 读写 | 每条线独立屏蔽; 低 6 位有效                    |
| `0x10` | `CLEAR`   | 只写 | 写 1 清除对应 pending 位 (W1C); 读视为设备错误 |
| `0x18` | `TRIGGER` | 只写 | 写 1 置位对应 pending 位; 读视为设备错误       |

## 中断线

| 线号 | 来源                                  | CPU 向量 |
|-----:|---------------------------------------|---------:|
|    0 | Timer (时钟 `COMPARE` one-shot)       |       16 |
|    1 | Disk (SSD 完成)                       |       17 |
|    2 | Software (可由 `TRIGGER` 置位)        |       18 |
|    3 | Keyboard (键盘控制器输出 FIFO 入队)   |       19 |
|    4 | RTC (`MIS` 由 0 变 1)                 |       20 |
|    5 | NIC (中断原因且屏蔽打开, 经 ITR 节流) |       21 |

## 语义

- INTC 读寄存器无任何副作用; CPU 进入中断不会自动清 pending, 必须由软件 W1C.
- 固定优先级为线号越小越高: Timer > Disk > Software > Keyboard > RTC > NIC.
- `ENABLE` 与 `STATUS.IE` 是两层显式屏蔽.
- 边沿事件置 pending 锁存位; 设备侧只在该线 pending 未置位时再触发一次新的边沿.
- SSD 完成时先写回完成状态 (release 序), 再向 Disk 线发出边沿回调.
- 键盘控制器在输出字节成功入队且 `IRQ_ENABLE=1` 时向 Keyboard 线发出边沿.
- RTC 在匹配中断状态 `MIS` 由 0 变 1 时向 RTC 线发出边沿.
- NIC 在中断原因置位且屏蔽打开、经 ITR 合并节流后向 NIC 线发出边沿.

结合 `STATUS.IE` 采样的规则、向量表与 trap 流程见 [CPU 状态与特权](../architecture/cpu-system.md).
