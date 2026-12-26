# 程序模型

wdos 程序是普通 `RWINDIMG` 镜像, 与其他 Wind 程序相同, 但有以下约定:

- 入口符号 `_start`: 普通 C 程序由 `runtime/app_crt0.asm` 提供, 调用 `long entry(void)`;
  M2 程序由 `runtime/m2_crt0.asm` (无 M2libc) 或 `m2libc/wind/libc-core.asm` + `wind/bootstrap.c` 提供;
  picolibc 程序由 `libc/wdos_start.asm` 提供, 调用 `wdos_program_start(argc, argv)`;
- 加载器进入 `_start` 时 `NR1 = argc`, `NR2 = argv` (`argv[argc] == NULL`), `TPR` 指向程序栈顶;
- 程序装载到程序装载区 (`0x600000` 起), 使用内存顶端的独立栈, 以 **Supervisor** 态运行;
- 程序返回值放在 `NR1`; 非 0 时 Shell 打印 `run: program exited with status N`;
- 程序触发异常 (非法指令/越界访问等) 时, Shell 打印 cause、EPC 与 fault 地址并回到提示符;
- 所有中断/异常向量指向同一个 trap 入口, 当前版本不在运行用户程序时依赖中断;
- 程序可直接调用 `Lib/wind_io.asm` (`wind_puts`, `wind_putc`, `wind_puthex64`, `wind_putdec`), 或通过终端 MMIO 输出;
- 页面/段权限由 BootLoader 在启动 wdos 时按镜像 `RWINDIMG` 段表登记; 程序镜像默认 `.text` RX, `.data`/`.bss` RW.

内存布局与链接脚本见 [wdos 概览](index.md#内存布局).

## 编写一个程序

`Examples/wdos/programs/hello.c`:

```c
extern void wind_puts(const char *text);

long entry(void) {
    wind_puts("Hello from a wdos program!\n");
    return 0;
}
```

`build.py` 会编译 `programs/*.c`, 与 `app_crt0.rwo`、`wind_io.rwo` 一起按 `app.ld` 链接为 `<name>.img`,
再通过 `wdos_mkimage --file` 放入卷根目录 (默认 `/`、后缀 `.img`). 添加新程序只需把 `.c` 放进 `Examples/wdos/programs/`
并重新运行 `build.py`; 如需改变镜像内目录或后缀, 可用 `--config` 的 `layout.programs.<name>` 覆盖,
详见 [构建清单与布局配置](build-config.md). 运行已有 wdos 镜像时可用 `wdos_put` 追加程序.

## 系统调用与运行库

- 普通 C 程序可链接 `runtime/program_syscall.asm` 获得 `long wdos_syscall(...)` 包装;
- picolibc 程序由 `libc/wdos_start.asm` 提供同名包装;
- 程序直接调用 `Lib/wind_io.asm` 或终端 MMIO 输出; User 态约定由内核自行定义, wdos 程序以 Supervisor 态运行.

syscall ABI、调用号、错误码与终端 ioctl 见 [系统调用](syscalls.md).

## 在 wdos 内编译程序

镜像内置 `/m2.img` (M2-Planet)、`/windasm.img`、`/windld.img`、`/cproc.img`、`/qbe.img` 与 `/picolibc/`,
可在 wdos 内直接编译、汇编、链接并运行程序; 流程与示例见 [构建与工具链](toolchain.md).

## 运行已有程序

```text
wdos:/> run /hello.img
wdos:/> run /lua.img /examples/hello.lua
wdos:/> run /qjs.img -e "print(1 + 2)"
```

`run` 支持传递参数 (`argv[1..]`), 程序加载到 `0x600000` 起的程序区并使用独立栈.
