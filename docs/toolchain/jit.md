# 可选的 x86-64 JIT (Copy-and-Patch)

`CPU/jit/` 是宿主模拟器的可选 Copy-and-Patch 风格 JIT 后端. 仅当 CMake 配置 `-DWIND_ENABLE_JIT=ON` 时编译;
默认构建不包含 JIT 代码, 继续使用解释器.

## 边界

- `CPU/cpu_jit.h` 是由 `cpu_core` 拥有的薄接口 (`CPUJitOps_t`). `CPU_t` 只存储可选的 `jit_ops` 表和 `jit_state` 指针.
- `CPU/jit/wind_jit.c` + `CPU/jit/x64_templates.S` 组成独立的 `cpu_jit` 静态库; `cpu_core` 不链接它;
  只有 `emulator` 在启用 `WIND_ENABLE_JIT` 时链接它, 并由 `CPU/main.c` 调用 `wind_jit_attach`.
- 禁用 JIT 时, `run_cpu_limited()` 只有一次空指针检查并分派到解释器.

## 实现概览

- 客户机指令按基本块翻译为从 `x64_templates.S` 模板复制得到的 x86-64 代码 (Windows x64 调用约定).
- 生成块在 `RCX` 接收 `CPU_t *`, 在 `RDX` 接收链预算. `RDI` 保存 `CPU_t *`, `R12` 统计已执行客户机指令数,
  `R13` 保存链预算, `R14`/`R15` 缓存 `jit_state`/`code_pages`. 客户机寄存器通过 `CPU_t.reg_s` 以固定偏移读写.
- 块在生成代码内部直接互相链接: 出口比较 `R12` 与 `R13`, 然后 `JMP rel32` 到目标块主体.
  立即数目标在翻译后修补 (前向引用使用待修补表); 寄存器目标 (例如 `JMP LR`) 使用内联检查的直接映射链表.
  预算耗尽、链未命中及状态变化回退到 C 驱动并存储 `NIP`, 以便解释器/JIT 继续执行.
- 链接期间 `NIP` 保持惰性: 客户机对 `NIP` 的读取常量折叠为 `pc + 8`, 辅助函数调用进入 C 前将 `NIP` 设为 `pc + 8`,
  块出口仅在慢路径存储 `NIP`.
- 支持指令: `HALT`、`LOAD`、`STR`、`COPY`、`JMP`、`JZ`、`JNZ`、`SADD`、`SSUB`、`NANDT`、`LGR`、`LSFT`、`LRSFT`.
- 窥孔优化: 常量折叠的 `NIP` 操作数和双常量 ALU、立即数 `add/sub/and` 形式、`SSUB x,x`、`NANDT x,x`、
  空操作 `COPY x,x`, 以及相邻相反立即数移位对 (`LSFT k; LRSFT k` 或 `LRSFT k; LSFT k`) 融合为 AND 掩码, 保留步数计数.
- 不支持的指令结束当前块, 解释器从该 PC 继续执行 (JIT 在下一个受支持块处恢复).
- `LOAD`/`STR` 内联监管者数据页缓存快速路径 (对齐、原始页号命中、权限存在、监管者模式).
  与 MMIO 窗口重叠的页不缓存; 区域版本变化使缓存页失效. 未命中、用户模式、非对齐、MMIO 与故障回退到
  `cpu_guest_read_u64`/`cpu_guest_write_u64`, 保留权限检查、异常与 EPC 报告.
- `STR` 内联检查每页字节代码页表 (`R15`), 仅当目标页包含已翻译代码时调用 `wind_jit_notify_write` 并退出链.
- 块缓存使用直接移位索引 `(pc >> 3) & 4095` 与 4 路探测; 翻译为 `noinline`.
- 块缓存失效: `MMU.region_version` 变化刷新生成代码; 对已翻译客户机代码页的写入通过 `CPUJitOps_t.notify_write` 处理.
- `STATUS.IE` 被设置时绕过 JIT, 保持中断交付在指令边界.

## 构建与测试

```powershell
cmake -S . -B .temp/build-jit -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=<C Compiler Path> `
  -DLLVM_ROOT=<LLVM_PATH> `
  -DWIND_ENABLE_JIT=ON
cmake --build .temp/build-jit --target emulator jit_test
ctest --test-dir .temp/build-jit -R "jit_test|wdos_test" --output-on-failure
```

当前原型启用 JIT 时完整测试套件通过; wdos 中 `fib(30)` 从约 0.75 秒 (解释器) 提升到约 0.06 秒,
`fib(32)` 从约 3.18 秒提升到约 0.15 秒.

## 限制 / 后续步骤

- 模板仅支持 Windows x86-64 宿主.
- 寄存器目标出口仍检查直接映射链表, 未使用修补 `JMP rel32` 位点.
- 慢路径内存访问 (用户模式、非对齐、页未命中、MMIO) 仍通过 C 辅助函数; 用户模式代码无法获得监管者快速路径.
- `ALOAD`、`STRA`、`ASTR`、`STRAI`、`TRAP`、`CSR`、`ERET` 回退到解释器.
