# SSD 块设备与磁盘驱动库

## 设备模型

- 块大小固定 4096 字节; 保存为宿主文件, 文件前 4 KiB 为元数据块, 数据块从逻辑块 0 (文件偏移 4096) 开始.
- `TRAP DISK` 异步提交磁盘命令, 设备把完成状态写回 `status_reg` 指向的 8 字节内存, 并在完成时向
  INTC Disk 线 (line 1, 向量 17) 发出边沿. 完成状态写回先于中断边沿.

### 元数据块

|   偏移 | 大小 | 字段                           |
|-------:|-----:|--------------------------------|
| `0x00` |    8 | magic, `0x445353444E495752`    |
| `0x08` |    4 | version = 1                    |
| `0x0C` |    4 | block_size = 4096              |
| `0x10` |    8 | total_block_count (含元数据块) |
| `0x18` |    8 | data_start_block = 1           |
| `0x20` |    8 | data_block_count               |
|   其余 |    — | 填 0                           |

### `SELECT_D` 信息包

`SELECT_D` 将 64 字节信息包写入客户机内存:

|   偏移 | 大小 | 字段                                             |
|-------:|-----:|--------------------------------------------------|
| `0x00` |    8 | magic, `0x464E494453535752` (`"RWINDSINF"` 小端) |
| `0x08` |    4 | version = 1                                      |
| `0x0C` |    4 | block_size                                       |
| `0x10` |    8 | data_start_block                                 |
| `0x18` |    8 | data_block_count                                 |
| `0x20` |    8 | total_block_count                                |
| `0x28` |   24 | 保留, 填 0                                       |

### `TRAP DISK` 与完成状态

```text
TRAP DISK, sub_op, addr_reg, mem_reg, status_reg
```

- `sub_op`: `SELECT_D`, `READ_D`, `WRITE_D`; `addr_reg` 为块号, `mem_reg` 为客户机内存缓冲区地址,
  `status_reg` 为完成状态字地址; `READ_D`/`WRITE_D` 每次处理一个 4096 字节块.
- 命令投递后 CPU 立即继续执行; 轮询 `status_reg` 直到非 0, 或使用 Disk 中断.
- 完成状态值: `0` pending, `1` 成功, `2` 非法操作, `3` 非法块, `4` 非法内存地址, `5` 宿主 I/O 错误.
- 未挂载磁盘或提交失败会按架构异常流程进入向量 4; 调用者需提供向量处理.

## 驱动库 `Firmware/Disk/wind_disk.asm`

把异步的 `TRAP DISK` 指令封装为阻塞式 C ABI 函数, 每次调用提交请求并轮询栈上的完成状态字:

| 函数                    | 输入                                | 返回 (`NR1`) | 说明                                   |
|-------------------------|-------------------------------------|--------------|----------------------------------------|
| `wind_disk_read_block`  | `NR1`=逻辑块号, `NR2`=4096 字节缓冲 | 完成状态     | 读取一个 SSD 逻辑块到客户机内存        |
| `wind_disk_write_block` | `NR1`=逻辑块号, `NR2`=4096 字节缓冲 | 完成状态     | 写入一个客户机内存块到 SSD 逻辑块      |
| `wind_disk_select`      | `NR1`=64 字节信息包缓冲地址         | 完成状态     | 获取 SSD 信息 (块大小/数据块数/总块数) |

所有函数遵循 C ABI: 参数在 `NR1`/`NR2`, 结果在 `NR1`, 通过 `LR` 返回,
保留 `NR8`/`NR9`/`NRA`/`BPR`、`TPR` 与 `LR`; 仅改写 `NR1`、`NR3`.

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

C 代码可声明 `extern long wind_disk_read_block(unsigned long block, void *buffer);` 等符号,
经 `windasm -c` 生成可重定位目标后与程序链接.

### 使用约束

- 每次调用在栈上分配 16 字节存放状态字; 调用者的 `TPR` 必须指向可写内存.
- 客户机内存桥按任意字节拷贝, 不检查 MMU/MPU 权限.
- `TRAP DISK` 本身异步; 本库的阻塞语义来自轮询完成状态字. 期间设备中断仍会置 INTC Disk pending,
  不处理也不影响后续执行, 直到读取 `PENDING`/`CLEAR`.
- 未挂载磁盘或提交失败会进入向量 4.

## 相关

- 文件系统驱动: [ext2](../filesystem/ext2.md)
- wdos 镜像与 SSD 打包: [wdos 宿主工具](../wdos/host-tools.md)
- BootLoader 通过 SSD 加载镜像: [启动与镜像](../architecture/boot-and-images.md)
