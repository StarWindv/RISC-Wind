# RISC-Wind RTC 驱动与日历库

硬件寄存器与计时语义见 [`../../arch-guide.md`](../../arch-guide.md) 2.7 节. 本目录包含:

- `wind_rtc.asm` — MMIO 寄存器驱动 (C ABI, 仅 Supervisor 可调用), MMIO 基址从启动信息块 `0x18` 读取;
- `rtc_time.c` / `rtc_time.h` — 纯 C 日历换算库 (Unix 秒 <-> UTC 日期时间与星期);
- `rtc_demo.c` — 裸机演示 (初始化、装载、冻结/恢复、匹配闹钟、往返换算);
- `run_rtc_demo_test.py` — 构建并运行演示的 CTest 脚本.

## 驱动 API

| 函数 | 说明 |
|---|---|
| `wind_rtc_init()` | 使能 RTC, 清 RIS, 打开 INTC RTC 线 (line 4) 并清其 pending |
| `wind_rtc_now()` / `wind_rtc_get_dr()` | 读取当前 Unix 秒 (`DR`) |
| `wind_rtc_set_lr(seconds)` | 装载计数并重置秒内相位 |
| `wind_rtc_get_mr()` / `wind_rtc_set_mr(value)` | 读写匹配值 |
| `wind_rtc_get_cr()` / `wind_rtc_set_enabled(enabled)` | 读写 `RTCEN` |
| `wind_rtc_get_imsc()` / `wind_rtc_set_imsc(mask)` | 读写匹配中断屏蔽 |
| `wind_rtc_get_ris()` / `wind_rtc_get_mis()` / `wind_rtc_clear_ris()` | 匹配状态读取与 W1C |
| `wind_rtc_set_alarm(seconds)` | 清状态、写 `MR`、清 INTC RTC pending 并打开中断 |
| `wind_rtc_disable_alarm()` | 关中断、清 RIS 与 INTC RTC pending |
| `wind_rtc_wait_match()` | 以 `TRAP WAIT` 阻塞等待匹配中断, 返回当前 DR |

## 日历换算库

`rtc_time.h` 提供 `wind_rtc_secs_to_civil(seconds, WindCivilTime_t *)` 与
`wind_rtc_civil_to_secs(const WindCivilTime_t *)`. 支持完整公历闰年规则与 1970 年起的时间范围;
宿主侧单元测试为 `rtc_time_test.c`.

## 构建与验证

宿主单元测试 (`ctest` 中的 `rtc_time_test`) 验证已知纪元、闰年、2038 与世纪非闰年及往返换算.
`rtc_demo_test` 使用 clang + `windllc-llvm` + `windasm` + `windld` 构建演示镜像, 通过
BootLoader 装入模拟器运行, 断言输出包含:

```text
RTC DEMO
loaded: 1000000000 2001-09-09 01:46:40
frozen: 1000000000
alarm: 1000000001 2001-09-09 01:46:41
roundtrip: 1000000001
RTC DONE
```
