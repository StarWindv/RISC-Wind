# picolibc POSIX sockets

picolibc 的 Wind 平台层提供标准 POSIX socket 头文件与实现, 有两条路径:

- **裸机 (无 wdos)**: picolibc-wind 的 `wind_socket.c` 直接调用 `Firmware/Network`, 不经过 syscall;
- **wdos 内**: `Examples/wdos/libc/wdos_socket.c` 把同名接口转发到 wdos socket/resolve syscall.

平台层内部组成见 [picolibc Wind 平台层](../toolchain/picolibc.md); wdos 平台细节见 [wdos picolibc](../wdos/picolibc.md).

## 头文件与接口

随 picolibc 提供 `sys/socket.h`、`netinet/in.h`、`arpa/inet.h`、`netdb.h`:

- `socket`, `bind`, `listen`, `accept`, `connect`, `send`, `recv`, `sendto`, `recvfrom`, `close`;
- `inet_aton`, `inet_addr`, `inet_ntoa`, `inet_pton`, `inet_ntop`, `htons`/`htonl`/`ntohs`/`ntohl`;
- `getaddrinfo`, `freeaddrinfo`, `gai_strerror`, `gethostbyname`.

示例:

```c
int fd = socket(AF_INET, SOCK_STREAM, 0);
struct sockaddr_in target;
memset(&target, 0, sizeof(target));
target.sin_family = AF_INET;
target.sin_port = htons(80);
inet_pton(AF_INET, "127.0.0.1", &target.sin_addr);
if (connect(fd, (const struct sockaddr *)&target, sizeof(target)) == 0) {
    send(fd, "GET / HTTP/1.0\r\n\r\n", 18, 0);
    char buffer[256];
    ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
    (void)n;
}
close(fd);
```

## 裸机链接

裸机程序把 `Firmware/Network` 的 C 对象 (`wind_nic.c` + `net_*.c`)、`wind_net_asm.asm` 与 picolibc 的
`crt0-semihost.o`、`libc.a`、`libsemihost.a`、`libos-fallback.a` 一起按 `.repos/picolibc/scripts/wind.ld` 链接.
`wind_close.c` 接管 socket fd (从 1000 起) 的 `close()`, 其他 fd 保持无操作语义.

- 首次 `socket()` 自动初始化 NIC 并在未配置 IP 时执行 DHCP; 调用 `wind_net_set_config()` 可先设置静态地址.
- 若程序只有 `close()` 而不使用 socket, 不会引入网络库依赖.
- `Firmware/Network/run_picolibc_network_test.py` 构建并运行 `picolibc_network_demo.c`, 验证 DHCP、DNS、
  TCP/UDP 出站与端口映射入站; CTest 名 `picolibc_network_test`.

## 限制

- 仅 IPv4 与 TCP/UDP; `AF_INET6` 等不支持.
- `getsockname`/`getpeername` 返回 `ENOSYS`; `shutdown` 仅 `SHUT_RDWR` 关闭, 其他模式返回 `ENOSYS`;
  `setsockopt` 只接受 `SO_REUSEADDR`/`SO_BROADCAST`/`SO_KEEPALIVE` 空操作.
- 无 select/poll 与非阻塞模式; socket 调用为阻塞语义, 无超时参数.
- wdos 下 socket fd 使用 `1000+` 编号; wdos `close` 同时支持文件与 socket fd.
