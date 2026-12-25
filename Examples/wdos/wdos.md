# wdos: DOS for RISC-Wind

`wdos` 是一个运行在 RISC-Wind 上的小型磁盘操作系统 (Supervisor 态单任务), 目标是提供一个
像真实环境一样的交互式编程/使用环境: 自带 ext2 文件系统驱动、交互式 Shell, 并能从磁盘加载运行
`RWINDIMG` 程序, 而不必每次把测试程序重新交叉编译进启动镜像.

> 虽然也许没那么真实,<br>
> 但是起码可以让我们以一种很复古的方式把系统跑起来

## 1. 目录结构

| 路径                                        | 内容                                                                       |
|---------------------------------------------|----------------------------------------------------------------------------|
| `Examples/wdos/wdos.ld`                     | wdos 内核链接脚本                                                          |
| `Examples/wdos/app.ld`                      | wdos 普通 C 程序默认链接脚本                                               |
| `Examples/wdos/m2.ld`                       | 链接 M2libc 的 M2-Planet 程序默认链接脚本                                  |
| `Examples/wdos/build.py`                    | 一键构建内核、示例程序、guest 工具链与固件并打包 SSD 镜像                  |
| `Examples/wdos/kernel/`                     | 内核 C 源码 (Shell、命令、控制台、程序加载器、磁盘对接等)                  |
| `Examples/wdos/runtime/wdos_runtime.asm`    | trap 向量入口、程序切换辅助、trap/CSR 包装                                 |
| `Examples/wdos/runtime/app_crt0.asm`        | 普通 C 程序启动桩 (`_start`)                                               |
| `Examples/wdos/runtime/m2_crt0.asm`         | 不依赖 M2libc 的 M2 程序最小启动桩                                         |
| `Examples/wdos/runtime/program_syscall.asm` | 普通 C 程序的 `wdos_syscall` 包装                                          |
| `Examples/wdos/libc/`                       | picolibc 的 wdos 平台层、启动与默认链接脚本                                |
| `Examples/wdos/include/wdos_abi.h`          | 程序侧 syscall ABI 常量与约定                                              |
| `Examples/wdos/include/cproc/`              | CProc 内置标准头 (`stdarg.h`/`stddef.h`/`float.h` 等)                      |
| `Examples/wdos/lua/`                        | 镜像内 Lua 测试脚本                                                        |
| `Examples/wdos/quickjs/`                    | QuickJS 兼容层、桩头文件、链接脚本与测试脚本                               |
| `Examples/wdos/examples/`                   | 镜像内示例源码 (`hello.c`, `tiny.c`, `hello.lua`, `hello.js`)              |
| `Examples/wdos/programs/`                   | 示例程序 (`hello.c`, `status.c`, `fault.c`)                                |
| `Examples/wdos/tools/`                      | 宿主工具 `wdos_mkimage`, `wdos_put`, `wdos_get` 与 `wdos_resize` 的 C 源码 |
| `Examples/wdos/tests/`                      | 集成测试脚本 (`wdos_test.cmake` 与多份会话输入)                            |

wdos 使用两个独立提取的驱动库:

- `Firmware/FileSystem/`: ext2 文件系统驱动, 见 [`ext2.md`](../../Firmware/FileSystem/ext2.md);
- `Firmware/Disk/wind_disk.asm`: `TRAP DISK` 的阻塞式 C ABI 封装, 见 [`wind_disk.md`](../../Firmware/Disk/wind_disk.md).

`build.py` 在 `.repos/M2-Planet`、`.repos/picolibc`、`.repos/QBE`、`.repos/lua` 与 `.repos/quickjs` 存在时还会构建 guest 工具链并打包进镜像:
`/m2.img` (M2-Planet)、`/cproc.img` (CProc 前端)、`/qbe.img` (QBE 代码生成器)、
`/lua.img` (由 `.repos/lua/onelua.c` 构建的 Lua 解释器)、`/lua_test.lua`、
`/qjs.img` (由 `.repos/quickjs` 构建的 QuickJS 解释器)、`/qjs_test.js`、
`/windasm.img`、`/windld.img`、`/m2_crt0.rwo`、`/libc-core.rwo`、`/m2.ld`、`/app.ld`、
`/m2libc/` (已统一为 LF 换行)、`/examples/`、`/picolibc/` (`libc.a`、`libos-fallback.a`、
wdos 平台对象 `wdos_picolibc.rwo`/`wdos_multi3.rwo`/`wdos_start.rwo`、
`wdos_picolibc.ld` 以及 `/picolibc/include/` 头文件) 与 `/cproc/include/` 编译器内置头.

