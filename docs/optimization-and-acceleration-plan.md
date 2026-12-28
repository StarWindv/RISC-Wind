# RISC-Wind 性能优化与硬件加速演进计划（Plan）

本文档为 **RISC-Wind** 从“教学级逐指令模拟器”演进为“充分利用宿主多核 CPU 与 GPU 算力的现代虚拟机平台”制定系统性的架构设计方案与分阶段实施计划。

- **适用宿主机**：优先支持 **macOS (Apple Silicon arm64)**，同时保持 **Windows x86-64** 与 **Linux** 完整兼容。
- **文档基准**：基于当前仓库代码基线（`CMakeLists.txt`、C23 宿主层 `Image/host_platform.h`、`CPU/`、`Devices/`、`SSD/`、`Compiler/llvm/`、`Examples/wdos/`）。

---

## 1. 现状评估与瓶颈分析

### 1.1 与标准虚拟机的核心差异

| 维度 | 标准虚拟机（KVM / Hyper-V / Apple Virtualization.framework） | 当前 RISC-Wind |
| --- | --- | --- |
| 指令集架构 | 与宿主机同架构（x86-on-x86 / arm64-on-arm64） | **自定义 64 位 Wind ISA**（非 x86 非 arm64） |
| CPU 执行方式 | 硬件虚拟化直接裸跑物理核（接近原生速度） | macOS 上为逐指令解释器；仅 Windows x86-64 有原型 Copy-and-Patch JIT |
| 内存管理 | 硬件两级页表（EPT/NPT/VTT）+ 大页 | 稀疏 4 KiB 页哈希表 + 物理区间权限检查（MPU 风格） |
| 设备模型 | Virtio / VFIO / GPU 直通（宿主机 GPU 3D 加速） | 字符终端 MMIO、文件模拟 SSD、软件模拟网卡（loopback/vnet/NAT） |
| 并发模型 | 多核 vCPU 线程 + 中断控制器异步投递 | 单主循环驱动主 CPU，SSD/Clock/RTC/NIC/NAT 已独立线程，键盘 MCU 按步数分片 |
| 图形与加速 | 硬件 GPU 直通 / virtio-gpu / Metal/Vulkan 渲染 | 无图形输出，无 GPU/向量硬件加速设备 |

**关键结论**：
1. **CPU 侧**：Wind 为自定义 ISA，无法使用 Apple `Hypervisor.framework` 直接裸跑；必须通过 **动态/静态 JIT 编译（翻译为宿主 arm64 机器码）** 释放单核性能，并通过 **外设彻底事件化 + 可选多核 SMP** 释放多核 CPU。
2. **GPU 侧**：**不能用 GPU 直接跑通用 CPU 解释器**（GPU 的 SIMT 架构极怕分支跳转和串行指令依赖，延迟会比 CPU 慢一个数量级）；正确的架构路径是**把 GPU 作为 Guest 的图形显示与并行计算加速器（MMIO GPU + Metal 渲染/Compute Shader 卸载）**，并在指令集层逐步激活预留的 SIMD/向量能力。

### 1.2 现有可直接复用的架构资产

本仓库当前设计克制且解耦良好，具备极佳的加速扩展基础：

1. **JIT 薄接口已解耦**（`CPU/cpu_jit.h`）：`CPU_t` 仅通过 `const CPUJitOps_t *jit_ops` 挂载 JIT，`cpu_core` 不依赖具体后端，支持 `try_run` / `invalidate` / `notify_write` / `detach`。
2. **Windows x86-64 JIT 已有完整参考实现**（`CPU/jit/wind_jit.c`、`x64_templates.S`）：已验证基本块翻译、块间直接链式跳转（block chaining）、窥孔优化、监管者数据页内联快速路径及代码页自修改失效。
3. **指令集预留 SIMD 编码空间**（`CPU/opcode.h:16-22`）：`enum OpClass` 已预留 `SIMD_8`、`SIMD_16`、`SIMD_32`、`SIMD_64`、`SIMD_128`、`SIMD_256`、`SIMD_512` 操作族。
4. **MMIO 总线留有充裕窗口**（`Devices/mmio.h:8-27`）：`mmio_base` 窗口共 `0x10000`（16 个 `0x1000` 槽位），目前仅使用 `+0x0000` ~ `+0x6000` 共 7 个，**`+0x7000` ~ `+0xF000` 共 9 个设备窗口完全空闲**；INTC 向量表 `16..21` 对应线 `0..5`，向量 `22+` 空闲。
5. **稀疏内存与并发安全基础**（`CPU/mmu.h`）：完整 64 位物理地址空间按 4 KiB 稀疏页分配，已内置 `host_mutex_t page_lock` 与无锁原子读页表（`__atomic_*`），天然适合划出大块显存或共享多核内存。
6. **宿主工具链已就位**：macOS 本机已安装 `CMake 4.5.2`、`Ninja`、`LLVM 18.1.8`、`AppleClang 21` 与 `SDL3`，且 `Compiler/llvm/build/windllc-llvm` 已构建可用。

