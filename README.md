# RISC-Wind

RISC-Wind 是一套自定义 64 位指令集 (Wind) 实验平台:

- 逐指令执行的 CPU 模拟器, 支持 MMU/MPU、Supervisor/User 特权、异常与中断;
- WindAssembly 汇编器 `windasm`、可重定位目标 `RWINDOBJ`、链接器 `windld` 与 `RWINDIMG` 镜像格式;
- WindAssembly BootLoader、终端/时钟/中断控制器/键盘/RTC/网卡等 MMIO 设备与文件模拟 SSD;
- C 工具链: LLVM 18 out-of-tree 后端 `windllc-llvm` (推荐) 与旧版 `windllc`, 以及 QBE/CProc Wind 目标;
- 独立 ext2 文件系统驱动与磁盘操作系统 `wdos`: 交互式 Shell、程序加载、M2-Planet/CProc+QBE/picolibc 工具链、
  Lua 与 QuickJS.

完整的架构、设备、编程、工具链、网络与 wdos 文档见 **[文档中心](docs/index.md)**.

---

## 方向

见[此处](./碎碎念.md).

---

## 快速开始

需要 CMake 4.4+ 与 Clang/GCC，支持 Windows（MinGW Makefiles 或 Ninja）及 macOS/Linux（Ninja 或 Unix Makefiles）：

```bash
cmake -S . -B build -G Ninja
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

Windows 上也可使用 `-G "MinGW Makefiles"`。

生成 `build/windasm`、`build/windld`、`build/emulator`（Windows 下带 `.exe` 后缀）与 `build/wdos_*` 宿主工具。
LLVM 18 后端 `Compiler/llvm/` 使用独立 CMake 工程构建，步骤见
[构建文档](docs/getting-started/build.md#构建-llvm-18-后端)。

构建并运行 wdos 镜像:

```bash
python Examples/wdos/build.py --out .temp/wdos
build/emulator .temp/wdos/run/config.bin --disk .temp/wdos/run/ssd.img
```

启用网络功能时传入 `--nic-backend nat` (可选 `--port-map` 映射入站端口):

```bash
python Examples/wdos/build.py --out .temp/wdos_net --nic-backend nat
```

---

## 仓库结构

| 路径                              | 内容                                                           |
|-----------------------------------|----------------------------------------------------------------|
| `CPU/`                            | CPU 核心、译码、MMU、BooterLoader、模拟器入口与可选 JIT        |
| `Devices/`                        | MMIO 总线、终端、时钟、中断控制器、键盘控制器、RTC、网卡及后端 |
| `SSD/`                            | 文件模拟 SSD 块设备与异步队列                                  |
| `Assembler/`, `Linker/`, `Image/` | 汇编器、链接器与镜像/目标格式                                  |
| `Firmware/`                       | BootLoader、键盘固件、ext2、磁盘/RTC 驱动、网络协议栈          |
| `Lib/`                            | `wind_macros.asm` 与终端 I/O 库 `wind_io.asm`                  |
| `Compiler/`                       | LLVM 18 后端源码、C ABI 文档与旧 `windllc`                     |
| `Examples/`                       | 示例程序与磁盘操作系统 `wdos/`                                 |
| `Scripts/`                        | 镜像打包脚本 (`make_runable_img.py`)                           |
| `docs/`                           | 分类文档                                                       |

---

## 文档

- [文档中心](docs/index.md)
- [入门](docs/getting-started/index.md): 构建、第一个汇编/C 程序、测试
- [架构](docs/architecture/index.md): ISA、CPU 系统、内存与 MMU、启动与镜像、配置、MMIO
- [设备](docs/devices/index.md): 终端、时钟、INTC、键盘、RTC、网卡、SSD
- [编程](docs/programming/index.md): WindAssembly、wind_io 库
- [工具链](docs/toolchain/index.md): C ABI、LLVM 后端、JIT、picolibc Wind 平台层
- [网络](docs/networking/index.md): Guest 协议栈、NAT 后端、picolibc/Lua socket
- [wdos](docs/wdos/index.md): Shell、程序模型、syscall、工具链、Lua/QuickJS
- [文件系统](docs/filesystem/ext2.md): ext2 驱动

---

## 相关项目

- [M2-Planet-Wind](https://github.com/StarWindv/M2-Planet-Wind): 运行在 Wind 上并自举的 M2-Planet 移植;
- [picolibc-wind](https://github.com/StarWindv/picolibc-wind): 带 Wind 机器层、软浮点与 POSIX socket 的 picolibc 移植.

---

## 开源协议与署名

- **原作者**：[星灿长风v (StarWindv)](https://github.com/StarWindv)（上游仓库：[StarWindv/RISC-Wind](https://github.com/StarWindv/RISC-Wind)）
- **开源协议**：本项目基于 [Apache License 2.0](LICENSE) 协议开源发布，版权、修改声明与第三方组件协议详见 [`NOTICE`](NOTICE)。
- **修改说明**：本仓库（`GeminiMortal/RISC-Wind`）基于上游 Apache-2.0 开源版本修改，补充了 macOS/Linux 宿主层 POSIX 支持、跨平台 CMake 构建适配及相关文档更新；具体修改清单见 [`NOTICE`](NOTICE)，参与贡献请查阅 [`CONTRIBUTING.md`](CONTRIBUTING.md)。
