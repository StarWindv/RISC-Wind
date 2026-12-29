# 配置文件 `config.bin`

配置以固定偏移的裸二进制文件存放 (小端序, 固定 2048 字节). 文档中的"真机"指运行 RISC-Wind 的真实 Host 主机.

## 字段表

|    偏移 | 大小 | 字段                      | 说明                                                                                |
|--------:|-----:|---------------------------|-------------------------------------------------------------------------------------|
| `0x000` |    8 | `memory_size`             | CPU 总内存量 (字节), `uint64`, 64-bit 地址上界, 稀疏按页分配                        |
| `0x008` |    8 | `reset_vector`            | 复位后 `NIP` 指向地址, 客户机物理字节地址, `uint64`, 8 字节对齐                     |
| `0x010` |    8 | `bootloader_load_address` | BootLoader 装入客户机内存的物理地址, `uint64`, 8 字节对齐                           |
| `0x018` |    8 | 保留                      | 填 0                                                                                |
| `0x020` | 1024 | `bootloader_path`         | BootLoader 独立文件在宿主上的路径, UTF-8, NUL 结尾, 剩余补 0                        |
| `0x420` |  512 | `keyboard_firmware_path`  | 键盘控制器固件路径, UTF-8, NUL 结尾, 剩余补 0; 首字节 0 表示未安装固件              |
| `0x620` |    8 | `mmio_base`               | MMIO 窗口基址, `uint64`, 4 KiB 对齐; 0 表示默认 `0x10000000`                        |
| `0x628` |    8 | 保留                      | 填 0                                                                                |
| `0x630` |    8 | `nic_backend`             | NIC 后端: 0 无, 1 loopback, 2 udp-vnet, 3 user-mode NAT                             |
| `0x638` |    8 | `nic_mac`                 | NIC MAC 地址, 低 48 位; 0 表示默认 `02:00:00:00:00:01`, 须为单播                    |
| `0x640` |    8 | `nat_guest_ip`            | NAT 客户机地址; 0 表示 `192.168.76.2`                                               |
| `0x648` |    8 | `nat_gateway_ip`          | NAT 网关地址; 0 表示 `192.168.76.1`                                                 |
| `0x650` |    8 | `nat_netmask`             | NAT 子网掩码; 0 表示 `255.255.255.0`                                                |
| `0x658` |    8 | `nat_dns_ip`              | NAT DNS 代理的上游 DNS 地址 (非监听地址); 0 表示自动取宿主 DNS (失败回退 `8.8.8.8`) |
| `0x660` |    8 | `nat_dns_port`            | NAT DNS 代理的上游 DNS 端口; 0 表示 53                                              |
| `0x668` |    8 | `vnet_bind_ip`            | udp-vnet 绑定地址; 0 表示 `127.0.0.1`                                               |
| `0x670` |    8 | `vnet_bind_port`          | udp-vnet 绑定端口 (须显式非 0, 冲突时启动失败)                                      |
| `0x678` |    8 | `vnet_peer_ip`            | udp-vnet 对端地址; 0 表示不发送                                                     |
| `0x680` |    8 | `vnet_peer_port`          | udp-vnet 对端端口                                                                   |
| `0x688` |   24 | 保留                      | 填 0                                                                                |
| `0x6A0` |  256 | `port_map[16]`            | NAT 入站端口映射定长表, 每项 16 字节                                                |
| `0x7A0` |   96 | 保留                      | 填 0                                                                                |

IPv4 地址字段以 64-bit 字存放 32-bit 主机序地址值 (例如 `192.168.76.1` = `0xC0A84C01`).

端口映射项布局 (16 字节):

| 偏移 | 大小 | 字段                                    |
|-----:|-----:|-----------------------------------------|
| `+0` |    1 | 协议: `1`=TCP, `2`=UDP, `0`=空项        |
| `+2` |    2 | 宿主端口 (u16)                          |
| `+4` |    2 | 客户机端口 (u16)                        |
| `+8` |    4 | 客户机地址 (u32, 0 表示 `nat_guest_ip`) |
| 其余 |    7 | 填 0                                    |

重复的 (协议, 宿主端口) 视为配置错误; 后端绑定端口冲突时模拟器启动失败, 不自动改用其它端口.
NAT 选项与错误排查见 [NAT 后端](../networking/nat-backend.md).

## BooterLoader 校验与装载约定

- `memory_size` 取 1..2^64-1; 内存稀疏按 4 KiB 页按需分配.
- `reset_vector` 与 `bootloader_load_address` 需 8 字节对齐且位于内存范围内.
- 读取 `bootloader_path` 指向的宿主文件作为 BootLoader 镜像 (与磁盘无关).
- BootLoader 镜像按 [镜像格式](boot-and-images.md) 解析; 各段总长度不超过 4 KiB, 装入范围不得超过 `memory_size`,
  且不得覆盖启动信息块 (`0x0000..0x003F`).
- 需有段起始于 `bootloader_load_address`, 且 `reset_vector` 位于某个已加载段内.
- 将各段装入客户机内存 (BSS 段清零), 设置 `NIP = reset_vector` 后启动.
- `keyboard_firmware_path` 首字节为 0 时不装载固件, 控制器静默 (兼容旧配置).
- `mmio_base` 需 4 KiB 对齐且不得导致窗口地址回绕; MMIO 窗口优先于同地址 RAM.
- `nic_backend`/NIC 参数与端口映射由模拟器初始化网卡后端时使用; 端口映射冲突或后端端口绑定失败时启动失败.
- 启动信息块由 BooterLoader 写入 guest 物理地址 `0x0000`; 字段见 [启动与镜像](boot-and-images.md#启动信息块).

## 生成方式

- `Scripts/make_runable_img.py`: 将单个 `RWINDIMG` 打包成 `config.bin` + `ssd.img`, 支持 `--nic-backend`、`--mac`、
  `--guest-ip`、`--gateway-ip`、`--netmask`、`--dns-ip`、`--dns-port`、`--vnet-bind`、`--vnet-peer`、`--port-map`;
- `wdos_mkimage`: 生成 wdos 的 `config.bin` + `ssd.img`, 记录 wdos 镜像、ext2 卷、启动器/键盘固件与附加文件路径;
- `Examples/wdos/build.py`: 构建整个 wdos 镜像并通过 `wdos_mkimage` 打包, 支持同样形式的 NIC 参数.