---

## 2. 总体架构蓝图

```text
+------------------------------------------------------------------------------+
|                               Host (macOS arm64 / Win / Linux)               |
|                                                                              |
|  +-----------------------------+     +------------------------------------+  |
|  |   CPU Execution Engine      |     |   Wind GPU / Display Subsystem     |  |
|  |  - Phase 0: Fast Interp     |     |  - MMIO GPU Device (+0x7000)       |  |
|  |  - Phase 1: arm64 / LLVM JIT|     |  - Sparse VRAM (0x02000000+)       |  |
|  |  - Phase 3: SMP Multi-Core  |     |  - Metal/MetalKit / SDL3 Renderer  |  |
|  |    (+0x8000 IPI + AMO/CAS)  |     |  - Metal Compute Shader Executor   |  |
|  +--------------+--------------+     +-----------------+------------------+  |
|                 |                                      |                     |
|                 +------------------+-------------------+                     |
|                                    v                                         |
|  +------------------------------------------------------------------------+  |
|  |                   Shared Sparse Memory (MMU_t) + MMIOBus_t             |  |
|  |  +0x0000 Term | +0x1000 Clk | +0x2000 MMU | +0x3000 INTC | +0x4000 Kbd |  |
|  |  +0x5000 RTC  | +0x6000 NIC | +0x7000 GPU | +0x8000 SMP  | +0x9000 NPU |  |
|  +------------------------------------------------------------------------+  |
|         ^                  ^                  ^                  ^           |
|         |                  |                  |                  |           |
|  +------+------+    +------+------+    +------+-------+    +-----+------+    |
|  | SSD Worker  |    | NIC/NAT Thd |    | Clock/RTC Thd|    | Host Input |    |
|  |   Thread    |    |   Thread    |    |   Threads    |    |   Thread   |    |
|  +-------------+    +-------------+    +--------------+    +------------+    |
+------------------------------------------------------------------------------+
                                     |
                                     v
+------------------------------------------------------------------------------+
|                          Wind Guest (Bare-metal / wdos)                      |
|   Firmware/Gpu/wind_gpu.c  |  wdos GUI & Compute Demos  |  SMP / Snapshot    |
+------------------------------------------------------------------------------+
```

---

## 3. 分阶段实施计划

整体规划分为 **Phase 0 ~ Phase 4**，按“先量化、再吃满 CPU 单核、再吃满 GPU、再吃满多核 CPU、最后补齐现代 VM 能力”的顺序推进。每个阶段独立可交付、可回归测试。

---

### Phase 0：建立性能基准体系与解释器热路径优化

**目标**：建立可复现的客观基准，先通过低风险改动把当前 macOS 解释器提升 **2x ~ 3x**，并消除主循环的无谓开销。

#### 任务清单

1. **建立基准测试套件（`Tests/bench/` 或 `Scripts/bench.py`）**：
   - `bench_fib.c`：`fib(30)` / `fib(32)` 计算密集型基准（参照 `Examples/fib30.c`），记录总步数、耗时、等效 MIPS（百万 Wind 指令/秒）。
   - `bench_memcpy.c`：64-bit 顺序与随机读写吞吐基准，暴露 MMU 页表与 `page_cache` 命中率瓶颈。
   - `bench_wdos.py`：自动化脚本，驱动 `wdos` 启动 + `ls` + `cat` + `run /hello.img` 并统计总步数与墙钟时间。
   - `bench_net.py`：NAT 后端下 TCP/UDP 本地环回吞吐基准。
