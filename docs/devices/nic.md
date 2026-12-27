# 网卡设备与驱动

## 硬件寄存器

网卡位于 `mmio_base + 0x6000`, 寄存器为 64-bit 对齐访问, 仅 Supervisor 可访问.
单队列实现, 队列块按索引与固定步长 `0x80` 排列, 预留多队列.

### 全局寄存器

|    偏移 | 寄存器            | 访问     | 说明                                                                                                                                                                                   |
|--------:|-------------------|----------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
|  `0x00` | `MAC_ADDR`        | 读写     | MAC 地址低 48 位                                                                                                                                                                       |
|  `0x08` | `CTRL`            | 读写     | bit0 `TX_ENABLE`, 1 `RX_ENABLE`, 2 `PROMISCUOUS`, 3 `ALL_MULTICAST`, 4 `BROADCAST`, 5 `VLAN_STRIP`, 6 `VLAN_FILTER`; bit7 `RESET` (只写自清, 清队列/表/统计/中断状态, 保留 MAC 与链路) |
|  `0x10` | `STATUS`          | 只读     | bit0 `LINK_UP`, bit1 `TX_QUEUE_ENABLED`, bit2 `RX_QUEUE_ENABLED`                                                                                                                       |
|  `0x18` | `ICR`             | 读写 W1C | 中断原因位图; 读无副作用, 写 1 清除                                                                                                                                                    |
|  `0x20` | `IMS`             | 读写     | 中断屏蔽: 读返回掩码, 写置位                                                                                                                                                           |
|  `0x28` | `IMC`             | 只写     | 写 1 清除掩码位; 读视为设备错误                                                                                                                                                        |
|  `0x30` | `ICS`             | 只写     | 写 1 置位中断原因; 读视为设备错误                                                                                                                                                      |
|  `0x38` | `ITR`             | 读写     | 中断合并节流 (微秒, 0 关闭)                                                                                                                                                            |
|  `0x40` | `CAP`             | 只读     | bit0..7 队列数 (`1`), bit8..15 最大队列数 (`4`), bit16..31 队列块步长 (`0x80`)                                                                                                         |
| `0x100` | `UNICAST_TABLE`   | 读写     | 8 项单播精确地址表, 每项 64-bit 低 48 位                                                                                                                                               |
| `0x140` | `MULTICAST_TABLE` | 读写     | 8 项多播精确地址表, 每项 64-bit 低 48 位                                                                                                                                               |
| `0x180` | `MULTICAST_HASH`  | 读写     | 256-bit 多播哈希表 (4 × 64-bit)                                                                                                                                                        |
| `0x200` | `QUEUE[q]`        | 读写     | 队列控制块, `q * 0x80`; 仅 q < CAP 队列数有效                                                                                                                                          |
| `0x400` | `VLAN_FILTER`     | 读写     | 4096-bit VLAN 过滤位图 (64 × 64-bit, 按 VID 索引)                                                                                                                                      |
| `0x600` | `STATS`           | 只读     | 统计寄存器组                                                                                                                                                                           |

### 队列控制块

|   偏移 | 寄存器        | 说明                                             |
|-------:|---------------|--------------------------------------------------|
| `0x00` | `RX_BASE`     | 接收描述符环客户机物理基址, 16 字节对齐          |
| `0x08` | `RX_COUNT`    | 描述符数量, 2 的幂 8..4096                       |
| `0x10` | `RX_BUF_SIZE` | 每个接收缓冲区字节数 (1..65535)                  |
| `0x18` | `RX_HEAD`     | 只读, 硬件已消费/写回的描述符计数                |
| `0x20` | `RX_TAIL`     | 读写, 软件发布的描述符计数, 未消费数不超过 COUNT |
| `0x28` | `RX_CTRL`     | bit0 `ENABLE`                                    |
| `0x30` | `TX_BASE`     | 发送描述符环基址, 16 字节对齐                    |
| `0x38` | `TX_COUNT`    | 发送描述符数量, 2 的幂 8..4096                   |
| `0x40` | `TX_HEAD`     | 只读, 硬件已消费描述符计数                       |
| `0x48` | `TX_TAIL`     | 读写, 软件发布的描述符计数                       |
| `0x50` | `TX_CTRL`     | bit0 `ENABLE`                                    |
| `0x58` | `CSUM_CTRL`   | bit0 `TX_ENABLE`, bit1 `RX_ENABLE`               |

### 描述符

描述符 16 字节, 环 16 字节对齐. Word0 为缓冲区客户机物理地址; Word1:

| 位     | 含义                                   |
|--------|----------------------------------------|
| 0..15  | `LEN`                                  |
| 16     | `EOP`                                  |
| 17     | `RS`                                   |
| 18     | `ERR`                                  |
| 19     | `CSUM_ERR`                             |
| 20     | `VLAN`                                 |
| 21     | `VLAN_STRIPPED`                        |
| 22     | `OVF`                                  |
| 23     | `CSUM_OK`                              |
| 24..31 | `CSUM_START`                           |
| 32..39 | `CSUM_OFFSET`                          |
| 40..41 | `CSUM_TYPE` (0 无, 1 IP, 2 TCP, 3 UDP) |
| 42..57 | `VLAN_TCI`                             |
| 63     | `DD` (descriptor done)                 |

接收描述符状态位写在 EOP 描述符上.

### DMA 与帧处理

