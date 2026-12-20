// Recursive fib(30); result stored at 0x9000, then HALT (temporary shutdown).
@[set_locate(target=0x8000)]
@[code]
entry:
    SADD 30, MR NR1
    SADD NIP, 8 LR
    JMP fib
after_fib:
    SADD 0x9000, MR NR5
    STR NR1 NR5
    HALT

fib:
    JZ NR1 fib_base
    SSUB NR1, 1 NR2
    JZ NR2 fib_base

    SSUB TPR, 8 TPR
    STR LR TPR

    SSUB NR1, 1 NR1
    SSUB TPR, 8 TPR
    STR NR1 TPR

    SADD NIP, 8 LR
    JMP fib

    SSUB TPR, 8 TPR
    STR NR1 TPR

    COPY TPR NR2
    SADD NR2, 8 NR2
    LOAD NR2 NR1
    SSUB NR1, 1 NR1

    SADD NIP, 8 LR
    JMP fib

    COPY TPR NR2
    LOAD NR2 NR2
    SADD NR1, NR2 NR1

    COPY TPR NR2
    SADD NR2, 16 NR2
    LOAD NR2 LR
    SADD TPR, 24 TPR
    JMP LR

fib_base:
    JMP LR

@[set_locate(target=0x9000)]
@[data(init=true, permission="rw")]
result: @[byte(8)] 0