2. **优化 `CPU/cpu.c` 解释器热路径**：
   - **寄存器局部缓存**：在 `run_cpu_interpreter_limited()` 中将 `uint64_t regs[16]` 加载到局部数组（或寄存器），基本块/页内执行后再回写 `cpu->reg_s`，减少访存；
   - **延迟中断与 `max_steps` 检查**：当 `STATUS.IE == 0` 时，在解释器内部以固定批大小（如 64 条指令）聚合 `cpu_has_pending_interrupt()` 与 `steps >= max_steps` 检查；仅在 `IE == 1`、跳转或 `TRAP`/`CSR`/`ERET` 后重新采样中断；
   - **页内取指与数据访问快路径**：在 `cpu_fetch_u64` / `cpu_read_u64` / `cpu_write_u64` 中缓存当前已验证页的基址与页尾边界，同页内直接按偏移读写，省去重复哈希查表和区间权限校验；
   - **无键盘固件时消除 `run_cpu_slice` 分片**（`CPU/main.c:368-391`）：当 `!has_keyboard_firmware` 且 `max_steps == 0` 时，直接调用 `run_cpu_limited(cpu, 0)` 连续执行，直到 `HALT` 或 `TRAP WAIT`，不再每 4096 步返回外层循环。

#### 验收标准（DoD）
- 全部现有 28 项 CTest 零回归通过；
- 在 macOS Apple Silicon Release 构建下，`fib(30)` 解释器执行速度较优化前提升 **≥ 2x**；无键盘固件时 `wdos` 启动耗时明显下降。

---

### Phase 1：Apple Silicon arm64 JIT 引擎（吃满单核 CPU）

**目标**：在 macOS arm64 上实现完整的 Wind 基本块 JIT 编译器，并通过现有 `CPUJitOps_t` 接口无缝接入 `emulator`，使 CPU 计算密集型负载提速 **10x ~ 50x**。

#### 1.1 技术路线对比与推荐选型

| 维度 | 方案 1A：arm64 Copy-and-Patch JIT | 方案 1B：LLVM 18 ORC JIT 基本块翻译 |
| --- | --- | --- |
| 实现原理 | 预编译 arm64 指令模板，运行时复制并修补立即数/偏移/跳转地址（与现有 `x64_templates.S` 同构） | 将 Wind 基本块翻译为宿主 LLVM IR，经 LLVM 18 ORC JIT 发射原生 arm64 机器码并直链 |
| 依赖 | 零外部依赖，仅需 `arm64` 汇编与 `mmap(MAP_JIT)` | 需链接 `LLVM-18`（本机已安装 `llvm@18` 且 `windllc-llvm` 已成功链接） |
| 编译延迟 | 极低（微秒级，适合短命程序与冷代码） | 首次编译单块约 0.2~2 ms（需配合块缓存与后台编译线程） |
| 生成代码质量 | 良好（依赖手写窥孔与模板优化） | **极高**（自动寄存器分配、指令融合、公共子表达式消除、后续原生映射 NEON SIMD） |
| 跨平台复用 | 需分别维护 x86-64 与 arm64 模板汇编 | **一套 LLVM IR 翻译器同时覆盖 arm64、x86-64、Windows/macOS/Linux** |

**推荐实施策略**：
- **主线采用方案 1B（LLVM 18 ORC JIT 基本块翻译）**，因为当前宿主机已具备 LLVM 18 且 Wind 指令集极简（不足 20 条指令），基本块到 LLVM IR 的 lowering 代码精炼且长期扩展性强（未来支持 SIMD 指令可直接生成 `<4 x i64>` 等 LLVM 向量类型，自动映射为 ARM NEON）；
- 同时保持 `CPU/cpu_jit.h` 的多态设计，保留现有 Windows x86-64 Copy-and-Patch JIT 路径不受影响。若后续追求零 LLVM 运行时依赖的轻量发行版，可再补充方案 1A。