## 2. 磁盘布局与启动流程

BootLoader 保持不变. SSD 逻辑块 0 开始存放 wdos 的 `RWINDIMG` 镜像; 镜像按 4 KiB 对齐后,
紧接着是从该块开始的 ext2 卷, 没有固定的分区大小或偏移限制.

wdos 启动后:

1. 从启动信息块读取 `memory_size` 与 `mmio_base`, 初始化终端与键盘;
2. 设置异常向量表 (全部向量指向同一个 trap 入口), 初始化键盘控制器;
3. 读取 SSD 信息包 (`SELECT_D`) 与自身镜像头/段表, 计算镜像占用块数, 得到卷起始块与卷大小;
4. 尝试挂载 ext2 卷; 若卷不存在或未格式化, 提示用户运行 `format`;
5. 进入 Shell.

内核内存布局 (`wdos.ld` 固定):

| 区域       | 地址                                       |
|------------|--------------------------------------------|
| 内核代码   | `0x10000` 起                               |
| 内核数据   | `0x300000` 起                              |
| 内核 BSS   | `0x340000` 起                              |
| 内核栈顶   | `0x500000` (向下增长)                      |
| 程序装载区 | `0x600000` 起, 到 `memory_size - 0x100000` |
| 程序栈     | 内存顶端 (保留 `0x100000`), 向下增长       |

默认 `memory_size` 为 64 MiB (`0x4000000`), 程序堆从装载结束地址开始, 由 `brk` syscall 分配,
上限为 `memory_size - 0x100000`. 默认程序链接脚本 (`app.ld`、`m2.ld`、`wdos_picolibc.ld`) 统一把
`.text` 放在 `0x600000`、`.data`/`.rodata` 放在 `0x1000000`、`.bss` 放在 `0x1200000`,
为代码预留 10 MiB、为数据预留 2 MiB 空间; 大多数程序无需自定义链接脚本.

## 3. Shell 与交互

提示符为 `wdos:<当前路径>> `. 支持:

- 行内编辑: Backspace/Delete 删除; Ctrl+C 取消当前行; Ctrl+D 在空行时退出;
  Ctrl+L 清屏并重绘当前行;
- 命令历史: 上/下方向键 (ESC `[A` / `[B`), 最近 32 条; `history` 查看;
- Tab 补全: 命令名补全 (唯一匹配时补齐并加空格, 多匹配时补全公共前缀);
- 输出重定向: `命令 参数... > 文件` 与 `>> 文件` (追加); 支持双引号包裹参数;
- 命令别名 (`dir`/`chdir`/`md`/`rd`/`del`/`rename`/`copy`/`type`/`edit`/`exec`/`check`/`clear`/`uname`/`halt`).

### 命令一览

| 命令                         | 说明                                               |
|------------------------------|----------------------------------------------------|
| `help [command]`             | 列出命令或查看单个命令用法                         |
| `ls [path]`, `dir [path]`    | 列出目录内容或单个文件信息                         |
| `cd [path]`, `chdir [path]`  | 切换当前目录 (无参数回到 `/`)                      |
| `pwd`                        | 显示当前目录                                       |
| `mkdir [-p] <path>...`, `md` | 创建目录 (`-p` 自动创建父目录)                     |
| `rmdir <path>...`, `rd`      | 删除空目录                                         |
| `rm [-r] <path>...`, `del`   | 删除文件; `-r` 递归删除目录                        |
| `mv <src> <dst>`, `rename`   | 重命名或移动文件/目录 (目标为目录时移入其中)       |
| `cp <src> <dst>`, `copy`     | 复制文件 (目标为目录时放入其中)                    |
| `cat <file>...`, `type`      | 输出文件内容                                       |
| `write [-a] <file>`, `edit`  | 交互式写文本文件, 单独一行 `.` 结束; `-a` 追加     |
| `echo [text]...`             | 输出文本, 常配合 `>`/`>>`                          |
| `run <image>`, `exec`        | 从文件系统加载并运行 `RWINDIMG` 程序               |
| `format [-y] [label]`        | 将当前卷重新格式化为 ext2 (`-y` 跳过确认)          |
| `fsck [-r]`, `check`         | 检查文件系统一致性 (`-r` 原地修复)                 |
| `df`                         | 显示卷块/inode 与内存信息                          |
| `stat <path>`                | 显示文件 inode、类型、权限、大小、链接数、占用字节 |
| `history`                    | 显示命令历史                                       |
| `cls`, `clear`               | 清屏                                               |
| `sync`                       | 写回文件系统缓存                                   |
| `ver`, `uname`               | 显示版本                                           |
| `exit`, `halt`               | 同步并停机 (`HALT`)                                |

