// Minimal M2-Planet program startup for wdos programs that do not use M2libc.
//
// The loader enters with NR1 = argc, NR2 = argv and TPR at the program stack.
// M2 functions receive arguments on the caller's stack frame with FPR as the
// base pointer and return their value in NR1 through LR.

@[code]
@[export]
_start:
    COPY TPR FPR
    SSUB TPR, 8 TPR
    STR NR1 TPR
    SSUB TPR, 8 TPR
    STR NR2 TPR
    SADD 8, NIP LR
    JMP FUNCTION_main
    COPY NR1 NR2
    SSUB NR1, NR1 NR1
    TRAP SOFT