#### 1.2 详细架构设计（方案 1B：LLVM 18 ORC JIT）

1. **CMake 集成与编译开关**：
   - 新增选项 `WIND_ENABLE_JIT` 支持三类值/自动检测：
     - Windows x86-64：继续构建 `cpu_jit`（`wind_jit.c` + `x64_templates.S`）；
     - macOS / Linux（检测到 LLVM 18 `LLVMORCJIT` 组件）：构建 `cpu_jit_llvm` 静态库，定义 `WIND_ENABLE_JIT=1` 并链接到 `emulator`；
     - 未开启 JIT 或无 LLVM 时：零开销回退解释器。
2. **JIT 代码页与 Apple Silicon W^X 合规**：
   - 在 macOS arm64 上使用 `mmap(..., PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0)` 或 LLVM `SectionMemoryManager` 配合 `pthread_jit_write_protect_np(false/true)`，严格满足 Apple Silicon 的 W^X（Write XOR Execute）与指令缓存刷新（`sys_icache_invalidate`）要求。
3. **基本块切分与 IR 翻译规则**：
   - **块边界**：以 `JMP`、`JZ`、`JNZ`、`HALT`、`TRAP`、`CSR`、`ERET` 结束当前基本块；单块上限 64 条指令。
   - **寄存器驻留**：块入口从 `CPU_t->reg_s[0..15]` 装载活跃寄存器到 LLVM SSA 值，块出口写回；`NIP` 在块内常量折叠为 `pc + 8`。
   - **内联内存快速路径**：
     - `LOAD` / `STR` 内联检查：8 字节对齐、非 MMIO 窗口、Supervisor 模式、当前页命中 `data_page_host` 且权限允许；
     - 命中时直接发射单条宿主 load/store；
     - 未命中、User 模式、非对齐、MMIO 访问统一调用 C 辅助函数 `cpu_guest_read_u64` / `cpu_guest_write_u64`，严格保留精确异常与 `EPC` 语义。
   - **块间直链（Block Chaining）**：
     - 采用间接跳转表 / 补丁槽实现热块直链，减少返回 C 调度循环的次数；
     - 缓存键 `(guest_pc, mmu.region_version)`，确保 MMU 权限变更时自动失效；
     - 写指令内联检查代码页脏标记，自修改代码通过 `CPUJitOps_t.notify_write` 精确失效对应块。
   - **精确中断边界**：`STATUS.IE == 1` 时仍由解释器或每条指令边界检查 INTC，保证时钟、键盘、网卡中断行为与解释器 100% 一致。
4. **解释器指令覆盖率渐进扩展**：
   - 第一批支持全部高频核心指令：`HALT`、`LOAD`、`STR`、`COPY`、`JMP`、`JZ`、`JNZ`、`SADD`、`SSUB`、`NANDT`、`LGR`、`LSFT`、`LRSFT`（与现有 x64 JIT 对齐，覆盖 >95% 动态执行指令）；
   - 第二批补齐 `ALOAD`、`STRA`、`ASTR`、`STRAI`，进一步减少 wdos/ext2 路径回退。

#### 验收标准（DoD）
- `ctest -R "jit_test|compiler_llvm_test|wdos_network_test"` 在启用 `-DWIND_ENABLE_JIT=ON` 下全部通过；
- 校验模式（`--jit-verify`）：可选逐块对比 JIT 与解释器的寄存器/内存终态完全一致；
- `fib(30)` 在 macOS Apple Silicon 上提速 **≥ 10x**（目标 < 0.08s），`fib(32)` < 0.35s，动态指令覆盖率 > 95%。

---

### Phase 2：Wind GPU / 图形显示与 Metal 并行加速子系统（吃满 GPU）

**目标**：把宿主 GPU（Apple Silicon Metal）真正接入 RISC-Wind 体系结构，让 Wind 和 `wdos` 具备**图形窗口显示、硬件级 2D 加速、以及基于 Metal Compute Shader 的并行计算加速**。

#### 2.1 硬件规格设计（新增 MMIO 设备 `WindGPU`）

