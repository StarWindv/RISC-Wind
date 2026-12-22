// wdos program startup stub.
//
// The kernel loads the image, sets TPR to a fresh program stack and jumps to
// _start. This stub calls the C function entry(void); when it returns the
// result is left in NR1 and TRAP SOFT hands control back to the shell.

@[code]
@[export]
_start:
    SADD 8, NIP LR
    JMP entry
    COPY NR1 NR2
    SSUB NR1, NR1 NR1
    TRAP SOFT
