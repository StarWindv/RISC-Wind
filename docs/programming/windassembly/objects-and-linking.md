# 目标与链接

## 单镜像模式

```powershell
build\windasm.exe input.asm -o output.img [-e entry_label]
```

- 输出 `RWINDIMG` 镜像容器, 包含头部、段表和已初始化段数据.
- `-e entry_label` 指定入口符号; 省略时使用第一个可执行段的起始地址.
- 段权限、BSS 属性和 `USER` 属性记录在镜像段表中; 格式见 [启动与镜像](../../architecture/boot-and-images.md).

## 可重定位对象模式

```powershell
build\windasm.exe -c input.asm -o input.rwo
```

输出 `RWINDOBJ` 可重定位目标文件, 包含节表、符号表和重定位表:

- `@[export]` 的标签进入导出符号表, 供其他模块或链接器入口使用.
- 默认节名为 `.text`、`.data`、`.bss`, 也可用 `name="..."` 自定义.
- 可重定位模式下禁止使用 `@[set_locate]`, 各节地址由 linker script 分配.
- 支持跨节/跨模块的绝对地址重定位 (`ADDR`、指针数据) 和相对跳转重定位.

## 链接器 `windld` 与 linker script

```powershell
build\windld.exe -T layout.ld -o output.img [-e entry] a.rwo b.rwo ...
```

```ld
ENTRY(_start)
SECTIONS {
  .text 0x1000 : { *(.text) }
  .data 0x8000 : { *(.data) }
  .bss  0xA000 : { *(.bss) }
}
```

- 默认输入节名是 `.text`、`.data`、`.bss`; 需要只读数据节时可写
  `@[data(init=true, permission="r", name=".rodata")]`, 在脚本中用 `*(.rodata)` 匹配.
- `ENTRY(symbol)` 指定入口符号; 命令行 `-e entry` 可覆盖它, 入口符号必须被导出.
- 每个输出段写为 `输出段名 起始地址 : { 输入节模式... }`, 地址必须是数字.
- 输入节模式可写 `*(模式)`、`(模式)` 或直接写模式; 模式支持 `*` 通配符, 例如 `*(.text.*)`.
- 每个输入节必须被某个输出段匹配, 否则链接报错; 输出段之间不能重叠.
- 链接器解析符号引用与重定位, 输出可直接由 BootLoader 或运行器装载的 `RWINDIMG`.

## 与 C 代码混用

`windllc-llvm` 输出可重定位风格的 WindAssembly, 没有 `@[set_locate]`; 经 `windasm -c` 与 `windld` 链接.
入口符号需 `@[export]`; 手工汇编函数与 C 互操作需遵守 [C ABI](../../toolchain/c-abi.md).