##### 设备地址与中断分配
- **MMIO 窗口**：`mmio_base + 0x7000`（占用原空闲第 8 个 `0x1000` 窗口，长度 `0x1000`）；
- **中断线**：扩展 `Devices/interrupt_controller.h` 的 `INTC_LINE_COUNT` 为 `8U`：
  - `INTC_LINE_GPU = 6` → 中断向量 **`22`**（`CPU_VECTOR_GPU_INTERRUPT = 22`）；
  - `INTC_LINE_IPI = 7` → 预留给 Phase 3 SMP 核间中断（向量 `23`）。

##### 显存（VRAM）约定
- 显存位于 Guest 物理地址空间高端稀疏区，**默认基址 `0x02000000`（32 MiB 处）**，完全避开现有 `wdos` 布局（`.text 0x600000`、`.data 0x1000000`、`.bss 0x1200000`）；
- 显存不预先全量分配，依托 `MMU_t` 的 4 KiB 稀疏页表按需分配（例如 `800×600×4` RGBA8888 仅占 ~1.8 MiB）；
- 支持双缓冲 / 多缓冲切换（`FRAMEBUFFER_ADDR` 动态切换实现无撕裂翻页）。

##### MMIO 寄存器表（全 64-bit 对齐，Supervisor 态访问）

| 偏移 | 名称 | 权限 | 说明 |
| ---: | --- | --- | --- |
| `0x00` | `GPU_CTRL` | RW | bit0 `ENABLE`, bit1 `RESET`(自清), bit2 `VSYNC_IRQ_EN`, bit3 `CMD_IRQ_EN` |
| `0x08` | `GPU_STATUS` | RO | bit0 `READY`, bit1 `VSYNC_PENDING`, bit2 `CMD_DONE`, bit3 `CMD_ERROR`, bit4 `WINDOW_OPEN` |
| `0x10` | `GPU_WIDTH` | RW | 显示宽度（像素，范围 `64..4096`，默认 `800`） |
| `0x18` | `GPU_HEIGHT` | RW | 显示高度（像素，范围 `64..4096`，默认 `600`） |
| `0x20` | `GPU_FORMAT` | RW | 像素格式：`0` = RGBA8888（默认），`1` = BGRA8888 |
| `0x28` | `GPU_FB_ADDR` | RW | 当前显存客户机物理基址（须 64 字节对齐，不越 `memory_size`） |
| `0x30` | `GPU_PRESENT` | WO | 写 `1` 触发将显存呈现到宿主窗口（可配 VSync 同步） |
| `0x38` | `GPU_VSYNC_COUNT` | RO | 已呈现/刷新的帧计数（单调递增） |
| `0x40` | `GPU_CMD_BASE` | RW | 命令环（Command Ring）客户机物理基址（16 字节对齐） |
| `0x48` | `GPU_CMD_COUNT` | RW | 命令环描述符数量（2 的幂，范围 `8..1024`） |
| `0x50` | `GPU_CMD_HEAD` | RO | GPU 已消费并完成的命令计数 |
| `0x58` | `GPU_CMD_TAIL` | RW | 软件发布的命令计数；写入后唤醒 GPU 工作线程执行命令流 |
| `0x60` | `GPU_IRQ_CLEAR` | WO | 写 1 清 `VSYNC_PENDING`，写 2 清 `CMD_DONE`，写 4 清 `CMD_ERROR` |
| `0x68` | `GPU_LAST_ERROR` | RO | 最近一次命令错误码（0 成功，1 非法命令，2 非法显存地址，3 Metal 执行失败） |
| `0x70` | `GPU_CAPS` | RO | bit0 `HAS_DISPLAY`, bit1 `HAS_METAL_COMPUTE`, bit8..31 `VRAM_MAX_MB` |

##### 2D 与 Compute 命令描述符（16 字节/项，小端）

与 NIC 描述符环风格保持一致（`Word0` + `Word1`，便于 Guest 零拷贝提交）：

