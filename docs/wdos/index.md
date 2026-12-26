# wdos: DOS for RISC-Wind

`wdos` 是运行在 RISC-Wind 上的小型磁盘操作系统 (Supervisor 态单任务), 自带 ext2 文件系统驱动、交互式 Shell,
能从磁盘加载运行 `RWINDIMG` 程序, 并内置 guest 工具链 (M2-Planet、CProc+QBE、picolibc、Lua/QuickJS).

## 文档导航

| 文档                                  | 内容                                                             |
|---------------------------------------|------------------------------------------------------------------|
| [Shell](shell.md)                     | 行编辑、历史、重定向、命令一览                                   |
| [程序模型](programs.md)               | 程序入口/参数、加载与运行、编写程序、返回值与异常处理            |
| [系统调用](syscalls.md)               | `TRAP SOFT` ABI、syscall 表、终端 ioctl、网络/时间接口           |
| [构建与工具链](toolchain.md)          | `build.py` 与 guest 工具链 (M2-Planet、CProc+QBE)                |
| [构建清单与布局配置](build-config.md) | 子模块清单、必需文件与安装路径/后缀覆盖配置                      |
| [picolibc 平台层](picolibc.md)        | `/picolibc/` 内容、平台对象、POSIX socket 与链接流程             |
| [Lua 运行时](lua.md)                  | `/lua.img` 的构建、用法、标准库与限制                            |
| [QuickJS 运行时](quickjs.md)          | `/qjs.img` 的构建、用法与限制                                    |
| [宿主工具](host-tools.md)             | `wdos_mkimage`、`wdos_put`、`wdos_get`、`wdos_resize` 与打包选项 |
| [当前限制](limitations.md)            | wdos 已知限制                                                    |

## 目录结构

| 路径                                        | 内容                                                                  |
|---------------------------------------------|-----------------------------------------------------------------------|
| `Examples/wdos/wdos.ld`                     | wdos 内核链接脚本                                                     |
| `Examples/wdos/app.ld`                      | 普通 C 程序默认链接脚本                                               |
| `Examples/wdos/m2.ld`                       | 链接 M2libc 的 M2-Planet 程序默认链接脚本                             |
| `Examples/wdos/build.py`                    | 构建入口 (参数解析与流程编排)                                         |
| `Examples/wdos/build_manifest.json`         | 数据驱动的子模块清单、必需文件与默认安装布局                          |
| `Examples/wdos/wdos_build/`                 | 模块化构建实现 (清单/布局、编译服务、子模块处理器)                    |
| `Examples/wdos/kernel/`                     | 内核 C 源码 (Shell、命令、控制台、程序加载器、磁盘对接等)             |
| `Examples/wdos/runtime/wdos_runtime.asm`    | trap 向量入口、程序切换辅助、trap/CSR 包装                            |
| `Examples/wdos/runtime/app_crt0.asm`        | 普通 C 程序启动桩 (`_start`)                                          |
| `Examples/wdos/runtime/m2_crt0.asm`         | 不依赖 M2libc 的 M2 程序最小启动桩                                    |
| `Examples/wdos/runtime/program_syscall.asm` | 普通 C 程序的 `wdos_syscall` 包装                                     |
| `Examples/wdos/libc/`                       | picolibc 的 wdos 平台层、启动与默认链接脚本                           |
| `Examples/wdos/include/wdos_abi.h`          | 程序侧 syscall ABI 常量与约定                                         |
| `Examples/wdos/include/cproc/`              | CProc 内置标准头 (`stdarg.h`/`stddef.h`/`float.h` 等)                 |
| `Examples/wdos/lua/`                        | Lua 包装/`socket` 模块与镜像内测试脚本                                |
| `Examples/wdos/quickjs/`                    | QuickJS 兼容层、桩头文件、链接脚本与测试脚本                          |
| `Examples/wdos/examples/`                   | 镜像内示例源码 (`hello.c`, `tiny.c`, `hello.lua`, `hello.js`)         |
| `Examples/wdos/programs/`                   | 示例程序 (`hello.c`, `status.c`, `fault.c`)                           |
| `Examples/wdos/tools/`                      | 宿主工具 `wdos_mkimage`, `wdos_put`, `wdos_get`, `wdos_resize` 的源码 |
| `Examples/wdos/tests/`                      | 集成测试脚本 (`wdos_test.cmake`、网络测试与多份会话输入)              |