每次命令执行后自动 `sync`; Shell 退出时卸载卷.

## 4. 程序模型

wdos 程序是普通的 `RWINDIMG` 镜像, 与其它 Wind 程序相同, 但约定:

- 入口符号 `_start`: 普通 C 程序由 `runtime/app_crt0.asm` 提供, 调用 `long entry(void)`;
  M2 程序由 `runtime/m2_crt0.asm` (无 M2libc) 或 `m2libc/wind/libc-core.asm`+`wind/bootstrap.c` 提供;
  picolibc 程序由 `libc/wdos_start.asm` 提供, 调用 `wdos_program_start(argc, argv)`;
- 加载器进入 `_start` 时 `NR1 = argc`, `NR2 = argv` (标准 C 风格, `argv[argc] == NULL`),
  `TPR` 指向程序栈顶;
- 程序被加载到程序装载区, 使用内存顶端的独立栈, 以 **Supervisor** 态运行;
- 程序返回值放在 `NR1`; 非 0 时 Shell 会打印 `run: program exited with status N`;
- 若程序触发异常 (非法指令/越界访问等), Shell 打印 cause、EPC 与 fault 地址并回到提示符;
- 所有中断/异常向量都指向同一个 trap 入口, 当前版本不在运行用户程序时依赖中断.

### 系统调用 ABI

程序通过 `TRAP SOFT` 发起系统调用 (见 `include/wdos_abi.h`):

- `NR1` = 调用号, `NR2..NR6` = 参数 0..4, 返回值写回 `NR1` (错误为负的 `WDOS_E*`);
- trap 处理会保存/恢复除 `NR1` 外的寄存器, `LR` 和 `TPR` 在返回时保持不变,
  因此 C 代码可直接以普通函数调用形式使用;

| 调用号 | 名称        | 说明                                                   |
|--------|-------------|--------------------------------------------------------|
| 0      | `exit`      | 结束程序, 参数 0 为退出状态                            |
| 1      | `open`      | 打开/创建文件 (`WDOS_O_*` 标志)                        |
| 2      | `read`      | 读文件或 stdin (fd 0)                                  |
| 3      | `write`     | 写文件或 stdout/stderr (fd 1/2)                        |
| 4      | `close`     | 关闭文件                                               |
| 5      | `lseek`     | 设置文件偏移                                           |
| 6      | `brk`       | 查询或调整程序堆顶                                     |
| 7      | `unlink`    | 删除文件                                               |
| 8      | `ftruncate` | 修改已打开文件的长度 (`arg0`=fd, `arg1`=新长度)        |
| 9      | `ioctl`     | 终端控制 (`arg0`=fd, `arg1`=请求, `arg2`=参数)         |
| 10     | `rename`    | 重命名/移动文件或目录 (`arg0`=oldpath, `arg1`=newpath) |

终端 `ioctl` 请求与打包格式定义在 `include/wdos_abi.h`: `GET_TERMIOS` 返回和
`SET_TERMIOS` 接受 `flags | (VMIN << 8) | (VTIME << 16)`, 其中 `flags` 包含
`CANONICAL` 与 `ECHO` 位; `GET_WINSIZE` 返回 `(rows << 16) | columns`, 其中行列由内核每次从
终端 MMIO 的只读 `ROWS`/`COLUMNS` 寄存器读取, 宿主非控制台或查询失败时回退 `24x80`.
终端模式由内核保存, 在程序开始与结束 (包括异常结束) 时恢复为规范输入并回显.
原始模式读取在无输入时使用 `TRAP WAIT` 休眠; 带 `VTIME` 超时的等待会临时使用时钟 `COMPARE`
与 INTC Timer 线唤醒, 不占用 CPU 指令步数.

