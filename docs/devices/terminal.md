# 终端设备

终端设备映射在 MMIO 窗口基址偏移 0 处 (`mmio_base + 0x0000`). MMIO 基址来自 `config.bin` 的 `mmio_base`
(默认 `0x10000000`), 由 BooterLoader 写入启动信息块 `0x18`. 仅 Supervisor 可访问.

|   偏移 | 寄存器    | 访问 | 说明                                                            |
|-------:|-----------|------|-----------------------------------------------------------------|
| `0x00` | `TX`      | 写   | 写入 64-bit 值, 低 8-bit 作为字符输出到宿主终端                 |
| `0x08` | `STATUS`  | 读   | bit0 恒为 1 (就绪)                                              |
| `0x10` | `ROWS`    | 只读 | 宿主终端可见行数; 每次读取时重新查询, 非控制台或查询失败回退 24 |
| `0x18` | `COLUMNS` | 只读 | 宿主终端可见列数; 每次读取时重新查询, 非控制台或查询失败回退 80 |

- 终端没有接收寄存器; 读取 `TX` 得到设备错误; 除只读尺寸寄存器外没有其他输入寄存器.
- MMIO 仅支持 64-bit 对齐访问, 必须使用 `STR`/`STRAI` 进行 64-bit 写入; 终端忽略高位, 只取低 8-bit.
- 如果显式检查就绪, 读取 `mmio_base + 0x08` 并检查 bit0.
- 终端输出不解析光标控制序列, 会原样转发 ANSI 序列.

## 从启动信息块获取基址并输出

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB NR1, NR1 NR1         // NR1 = 0
    SADD 0x18, NR1 NR1        // 启动信息块: mmio_base 字段
    LOAD NR1 NR1              // NR1 = 终端 TX 地址
    STRAI 3, 72 NR1           // 写入 64-bit 值 72 ('H')
    STRAI 3, 73 NR1           // 'I'
    STRAI 3, 10 NR1           // '\n'
    HALT
```

`STRAI immlen, imm addr` 中 `immlen` 为立即数位宽指数; `immlen=3` 表示 8-bit 立即数.
`MR` 复位为 0 但不是恒零寄存器; 构造地址前先清零一个临时寄存器再 `SADD`.

## 输出库

`Lib/wind_io.asm` 提供 `wind_putc`、`wind_puts`、`wind_puthex64`、`wind_putdec` 四个 C ABI 函数,
内部已处理字节提取与十进制/十六进制格式化; 用法与寄存器约定见 [wind_io 库](../programming/wind-io.md).

## 权限与输入

- **权限限制**: User 态访问终端 MMIO 会触发 MMIO 异常 (向量 3); User 程序必须通过 `TRAP SOFT` 等 trap 由内核代为输出.
- **键盘输入**: 终端本身没有输入寄存器; 输入通过 [键盘控制器](keyboard.md) (`mmio_base + 0x4000`) 完成.
- **持久化输出/输入**: 文件与程序通过 [SSD](ssd.md) 块设备访问.
