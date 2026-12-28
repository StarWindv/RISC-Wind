# 参与贡献（Contributing）

感谢关注 **RISC-Wind**！本项目原作者为 [星灿长风v (StarWindv)](https://github.com/StarWindv)（上游仓库：[StarWindv/RISC-Wind](https://github.com/StarWindv/RISC-Wind)）。

## 开源协议与贡献许可

- 本项目采用 **Apache License, Version 2.0** 开源发布（见 [`LICENSE`](LICENSE) 与 [`NOTICE`](NOTICE)）。
- 依据 Apache License 2.0 第 5 条（Submission of Contributions），除非你在提交时明确书面声明除外，你有意向本仓库提交的任何贡献（代码、文档、测试等）默认按 **Apache License 2.0** 授权。
- 贡献代码时请保留原作者及已有的版权与署名声明；若修改已有文件，请勿删除原有的 SPDX / 版权标注。

## 本地构建与测试

提交改动前，请确保本机构建与测试套件通过：

### macOS / Linux

```bash
cmake -S . -B build -G Ninja
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

### Windows

```powershell
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

## 编码与提交约定

- 宿主 C 代码遵循 C23 标准（`-Wall -Wextra -Wpedantic`），保持跨平台兼容（Windows `#ifdef _WIN32` 与 POSIX 路径同步维护）；跨平台原语优先复用 `Image/host_platform.h` 与 `Devices/host_net.h`。
- Guest / 固件代码（`Firmware/`、`Examples/wdos/kernel/` 等）使用 freestanding C23 子集，不引入宿主 `<windows.h>` 或宿主标准库依赖。
- 涉及指令集、CSR、MMIO、`config.bin`、`RWINDIMG`/`RWINDOBJ`、C ABI 或 `wdos` 系统调用的变更，请同步更新 `docs/` 中对应文档并补充或更新单元测试。
