# RISC-Wind 键盘输入与键盘驱动库

本文说明键盘控制器寄存器、宿主 raw 输入模式、可替换固件以及 guest 侧驱动库
[`wind_kbd.asm`](wind_kbd.asm). 硬件语义定义见 [`../../arch-guide.md`](../../arch-guide.md) 2.5 与 2.7 节. 

## 1. 用户输入模式

- 装载键盘控制器固件后, 模拟器把宿主终端输入切到 **raw 模式**: 关闭行缓冲、回显与 Ctrl+C 等信号处理,
  按键事件立即进入控制器; 模拟器退出时恢复原终端模式.
- 重定向的 `stdin` 按原始字节流送入同一事件队列, 每个字节作为一个无修饰的 unicode 事件.
- 宿主终端与键盘控制器**不回显**输入; 回显与行编辑由 guest 软件负责 (见下方 `wind_kbd_readline` 与 `../../Examples/kbd_demo.asm`).
- raw 模式下 Ctrl+C 不再是终止信号, 而是作为 `0x03` 字节交给 guest.
- 只写 guest 终端输出保持原样 (`mmio_base + 0x0000 TX`, `mmio_base` 从启动信息块 `0x18` 读取, 默认 `0x10000000`). 

## 2. 键盘控制器硬件 (guest 视角)

基址为 `mmio_base + 0x4000` (`mmio_base` 由 `config.bin` 配置并写入启动信息块 `0x18`, 默认 `0x10000000`),
仅 Supervisor 可访问; 所有寄存器为 64-bit 对齐访问:

| 偏移   | 寄存器    | 访问 | 说明                                                                               |
|--------|-----------|------|------------------------------------------------------------------------------------|
| `0x00` | `DATA`    | 只读 | 弹出并返回输出 FIFO 队首字节; FIFO 为空返回 0                                      |
| `0x08` | `STATUS`  | 只读 | bit0 `DATA_READY`, bit1 `OVERRUN`, bit2 `ENABLED`, bit3 `IRQ_ENABLED`              |
| `0x10` | `CONTROL` | 读写 | bit0 `ENABLE`, bit1 `IRQ_ENABLE`, bit2 `FLUSH` (写 1 清空 FIFO 与 OVERRUN, 读为 0) |

- 复位后控制器禁用 (`ENABLE=0`), 输出 FIFO 为空, 容量 1 MiB (1048576 字节).
- 只有 `ENABLE=1` 时固件才处理宿主事件并把输出字节放入 FIFO; 禁用期间宿主事件在控制器事件队列中暂存(容量 1 MiB, 131072 个 8 字节事件),
  重新启用后由固件继续转换, 不受 `FLUSH` 影响.
- FIFO 满时丢弃新字节并置 `OVERRUN`; `OVERRUN` 保持到 `FLUSH`; 读 `DATA` 不会清 `OVERRUN`.
- FIFO 按字符顺序读出: 用户提前输入的字节会留在 FIFO 中, guest 读取时先返回缓冲内容.
- 字节成功入队且 `IRQ_ENABLE=1` 时, 控制器向 INTC Keyboard 线 (line 3, CPU 中断向量 19) 发出边沿;
  pending 需 guest 写 INTC `CLEAR` 的 W1C 清除. 轮询方式可不依赖中断; `wind_kbd_getc` 在无数据时
  执行 `TRAP WAIT` 等待键盘中断, `getc` 与 `poll` 在读出字节后都会清除 Keyboard pending.

## 3. 控制器固件与替换

控制器内含独立 Wind MCU (16 KiB 内存), 在模拟器主循环中确定性步进执行 `RWINDIMG` 固件镜像. 
`config.bin` 的 `keyboard_firmware_path` (偏移 `0x420`, 512 字节) 指定固件文件路径:

```powershell
build/windasm.exe Firmware/Keyboard/keyboard_firmware.asm -o .temp/keyboard_firmware.img -e entry
python Scripts/make_runable_img.py .temp/hello.img .temp/bootloader.img .temp/run 0x100000 .temp/keyboard_firmware.img
```

- 固件镜像规则: 按 `RWINDIMG` 解析, 入口须位于可执行段内, 各段总长度 ≤ 8 KiB, 段范围在 MCU 16 KiB 内存内.
- 控制器 MCU 的私有 MMIO 基址固定为 `0x10000000` (与 guest 的 `mmio_base` 无关): `0x00 STATUS` (读, bit0 事件就绪);
  `0x08 EVENT` (读, 弹出打包宿主事件); `0x10 OUTPUT` (写, 低 8-bit 进入 guest 输出 FIFO).
- `EVENT` 布局: bit0..15 unicode (UTF-16 code unit), bit16..23 virtual key,
  bit24..31 modifiers (SHIFT=1, CTRL=2, ALT=4), bit32 key-up (1=释放).
- 默认固件 (`Firmware/Keyboard/keyboard_firmware.asm`) 忽略 key-up, 将 unicode 编码为 UTF-8
  (含代理对合并, 孤立代理项替换为 U+FFFD), 并把方向键、Home/End、Insert/Delete、PageUp/Down、F1-F12
  映射为常见 ANSI 终端序列 (如 `ESC [ A`).
- 更换烧录内容只需重新汇编新的固件镜像并更新配置路径; 固件路径为空(首字节 0)时控制器静默, 
  模拟器不切换 raw 模式, 兼容旧配置.

## 4. guest 驱动库 `Firmware/Keyboard/wind_kbd.asm`

