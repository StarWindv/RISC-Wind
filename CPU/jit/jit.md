# 可选的 x86-64 JIT (Copy-and-Patch) 

`CPU/jit/` 是宿主模拟器的可选 Copy-and-Patch 风格 JIT 后端. 仅当 CMake 配置了 `-DWIND_ENABLE_JIT=ON` 时才会编译; 默认构建不包含任何 JIT 代码, 继续使用解释器. 

## 边界

- `CPU/cpu_jit.h` 是由 `cpu_core` 拥有的薄接口 (`CPUJitOps_t`) . `CPU_t` 仅存储一个可选的 `jit_ops` 表和一个 `jit_state` 指针. 
- `CPU/jit/wind_jit.c` + `CPU/jit/x64_templates.S` 组成独立的 `cpu_jit` 静态库. `cpu_core` 不链接它; 只有 `emulator` 在启用 `WIND_ENABLE_JIT` 时才链接它, 并且 `CPU/main.c` 调用 `wind_jit_attach`. 
- 禁用 JIT 时, `run_cpu_limited()` 只有一次空指针检查, 并直接分派到解释器. 

## 实现概览

- 客户机指令按基本块翻译为从 `x64_templates.S` 中的模板复制而来的 x86-64 代码 (Windows x64 调用约定) . 
- 生成的块在 `RCX` 中接收 `CPU_t *`, 在 `RDX` 中接收链预算. `RDI` 保存 `CPU_t *`, `R12` 统计已执行的客户机指令数, `R13` 保存链预算, `R14`/`R15` 缓存 `jit_state`/`code_pages`. 客户机寄存器通过 `CPU_t.reg_s` 以固定偏移读写. 
- 块在生成代码内部直接相互链接: 出口将 `R12` 与 `R13` 比较, 然后 `JMP rel32` 到目标块主体. 立即数目标在翻译后修补 (前向引用使用待修补表) ; 寄存器目标 (例如 `JMP LR`) 使用内联检查的直接映射链表. 预算耗尽、链未命中以及状态变化会回退到 C 驱动, 并存储 NIP, 以便解释器/JIT 继续执行. 
- 链接期间 NIP 保持惰性: 客户机对 NIP 的读取被常量折叠为 `pc + 8`, 辅助函数调用在进入 C 之前将 NIP 设为 `pc + 8`, 块出口仅在慢路径上存储 NIP. 
- 支持的指令: `HALT`、`LOAD`、`STR`、`COPY`、`JMP`、`JZ`、`JNZ` 以及标量 `SADD`、`SSUB`、`NANDT`、`LGR`、`LSFT`、`LRSFT`. 
- 翻译器窥孔优化: 常量折叠的 NIP 操作数和双常量 ALU、立即数 `add/sub/and` 形式、`SSUB x,x`、`NANDT x,x`、空操作 `COPY x,x`, 以及相邻的相反立即数移位对 (`LSFT k; LRSFT k` 或 `LRSFT k; LSFT k`) 就地融合为 AND 掩码, 同时保留客户机步数计数. 
- 不支持的指令会结束当前块; 解释器从该 PC 开始执行 (JIT 在下一个受支持的块处恢复) . 
- `LOAD`/`STR` 在生成代码中内联监管者数据页缓存快速路径 (对齐、原始页号命中、权限存在、监管者模式) . 与 MMIO 窗口重叠的页永远不会缓存在数据页缓存中; 区域版本变化会使缓存的页失效. 未命中、用户模式、非对齐访问、MMIO 和故障会回退到 `cpu_guest_read_u64`/`cpu_guest_write_u64`, 保留权限检查、异常和 EPC 报告. 慢路径会验证 `MMU.region_version` 和 JIT 代次, 如果任一发生变化则离开链. 
- `STR` 内联检查每页字节代码页表 (`R15`) , 仅当目标页包含已翻译代码时才调用 `wind_jit_notify_write` (然后退出链) . 
- 块缓存使用直接移位索引 (`(pc >> 3) & 4095`) 和 4 路探测; 翻译为 `noinline`, 保持分派循环小巧. 
- 块缓存失效: `MMU.region_version` 变化会刷新生成代码, 对已翻译客户机代码页的写入通过 `CPUJitOps_t.notify_write` 处理. 
- 当 `STATUS.IE` 被设置时绕过 JIT, 以便中断交付保持在指令边界上. 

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

当前原型状态: 启用 JIT 时完整测试套件通过;

wdos 中的 `fib(30)` 从约 0.75 秒 (解释器) 提升到约 0.06 秒 (约 12 倍) , `fib(32)` 从约 3.18 秒 (解释器) 提升到约 0.15 秒 (约 20 倍) .<br>
最新的 VTune 采样显示约 95% 的 CPU 时间位于 JIT 生成代码中;<br>
键盘 MCU 在 MMIO 状态轮询未发现主机事件时会挂起, 仅在键盘事件队列中存在待处理事件时唤醒, 因此空闲固件轮询不再消耗模拟器时间.

## 限制 / 后续步骤

- 模板仅支持 Windows x86-64 宿主, 问就是别的架构平台我也没有, wsl 懒得开
- 寄存器目标出口仍在生成代码中检查直接映射链表, 而不是像立即数目标那样使用修补的 `JMP rel32` 位点. 
- 慢路径内存访问 (用户模式、非对齐、页未命中、MMIO) 仍通过 C 辅助函数; 用户模式客户机代码无法获得监管者快速路径. 
- 剩余客户机操作码 (`ALOAD`、`STRA`、`ASTR`、`STRAI`、`TRAP`、`CSR`、`ERET`) 回退到解释器, 主要是收益不大了, 目前也懒得再搞了.
