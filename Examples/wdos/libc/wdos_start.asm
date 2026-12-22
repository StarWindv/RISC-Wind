// wdos startup stub for programs built with the Wind C ABI + picolibc.
//
// The wdos loader jumps here with NR1 = argc, NR2 = argv and TPR set to the
// program stack top. We forward argc/argv to the C entry point, which clears
// .bss, runs initializers, calls main() and exits through the wdos syscall.

@[code]
@[export]
_start:
    SADD 8, NIP LR
    JMP wdos_program_start

// long wdos_syscall(number, arg0, arg1, arg2, arg3, arg4)
// The Wind C ABI already passes the first six arguments in NR1..NR6, which is
// exactly the wdos syscall convention; the trap handler preserves LR, so the
// call is a single TRAP SOFT followed by return.
@[export]
wdos_syscall:
    TRAP SOFT
    JMP LR
