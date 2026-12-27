# ext2 文件系统驱动

`Firmware/FileSystem/` 是独立 ext2 文件系统驱动, 用可移植 C (C23 freestanding 子集) 编写, 不依赖宿主 libc、
堆分配或 MMIO/设备细节. 它通过一组块设备回调读写 4096 字节块, 同一份源码可：

- 编译进宿主程序 (单元测试 `ext2_test`, 镜像工具 `wdos_mkimage`/`wdos_put`);
- 用 Wind LLVM 后端编译进 guest, 作为 wdos 的文件系统核心.

## 设计要点

- **块大小固定 4096 字节**, 与 SSD 块设备 1:1 对齐; 磁盘布局见 [SSD 设备](../devices/ssd.md).
- **无堆分配**: 所有状态在调用者提供的 `Ext2Volume` 结构内 (内含 16 块、64 KiB 块缓存);
  卷句柄较大, 应放在静态存储区或由调用者自行分配, 不要放在小栈上.
- **块设备接口**: `Ext2Device` 包含 `context`、`read_block`/`write_block` (返回 0 成功)、可选的
  `get_time` (返回 Unix 秒) 回调与 `read_only` 标记 (为真时跳过挂载/读取的元数据时间写回);
  卷的 `first_block` 参数用于把卷内块号换算为设备块号.
- **时间戳**: 挂载/卸载/同步更新超级块 `s_mtime`/`s_wtime`/`s_lastcheck`, 创建/写入/截断/读取/重命名/删除
  按 ext2 规则维护 inode 的 `atime`/`mtime`/`ctime`; 未提供 `get_time` 时保持原有字段不变 (新建对象为 0).
- **完整块映射**: 标准 15 个块指针 (12 直接 + 单级 + 双级 + 三级间接块) 全部实现, 支持稀疏文件
  (未分配区域读作零) 与 64 位文件大小 (`i_size_high`, LARGE_FILE 特性).
- **格式化与检查**: `ext2_format` 生成 ext2 revision 1 卷 (支持多块组与稀疏超级块备份);
  `ext2_check` 校验超级块/块组描述符计数、inode 块树、目录项、块位图与 inode 位图, 并可原地修复.
- **格式兼容**: 4096 字节块, 128 字节 inode, 支持 `FILETYPE` (目录项类型) 与 `SPARSE_SUPER`/`LARGE_FILE`
  只读兼容特性; 不启用校验和、扩展属性、日志等特性.

## 磁盘布局

格式化生成的卷符合标准 ext2 revision 1 布局:

- 块 0: 引导扇区保留区, 偏移 1024 处为 1024 字节超级块;
- 块 1 起: 块组描述符表 (`group_count * 32` 字节向上取整);
- 每个块组: (若该组为超级块备份组则先有 1 个超级块块 + 描述符表块) 块位图、inode 位图、inode 表、数据块;
- inode 1..10 保留 (根目录 inode 2, `first_ino = 11`);
- 默认每组最多 32768 块, inodes_per_group 按每 16 KiB 一个 inode 估算 (向上对齐到 32);
- 目录项使用 `inode(4) / rec_len(2) / name_len(1) / file_type(1) / name` 布局,
  `.`/`..` 与链接计数按 ext2 规则维护; 目录块只在需要时追加.

文件大小上限由 ext2 块树与 32 位块号决定; 超过 4 GiB 的文件通过 `i_size_high` 正确记录和读写.

## API 一览 (`ext2.h`)

