# WindAssembly 汇编器使用说明

本文档介绍 WindAssembly 的源文件语法、段与数据定义、宏、伪指令、可重定位目标和链接流程. 
指令语义与机器编码的完整定义见 [`../arch-guide.md`](../arch-guide.md). 

## 1. 基本书写规则

WindAssembly 的一条指令写成：

```text
助记符 参数组... 接收者
```

- 参数组内部的操作数用逗号分隔, 参数组与接收者之间用空格分隔, 末尾不能有多余逗号. 
- 助记符和寄存器名不区分大小写；寄存器和操作数之间可用空格或制表符. 
- 行注释使用 `//`, 块注释使用 `/* ... */`. 
- 数字支持十进制、`0x` 十六进制和 `0b` 二进制. 
- 标签写为 `name:`, 可以单独占一行, 也可以与后续指令或数据写在同一行. 

示例：

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    SSUB TPR, TPR TPR          // TPR = 0
    SADD 0x1F000, TPR TPR      // 设置栈顶
    HALT
```

说明：

- 所有数据访存指令按 64-bit 小端序访问, 地址须 8 字节对齐. 
- 含地址表达式或立即数的操作数如果超出单条指令的立即数容量, 由汇编器自动展开为多条指令. 
- 汇编器在需要额外临时寄存器时会使用 `NRA`, 并在使用前后压栈/弹栈保存恢复. 
- 跳转标签由汇编器计算相对下一条指令地址的偏移, 支持向前和向后跳转. 

## 2. 段与布局伪指令

### `@[code]` 和 `@[code(...)]`

切换到代码段 (默认名称 `.text`, 权限 RX) ：

```asm
@[code]
_start:
    HALT
```

可选参数：

| 参数              | 说明                                                |
|-------------------|-----------------------------------------------------|
| `user=true/false` | 是否为 User 可访问段；默认 `false` (仅 Supervisor)  |
| `name=".text"`    | 自定义输入节名, 供链接器脚本匹配                    |

```asm
@[code(user=true, name=".text.app")]
app_entry:
    HALT
```

`user=true` 只是把该段标记为 MMU 中 User 可访问的区域, **不会改变 CPU 当前特权级**；
BootLoader 加载镜像后仍以 Supervisor 态跳转到入口, 进入 User 态需要内核通过 `ERET` 切换. 

### `@[data]` 和 `@[data(...)]`

切换到数据段：

```asm
@[data(init=true, permission="rw")]
value: @[byte(8)] 0

@[data(init=false, permission="rw")]
buffer: @[byte(1)] 0, 0, 0, 0
```

可选参数：

| 参数               | 说明                                                                                   |
|--------------------|----------------------------------------------------------------------------------------|
| `init=true/false`  | `true` 为已初始化段, 数据写入镜像；`false` 为 BSS 段, 只记录长度和地址, 运行时零初始化 |
| `permission="..."` | 权限字符串, 可由 `r` (读) 、`w` (写) 、`x` (执行) 、`u` (User 可访问) 组合             |
| `name=".data"`     | 自定义输入节名；默认已初始化段为 `.data`, BSS 段为 `.bss`                              |

`@[data]` 等价于 `init=true, permission="rw"`. BSS 段 (`init=false`) 的权限必须包含读写位 `rw`, 
可以附加 `u`, 不能只给只读或执行权限. 
`permission` 中的 `u` 同样是 MMU 的 USER 权限位, 不是 CPU 运行模式选择位. 

### `@[set_locate(target=地址)]`

把当前位置设置为指定物理地址, 类似 `.org`：

```asm
@[set_locate(target=0x8000)]
@[code]
_start:
    HALT
```

- `target` 不能小于当前位置, 否则汇编报错；设置位置时会结束当前段. 
- 单镜像模式下用于指定各段在物理内存中的起始地址. 
- 可重定位对象模式 (`windasm -c`) 禁止使用 `@[set_locate]`, 地址由 linker script 决定. 

### `@[export]`

导出紧随其下一条标签符号, 供链接器解析其他模块的引用或作为入口符号：

```asm
@[export]
_start:
    HALT
