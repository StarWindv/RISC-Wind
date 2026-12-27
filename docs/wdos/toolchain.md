# 构建与工具链

## 前置条件

已按 [构建](../getting-started/build.md) 构建模拟器与工具链 (`build/windasm.exe`, `build/windld.exe`,
`build/emulator.exe`), 并构建 LLVM 后端 (`Compiler/llvm/build/windllc-llvm.exe`), 同时存在 CMake 构建的宿主工具
`build/wdos_mkimage.exe`, `build/wdos_put.exe`, `build/wdos_get.exe` 与 `build/wdos_resize.exe`.

构建由 `Examples/wdos/build_manifest.json` 中的数据驱动清单决定要构建哪些子模块以及每个子模块的必需文件;
`build.py` 仅作为入口, 实现位于 `Examples/wdos/wdos_build/`. 清单结构与布局覆盖见 [构建清单与布局配置](build-config.md).

初始化 `.repos/` 子模块后, `build.py` 会为客机镜像生成如下工具链:

- M2-Planet: C 编译器
- M2libc: C 库
- PicoLibc: C 库 (含 Wind 机器层与 POSIX socket, 见 [picolibc 平台层](picolibc.md))
- QBE: 轻量寄存器式 C 后端
- CProc: QBE 配套前端
- Lua: 解释器 (含 `socket` 模块, 见 [Lua 运行时](lua.md))
- QuickJS: 解释器 (见 [QuickJS 运行时](quickjs.md))

`build.py` 会自动查找工具, 也可用环境变量覆盖:
`WIND_CLANG`, `WIND_LLVM_WINDLLC`, `WIND_WINDASM`, `WIND_WINDLD`, `WDOS_MKIMAGE`, 以及可选的 `WIND_CLANG_RESOURCE_DIR`.

```powershell
cmake --build build --target emulator windasm windld wdos_mkimage wdos_put wdos_get
python Examples/wdos/build.py --out .temp/wdos
build/emulator.exe .temp/wdos/run/config.bin --disk .temp/wdos/run/ssd.img
```

## `build.py` 参数

- `--out DIR`: 输出目录 (默认 `.temp/wdos`), 生成 `wdos.img`、各程序镜像、guest 工具链镜像、
  `bootloader.img`、`keyboard_firmware.img` 与 `run/{config.bin,ssd.img}`;
- `--volume-blocks N`: ext2 卷大小 (4096 字节块数, 默认 16384 即 64 MiB);
- `--memory-size N`: guest 内存大小 (字节, 支持 `0x` 前缀, 默认 `0x4000000` 即 64 MiB);
- `--skip-toolchain`: 跳过 guest 工具链镜像的构建与打包;
- `--config FILE`: 叠加自定义 JSON 配置, 可覆盖 `layout` (镜像内目录/后缀) 与 `enabled_submodules`/`disabled_submodules` 等,
  详见 [构建清单与布局配置](build-config.md);
- NIC 参数: `--nic-backend none|loopback|udp-vnet|nat`、`--nic-mac`、
  `--nat-guest-ip`/`--nat-gateway-ip`/`--nat-netmask`/`--nat-dns-ip`/`--nat-dns-port`、可重复的 `--port-map`
  (入站 `proto:host_port:guest_port[:guest_ip]`). `--nat-dns-ip`/`--nat-dns-port` 是 NAT DNS 代理的**上游**解析器,
  默认留空自动使用宿主 DNS; 不要与 `udp` 端口映射的宿主端口冲突, 详见 [NAT 后端](../networking/nat-backend.md);
- `--run`: 构建完成后直接启动模拟器.

## 在 wdos 内编译程序 (M2-Planet)

镜像自带 `/m2.img` (M2-Planet, Wind 后端)、`/windasm.img`、`/windld.img` 与 M2libc (`/m2libc/`).

不依赖 M2libc 的小程序 (以 `Examples/wdos/examples/tiny.c` 为例):

```text
wdos:/> run /m2.img -A wind -f /examples/tiny.c -o /m2_tiny.s
wdos:/> run /windasm.img -c /m2_tiny.s -o /m2_tiny.rwo
wdos:/> run /windld.img -T /app.ld -o /m2_tiny.img -e _start /m2_tiny.rwo /m2_crt0.rwo
wdos:/> run /m2_tiny.img a b c
```

使用 M2libc (`stdio`, `stdlib`, `string` 等) 的程序需要展开 include 并链接 M2 运行时 `/libc-core.rwo`
(`m2libc/wind/libc-core.asm` + `m2libc/wind/bootstrap.c` 提供 `_start`、`argc/argv` 和 `wdos_syscall`):

```text
wdos:/> run /m2.img -A wind --expand-includes -I /m2libc -f /m2libc/wind/bootstrap.c -f /examples/hello.c -o /hello.s
wdos:/> run /windasm.img -c /hello.s -o /hello.rwo
wdos:/> run /windld.img -T /app.ld -o /hello.img -e _start /hello.rwo /libc-core.rwo
wdos:/> run /hello.img x y
```

注意:

- `-I /m2libc` 与 `--expand-includes` 必须提供, 否则 `#include <stdio.h>` 等无法解析;
- 编译完整 M2libc 程序占用较多堆内存, 默认 64 MiB 内存足够; 较小 `--memory-size` 可能触发
  `Exhausted memory while trying to copy a token`;
- 镜像中 `/m2libc/` 文本文件统一为 LF 换行, M2-Planet 源码兼容 CRLF;
- 源码可放在 `/examples/` 或通过 `write` 命令创建, 编译产物写入当前 ext2 卷.

## 在 wdos 内编译 picolibc 程序 (CProc + QBE)

镜像自带 `/cproc.img` (CProc, 内置预处理器) 与 `/qbe.img` (QBE Wind 后端). guest CProc 默认目标为 `wind`,
默认头文件搜索路径为 `/picolibc/include` 与 `/cproc/include`, 支持 `-I`、`-D`、`-U`.

以 `Examples/wdos/examples/hello.c` 为例:

```text
wdos:/> run /cproc.img -o /hello.qbe /examples/hello.c
wdos:/> run /qbe.img -t wind -o /hello.s /hello.qbe
wdos:/> run /windasm.img -c /hello.s -o /hello.rwo
wdos:/> run /windld.img -T /picolibc/wdos_picolibc.ld -o /hello.img -e _start /hello.rwo /picolibc/wdos_picolibc.rwo /picolibc/wdos_socket.rwo /picolibc/wdos_multi3.rwo /picolibc/wdos_start.rwo /picolibc/libc.a /picolibc/libos-fallback.a
wdos:/> run /hello.img x y
```

注意:

- `/cproc.img` 是独立 `cproc-qbe` 前端, 只预处理并输出 QBE IR; 汇编与链接由 `/windasm.img` 与 `/windld.img` 完成;
- 需要额外头文件目录时可在 `cproc.img` 命令行加 `-I <dir>`;
- 生成结果与宿主 Wind C 工具链相同 ABI, 可与 `/pico_hello.img` 互操作.

## ABI 兼容性

M2 编译器与 Wind C ABI 的调用约定不同 (M2 用栈传参、`FPR` 作帧指针; Wind C ABI 用 `NR1..NR6` 寄存器传参),
两者的目标文件不能直接相互链接. 在 wdos 内用 `/m2.img` 编译时使用 M2libc; 需要 picolibc 时使用 `/cproc.img` + `/qbe.img`
流程或在宿主上用 Wind C 工具链构建.