在 Supervisor 代码段中通过 `@[include(path="...")]` 引入. 所有函数遵循 C ABI:
参数在 `NR1`/`NR2`, 结果在 `NR1`, 通过 `LR` 返回, 保留 `NR8/NR9/NRA/BPR` 与 `TPR`. 

| 函数                | 输入                         | 行为                                                                            | 被改写寄存器       |
|---------------------|------------------------------|---------------------------------------------------------------------------------|--------------------|
| `wind_kbd_init`     | 无                           | 写 `CONTROL=ENABLE                                                              | IRQ_ENABLE         |FLUSH`, 在 INTC `ENABLE` 中置 Keyboard 线并清其 pending (地址均基于启动信息块 `0x18` 的 `mmio_base`) | `MR`、`NR1`..`NR3`  |
| `wind_kbd_poll`     | 无                           | 非阻塞读取: 返回下一个字节并清除 Keyboard pending, 无数据返回 `-1`              | `MR`、`NR1`、`NR2` |
| `wind_kbd_getc`     | 无                           | 阻塞读取: 无数据时执行 `TRAP WAIT`, 读取后清除 INTC Keyboard pending 并返回字节 | `MR`、`NR1`、`NR2` |
| `wind_kbd_readline` | `NR1`=缓冲区地址, `NR2`=容量 | 带回显与行编辑读取一行, 返回长度(不含 NUL); 缓冲区容量 > 0 时写入 NUL 结尾      | `MR`、`NR1`..`NR7` |

`wind_kbd_readline` 语义:

- `容量` 包含结尾 NUL, 最多存储 `容量 - 1` 个字节; 缓冲区满时后续普通字符被忽略且不回显.
- 普通字节 (≥ `0x20`, 包括 UTF-8 多字节序列) 存入缓冲区并原样回显到终端 TX.
- `CR` (`0x0D`) 或 `LF` (`0x0A`) 结束一行: 回显 `CR LF`, 写入 NUL 并返回长度.
- `Backspace` (`0x08`) 或 `DEL` (`0x7F`) 删除缓冲区最后一个**字节**并回显 `\b \b`; 空行时忽略.
- 其他 `< 0x20` 控制字符忽略. 行编辑按字节进行, 删除 UTF-8 多字节字符时一次删除一个字节.

示例见 [`../../Examples/kbd_demo.asm`](../../Examples/kbd_demo.asm): 初始化键盘, 循环读行并回显整行:

```asm
@[set_locate(target=0x8000)]
@[code]
@[include(path="../Firmware/Keyboard/wind_kbd.asm")]
@[include(path="../Lib/wind_io.asm")]
_start:
    SSUB TPR, TPR TPR
    SADD 0x1F000, TPR TPR
    SADD 8, NIP LR
    JMP wind_kbd_init
    ADDR line_buffer NR1
    SSUB NR2, NR2 NR2
    SADD 64, NR2 NR2
    SADD 8, NIP LR
    JMP wind_kbd_readline
    HALT
```

`wind_kbd.asm` 直接访问 MMIO, 因此只能在 Supervisor 态使用; User 态程序必须通过 `TRAP SOFT`
等 trap 请求内核代为读取键盘并交付字符. 

## 5. C 语言键盘回显实测程序

[`../../Examples/kbd_echo.c`](../../Examples/kbd_echo.c) 是一个基于键盘驱动与终端 I/O 库的简单 C 程序:
循环打印 `> `, 读取一行 (驱动负责回显与行编辑), 输出 `echo: <行内容>`, 直到输入 `exit` 后输出 `bye` 并停机.
链接脚本为 [`../../Examples/app.ld`](../../Examples/app.ld).

```powershell
# 1. C -> LLVM IR
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples/kbd_echo.c -o .temp/kbd_echo.ll

# 2. LLVM IR -> WindAssembly (生成 _start 包装设置栈顶)
Compiler/llvm/build/windllc-llvm.exe .temp/kbd_echo.ll -o .temp/kbd_echo.s --start entry

# 3. 分别汇编 C 程序、键盘驱动库和终端 I/O 库
build/windasm.exe -c .temp/kbd_echo.s -o .temp/kbd_echo.rwo
build/windasm.exe -c Firmware/Keyboard/wind_kbd.asm -o .temp/wind_kbd.rwo
build/windasm.exe -c Lib/wind_io.asm -o .temp/wind_io.rwo

# 4. 链接为镜像
build/windld.exe -T Examples/app.ld -o .temp/kbd_echo.img -e _start `
  .temp/kbd_echo.rwo .temp/wind_kbd.rwo .temp/wind_io.rwo
```

在完整模拟器上实测 (需要 BootLoader 镜像和键盘控制器固件镜像):

```powershell
build/windasm.exe Firmware/BootLoader/bootloader.asm -o .temp/bootloader.img -e start
build/windasm.exe Firmware/Keyboard/keyboard_firmware.asm -o .temp/keyboard_firmware.img -e entry
python Scripts/make_runable_img.py .temp/kbd_echo.img .temp/bootloader.img .temp/run 0x100000 .temp/keyboard_firmware.img
build/emulator.exe .temp/run/config.bin --disk .temp/run/ssd.img
```

交互示例:

```text
BOOT
> hello
echo: hello
> exit
bye
```

注意: 固件装载后宿主终端处于 raw 模式, `Ctrl+C` 会作为 `0x03` 交给 guest 而不是终止模拟器;
输入 `exit` 回车或让模拟器正常停机时, 终端模式会自动恢复. 