普通 C 程序可链接 `runtime/program_syscall.asm` 获得 `long wdos_syscall(...)` 包装;
picolibc 程序由 `libc/wdos_start.asm` 提供同名包装. 每个程序最多同时打开 16 个文件
(fd 从 3 开始).

程序可直接调用 `Lib/wind_io.asm` (`wind_puts`, `wind_putc`, `wind_puthex64`, `wind_putdec`),
或通过终端 MMIO 输出. 页面/段权限由 BootLoader 在启动 wdos 时按镜像 `RWINDIMG` 段表登记;
程序镜像的段权限来自链接脚本输出段 (默认 `.text` RX, `.data`/`.bss` RW).

### 编写一个程序

`Examples/wdos/programs/hello.c`:

```c
extern void wind_puts(const char *text);

long entry(void) {
    wind_puts("Hello from a wdos program!\n");
    return 0;
}
```

`build.py` 会编译 `programs/*.c`, 与 `app_crt0.rwo`、`wind_io.rwo` 一起按 `app.ld` 链接为
`<name>.img`, 再通过 `wdos_mkimage --file` 放入卷根目录. 添加新程序只需把 `.c` 放进
`Examples/wdos/programs/` 并重新运行 `build.py`; 运行已有 wdos 镜像时可使用 `wdos_put` 追加程序.

### 在 wdos 内编译程序 (M2-Planet)

镜像内自带 `/m2.img` (M2-Planet, Wind 后端)、`/windasm.img`、`/windld.img` 与 M2libc
(`/m2libc/`), 可以在 wdos 里直接完成 编译 → 汇编 → 链接 → 运行, 不必每次重新交叉编译宿主镜像.

不依赖 M2libc 的小程序 (只使用内建类型), 以 `Examples/wdos/examples/tiny.c` 为例:

```text
wdos:/> run /m2.img -A wind -f /examples/tiny.c -o /m2_tiny.s
wdos:/> run /windasm.img -c /m2_tiny.s -o /m2_tiny.rwo
wdos:/> run /windld.img -T /app.ld -o /m2_tiny.img -e _start /m2_tiny.rwo /m2_crt0.rwo
wdos:/> run /m2_tiny.img a b c
```

使用 M2libc (`stdio`, `stdlib`, `string` 等) 的程序需要展开 include 并链接 M2 运行时
`/libc-core.rwo` (`m2libc/wind/libc-core.asm` + `m2libc/wind/bootstrap.c` 提供 `_start`,
`argc/argv` 和 `wdos_syscall`):

```text
wdos:/> run /m2.img -A wind --expand-includes -I /m2libc -f /m2libc/wind/bootstrap.c -f /examples/hello.c -o /hello.s
wdos:/> run /windasm.img -c /hello.s -o /hello.rwo
wdos:/> run /windld.img -T /app.ld -o /hello.img -e _start /hello.rwo /libc-core.rwo
wdos:/> run /hello.img x y
```

注意:

- `-I /m2libc` 与 `--expand-includes` 必须提供, 否则 `#include <stdio.h>` 等无法解析;
- 编译完整 M2libc 程序会占用较多堆内存, 默认 64 MiB 内存足够; 较小的 `--memory-size`
  可能触发 `Exhausted memory while trying to copy a token`;
- 镜像中 `/m2libc/` 的文本文件已统一为 LF 换行, M2-Planet 源码也兼容 CRLF;
- 源码可放在 `/examples/` 或通过 `write` 命令创建, 编译产物直接写入当前 ext2 卷.

### 在 wdos 内编译 picolibc 程序 (CProc + QBE)

镜像内也自带 `/cproc.img` (CProc, 使用其内置预处理器) 与 `/qbe.img` (QBE Wind 后端).
guest CProc 默认目标为 `wind`, 内置 `#include`、条件编译、宏粘贴等预处理器功能,
默认头文件搜索路径为 `/picolibc/include` 与 `/cproc/include`, 也支持 `-I`、`-D`、`-U`.
以 `Examples/wdos/examples/hello.c` 为例, 可在 wdos 内完成完整流程:

