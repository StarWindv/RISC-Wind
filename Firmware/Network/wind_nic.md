# RISC-Wind 网卡驱动 `wind_nic.c`

硬件寄存器、描述符与过滤/校验和语义见 [`../../arch-guide.md`](../../arch-guide.md) 2.7 节.
`wind_nic.c` / `wind_nic.h` 是 Supervisor 侧 guest 驱动, MMIO 基址由启动信息块 `0x18` 读取
(网卡窗口 `+0x6000`), `wind_net_asm.asm` 提供 `TRAP WAIT` 等待封装.

## 资源与环

- RX / TX 描述符环各 32 项, 环基址在初始化时动态按 16 字节对齐 (链接器默认只保证 8 字节对齐);
- RX / TX 缓冲区各 32 × 1536 字节池; RX 缓冲区容量足以容纳单个最大以太网帧, 因此期望单描述符成帧,
  驱动仍检查 EOP/ERR 标志;
- 驱动使能 `TX_ENABLE | RX_ENABLE | BROADCAST`, 中断屏蔽为 RX/RXO/LSC/EERR, 并使能 INTC NIC 线 (line 5);
  TX 不发 TXDW 中断, 发送后轮询 TX_HEAD 与描述符 DD/ERR 完成.

## API

| 函数 | 说明 |
|---|---|
| `wind_nic_init(flags)` | 复位并配置环/缓冲区池、使能收发与 INTC 线, 可重复调用 (幂等) |
| `wind_nic_send(frame, length)` | 复制帧到 TX 缓冲区池, 提交描述符并等待完成; 返回 0 或负错误码 |
| `wind_nic_receive(buffer, capacity, *out_length)` | 非阻塞取出一个已收帧并回收/重发 RX 描述符; 返回 1/0/-1 |
| `wind_nic_wait_interrupt()` | 执行 `TRAP WAIT` (IE=0 时仅挂起至 INTC 有使能 pending 线) |
| `wind_nic_irq_ack()` | 清 NIC 中断原因与 INTC NIC pending |
| `wind_nic_link_up()` / `wind_nic_mac_address()` / `wind_nic_rx_pending()` | 状态查询 |

协议栈通过 `wind_net_poll_once()` 结合 NIC 中断与时钟 one-shot 定时器实现阻塞等待与超时,
不使用前台忙等.
