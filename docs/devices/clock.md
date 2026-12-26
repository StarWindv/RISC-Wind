# 时钟设备

位于 `mmio_base + 0x1000`, 仅 Supervisor 可访问, 寄存器为 64-bit 对齐访问:

|   偏移 | 寄存器      | 访问 | 说明                                                                       |
|-------:|-------------|------|----------------------------------------------------------------------------|
| `0x00` | `FREQUENCY` | 读写 | 晶振频率 (Hz)                                                              |
| `0x08` | `CONTROL`   | 读写 | bit0 启用; bit1 写 1 复位计数器 (自清零); bit2 允许定时器中断 (IRQ_ENABLE) |
| `0x10` | `TICKS`     | 只读 | 启用后按宿主单调时钟累计的 tick 数                                         |
| `0x18` | `COMPARE`   | 读写 | 定时器比较值; 写入即武装一次 one-shot                                      |

定时器语义:

- 当计数器启用且 `CONTROL.IRQ_ENABLE=1` 且已武装且 `TICKS >= COMPARE` 时, 设备向 INTC 的 Timer 线
  (line 0, 向量 16) 产生一次边沿事件并解除武装; 多次触发需软件重新写 `COMPARE` 武装.
- `COMPARE` 基于宿主单调时钟异步触发; 确定性测试可用 INTC 的 `TRIGGER` 寄存器.
- 软件通常先读取 `TICKS`, 写 `COMPARE = TICKS + delta`, 再用 `TRAP WAIT` 等待中断或在 `STATUS.IE=0` 下等待唤醒.
  等待结束后清理时钟 pending 与 INTC pending.

初始化示例:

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

寄存器与中断语义见 [中断控制器](interrupt-controller.md) 与 [CPU 状态与特权](../architecture/cpu-system.md).