wdos 使用两个独立驱动库:

- `Firmware/FileSystem/`: ext2 文件系统驱动, 见 [ext2](../filesystem/ext2.md);
- `Firmware/Disk/wind_disk.asm`: `TRAP DISK` 的阻塞式 C ABI 封装, 见 [SSD 与磁盘驱动库](../devices/ssd.md).

## 磁盘布局与启动流程

BootLoader 保持不变. SSD 逻辑块 0 开始存放 wdos 的 `RWINDIMG` 镜像; 镜像按 4 KiB 对齐后, 紧接着是从该块开始的 ext2 卷,
没有固定分区大小或偏移限制.

wdos 启动后:

1. 从启动信息块读取 `memory_size` 与 `mmio_base`, 初始化终端与键盘;
2. 设置异常向量表 (全部向量指向同一个 trap 入口), 初始化键盘控制器;
3. 读取 SSD 信息包 (`SELECT_D`) 与自身镜像头/段表, 计算镜像占用块数, 得到卷起始块与卷大小;
4. 尝试挂载 ext2 卷; 若卷不存在或未格式化, 提示用户运行 `format`;
5. 进入 Shell.

### 内存布局

`wdos.ld` 固定:

| 区域       | 地址                                       |
|------------|--------------------------------------------|
| 内核代码   | `0x10000` 起                               |
| 内核数据   | `0x300000` 起                              |
| 内核 BSS   | `0x340000` 起                              |
| 内核栈顶   | `0x500000` (向下增长)                      |
| 程序装载区 | `0x600000` 起, 到 `memory_size - 0x100000` |
| 程序栈     | 内存顶端 (保留 `0x100000`), 向下增长       |

默认 `memory_size` 为 64 MiB (`0x4000000`), 程序堆从装载结束地址开始, 由 `brk` syscall 分配, 上限为
`memory_size - 0x100000`. 默认程序链接脚本 (`app.ld`、`m2.ld`、`wdos_picolibc.ld`) 统一把
`.text` 放在 `0x600000`、`.data`/`.rodata` 放在 `0x1000000`、`.bss` 放在 `0x1200000`,
为代码预留 10 MiB、为数据预留 2 MiB; 大多数程序无需自定义链接脚本.

## 快速开始

前置条件: 已按 [构建](../getting-started/build.md) 构建 `build/` 工具与 LLVM 18 后端 (`Compiler/llvm/build/windllc-llvm.exe`).

```powershell
cmake --build build --target emulator windasm windld wdos_mkimage wdos_put wdos_get
python Examples/wdos/build.py --out .temp/wdos
build/emulator.exe .temp/wdos/run/config.bin --disk .temp/wdos/run/ssd.img
```

`build.py` 产出 `wdos.img`、各程序镜像、guest 工具链镜像、`bootloader.img`、`keyboard_firmware.img` 与
`run/{config.bin,ssd.img}`. 使用网络功能需传 `--nic-backend nat`, 详见 [NAT 后端](../networking/nat-backend.md).

## 测试

```powershell
ctest --test-dir build -R "wdos_test|wdos_network_test|wdos_lua_socket_test|wdos_build_config_test" --output-on-failure
```

`wdos_test` 覆盖文件系统、Shell、M2-Planet/CProc+QBE/picolibc、Lua、QuickJS 与 Tree; 网络测试说明见
[Guest 协议栈](../networking/guest-stack.md).
