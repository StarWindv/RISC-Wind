# 启动与镜像

## `RWINDIMG` 镜像格式

汇编器/链接器输出镜像容器 (小端序), 包含头部、段表与已初始化段数据.

头部 (32 字节):

|   偏移 | 大小 | 字段                       |
|-------:|-----:|----------------------------|
| `0x00` |    8 | magic, 固定为 `"RWINDIMG"` |
| `0x08` |    4 | version = 1                |
| `0x0C` |    4 | segment_count              |
| `0x10` |    8 | entry_address              |
| `0x18` |    8 | 保留, 填 0                 |

段表项 (每项 32 字节):

|   偏移 | 大小 | 字段                                                   |
|-------:|-----:|--------------------------------------------------------|
| `0x00` |    8 | start_address, 客户机物理起始地址                      |
| `0x08` |    8 | length, 段字节长度                                     |
| `0x10` |    8 | file_offset, 数据在文件中的偏移 (BSS 段为 0)           |
| `0x18` |    4 | flags: R=1, W=2, X=4, BSS=8, OCCUPIES_FILE=16, USER=32 |
| `0x1C` |    4 | 保留, 填 0                                             |

- 段数据紧跟在段表之后按段表顺序存放; 已初始化段数据负载按 8 字节对齐填充; BSS 段不写入数据.
- `USER=32` 表示该段映射为 MMU 用户可访问区域 (映射到 MMU 权限 USER=8); 未设置段仅 Supervisor 可访问.
- 汇编器语法: `@[code]` 默认 RX, `@[code(user=true)]` 带 USER 标志; `@[data(..., permission="...")]`
  权限字符串由 `r/w/x/u` 组合; BSS (`init=false`) 仍要求读写位且可带 `u`.
- 可重定位目标 `RWINDOBJ` 与 linker script 用法见 [WindAssembly 目标与链接](../programming/windassembly/objects-and-linking.md).

## BooterLoader 启动流程

模拟器入口读取 `config.bin`, 装载 BootLoader 到 `bootloader_load_address`, 写入启动信息块后设置 `NIP = reset_vector` 启动 CPU:

```text
emulator.exe <config.bin> [--disk <ssd.img>] [--max-steps <n>]
  -> BooterLoader 校验 config.bin 并登记 BootLoader 段权限
  -> 初始化终端/键盘/INTC/RTC/NIC 等 MMIO 设备
  -> 向 guest 物理地址 0x0000 写入启动信息块
  -> 可选装载键盘控制器固件
  -> 设置 NIP=reset_vector 开始执行 CPU
```

`config.bin` 字段与校验规则见 [配置文件](config.md).

### 启动信息块

BooterLoader 在 guest 物理地址 `0x0000` 写入 64 字节启动信息块:

|   偏移 | 大小 | 字段                                             |
|-------:|-----:|--------------------------------------------------|
| `0x00` |    8 | magic, 固定为 `"WINDBOOT"`                       |
| `0x08` |    8 | version = 1                                      |
| `0x10` |    8 | `memory_size`                                    |
| `0x18` |    8 | `mmio_base` (实际生效的 MMIO 基址, 已应用默认值) |
| `0x20` |    8 | `mmio_size` (MMIO 窗口总长度, 固定 `0x10000`)    |
| `0x28` |   40 | 保留, 填 0                                       |

BootLoader 与 guest 库通过读取 `0x18` 获取 MMIO 基址, 不假定固定基址.
BootLoader 交接后程序默认处于 Supervisor 态.

## BootLoader 流程

BootLoader 由 WindAssembly 编写并编译为独立固件镜像 (段总长度不超过 4 KiB), 默认链接在 `0x200`, 由配置的
`reset_vector` 指向入口:

1. 初始化栈寄存器, 从启动信息块 `0x18` 读取 `mmio_base`, 初始化时钟 MMIO (`FREQUENCY`, `CONTROL`);
2. 通过终端 MMIO (`mmio_base + 0x0000`) 输出调试横幅;
3. 读取 SSD 逻辑块 0 到头部缓冲区, 解析镜像头部的 `segment_count`、`entry_address` 与段表;
4. 遍历段表: BSS/不占文件段跳过数据复制, 但仍登记段权限; 对占文件段按 8 字节字从磁盘块复制到 `start_address`
   (按需发起 `TRAP DISK READ_D` 并轮询状态字), 复制完成后通过 MMU 配置设备 (`mmio_base + 0x2000`) 登记该段权限
   (R/W/X 来自 flags 低 3 位, IMAGE USER bit5 映射为 MMU USER bit3);
5. 全部段加载完成后跳转到 `entry_address`.

## SSD 与程序镜像

- SSD 以 4096 字节块为单位, 文件前 4 KiB 为元数据块, 逻辑块 0 对应数据区起始块 1.
- 程序镜像从 SSD 逻辑块 0 开始存放; BootLoader 从该块读取下一阶段 `RWINDIMG`.
- wdos 在自身镜像之后存放 ext2 卷, 卷起始块由镜像实际占用块数自动决定; 详见 [wdos 概览](../wdos/index.md).
- 主机打包工具与 `config.bin` 生成方式见 [入门: 第一个程序](../getting-started/first-program.md) 与 [wdos 宿主工具](../wdos/host-tools.md).