```

`@[export]` 必须紧贴在标签上一行, 中间不能有空行或注释, 否则会报汇编错误. 
未标记的标签只在当前模块内可见. 

### `@[include(path="...")]`

在当前位置插入另一个源文件, 路径相对于当前源文件解析：

```asm
@[include(path="../Lib/wind_macros.asm")]
```

## 3. 数据定义

数据定义必须写在 `@[code]`/`@[data]` 段内, 与标签配合使用. 

### `@[byte(len)]`

定义若干个 `len` 字节的小端整数, `len` 范围 1..8：

```asm
@[data(init=true, permission="rw")]
age:   @[byte(4)] 114514
bytes: @[byte(1)] 0xC4, 0xE3, 0xBA, 0xC3, 0
```

- 多个值用逗号分隔；也可以写符号标签 (可带 `+偏移` / `-偏移`) , 未解析的符号会生成重定位项. 
- 每个值必须能放进 `len` 字节, 溢出会报错. 
- 在 BSS 段中只保留对应长度的零空间, 不写入镜像数据. 

### `@[chars(zero_end=bool)]`

定义字节字符串, 支持转义 `\n`、`\r`、`\t`、`\0`、`\\`、`\xNN`：

```asm
@[data(init=true, permission="r")]
message: @[chars(zero_end=true)] "Hello, Wind!"
```

`zero_end=true` 时在末尾自动追加一个 `\0`. 

### `ADDR` 取地址伪指令

```asm
ADDR symbol rd
```

把符号 `symbol` 的 64-bit 地址装入寄存器 `rd`：

- 汇编器将其展开为 4 条指令: `SSUB rd, rd rd`、`SADD high32, rd rd`、`LSFT 32, rd rd`、`SADD low32, rd rd`.
- 单镜像模式下由汇编器按标签最终 64-bit 地址分别回填高/低 32 位立即数. 
- `windasm -c` 可重定位模式下生成两条 4 字节绝对地址重定位: `OBJECT_RELOC_ABS_HIGH` (地址 `>> 32`) 与 `OBJECT_RELOC_ABS_LOW` (地址低 32 位), 由 `windld` 解析. 
- 支持完整 64-bit 镜像地址空间; 数据字引用符号仍使用 `OBJECT_RELOC_ABS` (`@[byte(8)] symbol` 支持 64-bit). 

## 4. `LET` 地址表达式变量

`LET` 定义一个符号化的内存操作数变量, 语法为：

```text
LET condition_register, address_expression variable_name
```

- `condition_register` 是汇编器展开该变量时使用的临时寄存器；
- `address_expression` 可以是 `基址寄存器 + 偏移`、`基址寄存器 - 偏移`, 也可以是常数或标签表达式；
- 变量定义后可以作为访存指令的地址操作数, 也可以作为算术指令的源或接收者；汇编器会自动展开为相应的加载/存储序列. 

示例：

```asm
LET NR1, FPR-8  original
LET NR2, FPR-16 offset

STRAI 2, 6 original
STRAI 2, 8 offset
LSFT offset, original original
```

使用约束：

- 同一条指令中使用的多个 `LET` 变量必须分配不同的 `condition_register`. 
- 作为接收者的变量不能与源变量共用 `condition_register`. 
- `condition_register` 会被汇编器在展开时改写, 调用者不要依赖它在使用前后的值. 
- 不要用 `TPR` 作为需要加载/存储变量的 `condition_register`, 除非你明确接受它对栈指针的修改. 

## 5. 宏

### 无参数宏

```asm
#define @[rodata]
    @[data(init=true, permission="r")]
#endef
```

调用时写 `@[rodata]`. 

### 带参数宏

```asm
#define @[store_pair(a, b, base)]
    STR $a $base
    SADD 8, $base $base
    STR $b $base
#endef
```

规则：

- 定义形式为 `#define @[名称(参数1, 参数2, ...)] ... #endef`；
- 调用形式为 `@[名称(实参1, 实参2, ...)]`, 实参个数必须与定义一致；
- 宏体中的 `$参数名` 在展开时替换为实参文本；
- 宏体中的局部标签写作 `%%label`, 每次展开会替换为唯一标签, 避免多次展开时重名；
- 宏体内不能引用未声明的 `$参数`, 否则汇编报错. 