| 操作码 (`Word0` 低 8 位) | 名称 | 参数布局与行为 |
| ---: | --- | --- |
| `0` | `GPU_CMD_NOP` | 空操作，占位/对齐 |
| `1` | `GPU_CMD_FILL_RECT` | `Word0`: `x16 | y16 | w16 | h16`；`Word1`: RGBA 颜色。在目标显存区域用 GPU 并行填充矩形 |
| `2` | `GPU_CMD_BLIT` | `Word0`: 源物理地址；`Word1`: 目标偏移/尺寸打包。显存内/内存到显存块拷贝与 Alpha 混合 |
| `3` | `GPU_CMD_CLEAR` | `Word1`: RGBA 颜色。用 Metal 并行清屏整个 `WIDTH×HEIGHT` 帧缓冲 |
| `4` | `GPU_CMD_COMPUTE_VADD` | `Word0`: `dst_addr`；`Word1`: `src_a_addr`。配合寄存器参数实现大规模 64-bit / float32 向量并行加法/乘加（Metal Compute Shader） |
| `5` | `GPU_CMD_COMPUTE_MATMUL` | `Word0`: `A_addr`；`Word1`: `B_addr`（参数表指向 `C_addr, M, N, K`）。Metal Compute Shader 并行矩阵乘，用于验证 GPU 大规模并行算力 |
| `6` | `GPU_CMD_CUSTOM_KERNEL` | 预留扩展：未来支持上传字节码着色器或自定义并行核函数 |

#### 2.2 宿主 GPU 后端架构（`Devices/gpu/`）

采用三后端抽象（编译期与运行期可选）：

1. **Metal + MetalKit 后端（macOS 默认启用，需链接 `-framework Metal -framework MetalKit -framework Cocoa`）**：
   - **零拷贝帧缓冲呈现**：因为 `MMU_t` 的页表为稀疏 4 KiB 页，为显存区维护一块连续宿主 staging buffer（或直接对显存物理区间映射连续缓冲 `vram_host`），Guest 修改显存后 `GPU_PRESENT` 仅触发一次 `MTLTexture replaceRegion:` 提交到 `CAMetalLayer`，由独立 UI 主线程以 60 FPS 刷新 Cocoa/MetalKit 窗口，并维护窗口关闭与键鼠事件队列；
   - **Metal Compute Shader 加速**：内置预编译（运行时 `newLibraryWithSource:` 加载）的 `.metal` 着色器库（`FillRect`、`Clear`、`BlitAlpha`、`VecAdd`、`MatMul`），命令环提交后由 GPU 工作线程编码到 `MTLComputeCommandBuffer`，在 Apple Silicon GPU 上并行算完，经回调更新 `GPU_CMD_HEAD` 并触发 `intc_raise(..., INTC_LINE_GPU)`。
2. **SDL3 跨平台后端（Windows / Linux 及无原生 Cocoa 偏好时）**：
   - 复用本机已安装的 `SDL3`（`/opt/homebrew/Cellar/sdl3`），提供跨平台窗口呈现与 2D 加速；Compute 命令在非 Metal 平台走多线程 CPU 并行回退。
3. **Headless / Null 后端（CI 与 CTest 默认）**：
   - 不创建真实窗口，所有寄存器读写、显存稀疏映射、命令环消费与错误校验完全生效，支持将渲染结果导出为 PPM/PNG 文件供自动化单元测试逐像素断言！

#### 2.3 Guest 驱动与 `wdos` 应用
- 新增 `Firmware/Gpu/wind_gpu.h` / `wind_gpu.c`（freestanding C23，支持设置分辨率、清屏、矩形绘制、提交 Compute 命令与等待完成中断）；
- 新增 `wdos` 演示程序 `Examples/wdos/programs/gpudemo.c`（清屏 + 彩色分形/动态彩条 + GPU 矩阵运算性能对比演示）。

#### 验收标准（DoD）
- 新增 CTest `gpu_test`：覆盖寄存器合法性、非法地址异常、Headless 渲染帧缓冲像素校验、命令环回绕与中断触发；
- 在 macOS 上运行 `emulator` 启动 `gpudemo.img` 弹出真实 Metal 窗口，60 FPS 流畅刷新，且 Metal Compute 矩阵运算与 CPU 串行计算结果一致且吞吐显著占优。

---

### Phase 3：吃满多核 CPU（外设完全异步化 + SMP 多核架构）

