# 系统调用 ABI

程序通过 `TRAP SOFT` 发起系统调用 (常量见 `Examples/wdos/include/wdos_abi.h`):

- `NR1` = 调用号, `NR2..NR6` = 参数 0..4, 返回值写回 `NR1` (错误为负的 `WDOS_E*`);
- trap 处理保存/恢复除 `NR1` 外的寄存器, `LR` 和 `TPR` 在返回时保持不变, C 代码可直接以普通函数调用形式使用;
- 普通 C 程序链接 `runtime/program_syscall.asm` 获得 `long wdos_syscall(number, arg0..arg4)`;
  picolibc 程序由 `libc/wdos_start.asm` 提供同名包装;
- 每个程序最多同时打开 16 个文件 (fd 从 3 开始); socket fd 从 `WDOS_SOCKET_FD_BASE (1000)` 起编号, 与文件 fd 不冲突.

## 调用号

| 调用号 | 名称        | 参数与语义                                                                           |
|-------:|-------------|--------------------------------------------------------------------------------------|
|      0 | `exit`      | 结束程序, 参数 0 为退出状态                                                          |
|      1 | `open`      | 打开/创建文件 (`WDOS_O_*` 标志), 返回 fd                                             |
|      2 | `read`      | 读文件或 stdin (fd 0)                                                                |
|      3 | `write`     | 写文件或 stdout/stderr (fd 1/2)                                                      |
|      4 | `close`     | 关闭文件或 socket fd                                                                 |
|      5 | `lseek`     | 设置文件偏移                                                                         |
|      6 | `brk`       | 查询或调整程序堆顶                                                                   |
|      7 | `unlink`    | 删除文件                                                                             |
|      8 | `ftruncate` | 修改已打开文件长度 (`arg0`=fd, `arg1`=新长度)                                        |
|      9 | `ioctl`     | 终端控制 (`arg0`=fd, `arg1`=请求, `arg2`=参数)                                       |
|     10 | `rename`    | 重命名/移动文件或目录 (`arg0`=oldpath, `arg1`=newpath)                               |
|     11 | `stat`      | 查询路径元数据 (`arg0`=path, `arg1`=`WdosFileStat*`)                                 |
|     12 | `readdir`   | 读取目录项 (`arg0`=inode, `arg1`=index, `arg2`=`WdosDirEntry*`)                      |
|     13 | `time`      | 读取 RTC 墙上时间 (`arg0`=`WdosTime* {seconds, nanoseconds}`)                        |
|     14 | `socket`    | 创建 socket (`arg0`=`WDOS_SOCK_STREAM`/`DGRAM`), 返回 `1000+fd`                      |
|     15 | `bind`      | 绑定 (`arg0`=fd, `arg1`=ip, `arg2`=port)                                             |
|     16 | `listen`    | 监听 (`arg0`=fd, `arg1`=backlog)                                                     |
|     17 | `accept`    | 阻塞接受 (`arg0`=fd, `arg1`=uint64 ip 指针, `arg2`=uint64 port 指针)                 |
|     18 | `connect`   | 连接 (`arg0`=fd, `arg1`=ip, `arg2`=port)                                             |
|     19 | `send`      | 发送 (`arg0`=fd, `arg1`=buffer, `arg2`=length)                                       |
|     20 | `recv`      | 接收 (`arg0`=fd, `arg1`=buffer, `arg2`=length)                                       |
|     21 | `sendto`    | UDP 发送 (`arg0`=fd, `arg1`=buffer, `arg2`=length, `arg3`=ip, `arg4`=port)           |
|     22 | `recvfrom`  | UDP 接收 (`arg0`=fd, `arg1`=buffer, `arg2`=length, `arg3`=ip 指针, `arg4`=port 指针) |
|     23 | `resolve`   | DNS 解析 (`arg0`=域名字符串, `arg1`=uint64 ip 输出指针)                              |
|     24 | `mkdir`     | 创建单级目录 (`arg0`=path; 忽略 mode, wdos 无权限检查)                               |
|     25 | `rmdir`     | 删除空目录 (`arg0`=path)                                                             |
|     26 | `utime`     | 设置 atime/mtime (`arg0`=path, `arg1`=atime 秒, `arg2`=mtime 秒)                     |

`WdosFileStat` 与 `WdosDirEntry` 末尾包含 `atime`/`mtime`/`ctime` (Unix 秒); `stat` 和 `readdir` 会填充这些字段.
目录创建/删除、文件创建/写入/截断/删除、重命名等操作会自动更新相应 inode 与父目录时间.

## 时间

`time` syscall 返回基于 RTC `DR` 与时钟秒内相位计算的 UTC 时间 (`WdosTime`).
ext2 的 inode/超级块时间戳也由该 RTC 时钟驱动; picolibc 的 `gettimeofday`/`clock_gettime`/`time`/`stat`/`utime`
已接入该实现; RTC 硬件见 [RTC 设备](../devices/rtc.md).

## 网络

第一次 socket 调用会在内核中初始化网卡驱动并自动完成 DHCP; socket fd 使用 1000 起编号, `close` 同时接受文件与 socket fd.
IP 参数为 32-bit 主机序地址 (例如 `127.0.0.1` = `0x7F000001`). `resolve` 使用内核 DNS 客户端查询当前 DHCP 下发的
DNS 服务器, 供 picolibc `getaddrinfo`/`gethostbyname` 与 Lua `socket.dns` 使用.

网络协议栈细节见 [Guest 协议栈](../networking/guest-stack.md), POSIX 封装见 [wdos picolibc](picolibc.md),
Lua 模块见 [Lua socket](../networking/lua-socket.md).

## 终端 ioctl

请求与打包格式定义在 `include/wdos_abi.h`:

- `GET_TERMIOS` 返回和 `SET_TERMIOS` 接受 `flags | (VMIN << 8) | (VTIME << 16)`;
  `flags` 包含 `CANONICAL` 与 `ECHO` 位;
- `GET_WINSIZE` 返回 `(rows << 16) | columns`, 行列由内核每次从终端 MMIO 的只读 `ROWS`/`COLUMNS` 读取,
  宿主非控制台或查询失败时回退 `24x80`.

终端模式由内核保存, 在程序开始与结束 (包括异常结束) 时恢复为规范输入并回显.
原始模式读取在无输入时使用 `TRAP WAIT` 休眠; 带 `VTIME` 超时的等待会临时使用时钟 `COMPARE` 与 INTC Timer 线唤醒,
不占用 CPU 指令步数.
