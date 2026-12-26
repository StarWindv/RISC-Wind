# MMIO 与设备布局

## 窗口布局

MMIO 窗口基址来自配置 `mmio_base` (默认 `0x10000000`), 整个窗口长 `0x10000` 字节 (16 个 `0x1000` 字节设备窗口).
若 `mmio_base` 与 RAM 重叠, MMIO 窗口优先, 对应 RAM 被遮蔽. guest 代码应从启动信息块 `0x18` 读取实际 MMIO 基址.

| 基址 + 偏移 | 设备                  | 主要寄存器                                                                                                                                                                   | 文档                                             |
|-------------|-----------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------|
| `+0x0000`   | 终端 `Terminal`       | `+0x00 TX`, `+0x08 STATUS`, `+0x10 ROWS`, `+0x18 COLUMNS`                                                                                                                    | [终端](../devices/terminal.md)                   |
| `+0x1000`   | 时钟 `Clock`          | `+0x00 FREQUENCY`, `+0x08 CONTROL`, `+0x10 TICKS`, `+0x18 COMPARE`                                                                                                           | [时钟](../devices/clock.md)                      |
| `+0x2000`   | MMU 配置              | `+0x00 START`, `+0x08 LENGTH`, `+0x10 PERMISSIONS`, `+0x18 COMMAND`, `+0x20 STATUS`, `+0x28 REGION_COUNT`                                                                    | [内存与 MMU](memory.md)                          |
| `+0x3000`   | 中断控制器 `INTC`     | `+0x00 PENDING`, `+0x08 ENABLE`, `+0x10 CLEAR`, `+0x18 TRIGGER`                                                                                                              | [中断控制器](../devices/interrupt-controller.md) |
| `+0x4000`   | 键盘控制器 `Keyboard` | `+0x00 DATA`, `+0x08 STATUS`, `+0x10 CONTROL`                                                                                                                                | [键盘](../devices/keyboard.md)                   |
| `+0x5000`   | RTC                   | `+0x00 DR`, `+0x08 MR`, `+0x10 LR`, `+0x18 CR`, `+0x20 IMSC`, `+0x28 RIS`, `+0x30 MIS`, `+0x38 ICR`                                                                          | [RTC](../devices/rtc.md)                         |
| `+0x6000`   | 网卡 `NIC`            | `+0x00 MAC_ADDR`, `+0x08 CTRL`, `+0x10 STATUS`, `+0x18 ICR`, `+0x20 IMS`, `+0x28 IMC`, `+0x30 ICS`, `+0x38 ITR`, `+0x40 CAP`, `+0x200 队列块`, `+0x400 VLAN`, `+0x600 STATS` | [网卡](../devices/nic.md)                        |

## 访问规则

- CPU 的 64-bit 访存先检查 MMIO 区域并分派给设备; 所有寄存器按 64-bit 对齐访问, 未映射偏移或只写寄存器被读取触发 MMIO 异常 (向量 3).
- MMIO 只能由 Supervisor 访问; User 访问 MMIO 窗口触发 MMIO 异常 (向量 3).
- 取指不允许来自 MMIO 窗口, 否则触发 MMIO 异常.
- 未映射、未对齐或设备错误进入 [异常流程](cpu-system.md); 设备错误的状态定义见各设备文档.
- 若设备寄存器访问范围跨越 RAM/MMIO 边界, 按总线/设备错误处理.
