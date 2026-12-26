# 设备

MMIO 窗口布局与访问规则见 [架构: MMIO](../architecture/mmio.md). 每个设备占 `0x1000` 字节窗口.

| 设备              | 偏移                  | 中断线 / 向量         | 文档                                    |
|-------------------|-----------------------|-----------------------|-----------------------------------------|
| 终端 `Terminal`   | `+0x0000`             | 无                    | [终端](terminal.md)                     |
| 时钟 `Clock`      | `+0x1000`             | INTC line 0 / 向量 16 | [时钟](clock.md)                        |
| MMU 配置          | `+0x2000`             | 无                    | [内存与 MMU](../architecture/memory.md) |
| 中断控制器 `INTC` | `+0x3000`             | 无                    | [中断控制器](interrupt-controller.md)   |
| 键盘控制器        | `+0x4000`             | INTC line 3 / 向量 19 | [键盘](keyboard.md)                     |
| RTC               | `+0x5000`             | INTC line 4 / 向量 20 | [RTC](rtc.md)                           |
| 网卡 `NIC`        | `+0x6000`             | INTC line 5 / 向量 21 | [网卡](nic.md)                          |
| SSD 块设备        | 非 MMIO (`TRAP DISK`) | INTC line 1 / 向量 17 | [SSD](ssd.md)                           |
