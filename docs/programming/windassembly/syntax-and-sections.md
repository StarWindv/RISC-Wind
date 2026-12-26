# 语法与段

指令语义与编码见 [ISA](../../architecture/isa.md); `LET`、宏与链接见 [LET 与宏](macros-and-let.md) 与
[目标与链接](objects-and-linking.md).

## 基本书写规则

一条指令写成:

```text
助记符 参数组... 接收者
```

- 参数组内部的操作数用逗号分隔, 参数组与接收者之间用空格分隔, 末尾不能有多余逗号.
- 助记符和寄存器名不区分大小写; 寄存器和操作数之间可用空格或制表符.
- 行注释使用 `//`, 块注释使用 `/* ... */`.
- 数字支持十进制、`0x` 十六进制和 `0b` 二进制.
- 标签写为 `name:`, 可单独占一行, 也可与后续指令或数据写在同一行.

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB TPR, TPR TPR          // TPR = 0
    SADD 0x1F000, TPR TPR      // 设置栈顶
    HALT
```

说明:

- 所有数据访存按 64-bit 小端序访问, 地址须 8 字节对齐.
- 含地址表达式或立即数的操作数超出单条指令立即数容量时, 由汇编器自动展开为多条指令.
- 汇编器在需要额外临时寄存器时使用 `NRA`, 并在使用前后压栈/弹栈保存恢复.
- 跳转标签偏移由汇编器按相对下一条指令地址计算, 支持向前和向后跳转.

## 段与布局伪指令

### `@[code]` / `@[code(...)]`

切换到代码段 (默认名称 `.text`, 权限 RX):

```asm
@[code]
_start:
    HALT

@[code(user=true, name=".text.app")]
app_entry:
    HALT
```

| 参数              | 说明                                               |
|-------------------|----------------------------------------------------|
| `user=true/false` | 是否为 User 可访问段; 默认 `false` (仅 Supervisor) |
| `name=".text"`    | 自定义输入节名, 供链接器脚本匹配                   |

`user=true` 只设置段在 MMU 中的 USER 权限, 不改变 CPU 当前特权级; BootLoader 加载后仍以 Supervisor 态跳转到入口.

### `@[data]` / `@[data(...)]`

```asm
@[data(init=true, permission="rw")]
value: @[byte(8)] 0

@[data(init=false, permission="rw")]
buffer: @[byte(1)] 0, 0, 0, 0
```

| 参数               | 说明                                                                                 |
|--------------------|--------------------------------------------------------------------------------------|
| `init=true/false`  | `true` 为已初始化段 (写入镜像); `false` 为 BSS 段 (只记录长度和地址, 运行时零初始化) |
| `permission="..."` | 权限字符串, 由 `r` (读)、`w` (写)、`x` (执行)、`u` (User 可访问) 组合                |
| `name=".data"`     | 自定义输入节名; 默认已初始化段为 `.data`, BSS 段为 `.bss`                            |

`@[data]` 等价于 `init=true, permission="rw"`. BSS 段权限必须包含读写位 `rw`, 可附加 `u`, 不能只给只读或执行权限.
`permission` 中的 `u` 映射为 MMU USER 权限位, 不改变 CPU 运行模式.

### `@[set_locate(target=地址)]`

把当前位置设置为指定物理地址, 类似 `.org`:

- `target` 不能小于当前位置, 否则汇编报错; 设置位置时会结束当前段.
- 单镜像模式下用于指定各段在物理内存中的起始地址.
- 可重定位对象模式 (`windasm -c`) 禁止使用 `@[set_locate]`, 地址由 linker script 决定.

### `@[export]`

导出紧随其下一条标签符号, 供链接器解析其他模块引用或作为入口符号:

```asm
@[export]
_start:
    HALT
```

`@[export]` 必须紧贴标签上一行, 中间不能有空行或注释. 未标记的标签只在当前模块内可见.

### `@[include(path="...")]`

在当前位置插入另一个源文件, 路径相对于当前源文件解析:

```asm
@[include(path="../Lib/wind_macros.asm")]
```

## 数据定义

数据定义必须写在 `@[code]`/`@[data]` 段内, 与标签配合使用.

### `@[byte(len)]`

定义若干个 `len` 字节的小端整数, `len` 范围 1..8:

```asm
@[data(init=true, permission="rw")]
age:   @[byte(4)] 114514
bytes: @[byte(1)] 0xC4, 0xE3, 0xBA, 0xC3, 0
```

- 多个值用逗号分隔; 也可写符号标签 (可带 `+偏移`/`-偏移`), 未解析符号生成重定位项.
- 每个值必须能放进 `len` 字节, 溢出报错.
- BSS 段只保留对应长度零空间, 不写入镜像数据.

### `@[chars(zero_end=bool)]`

定义字节字符串, 支持转义 `\n`、`\r`、`\t`、`\0`、`\\`、`\xNN`:

```asm
@[data(init=true, permission="r")]
message: @[chars(zero_end=true)] "Hello, Wind!"
```

`zero_end=true` 时末尾自动追加 `\0`.

### `ADDR` 取地址伪指令

```asm
ADDR symbol rd
```

把符号 `symbol` 的 64-bit 地址装入寄存器 `rd`:

- 展开为 4 条指令: `SSUB rd, rd rd`、`SADD high32, rd rd`、`LSFT 32, rd rd`、`SADD low32, rd rd`.
- 单镜像模式下由汇编器按最终 64-bit 地址回填高/低 32 位立即数.
- 可重定位模式生成 `OBJECT_RELOC_ABS_HIGH` 与 `OBJECT_RELOC_ABS_LOW` 重定位, 由 `windld` 解析.
- 数据字引用符号使用 `OBJECT_RELOC_ABS` (`@[byte(8)] symbol` 支持 64-bit).
