# 构建

## 构建模拟器、汇编器与宿主工具

需要 CMake 4.4+、Clang 或 GCC，支持 Windows 与 macOS/Linux：

- **macOS / Linux**（需 `clang`/`gcc` 与 `ninja` 或 `make`）：

```bash
cmake -S . -B build -G Ninja
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

- **Windows**（可使用 MinGW Makefiles 或 Ninja，确保 `clang` 和 `mingw32-make` 在 `PATH` 中）：

```powershell
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

工具不在 `PATH` 中时, 可通过 `-DCMAKE_C_COMPILER=<clang>`、`-DCMAKE_MAKE_PROGRAM=<make>` 指定.
`CMakeLists.txt` 会从 `PATH` 或环境变量 `LLVM_HOME` / `LLVM_ROOT` 查找 LLVM 18, 也可传入 `-DLLVM_ROOT=<llvm-install-prefix>`.

常用 CMake 变量:

- `LLVM_RESOURCE_DIR`: clang 的 `-resource-dir`;
- `LLVM_C_INCLUDE_DIR` / `LLVM_C_LIBRARY` / `LLVM_C_DLL`: 旧 `windllc` 使用的 LLVM 18 C API;
- `WIND_CLANG`: 编译器集成测试使用的 clang;
- `WIND_LLVM_WINDLLC`: 新 LLVM 后端可执行文件路径, 默认指向 `Compiler/llvm/build/windllc-llvm` (Windows 下为 `.exe`);
- `WIND_ENABLE_JIT`: 可选开启 x86-64 copy-patch JIT (默认 OFF, 仅 Windows x86-64 主机; 见 [JIT](../toolchain/jit.md)).

主要构建产物位于 `build/` (Windows 下带 `.exe` 后缀):

```text
build/windasm             WindAssembly 汇编器
build/windld              链接器
build/emulator            CPU 模拟器
build/windllc             旧版栈机式 C 后端 (找到 LLVM C API 时构建)
build/wdos_mkimage        wdos 镜像/SSD 打包工具
build/wdos_put            向 wdos ext2 卷写入文件
build/wdos_get            从 wdos ext2 卷提取文件
build/wdos_resize         扩大 wdos ext2 卷
```

## 构建 LLVM 18 后端

`windllc-llvm` 位于 `Compiler/llvm/`, 使用独立的 CMake 工程构建. 需要本机安装 LLVM 18 开发库、`clang-cl`、
`lld-link`、`llvm-tblgen`、Ninja, 以及 MSVC 头文件和 Windows SDK:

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

生成 `Compiler/llvm/build/windllc-llvm.exe`. 完整选项与实现说明见 [LLVM 后端](../toolchain/llvm-backend.md).

## wdos 与 guest 工具链依赖

完整构建 wdos 镜像时还需要本地 `.repos/` 中的第三方源码 (`M2-Planet`、`picolibc`、`QBE/CProc`、`lua`、`quickjs`,
以及宿主工具链 `meson` 等). `Examples/wdos/build.py` 会自动发现工具, 也可用 `WIND_CLANG`、
`WIND_LLVM_WINDLLC`、`WIND_WINDASM`、`WIND_WINDLD`、`WDOS_MKIMAGE`、`WIND_CLANG_RESOURCE_DIR` 覆盖.
详见 [wdos 工具链](../wdos/toolchain.md).

## 验证构建

```powershell
ctest --test-dir build --output-on-failure
```

测试分类与筛选方式见 [测试](testing.md).
