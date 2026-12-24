# Wind LLVM 18 Out-of-Tree Target

`Compiler/llvm/` 是 RISC-Wind 的 LLVM 18 out-of-tree 后端（目标 triple 默认为 `wind-unknown-none`）。
它复用已安装的 LLVM 18 开发库，不修改也不重建 LLVM，通过 TableGen、SelectionDAG 和 LLVM 机器代码框架
将优化后的 LLVM IR 生成 **WindAssembly** 文本，再交给 `windasm` 汇编成 `RWINDIMG`。

```text
C 源文件
  -> clang -O2 -S -emit-llvm      (LLVM IR 优化)
  -> windllc-llvm                 (指令选择 + 寄存器分配 + WindAssembly 发射)
  -> windasm                      (RWINDIMG 镜像)
  -> emulator / BootLoader        (执行)
```

## 构建

### 依赖

- LLVM 18 安装目录（包含 `LLVMConfig.cmake`、头文件、静态库、`clang-cl.exe`、`lld-link.exe`、`llvm-tblgen.exe`）；
- Windows 主机上的 MSVC 头文件库与 Windows SDK（由 `Toolchain.cmake` 显式传入，不需要 vcvars 环境）；
- CMake 3.20+、Ninja。

### 配置与编译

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

四个 `WIND_*` 变量分别指向: 

| 变量                       | 含义                                           | 可用环境变量              |
|----------------------------|------------------------------------------------|---------------------------|
| `WIND_LLVM_ROOT`           | LLVM 18 安装根目录                             | `LLVM_HOME` / `LLVM_ROOT` |
| `WIND_MSVC_DIR`            | MSVC 工具链根目录（含 `include/`、`lib/x64/`） | `VCToolsInstallDir`       |
| `WIND_WINDOWS_SDK_DIR`     | Windows SDK 根目录                             | `WindowsSdkDir`           |
| `WIND_WINDOWS_SDK_VERSION` | Windows SDK 版本目录名                         | `WindowsSDKVersion`       |

其他说明: 

- `cmake/Toolchain.cmake` 会设置 `clang-cl`、`lld-link`、`llvm-mt` 以及 Windows SDK 的 `rc.exe` 路径，
  并把 MSVC/Windows SDK 头文件与库路径显式写入编译和链接参数。
- `Compiler/llvm/CMakeLists.txt` 通过 `find_package(LLVM REQUIRED CONFIG)` 查找 LLVM，
  并自动从 `${LLVM_TOOLS_BINARY_DIR}` 或 `${WIND_LLVM_ROOT}/bin` 查找 `llvm-tblgen`；
  无法自动找到时可额外传入 `-DWIND_TABLEGEN=<llvm-tblgen>`。
- 若 `ninja` 不在 `PATH` 中，追加 `-DCMAKE_MAKE_PROGRAM=<ninja-executable>`。

构建产物: 

```text
Compiler/llvm/build/windllc-llvm.exe
Compiler/llvm/build/gen/WindGenRegisterInfo.inc
Compiler/llvm/build/gen/WindGenInstrInfo.inc
```

## 快速使用

以 [`Examples/fib30.c`](../../Examples/fib30.c) 为例: 

```c
long fib(long n) {
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

long entry(void) {
    return fib(30);
}
```

```powershell
# 1. 用 clang 做 LLVM IR 优化
clang --target=riscv64-unknown-elf -ffreestanding -fno-builtin -fno-stack-protector `
  -O2 -S -emit-llvm Examples\fib30.c -o .temp\fib30.ll

# 2. LLVM IR -> WindAssembly
Compiler\llvm\build\windllc-llvm.exe .temp\fib30.ll `
  -o .temp\fib30.s --start entry

# 3. 汇编为 RWINDIMG 镜像
build\windasm.exe .temp\fib30.s -o .temp\fib30.img -e _start
```

`--start entry` 会在输出中附加 `_start` 包装代码: 设置栈顶、调用 `entry`，返回后执行 `HALT`。
默认栈顶是 `0x1F000`，可用 `--stack-top <地址>` 修改。对于 `fib(30)`，程序停机时结果 `832040`
位于寄存器 `NR1`。

如果手上已有 LLVM IR 文件，可以先用 `opt` 单独运行优化管线，再交给 `windllc-llvm`: 