```text
wdos:/> run /cproc.img -o /hello.qbe /examples/hello.c
wdos:/> run /qbe.img -t wind -o /hello.s /hello.qbe
wdos:/> run /windasm.img -c /hello.s -o /hello.rwo
wdos:/> run /windld.img -T /picolibc/wdos_picolibc.ld -o /hello.img -e _start /hello.rwo /picolibc/wdos_picolibc.rwo /picolibc/wdos_multi3.rwo /picolibc/wdos_start.rwo /picolibc/libc.a /picolibc/libos-fallback.a
wdos:/> run /hello.img x y
```

注意:

- `/cproc.img` 是独立的 `cproc-qbe` 前端, 只负责预处理并输出 QBE IR; 汇编与链接分别由
  `/windasm.img` 与 `/windld.img` 完成;
- 需要额外头文件目录时可在 `cproc.img` 命令行加 `-I <dir>`;
- 该流程生成与宿主 Wind C 工具链相同 ABI 的 picolibc 程序, 可与 `/pico_hello.img` 等镜像互操作.

### 运行 Lua (`.repos/lua`)

`build.py` 在存在 `.repos/lua` 时会把 `onelua.c` 按通用 ISO C 配置编译为 `/lua.img`:
不定义 `LUA_USE_POSIX`/`LUA_USE_LINUX` (wdos 没有进程、动态库和 POSIX 终端接口),
使用 `-DLUA_USE_JUMPTABLE=0` 关闭 computed goto (Wind LLVM 后端不支持 `indirectbr` 与
`blockaddr`), 并直接使用默认的 `Examples/wdos/libc/wdos_picolibc.ld` 链接.
Lua 依赖的软浮点、数学函数、stdio、时间与临时文件接口由 picolibc 和 wdos 平台层提供;
`os.rename` 使用 wdos 新增的 `rename` syscall, `getentropy`/`clock` 由 wdos 平台层实现.

```text
wdos:/> run /lua.img -e "print(6 * 7)"
wdos:/> run /lua.img /examples/hello.lua
wdos:/> run /lua.img /lua_test.lua
```

注意:

- 标准库 `base`/`coroutine`/`debug`/`io`/`math`/`os`/`package`/`string`/`table`/`utf8` 均可用,
  `require` 可以按默认路径 `./?.lua` 从当前目录加载 Lua 模块;
- 当前不支持进程相关功能: `os.execute` 返回错误 (`ENOSYS`), `io.popen` 报错;
  `package.loadlib` 无可加载的动态库; 没有 readline 库, 交互式 REPL 使用 wdos 控制台的行编辑;
- Lua 解释器镜像约 4 MiB, 启动时 wdos 需要从 ext2 卷读取全部代码段, 因此首次运行会比普通
  小镜像慢一些.

### 运行 QuickJS (`.repos/quickjs`)

`build.py` 在存在 `.repos/quickjs` 时会把 QuickJS 独立解释器 `qjs` 编译为 `/qjs.img`,
并把 `Examples/wdos/quickjs/qjs_test.js` 与 `Examples/wdos/examples/hello.js` 打包为
`/qjs_test.js` 与 `/examples/hello.js`. `.repos/quickjs` 本身保持不修改, `build.py` 在
`<out>/obj/quickjs-src/quickjs.c` 生成一份仅做两处兼容改动的小副本 (为 Wind C 库启用时区回退
分支, 并在关闭 `CONFIG_ATOMICS` 时跳过 `js_atomics_free_waiters`). 编译时使用
`-D__EMSCRIPTEN__` 关闭 computed goto (Wind LLVM 后端不支持 `indirectbr`) 并禁用
`CONFIG_ATOMICS`; `Examples/wdos/quickjs/wdos_quickjs_compat.c` 配合 `pthread.h`/`stdatomic.h`
桩头文件为 `quickjs-libc` 的进程/线程/动态库/POSIX 文件系统接口提供错误桩 (返回 `ENOSYS`
等, 不伪装成功). QuickJS 代码段约 10 MiB, 会覆盖默认链接脚本的 `.data` 地址, 因此使用
`Examples/wdos/quickjs/qjs.ld` 链接.

```text
wdos:/> run /qjs.img -e "print(1 + 2)"
wdos:/> run /qjs.img /examples/hello.js
wdos:/> run /qjs.img /qjs_test.js
```

注意:

