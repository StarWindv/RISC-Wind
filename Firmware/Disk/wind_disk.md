# RISC-Wind 磁盘驱动库 `Firmware/Disk/wind_disk.asm`

本库把异步的 `TRAP DISK` 指令封装成阻塞式 C ABI 函数, 每次调用提交一个请求并轮询栈上的完成状态字,
返回设备写回的完成状态. 它是文件系统与 `TRAP DISK` 之间的薄层, 不包含任何文件系统逻辑.

硬件与 SSD 协议见 [`../../arch-guide.md`](../../arch-guide.md) 2.7 节与 [`../../SSD/ssd.h`](../../SSD/ssd.h).

## 函数

| 函数                       | 输入                                    | 返回 (`NR1`)    | 说明                                                       |
|----------------------------|-----------------------------------------|-----------------|------------------------------------------------------------|
| `wind_disk_read_block`     | `NR1` = 逻辑块号, `NR2` = 4096 字节缓冲 | 完成状态        | 读取一个 SSD 逻辑块到客户机内存                            |
| `wind_disk_write_block`    | `NR1` = 逻辑块号, `NR2` = 4096 字节缓冲 | 完成状态        | 把一个客户机内存块写入 SSD 逻辑块                          |
| `wind_disk_select`         | `NR1` = 64 字节信息包缓冲地址           | 完成状态        | 获取 SSD 信息 (块大小/数据块数/总块数)                     |

所有函数遵循 RISC-Wind C ABI: 参数在 `NR1`/`NR2`, 结果在 `NR1`, 通过 `LR` 返回,
保留 `NR8`/`NR9`/`NRA`/`BPR`、`TPR` 与 `LR`; 仅改写调用者保存寄存器 `NR1`、`NR3`.

完成状态值: `1` 成功, `2` 非法操作, `3` 非法块, `4` 非法内存地址, `5` 主机 I/O 错误.

## 使用

```asm
@[set_locate(target=0x8000)]
@[code]
@[include(path="../Firmware/Disk/wind_disk.asm")]

_start:
    ...
    ADDR block_buffer NR2
    SSUB NR1, NR1 NR1
    SADD 8, NIP LR
    JMP wind_disk_read_block
    ...
```

C 代码可以声明 `extern long wind_disk_read_block(unsigned long block, void *buffer);` 等符号,
经 `windasm -c` 生成可重定位目标后与程序链接.

## 使用约束

- 每次调用在栈上分配 16 字节存放状态字; 调用者的 `TPR` 必须指向可写内存.
- 缓冲地址与状态字都通过客户机内存桥读写, 支持任意字节拷贝; 客户机内存桥不检查页表/MPU 权限.
- `TRAP DISK` 本身是异步提交; 本库的阻塞语义来自轮询完成状态字. 期间设备中断仍会用 `INTC` Disk 线置
  pending, 不使用中断的调用者无需处理, 直到读取 `PENDING`/`CLEAR` 前不影响后续执行.
- 若未挂载磁盘或提交失败, `TRAP DISK` 会按架构异常流程进入向量 4; 内核/调用者需要自行提供向量处理.
