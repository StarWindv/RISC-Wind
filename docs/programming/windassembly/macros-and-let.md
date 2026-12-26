# `LET` 与宏

段与数据定义见 [语法与段](syntax-and-sections.md); 目标与链接见 [目标与链接](objects-and-linking.md).

## `LET` 地址表达式变量

`LET` 定义一个符号化的内存操作数变量:

```text
LET condition_register, address_expression variable_name
```

- `condition_register` 是汇编器展开变量时使用的临时寄存器.
- `address_expression` 可以是 `基址寄存器 + 偏移`、`基址寄存器 - 偏移`, 也可为常数或标签表达式.
- 变量可作为访存指令的地址操作数, 也可作为算术指令的源或接收者; 汇编器自动展开为加载/存储序列.

```asm
LET NR1, FPR-8  original
LET NR2, FPR-16 offset

STRAI 2, 6 original
STRAI 2, 8 offset
LSFT offset, original original
```

使用约束:

- 同一条指令中使用的多个 `LET` 变量必须分配不同的 `condition_register`.
- 作为接收者的变量不能与源变量共用 `condition_register`.
- `condition_register` 会被汇编器在展开时改写, 不要依赖其使用前后的值.
- 不要把 `TPR` 作为需要加载/存储变量的 `condition_register`, 除非接受它对栈指针的修改.

## 宏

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

规则:

- 定义形式: `#define @[名称(参数1, 参数2, ...)] ... #endef`.
- 调用形式: `@[名称(实参1, 实参2, ...)]`, 实参个数必须与定义一致.
- 宏体中的 `$参数名` 在展开时替换为实参文本.
- 宏体中的局部标签写作 `%%label`, 每次展开替换为唯一标签, 避免重名.
- 宏体内不能引用未声明的 `$参数`, 否则汇编报错.

## 标准宏库 `Lib/wind_macros.asm`

| 宏                                                  | 作用                                 | 说明                                                                                  |
|-----------------------------------------------------|--------------------------------------|---------------------------------------------------------------------------------------|
| `@[rodata]` / `@[rwdata]` / `@[reserve]`            | 只读数据 / 读写数据 / BSS 段快捷声明 | 等价于对应 `@[data(...)]`                                                             |
| `@[mul(a, b, result, tmp, count)]`                  | `result = a * b` (64-bit)            | `a`、`b`、`result`、`tmp`、`count` 会被改写且必须互不相同                             |
| `@[udivmod(n, d, quotient, remainder, tmp, count)]` | 无符号除法, 输出商和余数             | `d` 保持不变; `n`、`quotient`、`remainder`、`tmp`、`count` 被改写且互不相同; `d != 0` |
| `@[arshift(amount, value, result, temp1, temp2)]`   | 64-bit 算术右移                      | `amount`、`value` 保持不变; `result`、`temp1`、`temp2` 被改写且互不相同               |

```asm
@[include(path="../Lib/wind_macros.asm")]
```

终端输出库 `Lib/wind_io.asm` 也通过 `@[include(path="...")]` 引入, 提供 `wind_putc`、`wind_puts`、
`wind_puthex64`、`wind_putdec`, 用法见 [wind_io 库](../wind-io.md).
