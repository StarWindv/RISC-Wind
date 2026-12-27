# 当前限制

- 单任务, 不支持进程隔离;
- 没有 `fstat`、`fork`/`exec` 等系统调用接口;
- 程序以 Supervisor 态运行, 可直接访问 MMIO;
- 不支持把程序输出重定向到文件;
- 程序装载后不检查段权限的 USER 标志, 也不切换特权级;
- 程序返回前不会自动恢复全部调用者保存寄存器;
- 每个程序最多同时打开 16 个文件; 交互式 stdin 按行读取, 单行长度受内核输入缓冲限制;
- M2-Planet 与 Wind C ABI 调用约定不同, M2 目标文件不能直接链接 picolibc;
  wdos 内用 m2 编译请使用 M2libc, 使用 picolibc 时通过 cproc + qbe 流程或在宿主上构建;
- `fsck` 的检查位图默认支持最大 4 GiB 卷 (`EXT2_CHECK_MAX_BLOCKS = 1 MiB` 块);
- 卷上没有空闲块/inode 时所有写操作返回 "no space left on device"; 卷大小由
  `wdos_mkimage --volume-blocks` 在制作镜像时决定;
- 终端输出不解析光标控制序列, 会原样转发 ANSI 序列;
- 文件系统不实施权限检查, `mkdir` 的 mode 与 `chmod` 均被忽略; 文件时间戳为 32 位秒且无纳秒精度;
- picolibc 平台层未实现 `fstat` (返回 `EBADF`) 与进程相关接口;
- wdos picolibc POSIX socket 层不支持 `getsockname`/`getpeername` (C 层返回 `ENOSYS`), 不强制 `settimeout`,
  无 select/poll/TLS;
- Lua `socket` 模块为 LuaSocket 常用子集: 无 select/poll/TLS, `settimeout` 不改变阻塞语义;
- QuickJS 无进程/线程/动态库, `os.exec`/`os.fork`/`os.waitpid`/`Worker`/`dlopen` 不可用.
