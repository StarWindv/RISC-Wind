// RISC-Wind 基础宏库: 需要显式 @[include(path="...")]。
// 约定:
// - 宏参数由 $name 替换; 宏内局部标签写作 %%name, 每次展开自动生成唯一标签。
// - 带临时寄存器的宏只保证列出的输出/临时寄存器语义; 参数说明中明确 clobber 的寄存器会被改写。

#define @[rodata]
    @[data(init=true, permission="r")]
#endef

#define @[rwdata]
    @[data(init=true, permission="rw")]
#endef

#define @[reserve]
    @[data(init=false, permission="rw")]
#endef

// MUL: result = a * b (64-bit 低 64 位)
// clobber: a, b, result, tmp, count; 五个寄存器必须互不相同。
#define @[mul(a, b, result, tmp, count)]
    SSUB $result, $result $result
    SSUB $tmp, $tmp $tmp
    SADD 64, $tmp $count
    %%loop:
    LSFT 63, $b $tmp
    LRSFT 63, $tmp $tmp
    JZ $tmp %%skip
    SADD $result, $a $result
    %%skip:
    LSFT 1, $a $a
    LRSFT 1, $b $b
    SSUB $count, 1 $count
    JNZ $count %%loop
#endef

// UDIVMOD: 无符号除法; quotient = n / d, remainder = n % d
// clobber: n, quotient, remainder, tmp, count; d 保持不变;
// n、d、quotient、remainder、tmp、count 应为互不相同的寄存器; d != 0。
#define @[udivmod(n, d, quotient, remainder, tmp, count)]
    SSUB $quotient, $quotient $quotient
    SSUB $remainder, $remainder $remainder
    SSUB $tmp, $tmp $tmp
    SADD 64, $tmp $count
    %%loop:
    LRSFT 63, $n $tmp
    LSFT 1, $remainder $remainder
    SADD $remainder, $tmp $remainder
    LSFT 1, $n $n
    LSFT 1, $quotient $quotient
    LGR $d, $remainder $tmp
    JNZ $tmp %%skip
    SSUB $remainder, $d $remainder
    SADD $quotient, 1 $quotient
    %%skip:
    SSUB $count, 1 $count
    JNZ $count %%loop
#endef

// ARSHIFT: result = value 算术右移 amount 位 (64-bit; amount 0..63)
// clobber: result, temp1, temp2; amount 与 value 保持不变;
// amount、value、result、temp1、temp2 应为互不相同的寄存器。
#define @[arshift(amount, value, result, temp1, temp2)]
    LRSFT 63, $value $temp1
    SSUB 0, $temp1 $temp1
    LRSFT $amount, $value $result
    SSUB 64, $amount $temp2
    LSFT $temp2, $temp1 $temp1
    NANDT $result, $result $temp2
    NANDT $temp1, $temp1 $temp1
    NANDT $temp2, $temp1 $result
#endef
