# WindAssembly 汇编器

WindAssembly 是 Wind 的汇编语言, 由 `windasm` 汇编为 `RWINDIMG` 镜像或 `RWINDOBJ` 可重定位目标.
指令语义与机器编码见 [ISA](../../architecture/isa.md).

| 文档                                 | 内容                                                                                          |
|--------------------------------------|-----------------------------------------------------------------------------------------------|
| [语法与段](syntax-and-sections.md)   | 基本书写规则、`@[code]`/`@[data]`/`@[set_locate]`/`@[export]`/`@[include]`、数据定义与 `ADDR` |
| [LET 与宏](macros-and-let.md)        | `LET` 地址表达式、无参/带参宏、`%%local` 标签与标准宏库                                       |
| [目标与链接](objects-and-linking.md) | 单镜像/可重定位模式、`RWINDOBJ`、linker script 与 `windld`                                    |

## 快速示例

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB TPR, TPR TPR          // TPR = 0
    SADD 0x1F000, TPR TPR      // 设置栈顶
    HALT
```

```powershell
build/windasm.exe input.asm -o output.img -e _start
```
