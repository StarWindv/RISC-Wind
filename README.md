# RISC-Wind: 64 位 CPU 模拟器与工具链

RISC-Wind 是一套完整的自定义 64 位指令集 (ISA) 实验平台(简称"Wind"), 包含: 

- 逐指令执行的 CPU 模拟器与 MMU、特权级、异常/中断机制; 
- 自定义汇编语言 **WindAssembly** 的汇编器 `windasm`; 
- 可重定位目标格式 `RWINDOBJ` 与链接器 `windld`; 
- 由 WindAssembly 编写的 BootLoader 和 `RWINDIMG` 镜像格式; 
- 终端、时钟、MMU 配置、中断控制器等 MMIO 设备; 
- 基于文件模拟的块设备 SSD, 以及异步磁盘命令; 
- C 语言工具链: LLVM 18 out-of-tree 后端 `windllc-llvm` (推荐) , 以及旧的栈机式后端 `windllc`. 

ISA、指令编码与系统机制的精确定义见 [`arch-guide.md`](arch-guide.md); 本文档侧重整体介绍、构建方法和程序开发流程. 

---

> 你或许想看看[这个](https://github.com/StarWindv/M2-Planet-Wind),<br>
> 我们令一个修改过的[M2-Planet](https://github.com/oriansj/M2-Planet)运行在了 Wind 上, 并且以 Wind 为后端自举了M2本身

---

> 如果有对 libc 的需求, 为什么不看看[它](https://github.com/starwindv/picolibc-wind)呢?<br>
> 这是我们修改过的[picolibc](https://github.com/picolibc/picolibc), 还附带了软浮点支持 (Wind 还没有 FPR)

---

## ToC

- [RISC-Wind: 64 位 CPU 模拟器与工具链](#risc-wind-64-位-cpu-模拟器与工具链)
  - [ToC](#toc)
  - [特性概览](#特性概览)
  - [仓库结构](#仓库结构)
  - [构建与测试](#构建与测试)
    - [构建模拟器与汇编/链接工具链](#构建模拟器与汇编链接工具链)
    - [构建 LLVM 18 后端](#构建-llvm-18-后端)
  - [第一个 WindAssembly 程序](#第一个-windassembly-程序)
  - [在完整模拟器上运行程序](#在完整模拟器上运行程序)
    - [1. 生成 BootLoader 镜像](#1-生成-bootloader-镜像)
    - [2. 生成键盘控制器固件镜像 (可选)](#2-生成键盘控制器固件镜像-可选)
    - [3. 准备配置文件和 SSD 镜像](#3-准备配置文件和-ssd-镜像)
  - [CPU 与指令集速览](#cpu-与指令集速览)
    - [寄存器](#寄存器)
    - [指令集分类](#指令集分类)
    - [内存映射与运行模式](#内存映射与运行模式)
  - [为 RISC-Wind 编写程序](#为-risc-wind-编写程序)
    - [终端输出、内存与 MMIO I/O](#终端输出内存与-mmio-io)
    - [方式一: WindAssembly 汇编](#方式一-windassembly-汇编)
    - [方式二: C 语言 + LLVM 18 后端](#方式二-c-语言--llvm-18-后端)
    - [多文件与链接](#多文件与链接)
  - [文档索引](#文档索引)

---

## 特性概览

- **64 位、8 字节定长指令**: 所有寄存器为 64-bit, 取指按 8 字节推进. 
- **16 个通用/具名寄存器**: 没有硬连线零寄存器, ALU 不隐式修改标志位. 
- **Load/Store 架构**: 运算只在寄存器间进行, 访存由专用指令完成. 
- **64 位小端序内存**: 数据访存以 8 字节对齐访问, MMIO 同样通过 64-bit 访问; 物理地址空间为完整 64-bit, 内存按 4 KiB 页稀疏分配. 
- **Supervisor / User 两级特权**: 支持 CSR、异常向量表、`ERET`、定时器/磁盘/软件/键盘/RTC/网卡中断. 
- **MMIO 外设**: 终端、时钟、MMU 配置设备、中断控制器、带可替换 Wind MCU 固件的键盘控制器、RTC 与网卡 (loopback / UDP 虚拟网线 / 用户态 NAT 后端); MMIO 基址可由配置调整. 
- **完整工具链**: 汇编 → 可重定位目标 → 链接 → 镜像 → BootLoader/模拟器. 
- **文件系统与磁盘操作系统**: 独立的 ext2 驱动与交互式 `wdos` (文件/目录管理、Shell 重定向与历史, 可直接加载运行磁盘上的 `RWINDIMG` 程序; 镜像内含 M2-Planet、CProc + QBE 编译器、Lua 解释器、guest `windasm`/`windld` 与 picolibc 头文件/库, 支持在 DOS 内直接编译并运行 C 程序与运行 Lua 脚本). 
- **C 语言支持**: LLVM 18 后端将优化后的 LLVM IR 生成 WindAssembly, 支持标量整数/指针、控制流、函数调用、递归、结构体/数组和全局数据; 另提供 CProc + QBE Wind 后端, 可直接在 wdos 内编译链接 picolibc 程序. 

## 仓库结构

| 路径             | 内容                                                                                                                                                                                    |
|------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `CPU/`           | CPU 核心、寄存器与译码、MMU、BooterLoader、模拟器入口                                                                                                                                   |
| `Devices/`       | MMIO 总线、终端、时钟、RTC、中断控制器、键盘控制器、网卡及 (loopback/udp-vnet/NAT) 后端                                                                                                |
| `SSD/`           | 文件模拟的 SSD 块设备与异步队列                                                                                                                                                         |
| `Assembler/`     | WindAssembly 汇编器、镜像与可重定位目标输出                                                                                                                                             |
| `Linker/`        | `windld` 链接器与 linker script 解析器                                                                                                                                                  |
| `Image/`         | `RWINDIMG`/`RWINDOBJ` 格式定义与镜像文件读取                                                                                                                                            |
| `Firmware/`      | 固件与驱动: `BootLoader/`、`Keyboard/`、`FileSystem/` (ext2)、`Disk/` (`wind_disk.asm`)、`RTC/` (`wind_rtc.asm`、日历库与演示)、`Network/` (网卡驱动、TCP/IP 协议栈与 socket 库) |
| `Lib/`           | 通用汇编库 `wind_macros.asm` 与终端 I/O 库 `wind_io.asm`                                                                                                                                |
| `Examples/`      | 示例 (`fib30.asm`、`fib30.c`、`io_demo.c`、`kbd_demo.asm`、`kbd_echo.c`) 与磁盘操作系统 `wdos/` (内核、示例程序、guest 工具链与 Lua 移植、picolibc 平台层、宿主打包工具、测试)          |
| `Compiler/`      | C ABI 文档与旧栈机式后端 `windllc`                                                                                                                                                      |
| `Compiler/llvm/` | LLVM 18 out-of-tree 目标后端 `windllc-llvm`                                                                                                                                             |
| `arch-guide.md`  | 权威架构与指令集文档                                                                                                                                                                    |

## 构建与测试

### 构建模拟器与汇编/链接工具链

需要 CMake 4.4+、Clang 或 GCC; Windows 上可使用 MinGW Makefiles. 确保 `clang` 和 `mingw32-make` 在 `PATH` 中: 

```powershell
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

若工具不在 `PATH` 中, 可通过 `-DCMAKE_C_COMPILER=<clang>`、`-DCMAKE_MAKE_PROGRAM=<make>` 指定. 

`CMakeLists.txt` 会从 `PATH` 或环境变量 `LLVM_HOME` / `LLVM_ROOT` 查找 LLVM 18, 也可传入
`-DLLVM_ROOT=<llvm-install-prefix>`. 可选变量包括: 

- `LLVM_RESOURCE_DIR`: clang 的 `-resource-dir`; 
- `LLVM_C_INCLUDE_DIR` / `LLVM_C_LIBRARY` / `LLVM_C_DLL`: 旧 `windllc` 使用的 LLVM 18 C API; 
- `WIND_CLANG`: 编译器集成测试使用的 clang; 
- `WIND_LLVM_WINDLLC`: 新 LLVM 后端可执行文件路径, 默认指向 `Compiler/llvm/build/windllc-llvm.exe`; 
- `WIND_ENABLE_JIT`: 可选开启 x86-64 copy-patch JIT (默认 OFF, 仅 Windows x86-64 主机; 见 `CPU/jit/jit.md`). 

构建产物位于 `build/`, 主要包括: 

```text
build/windasm.exe          WindAssembly 汇编器
build/windld.exe           链接器
build/emulator.exe         CPU 模拟器
build/windllc.exe          旧版栈机式 C 后端 (找到 LLVM C API 时构建) 
```

### 构建 LLVM 18 后端

新后端位于 `Compiler/llvm/`, 使用独立的 CMake 工程构建. 需要本机安装 LLVM 18 开发库、`clang-cl`、`lld-link`、`llvm-tblgen`、Ninja, 以及 MSVC 头文件和 Windows SDK: 

```powershell
cmake -S Compiler/llvm -B Compiler/llvm/build -G Ninja `
  "-DCMAKE_TOOLCHAIN_FILE=$PWD/Compiler/llvm/cmake/Toolchain.cmake" `
  "-DWIND_LLVM_ROOT=<llvm-install-root>" `
  "-DWIND_MSVC_DIR=<msvc-toolchain-root>" `
  "-DWIND_WINDOWS_SDK_DIR=<windows-sdk-root>" `
  "-DWIND_WINDOWS_SDK_VERSION=<windows-sdk-version>" `
  -DCMAKE_BUILD_TYPE=Release
ninja -C Compiler/llvm/build
```

生成 `Compiler/llvm/build/windllc-llvm.exe`. 详细说明见 [`Compiler/llvm/README.md`](Compiler/llvm/README.md). 

## 第一个 WindAssembly 程序

WindAssembly 的基本书写形式是 `助记符 参数组 接收者`, 例如 `SADD 1, NR1 NR2` 表示把 `1 + NR1` 写入 `NR2`. 下面是一个通过终端 MMIO 输出 `HI` 的完整程序: 

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB TPR, TPR TPR
    SADD 0x1F000, TPR TPR     // 设置栈顶

    SSUB NR1, NR1 NR1         // NR1 = 0
    SADD 0x18, NR1 NR1        // 启动信息块: mmio_base 字段
    LOAD NR1 NR1              // 终端 TX 窗口地址
    STRAI 3, 72 NR1           // 'H'
    STRAI 3, 73 NR1           // 'I'
    STRAI 3, 10 NR1           // '/n'
    HALT
```

汇编为镜像文件: 

```powershell
build/windasm.exe hello.asm -o .temp/hello.img -e _start
```

`-e _start` 指定镜像入口地址; 如果省略, 默认入口是第一个可执行段起始地址. 
`@[set_locate(target=...)]` 指定当前段在物理内存中的位置; 一个程序可以包含多个代码/数据段. 

更完整的 WindAssembly 语法 (段权限、数据定义、宏、`LET` 变量、`ADDR`、可重定位目标与链接) 见 [`Assembler/pseudo_inst.md`](Assembler/pseudo_inst.md). 

如果需要输出字符串、十六进制或十进制数字, 可以直接使用随附的 [`Lib/wind_io.asm`](Lib/wind_io.asm), 
不必手写终端 MMIO 细节, 见 [`Lib/wind_io.md`](Lib/wind_io.md). 

## 在完整模拟器上运行程序

完整模拟器流程为: 

```text
emulator.exe <config.bin> [--disk <ssd.img>] [--max-steps <n>]
  -> BooterLoader 读取 config.bin, 装载 BootLoader 到 reset_vector
  -> BooterLoader 在 guest 物理地址 0x0000 写入启动信息块 (magic / memory_size / mmio_base / mmio_size)
  -> 按 config 可选装载键盘控制器固件, 并在有固件时启动 raw 键盘输入
  -> BootLoader 从启动信息块 0x18 读取 mmio_base, 初始化栈、时钟和终端, 输出 "BOOT"
  -> BootLoader 从 SSD 逻辑块 0 读取下一阶段 RWINDIMG
  -> 按段表装载、清零 BSS、登记 MMU 权限, 并跳转到镜像入口
```

`config.bin` 的 `memory_size` 是完整 64-bit 物理地址上界, 模拟器按 4 KiB 页稀疏分配宿主内存;
`mmio_base` 指定 MMIO 窗口基址 (默认 `0x10000000`), BootLoader 与 guest 库从启动信息块 `0x18` 读取它.

BootLoader 跳转到镜像入口时不会修改 `STATUS`, 因此下一阶段程序默认仍在 **Supervisor 态**
 (通常作为内核/加载器运行) . `@[code(user=true)]` 等镜像 `USER` 标志只设置 MMU 权限, 不会改变
CPU 当前特权级; 如果要运行 User 态程序, 由内核设置 `EPC`、`STATUS.PMODE=0` 后执行 `ERET` 切换. 

### 1. 生成 BootLoader 镜像

```powershell
build/windasm.exe Firmware/BootLoader/bootloader.asm -o .temp/bootloader.img -e start
```

### 2. 生成键盘控制器固件镜像 (可选)

```powershell
build/windasm.exe Firmware/Keyboard/keyboard_firmware.asm -o .temp/keyboard_firmware.img -e entry
```

固件是运行在键盘控制器自带 Wind MCU 上的独立 `RWINDIMG` 程序, 可像 BootLoader 一样替换;
路径记录在 `config.bin` 的 `keyboard_firmware_path` 字段. 不安装固件时控制器保持静默, 终端也不会切到 raw 模式(兼容旧配置).

### 3. 准备配置文件和 SSD 镜像

`config.bin` 固定 2048 字节, 记录内存大小、复位向量、BootLoader 装载地址和路径、可选的键盘控制器固件路径、MMIO 基址 `mmio_base`, 以及 NIC 后端/MAC/NAT 参数/入站端口映射表 (偏移 `0x630` 起, 详见 `arch-guide.md` 2.5).
SSD 镜像的第 0 个 4 KiB 块是元数据块, 数据区从文件偏移 4096 开始; 用户程序镜像从 SSD
逻辑块 0 (对应数据区起始位置) 开始存放. [这个 Python 脚本](./Scripts/make_runable_img.py)可以把任意 `RWINDIMG`
打包成模拟器所需文件; 第 5 个参数可选地传入键盘固件镜像路径, 第 6 个参数可选地传入 `mmio_base` (0 表示默认 `0x10000000`), 并通过 `--nic-backend`/`--dns-ip`/`--port-map` 等选项写入 NIC 配置 (默认 `--nic-backend nat`):

```powershell
python scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run
python scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run 0x100000 .temp/keyboard_firmware.img
python scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run 0x100000 "" 0x200000000
python scripts/make_runable_img.py .temp/net.img .temp/bootloader.img .temp/run 0x200000 "" 0 --port-map tcp:8080:80
build/emulator.exe .temp/run/config.bin --disk .temp/run/ssd.img --max-steps 100000
```

预期输出: 

```text
BOOT
HI
```

模拟器正常停机时退出码为 0, CPU 发生 fault 时退出码为 2. `--max-steps` 可用于防止死循环. 
`BootLoader` 会先输出 `BOOT` 横幅, 因此后续输出会紧跟在它之后. 
装载键盘固件时, 模拟器会把终端输入切到 raw 模式(按键事件直接送入控制器, 不回显), 退出时恢复原终端模式;
输入回显与行编辑由 guest 软件完成. raw 模式下 Ctrl+C 会作为 0x03 交给 guest, 而不是终止模拟器. 

## CPU 与指令集速览

### 寄存器

共 16 个 64-bit 寄存器, 编号 `0x0..0xF`: 

|       编号 | 名称         | 含义                                                      |
|-----------:|--------------|-----------------------------------------------------------|
|      `0x0` | `MR`         | Misc Register, 普通具名寄存器; 复位为 0, 但不是恒零寄存器 |
| `0x1..0xA` | `NR1`..`NRA` | 10 个通用寄存器; `NRA` 即 NR10                            |
|      `0xB` | `TPR`        | 栈顶指针 (Stack Top) , 栈向低地址增长                     |
|      `0xC` | `BPR`        | 栈底指针 (Stack Bottom)                                   |
|      `0xD` | `LR`         | 链接寄存器 (返回地址)                                     |
|      `0xE` | `NIP`        | 下一条指令指针 (PC) ; 读取时得到当前指令地址 + 8          |
|      `0xF` | `FPR`        | 帧指针 (Frame Pointer)                                    |

C ABI 对寄存器的分工见 [`Compiler/abi.md`](Compiler/abi.md). 手工汇编可以自由使用寄存器, 
但与 C 代码交互或调用 `windllc-llvm` 生成的函数时应遵守 ABI. 

### 指令集分类

指令全部为 64-bit 定长, 内存为小端序. 核心助记符如下: 

| 类别      | 指令                                                         | 说明                                                                                             |
|-----------|--------------------------------------------------------------|--------------------------------------------------------------------------------------------------|
| 访存/传送 | `LOAD`、`ALOAD`、`STR`、`STRA`、`STRAI`、`ASTR`、`COPY`      | `LOAD` 读内存; `ALOAD` 间接读; `STR` 写内存; `STRA`/`ASTR` 通过寄存器地址读写; `COPY` 寄存器复制 |
| 标量 ALU  | `SADD`、`SSUB`、`NANDT`、`LGR`、`LSFT`、`LRSFT`              | 64-bit 加法、减法、与非、无符号大于比较、左移、逻辑右移                                          |
| 跳转      | `JMP`、`JZ`、`JNZ`                                           | 无条件跳转、寄存器为零/非零时跳转; 目标可为标签或寄存器                                          |
| 系统/设备 | `HALT`、`TRAP DISK`、`TRAP SOFT`、`CSR GET/SET/XCHG`、`ERET` | 停机、磁盘命令、软件陷阱、CSR 访问、异常返回                                                     |

语法与编码要点: 

- 标量 ALU 的两个源按 `s1, s2` 顺序排列, 结果写入接收者: `SADD s1, s2 rd` 计算 `s1 + s2`. 
- 一个源可以是立即数, 但不能同时两个都是立即数; 立即数按无符号值使用, 环绕按 64-bit 运算. 
- `LSFT amount, value rd` 与 `LRSFT amount, value rd` 中, `amount` 为第一个操作数 (寄存器或立即数) , 
  `value` 必须为寄存器; 移位量 `>= 64` 时结果为 0. 
- `LGR s1, s2 rd` 按无符号值比较: `rd = (s1 > s2) ? 1 : 0`. 
- `STRAI immlen, imm addr` 中 `immlen` 取 0..5, 表示立即数位宽为 `2^immlen` 位 (例如 `immlen=3` 为 8-bit) . 
- 所有数据访存为 64-bit 小端访问, 要求 8 字节对齐; 非法地址或权限错误会进入异常流程. 
- 手工调用使用两条相邻指令建立返回地址: 

```asm
SADD 8, NIP LR      // LR = 当前地址 + 8 + 8 = JMP 的下一条指令地址
JMP target          // 间接调用可用 JMP NRx
```

函数返回使用 `JMP LR`. 栈操作示例: 

```asm
SSUB TPR, 8 TPR     // 分配 8 字节栈空间
STR NR1 TPR         // 保存 NR1
LOAD NR1 TPR        // 读取
SADD TPR, 8 TPR     // 释放
```

完整的指令编码、立即数布局和语义见 [`arch-guide.md`](arch-guide.md). 

### 内存映射与运行模式

物理内存大小由配置中的 `memory_size` 决定 (完整 64-bit 上界, 稀疏按 4 KiB 页分配).
MMIO 窗口基址由配置 `mmio_base` 决定 (默认 `0x10000000`), 窗口总长 `0x10000` 字节, 每个设备占 `0x1000` 字节. 
BooterLoader 把实际 `mmio_base` 写入 guest 物理地址 `0x0000` 的启动信息块 (`magic="WINDBOOT"`, `memory_size` 在 `0x10`, `mmio_base` 在 `0x18`, `mmio_size` 在 `0x20`);
BootLoader 和 guest 库都从 `0x18` 读取 MMIO 基址:

| 基址 + 偏移   | 设备                  | 主要寄存器                                                                                                |
|---------------|-----------------------|-----------------------------------------------------------------------------------------------------------|
| `+0x0000`     | 终端 `Terminal`       | `+0x00 TX`、`+0x08 STATUS`、`+0x10 ROWS`、`+0x18 COLUMNS`                                                 |
| `+0x1000`     | 时钟 `Clock`          | `+0x00 FREQUENCY`、`+0x08 CONTROL`、`+0x10 TICKS`、`+0x18 COMPARE`                                        |
| `+0x2000`     | MMU 配置              | `+0x00 START`、`+0x08 LENGTH`、`+0x10 PERMISSIONS`、`+0x18 COMMAND`、`+0x20 STATUS`、`+0x28 REGION_COUNT` |
| `+0x3000`     | 中断控制器 `INTC`     | `+0x00 PENDING`、`+0x08 ENABLE`、`+0x10 CLEAR`、`+0x18 TRIGGER`                                           |
| `+0x4000`     | 键盘控制器 `Keyboard` | `+0x00 DATA`、`+0x08 STATUS`、`+0x10 CONTROL`                                                             |
| `+0x5000`     | RTC                   | `+0x00 DR`、`+0x08 MR`、`+0x10 LR`、`+0x18 CR`、`+0x20 IMSC`、`+0x28 RIS`、`+0x30 MIS`、`+0x38 ICR`    |
| `+0x6000`     | 网卡 `NIC`            | `+0x00 MAC_ADDR`、`+0x08 CTRL`、`+0x10 STATUS`、`+0x18 ICR`、`+0x20 IMS`、`+0x28 IMC`、`+0x30 ICS`、`+0x38 ITR`、`+0x40 CAP`、`+0x200 队列块` |

- **特权级**: Supervisor 与 User; 复位后为 Supervisor, BootLoader 拉起下一阶段后也仍为 Supervisor. 
  `STATUS.MODE` 只会被 trap (自动切到 Supervisor) 和 `ERET` (恢复为 `STATUS.PMODE`) 改变; 
  镜像段的 `USER` 标志只是 MMU 权限位, 不是运行模式选择位. MMIO 只允许 Supervisor 访问. 
- **进入 User 态**: 内核设置用户代码/数据/栈的 MMU 区域 (带 `USER` 权限) 、异常向量表、`EPC=用户入口`、
  `STATUS.PMODE=0`、`PIE=期望的 IE`, 然后执行 `ERET`; 用户程序通过 `TRAP SOFT`、异常或中断 trap
  自动回到 Supervisor, 由内核保存/恢复上下文并调度. 硬件进入 trap 时不会自动压栈或切换栈, 
  通用寄存器和 trap frame 由软件保存. 
- **硬件 MMU 范围**: 当前硬件是一个 MPU: 访存/取指直接使用物理地址, 
  硬件检查已登记区间的 R/W/X/USER 权限, 但没有页表基址寄存器、TLB、页表遍历和缺页异常. 
  因此当前内核只能做物理区间划分/权限切换, 不能透明提供按进程的虚拟地址空间. 
  标准分页系统中的分工是: 硬件负责每次访存的地址翻译与权限检查 (TLB 命中/页表遍历) 并产生缺页异常; 
  内核负责虚拟地址空间布局、物理页分配、建立/修改页表、缺页异常处理和切换页表基址. 
  等它扩展后, 在内核实现页表管理, 不然现在只能做慢速软件虚拟内存... 
- **CSR**: `STATUS=0`、`EPC=1`、`CAUSE=2`、`FAULT_ADDR=3`、`VECTOR_BASE=4`、`SCRATCH=5`. 
- **异常向量**: `1` 非法指令、`2` 内存访问异常、`3` MMIO 异常、`4` 磁盘错误、`5` `TRAP SOFT`; 
  中断向量为 `16` Timer、`17` Disk、`18` Software、`19` Keyboard、`20` RTC、`21` NIC. 
- 发生 trap 时硬件只更新 CSR 并跳转到 `VECTOR_BASE + vector * 8` 指向的 handler; 
  不会自动压栈或切换栈, trap frame 由软件自行设计. 

MMU 权限、BootLoader 细节和异常/中断语义见 [`arch-guide.md`](arch-guide.md) 的 2.5–2.10 节. 

## 为 RISC-Wind 编写程序

### 终端输出、内存与 MMIO I/O

- **终端输出**: 向 `mmio_base + 0x00` (`TX`) 写入 64-bit 值, 终端把低 8 位作为字符输出; 
  `mmio_base + 0x08` (`STATUS`) bit0 恒为 1; `mmio_base + 0x10` (`ROWS`) 和 `mmio_base + 0x18` (`COLUMNS`)
  为只读寄存器, 每次读取时查询宿主控制台的可见行列数, 非控制台时回退 `24x80`. 终端没有输入寄存器. 默认 `mmio_base` 为 `0x10000000` (guest 从 0x18 读取). 
- **键盘输入**: 键盘控制器 MMIO 位于 `mmio_base + 0x4000`, 提供 `DATA`/`STATUS`/`CONTROL` 与 1 MiB 输出 FIFO;
  控制器内置 Wind MCU 执行可替换固件, 将宿主 raw 按键事件转换为 UTF-8 字节(含特殊键序列)并入队, 
  可触发 INTC Keyboard 线(line 3, 向量 19). 宿主终端只负责采集按键, 回显与行编辑由 guest 负责;
  `Firmware/Keyboard/wind_kbd.asm` 提供 `wind_kbd_init`、`wind_kbd_poll`、`wind_kbd_getc`、`wind_kbd_readline`. 
- **内存读写**: 使用 `LOAD` / `STR` / `STRAI` 等指令, 64-bit 小端、8 字节对齐; 
  字节数组需要按对齐字读取后用移位和掩码提取, 或直接使用 `wind_io.asm` 的 `wind_puts`. 
- **MMIO 设备**: 所有 MMIO 访问都是 64-bit 对齐, 并且只允许 Supervisor 访问; 
  时钟、MMU 配置、中断控制器和键盘控制器见上方内存映射表及 `arch-guide.md` 2.7 节. 
- **User 态输出限制**: User 态访问任何 MMIO (包括终端和键盘控制器) 都会触发 MMIO 异常 (向量 3) . 
  `Lib/wind_io.asm` 与 `Firmware/Keyboard/wind_kbd.asm` 的函数直接访问 MMIO, 只能用于 Supervisor 态 (内核或独立 Supervisor 程序) ; 
  User 态程序必须通过 `TRAP SOFT` 等 trap 请求内核代为输出/输入, 系统调用约定由内核自行定义. 
- **持久化 I/O**: SSD 以 4096 字节块为单位, 通过 `TRAP DISK` 异步读写 (BootLoader 就是其示例) ; 
  `Firmware/Disk/wind_disk.asm` 把 `TRAP DISK` 封装为 C ABI 的阻塞读写函数; `Firmware/FileSystem/`
  提供独立的 ext2 文件系统驱动 (4096 字节块、大文件间接块、格式化与检查), `Examples/wdos/` 在其上实现
  交互式 Shell、文件/目录命令与 `RWINDIMG` 程序加载运行, 并通过 `TRAP SOFT` syscall 支持链接 picolibc 的
  Wind C 程序以及镜像内的 M2-Planet 工具链. 除键盘外, 其他输入也可来自内存数据或 SSD 模块. 

完整说明与全部示例见 [`Lib/wind_io.md`](Lib/wind_io.md) 与 [`Firmware/Keyboard/wind_kbd.md`](Firmware/Keyboard/wind_kbd.md). 
前者列出 `Lib/wind_io.asm` 的 `wind_putc`、`wind_puts`、`wind_puthex64`、`wind_putdec` 四个函数的参数、寄存器和栈使用约定, 
并详细说明特权级切换、硬件 MMU 范围以及 User 态输出限制; 后者说明键盘控制器寄存器、固件替换与 `wind_kbd.asm` 驱动库. 

### 方式一: WindAssembly 汇编

适合底层控制、启动代码、实验指令与系统机制. 汇编流程: 

```powershell
build/windasm.exe Examples/fib30.asm -o .temp/fib30_asm.img -e entry
```

WindAssembly 支持: 

- 标签与跨段跳转、`@[code]` / `@[data]` 段声明、段权限与 `USER` 标志; 
- `@[byte(n)]`、`@[chars(zero_end=...)]` 数据定义与 BSS; 
- `#define` 文本宏与带参数宏、`%%local` 局部标签、`@[include(path=...)]`; 
- `LET cond_reg, base+offset name` 地址表达式变量; 
- `ADDR symbol reg` 取地址伪指令; 
- `windasm -c` 生成 `RWINDOBJ`, 配合 `windld` 做多模块链接. 

详细语法见 [`Assembler/pseudo_inst.md`](Assembler/pseudo_inst.md). 常用宏 (乘法、除法、算术右移等) 
见 `Lib/wind_macros.asm`, 终端输出函数见 `Lib/wind_io.asm`, 手写递归示例见 `Examples/fib30.asm`. 

### 方式二: C 语言 + LLVM 18 后端

C 语言由两条命令编译到 WindAssembly: `clang -O2 -S -emit-llvm` 负责 LLVM IR 优化, 
`windllc-llvm` 负责指令选择、寄存器分配和 WindAssembly 发射. 

```c
// Examples/fib30.c
long fib(long n) {
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

long entry(void) {
    return fib(30);
}
```

```powershell
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples/fib30.c -o .temp/fib30.ll

Compiler/llvm/build/windllc-llvm.exe .temp/fib30.ll `
  -o .temp/fib30.s --start entry

build/windasm.exe .temp/fib30.s -o .temp/fib30.img -e _start
```

`--start entry` 会额外生成 `_start` 包装代码: 设置栈顶 (默认 `0x1F000`, 可用 `--stack-top` 修改) 、
调用 `entry`, 返回后执行 `HALT`. 如果已有 `.ll`, 可以先运行 `opt -O2` 再交给 `windllc-llvm`. 

C ABI、支持特性、运行库辅助函数和限制见 [`Compiler/abi.md`](Compiler/abi.md); 
LLVM 后端构建与选项见 [`Compiler/llvm/README.md`](Compiler/llvm/README.md). 

除 LLVM 后端外, 仓库还维护 QBE 的 Wind 后端 (位于 `.repos/QBE/QBE/wind/`) 与 CProc 的
Wind 目标 (位于 `.repos/QBE/CProc/`, 含内置预处理器). `Examples/wdos/build.py` 会将
CProc 前端与 QBE 交叉编译为 wdos 镜像内的 `/cproc.img` 与 `/qbe.img`, 并配合
`/picolibc/include`、`/cproc/include`、`/windasm.img`、`/windld.img` 在 wdos 内直接完成
C 源文件 → QBE IR → WindAssembly → `.rwo` → picolibc 可执行镜像的流程;
`.repos/lua` 存在时 `build.py` 还会用同一套 Wind C 工具链编译 `onelua.c` 生成 `/lua.img`
(Lua 5.5 解释器); 详见 [`Examples/wdos/wdos.md`](Examples/wdos/wdos.md). 

### 多文件与链接

多个汇编文件 (或由编译器生成的目标) 可以先分别生成可重定位目标, 再用 linker script 链接: 

```powershell
build/windasm.exe -c a.asm -o a.rwo
build/windasm.exe -c b.asm -o b.rwo
build/windld.exe -T layout.ld -o app.img -e _start a.rwo b.rwo
```

`layout.ld` 示例: 

```ld
ENTRY(_start)
SECTIONS {
  .text 0x1000 : { *(.text) }
  .data 0x8000 : { *(.data) }
  .bss  0xA000 : { *(.bss) }
}
```

可重定位模式下不能用 `@[set_locate]`; 跨模块引用的符号和入口符号需要用 `@[export]` 导出. 
`@[code(name="...")]` / `@[data(..., name="...")]` 可自定义输入节名, 供 linker script 匹配. 

## 文档索引

| 文档                                                             | 内容                                                                             |
|------------------------------------------------------------------|----------------------------------------------------------------------------------|
| [`arch-guide.md`](arch-guide.md)                                 | 架构与指令集设计, 包含几乎全部思路和内容, 不过较为粗糙                           |
| [`Assembler/pseudo_inst.md`](Assembler/pseudo_inst.md)           | WindAssembly 汇编语法、伪指令、宏、数据段、可重定位目标与链接                    |
| [`Lib/wind_io.md`](Lib/wind_io.md)                               | 终端 MMIO、内存/MMIO 读写规则、汇编 I/O 库 API、C 调用示例、特权级切换与输出限制 |
| [`Firmware/Keyboard/wind_kbd.md`](Firmware/Keyboard/wind_kbd.md) | 键盘控制器寄存器、raw 输入模式、固件替换与 `wind_kbd.asm` 驱动库                 |
| [`Firmware/FileSystem/ext2.md`](Firmware/FileSystem/ext2.md)     | 独立 ext2 文件系统驱动: 块缓存、inode/目录/大文件、格式化与 fsck 检查            |
| [`Firmware/Disk/wind_disk.md`](Firmware/Disk/wind_disk.md)       | `TRAP DISK` 的 C ABI 驱动库 `wind_disk.asm`                                      |
| [`Firmware/RTC/wind_rtc.md`](Firmware/RTC/wind_rtc.md)           | RTC 驱动库 `wind_rtc.asm`、日历换算库与裸机演示                                   |
| [`Firmware/Network/wind_nic.md`](Firmware/Network/wind_nic.md)   | 网卡驱动 (描述符环、缓冲区池、中断/轮询)                                          |
| [`Firmware/Network/wind_net.md`](Firmware/Network/wind_net.md)   | Guest TCP/IP 协议栈与裸机 socket 库                                              |
| [`Examples/wdos/wdos.md`](Examples/wdos/wdos.md)                 | wdos 磁盘操作系统: Shell 命令、程序模型、构建打包与测试                          |
| [`Compiler/abi.md`](Compiler/abi.md)                             | C ABI、调用约定、栈布局、编译器流水线、支持范围与限制                            |
| [`Compiler/llvm/README.md`](Compiler/llvm/README.md)             | LLVM 18 out-of-tree 后端的构建、选项、实现结构与使用示例                         |
| [`Examples/fib30.asm`](Examples/fib30.asm)                       | 手写 WindAssembly 递归 `fib(30)` 示例                                            |
| [`Examples/fib30.c`](Examples/fib30.c)                           | C 语言 `fib(30)` 示例                                                            |
| [`Examples/io_demo.c`](Examples/io_demo.c)                       | C 调用 `Lib/wind_io.asm` 汇编 I/O 库的示例                                       |
| [`Examples/kbd_demo.asm`](Examples/kbd_demo.asm)                 | 使用 `Firmware/Keyboard/wind_kbd.asm` 的回显与行编辑示例                         |
| [`Examples/kbd_echo.c`](Examples/kbd_echo.c)                     | C 键盘回显实测程序 (输入 `exit` 退出)                                            |
