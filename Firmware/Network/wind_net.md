# RISC-Wind Guest TCP/IP 协议栈与 Socket 库

`Firmware/Network/` 是运行在 Supervisor 态的裸机网络软件, 不依赖 wdos 或宿主 libc.
模块划分:

| 文件 | 内容 |
|---|---|
| `wind_nic.c/.h`, `wind_net_asm.asm` | 网卡驱动 (见 [wind_nic.md](wind_nic.md)) |
| `net_core.c` | 以太网收发、IPv4 输入输出与分片/重组、校验和、轮询与时钟超时等待 |
| `net_arp.c` | ARP 缓存/请求/应答 (阻塞解析) |
| `net_icmp.c` | ICMP echo 应答与 `wind_ping` |
| `net_udp.c` | UDP 发送与每 socket 报文队列 |
| `net_tcp.c` | TCP 状态机 (主动/被动打开、窗口、重传、关闭、TIME_WAIT) |
| `net_socket.c` | 统一 socket 表与 `wind_socket` API |
| `net_dhcp.c` | DHCP 客户端 (DISCOVER/OFFER/REQUEST/ACK/NAK) |
| `net_dns.c` | DNS A 记录查询客户端 |
| `net_demo.c`, `network.ld` | 裸机演示程序与链接脚本 |
| `run_network_test.py` | 裸机演示集成测试脚本 |

## 核心行为

- 初始化: `wind_net_init()` 初始化 NIC 并登记 MAC; `wind_dhcp_acquire(timeout_ms)` 完成 DHCP 并写入
  IP/掩码/网关/DNS; 也可用 `wind_net_set_config(ip, mask, gateway, dns)` 静态配置.
- 路由与 ARP: 同子网直接 ARP 解析目的地址, 跨子网解析网关; 阻塞发送路径内可处理并发接收帧.
- 等待: 无事件时通过 `TRAP WAIT` 挂起; 有超时/TCP 重传定时器时使用时钟 `COMPARE` one-shot 或
  TCP 状态定时器计算等待时间, `wind_net_poll_once(timeout_ms)` 负责驱动接收与定时器.
- TCP 使用 MSS 1460 选项, 支持 8KB 收发缓冲与窗口更新; 对端重传由 ACK 确认机制驱动, 本端按
  RTO (250ms 起指数退避至 4s, 最多 8 次) 重传未确认的 SYN/SYN-ACK/数据/FIN.
- ICMP 支持网关/外部 echo 请求应答; `wind_ping()` 发送 echo 并等待匹配回复 (RTT 毫秒).

## Socket API (`wind_net.h`)

| 函数 | 说明 |
|---|---|
| `wind_socket(type)` | `WIND_NET_SOCK_STREAM` 或 `WIND_NET_SOCK_DGRAM`, 返回 fd 或负错误码 |
| `wind_bind(fd, ip, port)` | 绑定本地地址/端口, port=0 分配临时端口 |
| `wind_listen(fd, backlog)` / `wind_accept(fd, *ip, *port)` | TCP 监听与阻塞接受 |
| `wind_connect(fd, ip, port)` | UDP 设置默认对端; TCP 主动连接 (10s 超时) |
| `wind_send` / `wind_recv` | 阻塞发送/接收; TCP 读到 EOF 返回 0, 对端 RST 返回负错误 |
| `wind_sendto` / `wind_recvfrom` | UDP 指定/获取对端地址 |
| `wind_socket_close(fd)` | UDP 立即释放; TCP 发送 FIN 并异步完成关闭握手 |
| `wind_dns_resolve(name, *ip)` | 使用当前 DNS 服务器解析 IPv4 A 记录 |
| `wind_net_reset_sockets()` | 重置 socket 表 (wdos 在程序边界调用) |

错误码为 `WIND_NET_ERR_*` 负值 (见 `wind_net.h`).

## 演示与测试

`network_demo_test` 构建 `net_demo.c` 与协议栈镜像, 以 `--nic-backend nat` 在模拟器运行, 由
Python 脚本提供本地 DNS 桩、UDP/TCP echo 服务与 NAT 入站客户端, 验证:

- DHCP 获取 `192.168.76.2`/网关/DNS; ARP 解析网关; ping 网关;
- DNS 代理查询; UDP 流映射 (含复用同一映射) 与 TCP 代理 (握手、数据、重传、MSS 分段、FIN);
- NAT 显式端口映射的 UDP/TCP 入站收发.

`wdos_network_test` 在 wdos 内核中复用同一协议栈, 验证 RTC 时间与 socket 系统调用.

`run_internet_demo.py` 手动构建并运行 `internet_demo.c` (需要宿主可访问互联网), 通过 NAT 后端验证
DHCP、对 `1.1.1.1` 的 ICMP echo、`example.com` 的 DNS 解析、TCP HTTP GET 与 UDP DNS 查询.
真实互联网验证不属于 CTest (避免依赖外网):

```powershell
python Firmware/Network/run_internet_demo.py --root . `
  --clang <clang> --windllc <windllc-llvm> --windasm build/windasm.exe `
  --windld build/windld.exe --emulator build/emulator.exe
```
