# RISC-Wind 文档

RISC-Wind 是自定义 64 位 ISA (Wind) 的 CPU 模拟器、汇编/链接工具链、MMIO 设备、ext2 驱动与磁盘操作系统 wdos 组成的完整实验平台.

## 文档导航

| 分类                             | 内容                                                            |
|----------------------------------|-----------------------------------------------------------------|
| [入门](getting-started/index.md) | 构建模拟器与工具链, 编写并运行第一个程序, 测试套件              |
| [架构](architecture/index.md)    | ISA、CPU 状态与特权、MMU/内存、启动与镜像、`config.bin`、MMIO   |
| [设备](devices/index.md)         | 终端、时钟、中断控制器、键盘、RTC、网卡、SSD                    |
| [编程](programming/index.md)     | WindAssembly、终端 I/O 库、底层访存与字节访问                   |
| [工具链](toolchain/index.md)     | C ABI、LLVM 18 后端、JIT、picolibc Wind 平台层                  |
| [网络](networking/index.md)      | Guest 协议栈、网卡驱动与 NAT 后端、裸机/网络 socket、Lua socket |
| [wdos](wdos/index.md)            | wdos 内核、Shell、程序模型、syscall、guest 工具链与运行时       |
| [文件系统](filesystem/ext2.md)   | 独立 ext2 文件系统驱动                                          |
| [优化与加速演进计划](optimization-and-acceleration-plan.md) | CPU (JIT/多核) 与 GPU (Metal/显示/Compute) 分阶段架构设计 |

## 按任务查找

- 想快速跑起一个程序: [构建](getting-started/build.md) → [第一个程序](getting-started/first-program.md)
- 想查指令、CSR、异常或 MMIO 寄存器: [ISA](architecture/isa.md)、[CPU 系统](architecture/cpu-system.md)、[设备](devices/index.md)
- 想写汇编或用 C 编译 Wind 程序: [WindAssembly](programming/windassembly/index.md)、[C ABI](toolchain/c-abi.md)、[LLVM 后端](toolchain/llvm-backend.md)
- 想在 wdos 里开发或构建镜像: [wdos 概览](wdos/index.md)、[syscall](wdos/syscalls.md)、[工具链](wdos/toolchain.md)
- 想启用网络或排查端口映射: [网络概览](networking/index.md)、[NAT 后端](networking/nat-backend.md)