- DMA 地址检查 `[addr, addr+len)`: 加法不溢出, 不越 `memory_size`, 不与 MMIO 窗口相交;
  环基址 16 字节对齐且环范围合法.
- **TX**: 从 `TX_HEAD` 聚合描述符直到 EOP (EOP 描述符提供帧级 CSUM/VLAN 位). `CSUM_CTRL.TX_ENABLE` 时计算并插入
  IP 头校验和与 TCP/UDP 校验和 (IPv4/IPv6 伪首部); VLAN 插入在源 MAC 后加 802.1Q 标签; 不足 60 字节补零并追加
  CRC-32 FCS. 完成后写回 DD (失败置 ERR), 释放序更新 `TX_HEAD`, 再通知后端; 任一描述符 `RS=1` 时置 TXDW, 出错置 EERR.
- **RX**: 后端输入带 FCS 的线帧; 处理顺序为帧长/FCS -> VLAN (过滤位图按 VID, 未打标按 VID 0; 可选剥离) ->
  目的地址 (混杂 / 广播开关 / 全多播 / 精确多播表 OR 256-bit 哈希 / 本机 MAC 与单播表). 多播哈希使用
  IEEE 802.3 CRC-32, 256-bit 索引 `(crc >> 24) & 0xFF`. `CSUM_CTRL.RX_ENABLE` 时验证并回报 `CSUM_OK`/`CSUM_ERR`.
  帧按 `RX_BUF_SIZE` 分散写入多个描述符, 描述符不足时丢弃并置 RXO; 数据与描述符写回后释放序更新 `RX_HEAD`, 再发 RX 中断边沿.
- **中断原因**: bit0 `LSC`, bit1 `EERR`; 队列原因每组 4 位位于 bit `8 + queue*4`: TXDW(+0), RX(+1), RXO(+2).
  原因置位且 `IMS` 屏蔽打开时, 仅在该屏蔽有效状态由 0 变 1 时发 INTC NIC 线 (line 5, 向量 21) 边沿;
  `ITR > 0` 时延迟/合并边沿 (后台定时线程), `ITR = 0` 立即触发.
- **统计寄存器** (`0x600 + idx*8`): 0 RX_PACKETS, 1 RX_BYTES, 2 RX_DROPPED, 3 RX_ERRORS, 4 RX_UNICAST,
  5 RX_MULTICAST, 6 RX_BROADCAST, 7 TX_PACKETS, 8 TX_BYTES, 9 TX_DROPPED, 10 TX_ERRORS.

## 硬件后端

由 `config.bin` 的 `nic_backend` 选择:

- **loopback**: 将发送帧直接送回接收路径;
- **udp-vnet**: 通过阻塞 UDP socket 交换带 FCS 的线帧;
- **user-mode NAT** (默认): 进程内后台线程用宿主 socket 实现 ARP/DHCP/DNS 代理/ICMP echo/UDP 流映射/TCP 代理,
  并按 `port_map` 显式映射入站端口.

后端配置、端口映射与启动错误见 [NAT 后端](../networking/nat-backend.md).

## Guest 驱动 `Firmware/Network/wind_nic.c`

- MMIO 基址从启动信息块 `0x18` 读取 (网卡窗口 `+0x6000`), `wind_net_asm.asm` 提供 `TRAP WAIT` 等待封装.
- RX / TX 描述符环各 32 项, 环基址在初始化时动态按 16 字节对齐 (链接器默认只保证 8 字节对齐).
- RX / TX 缓冲区各 32 × 1536 字节池; RX 缓冲区容量足以容纳单个最大以太网帧, 驱动仍检查 EOP/ERR 标志.
- 驱动使能 `TX_ENABLE | RX_ENABLE | BROADCAST`, 中断屏蔽为 RX/RXO/LSC/EERR; INTC NIC 线 (line 5)
  仅在 `wind_net_poll_once()` 等待网络事件期间临时使能并在返回时恢复, 初始化时保持关闭并清理 pending,
  避免空闲期间到达的帧让键盘等无关的 `TRAP WAIT` 立即返回而忙等;
  TX 不发 TXDW 中断, 发送后轮询 `TX_HEAD` 与描述符 DD/ERR 完成.

| 函数                                                                      | 说明                                                                 |
|---------------------------------------------------------------------------|----------------------------------------------------------------------|
| `wind_nic_init(flags)`                                                    | 复位并配置环/缓冲区池、使能收发并关闭 INTC NIC 线, 可重复调用 (幂等) |
| `wind_nic_send(frame, length)`                                            | 复制帧到 TX 缓冲区池, 提交描述符并等待完成; 返回 0 或负错误码        |
| `wind_nic_receive(buffer, capacity, *out_length)`                         | 非阻塞取出一个已收帧并回收/重发 RX 描述符; 返回 1/0/-1               |
| `wind_nic_wait_interrupt()`                                               | 执行 `TRAP WAIT` (IE=0 时仅挂起至 INTC 有使能 pending 线)            |
| `wind_nic_irq_ack()`                                                      | 清 NIC 中断原因与 INTC NIC pending                                   |
| `wind_nic_link_up()` / `wind_nic_mac_address()` / `wind_nic_rx_pending()` | 状态查询                                                             |

协议栈通过 `wind_net_poll_once()` 结合 NIC 中断与时钟 one-shot 定时器实现阻塞等待与超时, 不使用前台忙等.
协议栈与 socket API 见 [Guest 协议栈](../networking/guest-stack.md).
