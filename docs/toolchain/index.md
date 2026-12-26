# 工具链

| 文档                                | 内容                                                                    |
|-------------------------------------|-------------------------------------------------------------------------|
| [C ABI](c-abi.md)                   | 数据模型、寄存器约定、调用约定、帧布局、支持范围与限制                  |
| [LLVM 18 后端](llvm-backend.md)     | `windllc-llvm` 的构建、选项、实现结构与测试                             |
| [JIT](jit.md)                       | 可选的 x86-64 copy-and-patch JIT                                        |
| [picolibc Wind 平台层](picolibc.md) | picolibc Wind fork 的机器层、头文件、socket/close/`__multi3` 与裸机链接 |

wdos 镜像内工具链 (`M2-Planet`、`CProc`+`QBE`、picolibc 程序构建) 见 [wdos 工具链](../wdos/toolchain.md).