- `/qjs.img` 是完整的 QuickJS 解释器, 支持脚本文件与 `-e` 表达式求值, 并提供 ES 标准内建对象、
  模块加载基础流程与 `--std` (`std`/`os` 模块基础接口);
- wdos 单任务环境没有进程/线程/动态库, `quickjs-libc` 的 `os.exec`/`os.fork`/`os.waitpid`、
  `Worker`、`dlopen` 等不可用 (兼容层返回错误), `Atomics.*` 在编译期禁用; `os` 模块的
  文件读写依赖 wdos 已有的 fd/stdio syscall, 目录相关操作返回 `ENOSYS`;
- QuickJS 镜像约 10.8 MiB, 启动时 wdos 需要从 ext2 卷读取全部代码段, 因此首次运行会比普通
  小镜像慢一些.

### picolibc (Wind C ABI) 程序

`/pico_hello.img` 是链接 picolibc 的 Wind C ABI 示例 (由 `build.py` 在宿主上编译,
源码为 `Examples/wdos/examples/hello.c`). 镜像的 `/picolibc/` 中打包了完整 `libc.a`、
`libos-fallback.a`、wdos 平台对象 (`wdos_picolibc.rwo` 提供 syscall、stdio 流、fopen/fdopen/fclose/fflush
与退出时全流刷新及 `brk`, `wdos_multi3.rwo` 提供 Wind 后端缺少的 `__multi3`,
`wdos_start.rwo` 提供 `_start`)、
链接脚本 `wdos_picolibc.ld` 与头文件 `/picolibc/include/`. 宿主上为 wdos 构建 picolibc 程序的流程为:
clang 生成 LLVM IR → `windllc-llvm` 生成 WindAssembly → `windasm` 汇编为 `.rwo` →
`windld -T wdos_picolibc.ld` 链接上述对象与归档.

picolibc 程序的 `main(argc, argv)` 由 `wdos_start.asm` 经 `wdos_program_start` 调用,
支持 `printf`/`fopen`/`fread`/`fwrite`/`malloc` 等标准功能, 文件通过 wdos syscall 读写.
`wdos_picolibc.c` 实现了 `brk`/`sbrk` (堆通过 wdos `brk` syscall 动态增长, 上限为
`memory_size - 0x100000`), 以及 `isatty`、`tcgetattr`/`tcsetattr`、
`ioctl(TIOCGWINSZ)`、`ftruncate`、`gettimeofday` 等终端与文件接口; 因此
Kilo 等需要原始模式与窗口大小的终端程序可以直接在宿主上编译后运行.
`wdos_picolibc.c` 跟踪通过 `fopen`/`fdopen` 打开的缓冲流, 在 `exit`/`_exit` 与 `fflush(NULL)`
时刷新所有流 (含 stdout/stderr), 解决 picolibc 未启用全局流注册表时的输出截断问题;
当前 picolibc 平台层未实现 `fstat` (返回 `EBADF`) 与目录/进程相关接口.

M2 编译器与 Wind C ABI 的调用约定不同 (M2 用栈传参、`FPR` 作帧指针, Wind C ABI 用
`NR1..NR6` 寄存器传参), 两者的目标文件不能直接相互链接; 在 wdos 内用 `/m2.img` 编译时请使用
M2libc. 需要 picolibc 时可以使用 `/cproc.img` + `/qbe.img` 的完整流程 (见上节), 或在宿主上
用 Wind C 工具链构建.

## 5. 构建、打包与运行

前置条件: 已按根目录 README 构建模拟器与工具链 (`build/windasm.exe`, `build/windld.exe`,
`build/emulator.exe`), 并已构建 LLVM 后端 (`Compiler/llvm/build/windllc-llvm.exe`),
同时存在 CMake 构建的宿主工具 `build/wdos_mkimage.exe`, `build/wdos_put.exe`, `build/wdos_get.exe` 与 `build/wdos_resize.exe`.

guest 工具链还需要:

- `.repos/M2-Planet`: 用宿主 C 编译器 (`gcc`/`cc`/`clang`, 可用 `WIND_HOST_CC` 指定) 构建
  `M2-Planet`, 再用它生成 guest `/m2.img`; 也可用 `WDOS_HOST_M2` 直接指定宿主 M2-Planet;
