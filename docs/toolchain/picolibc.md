# picolibc Wind 平台层

picolibc 的 Wind 移植位于独立仓库 `.repos/picolibc` (picolibc-wind fork). 它提供 Wind 机器层、软浮点实现、
基础 C 库/stdio, 以及 POSIX 风格 socket 接口. 本页说明平台层组成、裸机与 wdos 两种链接方式及限制.

## 机器层与头文件

- `libc/machine/wind/softfloat.c` / `softfloat_core.c`: `__adddf3` 等软浮点入口;
- `libc/machine/wind/multi3.c`: `__multi3` 运行时辅助函数 (Wind LLVM 后端不支持 i128 运算);
- `libos/semihost/machine/wind/wind_io.c`: 终端输出 (`MMIO +0x0000`);
- `libos/semihost/machine/wind/wind_os.c`: 时钟与 POSIX 时间/进程桩;
- `libos/semihost/machine/wind/wind_close.c` / `wind_socket.c`: POSIX socket/close/inet/DNS 接口, 见下文;
- `libc/include/sys/socket.h`、`netinet/in.h`、`arpa/inet.h`、`netdb.h`: POSIX 网络头文件;
- `scripts/windcc.py`: Meson 使用的编译器驱动, 读取 `WIND_CLANG_RESOURCE_DIR` 传入 `-resource-dir`.

## 裸机 POSIX socket 接口

`libos/semihost/machine/wind/wind_socket.c` 直接调用 `Firmware/Network` 的 `wind_*` 网卡/协议栈 API,
不经过 syscall; `wind_close.c` 通过 hook 让 socket fd (从 1000 起编号) 的 `close()` 正确关闭网络栈 socket.

| 类别     | 接口                                                                                                                                                        |
|----------|-------------------------------------------------------------------------------------------------------------------------------------------------------------|
| socket   | `socket`, `bind`, `listen`, `accept`, `connect`, `send`, `recv`, `sendto`, `recvfrom`, `shutdown`, `setsockopt`, `getsockopt`, `getsockname`, `getpeername` |
| 地址转换 | `inet_aton`, `inet_addr`, `inet_ntoa`, `inet_pton`, `inet_ntop`, `htons`/`htonl`/`ntohs`/`ntohl`                                                            |
| 名字解析 | `getaddrinfo`, `freeaddrinfo`, `gai_strerror`, `gethostbyname`                                                                                              |

- `socket()` 首次调用时自动 `wind_net_init()` 并在未配置 IP 时执行 DHCP (`wind_dhcp_acquire(8000)`);
  若程序先调用 `wind_net_set_config()` 设置静态配置则跳过 DHCP.
- 支持 IPv4 TCP/UDP、`AF_INET`、`SOCK_STREAM`/`SOCK_DGRAM`; 地址结构使用标准网络字节序 (`sockaddr_in`).
- `getsockname`/`getpeername` 在 C POSIX 层返回 `ENOSYS`; `shutdown` 仅 `SHUT_RDWR` 关闭 socket,
  其他模式返回 `ENOSYS`; `setsockopt` 仅接受 `SO_REUSEADDR`/`SO_BROADCAST`/`SO_KEEPALIVE` 空操作.
- `settimeout`/select/poll 不存在; 所有 socket 操作为阻塞语义.
- 裸机程序需要将 `Firmware/Network` 的 C 对象与 `wind_net_asm.asm`、picolibc 的
  `crt0-semihost.o`/`libc.a`/`libsemihost.a`/`libos-fallback.a` 一起链接:

```powershell
build/windld.exe -T .repos/picolibc/scripts/wind.ld -o app.img -e _start `
  crt0-semihost.o app.rwo wind_nic.rwo net_*.rwo wind_net_asm.rwo `
  libc.a libsemihost.a libos-fallback.a
```

`Firmware/Network/picolibc_network_demo.c` 与 `run_picolibc_network_test.py` 验证上述链路:
DHCP、DNS (`getaddrinfo`/`gethostbyname`)、TCP/UDP 出站与端口映射入站收发. CTest 名 `picolibc_network_test`.

## wdos 平台层

wdos 下的 picolibc 程序使用 `Examples/wdos/libc/wdos_socket.c` 的同名 POSIX 接口, 通过 wdos socket/resolve
syscall 访问内核协议栈, 调用约定与限制见 [wdos picolibc](../wdos/picolibc.md).

## 资源目录

clang 的默认 resource-dir 不可用时, 可通过环境变量 `WIND_CLANG_RESOURCE_DIR` 传给 `Examples/wdos/build.py`
与 picolibc 的 `windcc.py`; 也可在 CMake 构建中传 `-DLLVM_RESOURCE_DIR=<path>`.
