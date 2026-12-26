# RTC 设备与驱动库

RTC 位于 `mmio_base + 0x5000`, 寄存器为 64-bit 对齐访问, 仅 Supervisor 可访问.

## 寄存器

|   偏移 | 寄存器 | 访问 | 说明                                   |
|-------:|--------|------|----------------------------------------|
| `0x00` | `DR`   | 只读 | 64-bit 当前秒计数 (Unix epoch 秒)      |
| `0x08` | `MR`   | 读写 | 64-bit 匹配值                          |
| `0x10` | `LR`   | 只写 | 装载计数并重置秒内相位; 读视为设备错误 |
| `0x18` | `CR`   | 读写 | bit0 `RTCEN` 计数使能                  |
| `0x20` | `IMSC` | 读写 | bit0 匹配中断屏蔽                      |
| `0x28` | `RIS`  | 只读 | bit0 原始匹配标志                      |
| `0x30` | `MIS`  | 只读 | bit0 = `RIS & IMSC`                    |
| `0x38` | `ICR`  | 只写 | bit0 W1C 清 RIS; 读视为设备错误        |

## 计时与闹钟语义

- 上电读取宿主 UTC 一次, 保存 `base_seconds`、单调锚点与锚点秒内余数;
  `DR = base + floor((now - anchor + frac) / 1s)`, 惰性计算.
- `LR` 写入使 `base = value`, 重置锚点与秒内余数, 下一次进位在写入后 1 秒.
- `RTCEN=0` 锁存整秒与余数并冻结; 重新使能后恢复该余数并重置锚点, 不重复不丢失.
- 比较器在 DR 进位等于 `MR` 或写入 `MR` 等于当前 `DR` 时置 `RIS` (一次性); `MR` 不自动清除;
  清 `RIS` 后仍相等不再次置位. `MR` 小于当前 `DR` 时等待 64-bit 回绕.
- `MIS` 由 0 变 1 时向 INTC RTC 线 (line 4, 向量 20) 发出边沿; 读寄存器不产生额外边沿.
- 闹钟由后台条件变量按计算出的宿主到期时刻阻塞等待, 无闹钟时零唤醒.

## 驱动库 `Firmware/RTC/wind_rtc.asm`

驱动遵循 C ABI, 仅 Supervisor 可调用, MMIO 基址从启动信息块 `0x18` 读取:

| 函数                                                                 | 说明                                                     |
|----------------------------------------------------------------------|----------------------------------------------------------|
| `wind_rtc_init()`                                                    | 使能 RTC, 清 RIS, 打开 INTC RTC 线 (line 4) 并清 pending |
| `wind_rtc_now()` / `wind_rtc_get_dr()`                               | 读取当前 Unix 秒 (`DR`)                                  |
| `wind_rtc_set_lr(seconds)`                                           | 装载计数并重置秒内相位                                   |
| `wind_rtc_get_mr()` / `wind_rtc_set_mr(value)`                       | 读写匹配值                                               |
| `wind_rtc_get_cr()` / `wind_rtc_set_enabled(enabled)`                | 读写 `RTCEN`                                             |
| `wind_rtc_get_imsc()` / `wind_rtc_set_imsc(mask)`                    | 读写匹配中断屏蔽                                         |
| `wind_rtc_get_ris()` / `wind_rtc_get_mis()` / `wind_rtc_clear_ris()` | 匹配状态读取与 W1C                                       |
| `wind_rtc_set_alarm(seconds)`                                        | 清状态、写 `MR`、清 INTC RTC pending 并打开中断          |
| `wind_rtc_disable_alarm()`                                           | 关中断、清 RIS 与 INTC RTC pending                       |
| `wind_rtc_wait_match()`                                              | 以 `TRAP WAIT` 阻塞等待匹配中断, 返回当前 DR             |

## 日历换算库

`rtc_time.h` 提供 `wind_rtc_secs_to_civil(seconds, WindCivilTime_t *)` 与
`wind_rtc_civil_to_secs(const WindCivilTime_t *)`. 支持完整公历闰年规则与 1970 年起的时间范围;
宿主侧单元测试为 `rtc_time_test.c`.

## 演示与测试

`Firmware/RTC/rtc_demo.c` 演示初始化、装载、冻结/恢复、匹配闹钟与往返换算.
宿主单元测试与裸机演示注册为 CTest:

```powershell
ctest --test-dir build -R "rtc_time_test|rtc_demo_test|rtc_test" --output-on-failure
```

`rtc_demo_test` 使用 clang + `windllc-llvm` + `windasm` + `windld` 构建演示镜像, 通过 BootLoader 装入模拟器运行, 期望输出:

```text
RTC DEMO
loaded: 1000000000 2001-09-09 01:46:40
frozen: 1000000000
alarm: 1000000001 2001-09-09 01:46:41
roundtrip: 1000000001
RTC DONE
```

wdos 的 `time` syscall 与 picolibc `gettimeofday`/`time` 已接入该 RTC; 见 [wdos syscall](../wdos/syscalls.md).
