# Shell 与命令

提示符为 `wdos:<当前路径>> `. 支持:

- **行内编辑**: Backspace/Delete 删除; Ctrl+C 取消当前行; Ctrl+D 在空行时退出; Ctrl+L 清屏并重绘当前行;
- **命令历史**: 上/下方向键 (ESC `[A` / `[B`), 最近 32 条; `history` 查看;
- **Tab 补全**: 命令名补全 (唯一匹配时补齐并加空格, 多匹配时补全公共前缀);
- **输出重定向**: `命令 参数... > 文件` 与 `>> 文件` (追加); 支持双引号包裹参数;
- **命令别名**: `dir`/`chdir`/`md`/`rd`/`del`/`rename`/`copy`/`type`/`edit`/`exec`/`check`/`clear`/`uname`/`halt`.

## 命令一览

| 命令                            | 说明                                               |
|---------------------------------|----------------------------------------------------|
| `help [command]`                | 列出命令或查看单个命令用法                         |
| `ls [path]`, `dir [path]`       | 列出目录内容或单个文件信息                         |
| `cd [path]`, `chdir [path]`     | 切换当前目录 (无参数回到 `/`)                      |
| `pwd`                           | 显示当前目录                                       |
| `mkdir [-p] <path>...`, `md`    | 创建目录 (`-p` 自动创建父目录)                     |
| `rmdir <path>...`, `rd`         | 删除空目录                                         |
| `rm [-r] <path>...`, `del`      | 删除文件; `-r` 递归删除目录                        |
| `mv <src> <dst>`, `rename`      | 重命名或移动文件/目录 (目标为目录时移入其中)       |
| `cp <src> <dst>`, `copy`        | 复制文件 (目标为目录时放入其中)                    |
| `cat <file>...`, `type`         | 输出文件内容                                       |
| `write [-a] <file>`, `edit`     | 交互式写文本文件, 单独一行 `.` 结束; `-a` 追加     |
| `echo [text]...`                | 输出文本, 常配合 `>`/`>>`                          |
| `run <image> [args...]`, `exec` | 从文件系统加载并运行 `RWINDIMG` 程序               |
| `format [-y] [label]`           | 将当前卷重新格式化为 ext2 (`-y` 跳过确认)          |
| `fsck [-r]`, `check`            | 检查文件系统一致性 (`-r` 原地修复)                 |
| `df`                            | 显示卷块/inode 与内存信息                          |
| `stat <path>`                   | 显示文件 inode、类型、权限、大小、链接数、占用字节与 atime/mtime/ctime |
| `history`                       | 显示命令历史                                       |
| `cls`, `clear`                  | 清屏                                               |
| `sync`                          | 写回文件系统缓存                                   |
| `ver`, `uname`                  | 显示版本                                           |
| `exit`, `halt`                  | 同步并停机 (`HALT`)                                |

每次命令执行后自动 `sync`; Shell 退出时卸载卷.

## 会话示例

`Examples/wdos/tests/session1.txt` 展示典型交互:

```text
ver
mkdir -p /work/sub
cd /work
echo hello wdos > note.txt
cat note.txt
ls
cp note.txt sub/copy.txt
mv note.txt renamed.txt
run /hello.img
run /status.img
run /fault.img
cd /
rmdir work
fsck
df
exit
```

命令输出可被 `>`/`>>` 重定向到文件; 注意程序 stdout 不能重定向到文件 (尚无此功能).
