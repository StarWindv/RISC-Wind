# 架构

| 文档                                            | 内容                                                                    |
|-------------------------------------------------|-------------------------------------------------------------------------|
| [ISA 与指令](../architecture/isa.md)            | 寄存器、访存、ALU、跳转、设备/系统指令、立即数编码与设计约定            |
| [CPU 状态与特权](../architecture/cpu-system.md) | CSR、Supervisor/User、异常/中断、trap 入口/返回、双错误、上下文切换     |
| [内存与 MMU](../architecture/memory.md)         | 64-bit 物理地址空间、稀疏内存、MMU 权限区域、MPU 与分页的边界、子字访存 |
| [启动与镜像](boot-and-images.md)                | `RWINDIMG` 格式、启动信息块、BooterLoader/BootLoader 启动流程           |
| [配置文件](config.md)                           | `config.bin` 字段表、校验规则、NIC 参数与端口映射                       |
| [MMIO](mmio.md)                                 | MMIO 窗口布局、访问规则与各设备入口                                     |

设备寄存器与行为细节见 [设备](../devices/index.md).
