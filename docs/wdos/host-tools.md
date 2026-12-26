# 宿主工具与镜像打包

构建 `build/` 后可使用以下宿主工具 (CMake 目标 `wdos_mkimage`, `wdos_put`, `wdos_get`, `wdos_resize`).

## `wdos_mkimage`

从 DOS 镜像与 BootLoader/键盘固件生成可运行的 `config.bin` 与 `ssd.img`, 可在 ext2 卷预置文件:

```powershell
build/wdos_mkimage.exe -o .temp/out --dos .temp/wdos/wdos.img ^
  --bootloader .temp/wdos/bootloader.img --keyboard .temp/wdos/keyboard_firmware.img ^
  --memory-size 0x4000000 --volume-blocks 8192 --volume-label wdos ^
  --file .temp/wdos/hello.img /hello.img
```

- `--volume-blocks` 必须与镜像中 ext2 卷自身块数独立配置; 镜像只负责把 DOS 镜像放在块 0, 卷起始块由镜像实际占用块数
  自动决定, wdos 运行时同样通过读取自身镜像头计算, 不需重新配置 BootLoader.
- 支持 NIC 选项: `--nic-backend none|loopback|udp-vnet|nat`、`--nic-mac`、
  `--nat-guest-ip`/`--nat-gateway-ip`/`--nat-netmask`/`--nat-dns-ip`/`--nat-dns-port` 与可重复的
  `--port-map proto:host_port:guest_port[:guest_ip]`, 写入 `config.bin` 的 NIC 配置区 (见 [配置文件](../architecture/config.md)).
  默认不启用 NIC 后端, 使用 `--nic-backend nat` 时模拟器启动网卡 NAT 后端.
- 入站端口映射在模拟器启动时绑定宿主端口; 若端口被占用 (例如 Windows 常见被 mDNS 占用的 UDP 5353) 或权限不足,
  启动失败并打印协议/端口及 WSA 错误码, 不会自动改用其它端口. 详见 [NAT 后端](../networking/nat-backend.md).

## `wdos_put`

向已有 SSD 镜像的 ext2 卷添加或替换文件:

```powershell
build/wdos_put.exe .temp/out/ssd.img .temp/wdos/hello.img /again.img
```

## `wdos_get`

从已有 SSD 镜像提取文件或整个目录树:

```powershell
build/wdos_get.exe .temp/out/ssd.img / .temp/extracted
build/wdos_get.exe .temp/out/ssd.img /work/note.txt .temp/note.txt
```

## `wdos_resize`

原地扩大已有 SSD 镜像内的 ext2 卷 (保留文件与布局):

```powershell
build/wdos_resize.exe .temp/out/ssd.img 16384
```
