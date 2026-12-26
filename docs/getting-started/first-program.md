# 第一个 WindAssembly 程序

WindAssembly 的基本书写形式是 `助记符 参数组 接收者`, 例如 `SADD 1, NR1 NR2` 表示把 `1 + NR1` 写入 `NR2`.
下面的程序通过终端 MMIO 输出 `HI`:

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
    STRAI 3, 10 NR1           // '\n'
    HALT
```

汇编为镜像:

```powershell
build/windasm.exe hello.asm -o .temp/hello.img -e _start
```

`-e _start` 指定入口地址; 省略时入口是第一个可执行段的起始地址. 更完整的语法见 [WindAssembly](../programming/windassembly/index.md).

## 在完整模拟器上运行

完整启动流程:

```text
emulator.exe <config.bin> [--disk <ssd.img>] [--max-steps <n>]
  -> BooterLoader 读取 config.bin, 装载 BootLoader 到 reset_vector
  -> BooterLoader 在 guest 物理地址 0x0000 写入启动信息块
  -> 按 config 可选装载键盘控制器固件
  -> BootLoader 从启动信息块 0x18 读取 mmio_base, 初始化栈/时钟/终端, 输出 "BOOT"
  -> BootLoader 从 SSD 逻辑块 0 读取下一阶段 RWINDIMG
  -> 按段表装载、清零 BSS、登记 MMU 权限并跳转到入口
```

BootLoader 跳转到镜像入口时不会修改 `STATUS`, 下一阶段默认运行在 Supervisor 态.

### 1. 生成 BootLoader 镜像

```powershell
build/windasm.exe Firmware/BootLoader/bootloader.asm -o .temp/bootloader.img -e start
```

### 2. 生成键盘控制器固件镜像 (可选)

```powershell
build/windasm.exe Firmware/Keyboard/keyboard_firmware.asm -o .temp/keyboard_firmware.img -e entry
```

固件路径记录在 `config.bin` 的 `keyboard_firmware_path` 字段. 不安装固件时控制器静默, 终端不切换 raw 模式.

### 3. 生成配置与 SSD 镜像

`config.bin` 固定 2048 字节, 记录内存大小、复位向量、BootLoader 路径、键盘固件路径、MMIO 基址和 NIC 配置.
SSD 镜像第 0 个 4 KiB 块是元数据块, 用户镜像从逻辑块 0 开始存放. 可用 `Scripts/make_runable_img.py` 打包:

```powershell
python Scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run
python Scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run 0x100000 .temp/keyboard_firmware.img
python Scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run 0x100000 "" 0x200000000
build/emulator.exe .temp/run/config.bin --disk .temp/run/ssd.img --max-steps 100000
```

脚本默认写入 `--nic-backend nat`; 可加 `--nic-backend none` 关闭网卡, 或使用 `--dns-ip`/`--port-map` 等选项.
字段定义见 [配置](../architecture/config.md), SSD 布局见 [启动与镜像](../architecture/boot-and-images.md).

预期输出:

```text
BOOT
HI
```

模拟器正常停机时退出码为 0, CPU fault 时退出码为 2. `--max-steps` 用于防止死循环.
装载键盘固件时模拟器将宿主终端切为 raw 模式, 退出时恢复; Ctrl+C 作为 `0x03` 交给 guest, 输入回显由 guest 负责.

## 下一步

- 编写 C 程序: [第一个 C 程序](first-c-program.md)
- 查看寄存器与指令语义: [ISA](../architecture/isa.md)
- 查看 MMIO 设备: [设备](../devices/index.md)