标准宏库 `Lib/wind_macros.asm` 提供常用宏：

| 宏                                                  | 作用                                 | 说明                                                                                  |
|-----------------------------------------------------|--------------------------------------|---------------------------------------------------------------------------------------|
| `@[rodata]` / `@[rwdata]` / `@[reserve]`            | 只读数据 / 读写数据 / BSS 段快捷声明 | 等价于对应 `@[data(...)]`                                                             |
| `@[mul(a, b, result, tmp, count)]`                  | `result = a * b` (64-bit)            | `a`、`b`、`result`、`tmp`、`count` 会被改写且必须互不相同                             |
| `@[udivmod(n, d, quotient, remainder, tmp, count)]` | 无符号除法, 输出商和余数             | `d` 保持不变；`n`、`quotient`、`remainder`、`tmp`、`count` 被改写且互不相同；`d != 0` |
| `@[arshift(amount, value, result, temp1, temp2)]`   | 64-bit 算术右移                      | `amount`、`value` 保持不变；`result`、`temp1`、`temp2` 被改写且互不相同               |

使用宏库前通过 `@[include(path="...")]` 引入：

```asm
@[include(path="../Lib/wind_macros.asm")]
```

终端输出使用的 `Lib/wind_io.asm` 也通过 `@[include(path="...")]` 引入, 提供
`wind_putc`、`wind_puts`、`wind_puthex64`、`wind_putdec` 四个函数, 
详见 [`../Lib/wind_io.md`](../Lib/wind_io.md). 

## 6. 汇编器命令与可重定位目标

### 单镜像模式

```powershell
build\windasm.exe input.asm -o output.img [-e entry_label]
```

- 输出 `RWINDIMG` 镜像容器, 包含头部、段表和已初始化段数据；
- `-e entry_label` 指定入口符号；省略时使用第一个可执行段的起始地址；
- 段权限、BSS 属性和 `USER` 属性记录在镜像段表中. 

### 可重定位对象模式

```powershell
build\windasm.exe -c input.asm -o input.rwo
```

输出 `RWINDOBJ` 可重定位目标文件, 包含节表、符号表和重定位表：

- `@[export]` 的标签进入导出符号表, 供其他模块或链接器入口使用；
- 默认节名为 `.text`、`.data`、`.bss`, 也可用 `name="..."` 自定义；
- 可重定位模式下禁止使用 `@[set_locate]`, 各节地址由 linker script 分配；
- 支持跨节/跨模块的绝对地址重定位 (`ADDR`、指针数据) 和相对跳转重定位. 

## 7. 链接器脚本与 `windld`

```powershell
build\windld.exe -T layout.ld -o output.img [-e entry] a.rwo b.rwo ...
```

linker script 的基本语法：

```ld
ENTRY(_start)
SECTIONS {
  .text 0x1000 : { *(.text) }
  .data 0x8000 : { *(.data) }
  .bss  0xA000 : { *(.bss) }
}
```

- 默认输入节名是 `.text`、`.data`、`.bss`；若需要独立的只读数据节, 可在源码中写
  `@[data(init=true, permission="r", name=".rodata")]`, 再在脚本里用 `*(.rodata)` 匹配. 
- `ENTRY(symbol)` 指定入口符号；命令行 `-e entry` 可覆盖它, 入口符号必须被导出. 
- 每个输出段写为 `输出段名 起始地址 : { 输入节模式... }`, 地址必须是数字. 
- 输入节模式可写 `*(模式)`、`(模式)` 或直接写模式；模式支持 `*` 通配符, 例如 `*(.text.*)`. 
- 每个输入节必须被某个输出段匹配, 否则链接报错；输出段之间不能重叠. 
- 链接器解析符号引用与重定位, 输出一个可直接由 BootLoader 或运行器装载的 `RWINDIMG`. 

完整的镜像头、段表字段与权限位定义见 [`../arch-guide.md`](../arch-guide.md) 2.6 节. 