- `.repos/picolibc`: 若 `.temp/picolibc-wind-build/libc.a` 不存在, `build.py` 会调用
  Meson (`WIND_MESON` 或 `.temp/meson-venv`) 按 `cross-wind.txt` 配置重新编译; 可用
  `WIND_PICOLIBC_BUILD` 指定构建目录;
- `.repos/QBE`: `build.py` 会用 `clang` + `windllc-llvm` + `windasm` 交叉编译
  `.repos/QBE/QBE` 与 `.repos/QBE/CProc`, 生成 guest `/qbe.img` 与 `/cproc.img`;
- `.repos/lua`: `build.py` 会用同一套 Wind C 工具链编译 `.repos/lua/onelua.c`,
  生成 guest `/lua.img` 并打包 `/lua_test.lua` 与 `/examples/hello.lua`;
- `.repos/quickjs`: `build.py` 会用同一套 Wind C 工具链编译 QuickJS 解释器并生成 guest
  `/qjs.img`, 同时打包 `/qjs_test.js` 与 `/examples/hello.js`.

`build.py` 会自动查找上述工具, 也可用环境变量覆盖:
`WIND_CLANG`, `WIND_LLVM_WINDLLC`, `WIND_WINDASM`, `WIND_WINDLD`, `WDOS_MKIMAGE`,
以及可选的 `WIND_CLANG_RESOURCE_DIR`.

```powershell
cmake --build build --target emulator windasm windld wdos_mkimage wdos_put wdos_get
python Examples/wdos/build.py --out .temp/wdos
build/emulator.exe .temp/wdos/run/config.bin --disk .temp/wdos/run/ssd.img
```

`build.py` 的参数:

- `--out DIR`: 输出目录 (默认 `.temp/wdos`), 生成 `wdos.img`、各程序镜像、guest 工具链镜像、
  `bootloader.img`、`keyboard_firmware.img` 与 `run/{config.bin,ssd.img}`;
- `--volume-blocks N`: ext2 卷大小 (4096 字节块数, 默认 16384 即 64 MiB, 足以容纳工具链与 QuickJS 等完整镜像);
- `--memory-size N`: guest 内存大小 (字节, 支持 `0x` 前缀, 默认 `0x4000000` 即 64 MiB);
- `--skip-toolchain`: 跳过 M2-Planet/picolibc/CProc/QBE/Lua/QuickJS 等 guest 工具链镜像的构建与打包;
- `--run`: 构建完成后直接启动模拟器.

### 宿主工具

```powershell
# 从 DOS 镜像与 BootLoader/键盘固件生成可运行的 config.bin 与 ssd.img
build/wdos_mkimage.exe -o .temp/out --dos .temp/wdos/wdos.img ^
  --bootloader .temp/wdos/bootloader.img --keyboard .temp/wdos/keyboard_firmware.img ^
  --memory-size 0x4000000 --volume-blocks 8192 --volume-label wdos ^
  --file .temp/wdos/hello.img /hello.img

# 向已有 SSD 镜像的 ext2 卷中添加或替换一个文件
build/wdos_put.exe .temp/out/ssd.img .temp/wdos/hello.img /again.img

# 从已有 SSD 镜像中提取文件或整个目录树
build/wdos_get.exe .temp/out/ssd.img / .temp/extracted
build/wdos_get.exe .temp/out/ssd.img /work/note.txt .temp/note.txt

# 原地扩大已有 SSD 镜像内的 ext2 卷 (保留全部文件与 config.bin, 无需重建镜像)
build/wdos_resize.exe .temp/out/ssd.img 16384
```

`wdos_get` 以只读方式打开 SSD 镜像, 不会修改镜像; 提取目录时会在 host 端创建对应目录并递归输出所有文件.
`wdos_put`/`wdos_mkimage` 写入文件失败时会删除创建到一半的目标文件并报告 ext2 错误码
(例如 `(-7)` 表示卷空间不足), 不会留下截断的程序镜像.
`wdos_resize` 在模拟器未使用该镜像时原地增长 ext2 卷: 它扩展 SSD 文件与元数据, 更新超级块、
块组描述符、块位图、inode 表和稀疏超级块备份, 不移动已有文件, 也不修改 `config.bin`;
目前只支持扩大卷 (不能缩小), 目标大小不能超过卷原有 GDT 预留可容纳的块组范围.