| 函数                                          | 说明                                                                        |
|-----------------------------------------------|-----------------------------------------------------------------------------|
| `ext2_mount`                                  | 挂载卷 (校验超级块与特性位)                                                 |
| `ext2_unmount` / `ext2_sync`                  | 写回超级块与脏缓存块                                                        |
| `ext2_get_info`                               | 读取总块数、空闲块/inode、卷标等                                            |
| `ext2_format`                                 | 格式化新卷 (可指定 `first_block`、块数、每组块数/inode 数、卷标、UUID 种子) |
| `ext2_resize`                                 | 原地扩大已有卷 (保留文件与布局, 新增块组并更新位图/描述符/备份)             |
| `ext2_resolve`                                | 解析路径 (绝对路径从根开始, 相对路径从给定 inode 开始)                      |
| `ext2_get_stat`                               | 读取 inode 类型、权限位、链接数、大小、占用字节与 atime/mtime/ctime         |
| `ext2_set_times`                              | 设置 inode 的 atime/mtime (32 位秒), ctime 取当前时间回调                   |
| `ext2_open` / `ext2_close` / `ext2_sync_file` | 打开/关闭/写回 inode 句柄                                                   |
| `ext2_file_size` / `ext2_file_mode`           | 查询已打开文件的大小/模式                                                   |
| `ext2_file_read` / `ext2_file_write`          | 64 位偏移流式读写, 只触碰目标范围内的块                                     |
| `ext2_file_truncate`                          | 截断或扩展文件, 释放不再使用的数据块与间接块                                |
| `ext2_create_file` / `ext2_delete_file`       | 在目录中创建/删除文件                                                       |
| `ext2_mkdir` / `ext2_rmdir`                   | 创建/删除空目录                                                             |
| `ext2_rename`                                 | 同目录或跨目录重命名 (覆盖已有目标; 拒绝把目录移入自身/后代)                |
| `ext2_find_child`                             | 按名字查找目录项                                                            |
| `ext2_read_dir`                               | 遍历目录项 (回调返回 0 继续)                                                |
| `ext2_check`                                  | 一致性检查与可选修复, 返回 `Ext2CheckReport`                                |

错误码 (`enum Ext2Result`) 为负值, 常用: `EXT2_ERR_IO`, `EXT2_ERR_NOENT`, `EXT2_ERR_EXIST`, `EXT2_ERR_NOTDIR`,
`EXT2_ERR_ISDIR`, `EXT2_ERR_NOTEMPTY`, `EXT2_ERR_NOSPC`, `EXT2_ERR_NAMETOOLONG`, `EXT2_ERR_CORRUPT`,
`EXT2_ERR_INVALID`, `EXT2_ERR_RANGE`, `EXT2_ERR_NOMEM`.

## 限制

- 块大小只支持 4096 字节; 超级块 `blocks_count` 为 32 位 (卷最大 16 TiB 理论寻址, 受块号限制).
- 只读挂载要求 `incompat` 仅含 `FILETYPE`; 不识别校验和、64-bit (ext4)、extent、日志等扩展.
- 不支持创建/跟随符号链接与硬链接 (`links_count` 只有目录语义与普通文件 1).
- `ext2_check` 使用静态位图缓冲, 默认最多检查 `EXT2_CHECK_MAX_BLOCKS = 1 MiB` 块 (4 GiB 卷);
  超过时返回 `EXT2_ERR_RANGE`, 可在编译时通过宏覆盖 (会增加静态内存占用).

## 源文件

| 文件              | 内容                                                                         |
|-------------------|------------------------------------------------------------------------------|
| `ext2.h`          | 公共类型、错误码与 API 声明                                                  |
| `ext2_internal.h` | 内部格式常量、偏移、小端读写辅助与内部接口                                   |
| `ext2_cache.c`    | 16 块写回式块缓存与设备 I/O 封装                                             |
| `ext2_super.c`    | 挂载/卸载、超级块与块组描述符、块与 inode 位图分配                           |
| `ext2_inode.c`    | inode 读写、直接/单/双/三级间接块映射、截断释放                              |
| `ext2_file.c`     | 文件句柄、流式读写、目录操作与路径解析                                       |
| `ext2_dir.c`      | 目录项解析、查找、增删、空目录判断与 `..` 更新                               |
| `ext2_format.c`   | ext2 revision 1 卷格式化                                                     |
| `ext2_resize.c`   | ext2 卷原地扩容 (保留数据与布局, 新增块组)                                   |
| `ext2_check.c`    | 一致性检查与修复                                                             |
| `ext2_test.c`     | 宿主单元测试 (多块组、大文件、稀疏、目录增长、4 GiB+ 文件、损坏修复、时间戳) |

## 构建与测试

```powershell
cmake --build build --target ext2_test
ctest --test-dir build -R ext2_test --output-on-failure
```

使用该驱动的宿主工具位于 `Examples/wdos/tools/`, 用法见 [wdos 宿主工具](../wdos/host-tools.md).