**目标**：先消除模拟器自身的多线程干扰，再按需为 Wind 引入真正的多核 SMP 能力。

#### 3.1 Stage 3A：宿主侧彻底事件化与并发扩展
1. **键盘 MCU 独立线程化**：当前 `CPU/main.c` 在主循环里每 4096 步同步调用 `keyboard_controller_step()`。将其改为独立线程通过条件变量/事件驱动，彻底消除主 CPU 循环的切分开销；
2. **事件驱动零轮询**：审查 `clock.c`、`rtc.c`、`nic.c` 与 `CPU/main.c`，确保 `TRAP WAIT` 在无事件时 0% CPU 占用，有事件时微秒级唤醒；
3. **多实例并发工具**：支持命令行或测试框架下多核并行运行多个独立 Wind 模拟实例（例如并行跑编译器集成测试）。

#### 3.2 Stage 3B：Wind 多核 SMP 架构（硬件扩展）
1. **新增 SMP 控制 MMIO 设备（`mmio_base + 0x8000`）**：
   - 寄存器：`CPU_ID`（当前核号，只读）、`CPU_COUNT`（总核数，1..16，只读）、`TARGET_CORE`、`ENTRY_PC`、`STACK_PTR`、`CORE_CMD`（1 启动核 / 2 停止核 / 3 发送 IPI）、`IPI_TARGET_MASK`；
   - 使用中断线 `INTC_LINE_IPI = 7`（向量 `23`）投递核间中断；
   - 保留向量 `24` 作为 per-core 软件/定时器中断扩展。
2. **指令集新增 2 条原子指令（最小侵入）**：
   - 在 `CPU/opcode.h` 的 `SCALAR` 族或新增 `ATOMIC` 操作码中定义 `AMOADD`（原子加并返回旧值）与 `CAS`（64-bit 比较并交换），支持构建自旋锁与无锁队列；
   - 同步更新 `CPU/cpu.c`、`Assembler/`、`Compiler/llvm/Wind.td`、QBE 后端与 JIT。
3. **宿主多核线程模型**：
   - 将单 `CPU_t` 封装为 `Machine_t`（共享 `MMU_t`、`MMIOBus_t`、`SSD_t`、`INTC` 分发器与中断线），每个 vCPU 核拥有独立 `CPU_t`、独立 L1 `page_cache`/`perm_cache` 与独立 JIT 缓存线程；
   - `MMU_t` 现有稀疏页表已具备 `page_lock` 与原子读，可直接支撑多 vCPU 并发访存（需在 JIT 模式下确保跨核 `notify_write` 同步失效各核的代码缓存）。

#### 验收标准（DoD）
- 新增 `smp_test`：启动 4 个 Wind vCPU 核并发执行自旋锁保护的共享计数器累加，与理论值完全一致；
- `wdos` 或裸机多线程测试程序在多核模式下显著快于单核，且跨核 IPI 延迟可控。

---

### Phase 4：向现代虚拟机演进（快照、调试器、分页虚拟内存）

在 CPU/GPU 性能与多核基础夯实后，按以下三项独立能力向成熟虚拟机演进：

#### 4.1 稀疏页快照与秒级恢复（Snapshot / Restore）
- 利用 `MMU_t` 稀疏页表，只需遍历已分配页 + 序列化 `CPU_t`（所有核寄存器/CSR）+ 各 MMIO 设备状态（Clock、RTC、INTC、GPU 元数据、NIC/NAT 连接标记）+ SSD 脏块，即可实现 `emulator --save-state <file>` / `--load-state <file>`；
- 实现增量脏页追踪（结合 JIT 写屏障或页表脏位），支持运行中的 `wdos` 秒级存档与读档。

#### 4.2 GDB Remote Serial Protocol 调试器与性能剖析器
- 在 `emulator` 增加 `--gdb <port>`：实现标准 GDB RSP（`g`/`G`/`m`/`M`/`c`/`s`/`Z0` 软件断点/单步），可直接用 macOS 的 `lldb`（`gdb-remote localhost:1234`）或 `gdb` 源码级单步调试 Wind C/汇编程序；
- 增加 `--profile <out>`：统计热点 PC、基本块执行次数、JIT 命中率与指令分布，反哺后续 JIT 优化。

