# 测试

构建完成后使用 CTest 运行测试:

```powershell
ctest --test-dir build --output-on-failure
ctest --test-dir build -R "rtc_test|nic_test" --output-on-failure
```

部分集成测试需要 `clang`、`windllc-llvm`、`windasm`、`windld`、Python 与 `.repos/` 依赖; 不满足条件时 CMake 会跳过对应测试.

## 主要测试

| 范围           | 测试                                                                                                      | 说明                                                                     |
|----------------|-----------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------|
| CPU/工具链     | `cpu_test`, `cpu_ssd_test`, `mmu_test`, `system_test`, `boot_test`, `bootloader_test`                     | CPU 指令、MMU、异常/中断、启动与 BooterLoader 配置解析                   |
| 汇编/链接/编译 | `assembler_test`, `linker_test`, `compiler_test`, `compiler_llvm_test`                                    | 汇编器、链接器、旧 windllc 与 LLVM 18 后端                               |
| 设备           | `device_test`, `rtc_test`, `nic_test`, `nic_nat_test`, `keyboard_controller_test`, `kbd_test`, `ssd_test` | MMIO 设备、定时/闹钟、NIC 硬件与 NAT 后端、键盘控制器、SSD               |
| 固件库         | `io_test`, `macro_test`, `ext2_test`, `rtc_time_test`                                                     | 汇编 I/O 与宏、ext2 驱动、RTC 日历换算                                   |
| 裸机与网络     | `rtc_demo_test`, `network_demo_test`, `picolibc_network_test`                                             | RTC 裸机演示、Guest 协议栈 + NAT、picolibc 直接驱动网卡库                |
| wdos           | `wdos_test`, `wdos_network_test`, `wdos_lua_socket_test`                                                  | wdos 文件系统/Shell/工具链、socket syscall、Lua `socket` 模块            |
| JIT            | `jit_test`                                                                                                | 启用 `WIND_ENABLE_JIT` 时的 JIT 测试 (`wdos_test` 也会在 JIT 构建下运行) |

## 手动真实网络验证

`Firmware/Network/run_internet_demo.py` 需要宿主可访问互联网, 不属于 CTest:

```powershell
python Firmware/Network/run_internet_demo.py --root . `
  --clang <clang> --windllc <windllc-llvm> --windasm build/windasm.exe `
  --windld build/windld.exe --emulator build/emulator.exe
```

验证通过 NAT 后端的 DHCP、ICMP echo、DNS 解析、HTTP/TCP 与 UDP 查询. 说明见
[Guest 协议栈](../networking/guest-stack.md).
