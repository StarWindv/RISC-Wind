# wdos picolibc 平台层

`/pico_hello.img` 是链接 picolibc 的 Wind C ABI 示例 (`Examples/wdos/examples/hello.c`).

镜像的 `/picolibc/` 包含完整 `libc.a`、`libos-fallback.a`、wdos 平台对象、链接脚本 `wdos_picolibc.ld` 与头文件
`/picolibc/include/`. 平台对象:

| 对象                | 内容                                                                                             |
|---------------------|--------------------------------------------------------------------------------------------------|
| `wdos_picolibc.rwo` | wdos syscall、stdio 流、`fopen`/`fdopen`/`fclose`/`fflush`、退出时全流刷新、`brk`、终端/时间接口 |
| `wdos_socket.rwo`   | POSIX socket API、`inet_*`、`getaddrinfo`/`gethostbyname`                                        |
| `wdos_multi3.rwo`   | `__multi3` (Wind LLVM 后端缺少 i128 支持)                                                        |
| `wdos_start.rwo`    | `_start`, 调用 `wdos_program_start(argc, argv)` 并提供 `wdos_syscall`                            |

宿主上构建 wdos picolibc 程序的流程:

```text
clang 生成 LLVM IR -> windllc-llvm 生成 WindAssembly -> windasm 汇编为 .rwo
  -> windld -T wdos_picolibc.ld 链接平台对象与归档
```

`main(argc, argv)` 由 `wdos_start.asm` 经 `wdos_program_start` 调用, 支持 `printf`/`fopen`/`fread`/`fwrite`/`malloc`
等标准功能, 文件通过 wdos syscall 读写.

## 平台实现细节

`wdos_picolibc.c`:

- `brk`/`sbrk`: 堆通过 wdos `brk` syscall 动态增长, 上限为 `memory_size - 0x100000`;
- `isatty`, `tcgetattr`/`tcsetattr`, `ioctl(TIOCGWINSZ)`, `ftruncate`, `gettimeofday`/`clock_gettime` (RTC 时间);
- 文件与目录: `stat`/`lstat` (含 atime/mtime/ctime), `utime`, `mkdir`, `rmdir`, `opendir`/`readdir`/`closedir`, `mkdtemp`;
  `chmod` 为空操作, 不实施权限检查;
- 跟踪通过 `fopen`/`fdopen` 打开的缓冲流, 在 `exit`/`_exit` 与 `fflush(NULL)` 时刷新所有流 (含 stdout/stderr),
  解决 picolibc 未启用全局流注册表时的输出截断;
- 当前未实现 `fstat` (返回 `EBADF`) 与进程相关接口.

`wdos_socket.c`:

- 头文件 `sys/socket.h`、`netinet/in.h`、`arpa/inet.h`、`netdb.h` 随 `/picolibc/include/` 打包;
- 把 `socket`/`bind`/`listen`/`accept`/`connect`/`send`/`recv`/`sendto`/`recvfrom`/`close`、`inet_*`、
  `getaddrinfo`/`freeaddrinfo`/`gethostbyname` 转发到 wdos syscall (域名解析用 `resolve` syscall);
- socket fd 使用 1000 起编号, `close` 同时处理文件与 socket fd;
- `shutdown(SHUT_RDWR)` 等价关闭; C 层的 `getsockname`/`getpeername` 返回 `ENOSYS`;
  `setsockopt` 只接受 `SO_REUSEADDR`/`SO_BROADCAST`/`SO_KEEPALIVE` 空操作.

没有 wdos 时, picolibc-wind 平台的 `wind_socket.c` 提供同名接口, 直接链接 `Firmware/Network` 网卡库 (不经过 syscall),
由 `picolibc_network_test` 验证. 说明见 [picolibc POSIX sockets](../networking/picolibc-sockets.md) 与
[picolibc Wind 平台层](../toolchain/picolibc.md).

## 手动链接示例

在 wdos 内编译 picolibc 程序时的链接命令见 [wdos 工具链](toolchain.md#在-wdos-内编译-picolibc-程序-cproc--qbe).