```powershell
opt -O2 input.ll -S -o input.opt.ll
Compiler\llvm\build\windllc-llvm.exe input.opt.ll -o output.s --start entry
```

### 驱动选项

| 选项                  | 默认值                | 说明                             |
|-----------------------|-----------------------|----------------------------------|
| `<input.ll>`          | 必填                  | 输入 LLVM IR 文件                |
| `-o <file>`           | `-`（标准输出）       | 输出 WindAssembly 文件           |
| `--start <symbol>`    | 空（不生成 `_start`） | 生成 `_start` 包装并调用指定函数 |
| `--stack-top <value>` | `0x1F000`             | `_start` 设置的初始 `TPR` 值     |
| `-mtriple <triple>`   | `wind-unknown-none`   | 目标 triple                      |

### 在模拟器上运行

完整程序还需要按 `README.md` 中“在完整模拟器上运行程序”的步骤准备 `config.bin` 和 SSD 镜像；
`windllc-llvm` 的输出经 `windasm` 生成的 `.img` 就是可交给 BootLoader 加载的 `RWINDIMG`。

## 实现概览

| 文件                    | 作用                                                                    |
|-------------------------|-------------------------------------------------------------------------|
| `Wind.td`               | 寄存器、真实指令、伪指令与指令属性定义（TableGen）                      |
| `WindTargetMachine.*`   | `TargetMachine`、数据布局、Pass 配置、`_start` 包装注入                 |
| `WindISelLowering.*`    | 调用约定、参数/返回值 lowering、全局地址、常量、动态操作与 libcall 降级 |
| `WindISelDAGToDAG.*`    | SelectionDAG 到 MachineInstr 的指令选择、调用与返回处理                 |
| `WindExpandPseudos.cpp` | 寄存器分配前的伪指令展开（可能创建虚拟临时寄存器）                      |
| `WindInstrInfo.*`       | 指令信息、分支/调用相关辅助、寄存器类操作                               |
| `WindRegisterInfo.*`    | 寄存器表、保留寄存器、调用保留掩码、callee-saved 定义                   |
| `WindFrameLowering.*`   | 栈帧布局、prologue/epilogue                                             |
| `WindEmitPass.cpp`      | 寄存器分配后的伪指令展开和 WindAssembly 文本发射                        |
| `WindMCTargetDesc.*`    | MC 层寄存器/指令/子目标信息                                             |
| `WindDriver.cpp`        | 可执行文件入口: 解析 IR、创建目标机器、降级内存内建函数、调用 Pass 管线 |

当前数据布局字符串为: 

```text
e-m:e-p:64:64-i64:64-i32:32-i16:16-i8:8-n32:64-S128
```

## 目标能力与限制

后端支持标量整数/指针运算、比较/选择/分支、`phi`、函数调用、递归、间接调用、函数指针、
全局数据与字符串、结构体/数组的 `getelementptr`、`llvm.memcpy`/`memmove`/`memset` 以及
跨模块链接；详细 ABI 和限制见 [`../abi.md`](../abi.md)。

主要限制: 

- 不支持浮点、向量、`i128`、原子操作、可变参数、按值聚合参数/返回、内联汇编和异常/调试信息；
- 全局地址通过 `ADDR` 与 64-bit 绝对地址重定位支持完整 64-bit 镜像地址空间，不支持 PIC 和 TLS；
- 子字访存按自然对齐处理，非对齐 packed 访问未实现跨字慢路径；
- 生成代码的调用约定中，前 6 个参数使用 `NR1..NR6`，其余参数通过栈传递；
  `FPR` 被后端保留作地址临时寄存器，手写汇编不要假定它跨调用保持不变。

## 测试

在根目录构建后，如果 `Compiler/llvm/build/windllc-llvm.exe` 存在（或配置时用
`-DWIND_LLVM_WINDLLC=<path>` 指定了路径），CMake 会注册 `compiler_llvm_test`: 

```powershell
ctest --test-dir build -R compiler_llvm_test --output-on-failure
```

该测试使用 `clang -O2` 编译 `Compiler/test_program.c`，经 `windllc-llvm` 和 `windasm` 生成镜像，
并在 CPU 模拟器中运行校验结果。