`wdos_mkimage` 的 `--volume-blocks` 必须与镜像中 ext2 卷自身的块数独立配置:
镜像只负责把 DOS 镜像放在块 0, 卷起始块由镜像实际占用块数自动决定, wdos 运行时同样通过读取
自身镜像头来计算, 因此不需要重新配置 BootLoader.

## 6. 测试

`Examples/wdos/tests/wdos_test.cmake` 注册为 CTest 用例 `wdos_test`, 会:

1. 调用 `build.py` 构建 wdos、示例程序、guest 工具链与 SSD 镜像;
2. 调用 `wdos_put` 追加程序;
3. 以 `session1.txt` 与 `session2.txt` 作为键盘输入运行两次模拟器, 验证:
   目录/文件/重定向/复制/移动/删除、程序加载运行与返回值/异常报告、跨进程磁盘持久化、
   `format` 与 `fsck`;
4. 若镜像包含 guest 工具链, 再以 `session3.txt` 运行一次模拟器, 验证 wdos 内的
   `/pico_hello.img` (picolibc)、`/m2.img` 版本、M2 编译 `examples/tiny.c` → `windasm` →
   `windld` → 运行并检查退出码, 以及 `cproc.img` → `qbe.img` → `windasm` → `windld` →
   运行 `/examples/hello.c` 的完整 picolibc 编译流程和镜像中示例源码内容;
5. 若镜像包含 `/lua.img`, 再以 `session_lua.txt` 运行一次模拟器, 验证 `/lua_test.lua`
   中的 Lua 标准库、浮点/软浮点、协程、`io`、`os` 与 `require` 测试以及 `-e` 与脚本运行;
6. 若镜像包含 `/qjs.img`, 再以 `session_quickjs.txt` 运行一次模拟器, 验证 `/qjs_test.js`
   中的 QuickJS 语法、闭包、类继承、正则、日期、Map/Set、TypedArray、Proxy、生成器、
   异常与 Promise 测试以及 `-e` 与 `/examples/hello.js` 脚本运行.

```powershell
ctest --test-dir build -R wdos_test --output-on-failure
```

## 7. 当前限制

- 单任务, 不支持进程隔离; 已提供基础文件/内存/终端 syscall (`exit`/`open`/`read`/`write`/`close`/
  `lseek`/`brk`/`unlink`/`ftruncate`/`ioctl`/`rename`, 见 `include/wdos_abi.h`), 没有目录、`fstat`、
  `fork`/`exec` 等接口; 程序以 Supervisor 态运行, 可直接访问 MMIO; 提示符输入使用 `TRAP WAIT` 等待键盘中断,
  空闲时不持续消耗 CPU 指令步数;
- 不支持把程序输出重定向到文件 (重定向仅作用于 Shell 命令自身的输出);
- 程序装载后不检查段权限的 USER 标志, 也不切换特权级; 程序返回前不会自动恢复寄存器的
  全部调用者保存状态 (由 `app_crt0.asm` / `wdos_start.asm` 约定只依赖 C ABI);
- 每个程序最多同时打开 16 个文件; 交互式 stdin 按行读取, 单行长度受内核输入缓冲限制;
- M2-Planet 与 Wind C ABI 的调用约定不同, M2 生成的目标文件不能直接链接 picolibc;
  wdos 内用 `/m2.img` 编译请使用 M2libc, 使用 picolibc 时请通过 `/cproc.img` + `/qbe.img` 流程或在宿主上构建;
- picolibc 的 `fstat` 返回 `EBADF`; 仅提供 `open`/`read`/`write`/`close`/`lseek`/`unlink`/
  `brk`/`ftruncate`/`ioctl` (终端 `termios` 与 `TIOCGWINSZ`) 及 stdio/heap 支持;
- `fsck` 的检查位图默认支持最大 4 GiB 卷 (`EXT2_CHECK_MAX_BLOCKS = 1 MiB` 块);
- 卷上没有空闲块/inode 时的所有写操作会返回 "no space left on device"; 卷大小由
  `wdos_mkimage --volume-blocks` 在制作镜像时决定;
- 终端输出不解析光标控制序列, 但会原样转发 ANSI 序列 (`cls` / Ctrl+L 发送清屏序列);
- 文件时间戳未实现 (inode 时间字段保持 0).

