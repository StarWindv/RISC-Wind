# 编程

| 文档                                             | 内容                                                |
|--------------------------------------------------|-----------------------------------------------------|
| [WindAssembly 汇编器](windassembly/index.md)     | 源文件语法、段与数据、宏、`LET`、可重定位目标与链接 |
| [wind_io 汇编 I/O 库](wind-io.md)                | `Lib/wind_io.asm` 的 API、C 调用与寄存器约定        |
| [C ABI](../toolchain/c-abi.md)                   | 数据模型、寄存器约定、调用约定、帧布局与限制        |
| [LLVM 18 后端](../toolchain/llvm-backend.md)     | `windllc-llvm` 构建、选项、实现结构与测试           |
| [JIT](../toolchain/jit.md)                       | 可选的 x86-64 copy-and-patch JIT                    |
| [picolibc Wind 平台层](../toolchain/picolibc.md) | picolibc 头文件、机器层、socket 与 `__multi3`       |

底层设备寄存器见 [设备](../devices/index.md), 系统与异常机制见 [架构](../architecture/index.md).
