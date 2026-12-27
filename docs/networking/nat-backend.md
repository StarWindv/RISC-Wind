# NAT 后端与网卡后端

网卡后端由 `config.bin` 的 `nic_backend` (偏移 `0x630`) 选择:

| 值 | 名称     | 行为                                                   |
|---:|----------|--------------------------------------------------------|
|  0 | none     | 无后端, 链路 down, guest 网络不可用                    |
|  1 | loopback | 发送帧直接送回接收路径 (无 DHCP/ARP 应答)              |
|  2 | udp-vnet | 通过阻塞 UDP socket 交换带 FCS 的线帧 (需显式绑定端口) |
|  3 | nat      | 用户态 NAT, 使用宿主 socket 与后台工作线程             |

`config.bin` 字段表见 [配置文件](../architecture/config.md).

## user-mode NAT

NAT 后端在模拟器进程内建立后台线程, 使用宿主 socket 实现:

- 网关 ARP 应答; DHCP 服务器 (DISCOVER/OFFER/REQUEST/ACK/NAK), 默认分配 `192.168.76.2/24`,
  网关/DNS 为 `192.168.76.1`;
- 网关 DNS 代理 (UDP 53 -> 上游 `nat_dns_ip:nat_dns_port`);
- 网关本地 ICMP echo 应答; 外部 ICMP echo 通过宿主 `IcmpSendEcho`;
- UDP 出站流映射与响应转发;
- TCP 出站代理/入站代理 (握手、窗口、重传、半关闭由代理与宿主 socket 维护);
- 按 `port_map` 将宿主端口映射到 guest UDP/TCP 服务.

相关配置默认值:

| 字段                              | 默认值                                                     |
|-----------------------------------|------------------------------------------------------------|
| `nic_mac`                         | `02:00:00:00:00:01` (须为单播)                             |
| `nat_guest_ip`                    | `192.168.76.2`                                             |
| `nat_gateway_ip`                  | `192.168.76.1`                                             |
| `nat_netmask`                     | `255.255.255.0`                                            |
| `nat_dns_ip` / `nat_dns_port`     | NAT DNS 代理的上游 DNS 地址/端口; 0 -> 自动取宿主 DNS / 53 |
| `vnet_bind_ip` / `vnet_bind_port` | `127.0.0.1` / 0 (udp-vnet 须显式非 0)                      |

选中 NAT 后端且端口映射为空时只占用回环唤醒 socket 与临时出站 socket.

### DNS 代理与参数语义

- guest 始终把 DNS 查询发给 DHCP 下发的网关地址 `nat_gateway_ip:53`; NAT 代理再把查询转发到
  `nat_dns_ip:nat_dns_port` (上游解析器). 正常联网时不要设置 `--nat-dns-ip`/`--nat-dns-port`, 留空即可自动使用宿主 DNS.
- `--port-map udp:9898:53` 是**宿主到 guest 的入站映射** (宿主端口 9898 -> guest 端口 53),
  用于 guest 自己运行 DNS 服务; 它与 guest 出站 DNS 解析无关, 也不是“把 guest 的 DNS 请求映射到宿主”.
- 如果 `nat_dns_ip` 是回环地址 (如 `127.0.0.1`) 且 `nat_dns_port` 与某个 UDP 端口映射的宿主端口相同,
  上游查询会打到 NAT 自己监听的 UDP socket 并绕回 guest. 模拟器会检测这种遮蔽并回退到宿主 DNS, 同时打印:
  ```text
  [NIC] NAT DNS upstream 127.0.0.1:9898 is shadowed by a UDP port map on host port 9898; using host DNS 198.18.0.2:53 instead
  ```
- Lua/WDOS 出现 `temporary failure in name resolution` 时先检查:
  1. `config.bin` 的 `nic_backend` 是否为 `3` (构建 `build.py` 时传入 `--nic-backend nat`; 默认构建是 `none`);
  2. 是否误配了 `--nat-dns-ip`/`--nat-dns-port`; 删除这两个参数改用宿主 DNS, 或指向真实可达的上游解析器;
  3. 宿主是否能解析该域名, 以及 UDP 端口映射是否与上游 DNS 端口冲突.

## 端口映射

端口映射项格式 (`config.bin` `0x6A0` 起, 最多 16 项):

```text
proto:host_port:guest_port[:guest_ip]
```

- `proto`: `tcp` 或 `udp`;
- `host_port` / `guest_port`: 1..65535;
- `guest_ip` 省略或 0 时使用 `nat_guest_ip`;
- 重复的 (协议, 宿主端口) 在配置解析时报错.

命令行入口:

```powershell
python Scripts/make_runable_img.py --nic-backend nat `
  --port-map tcp:8080:80 --port-map udp:2053:53 `
  app.img bootloader.img .temp/run

python Examples/wdos/build.py --out .temp/wdos_net --nic-backend nat `
  --port-map tcp:8080:80
```

`--dns-ip`/`--dns-port` (生成工具的 `--nat-dns-ip`/`--nat-dns-port`) 只用于指定自定义上游 DNS;
默认留空时自动使用宿主 DNS. 若自定义上游运行在宿主另一些端口 (例如本地 `127.0.0.1:5353` 的 DNS 服务),
需确保该端口没有被 UDP 端口映射占用.

端口绑定失败时模拟器启动失败并打印具体原因, 不自动改用其它端口:

```text
[NIC] failed to initialize configured backend: cannot bind udp host port 5353: address already in use (WSA 10048)
```

Windows 上 UDP 5353 常被 mDNS/Bonjour 占用; 上例改用 2053. 同理应避免复用已被占用的宿主端口.

## udp-vnet

`udp-vnet` 在两个端口的 UDP socket 之间转发带 FCS 的线帧, 适合把模拟器接入自定义虚拟链路;
绑定地址 `vnet_bind_ip`/`vnet_bind_port` 必须显式配置, 对端 `vnet_peer_ip`/`vnet_peer_port` 为 0 表示不主动发送.
该后端不提供 DHCP, guest 需自行静态配置 IP (裸机 `wind_net_set_config`) 或接入提供 DHCP 的对端.

## 相关测试

```powershell
ctest --test-dir build -R "nic_test|nic_nat_test|network_demo_test" --output-on-failure
```

- `nic_test`: 硬件寄存器、描述符环、过滤、校验和、统计、中断与 UDP vnet 互通;
- `nic_nat_test`: ARP、DHCP、ICMP、DNS 代理、UDP 映射、TCP 代理与入站映射;
- `network_demo_test`: Guest 协议栈在 NAT 后端下完成 DHCP/ARP/DNS/UDP/TCP 与入站收发.
