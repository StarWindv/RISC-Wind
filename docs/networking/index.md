# 网络

| 文档                                          | 内容                                                                              |
|-----------------------------------------------|-----------------------------------------------------------------------------------|
| [Guest 协议栈](guest-stack.md)                | `Firmware/Network` 的 ARP/IPv4/ICMP/UDP/TCP/DHCP/DNS/协议栈与 `wind_*` socket API |
| [NAT 后端与网卡后端](nat-backend.md)          | loopback/udp-vnet/user-mode NAT、端口映射、启动失败排查                           |
| [picolibc POSIX sockets](picolibc-sockets.md) | 裸机直连网卡库与 wdos syscall 两条路径的 POSIX socket 使用方法                    |
| [Lua socket 模块](lua-socket.md)              | wdos `/lua.img` 内置 `require("socket")` 的 API、实现方式与限制                   |

硬件寄存器与 guest 网卡驱动见 [网卡设备](../devices/nic.md).