#### 4.3 分页 MMU（Paged MMU + TLB）
- 按 `docs/architecture/memory.md` 既定路线，新增 CSR `6 = PTBR`（页表基址）、`7 = TLB_CMD`（刷新 TLB），定义 4 KiB 4 级页表项格式（PPN + R/W/X/U/A/D 位）；
- 在 `MMU_t` 前置小型软件 TLB（如 256 项直接映射），命中时与现有页表快速路径性能相当；
- 缺页触发内存访问异常（向量 2）并在 `CAUSE`/`FAULT_ADDR` 中区分原因，使 `wdos` 能够支持真正隔离的 User 态虚拟地址空间与按需分页加载。

---

## 4. 跨平台兼容与工程约束

| 约束项 | 设计与保障方式 |
| --- | --- |
| **Windows 零回归** | 所有新增模块与开关均通过 `CMakeLists.txt` 条件编译；现有 Windows x86-64 JIT、Winsock NAT、控制台键盘路径原样保留 |
| **Headless 自动化测试** | GPU 与 GUI 严格分离，所有新增硬件设备均提供 Headless 后端，保证 `ctest` 在无显示器/CI 环境下 100% 可跑 |
| **Guest Freestanding 纯洁性** | `Firmware/Gpu/` 等新增 Guest 驱动严格遵守 freestanding C23，不引入宿主标准库或 `<windows.h>` |
| **开源协议合规** | 所有新增文件均标注 `SPDX-License-Identifier: Apache-2.0`，并遵守仓库 `NOTICE` 与 `CONTRIBUTING.md` 约定 |
| **ABI 与镜像兼容** | 新增 MMIO 设备与中断向量仅占用原保留窗口与空闲向量，`config.bin`、`RWINDIMG`、`RWINDOBJ` 格式保持 100% 向后兼容 |

---

## 5. 里程碑与推荐推进顺序

```text
Phase 0 (基准+解释器提速 2~3x)
   │
   ├──> Phase 1 (Apple Silicon arm64 / LLVM 18 JIT，单核提速 10x~50x)  <-- 最高优先级
   │       │
   │       ├──> Phase 2 (WindGPU MMIO + Metal 渲染/Compute，吃满 GPU)  <-- 最高体验价值
   │       │
   │       └──> Phase 3 (多核事件化 + Wind SMP 多核架构)
   │               │
   │               └──> Phase 4 (Snapshot 快照 / GDB 调试器 / 分页 MMU)
```

| 阶段 | 预计规模 | 核心交付物 | 核心量化指标 |
| --- | --- | --- | --- |
| **Phase 0** | 小 | 基准脚本 + 解释器优化 + 主循环去分片 | 解释器提速 **2x~3x**，建立稳定基准 |
| **Phase 1** | 中 | LLVM 18 ORC JIT（`CPU/jit/`）+ `jit_test` | `fib(30)` 提速 **≥ 10x**，`wdos` 显著流畅 |
| **Phase 2** | 中~大 | `WindGPU` MMIO (`+0x7000`) + Metal 渲染与 Compute + `gpudemo` | 60 FPS 图形窗口 + GPU 并行计算实测通过 |
| **Phase 3** | 中~大 | 键盘 MCU 独立线程 + `WindSMP` (`+0x8000`) + `AMO/CAS` | 多核并发执行与 IPI 中断验证通过 |
| **Phase 4** | 持续演进 | Snapshot 存档、GDB RSP 调试器、分页 MMU + TLB | 秒级读档、lldb 调试 Wind 程序、用户态虚拟内存 |

---

## 6. 建议立即启动的第一步

建议从 **Phase 0 + Phase 1** 切入，原因：
1. 零外部图形依赖，改动集中在 `CPU/` 与 `CMakeLists.txt`，风险可控；
2. 本机已完成 CMake 4.5.2 + LLVM 18.1.8 + `windllc-llvm` 全部配置，环境零阻塞；
3. 一旦 Apple Silicon JIT 跑通，后续 Phase 2 的图形与 Compute 演示、Phase 3 的多核调度都会获得立竿见影的速度支撑。
