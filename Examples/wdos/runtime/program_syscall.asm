// wdos program-side syscall helper.
//
// C ABI: long wdos_syscall(number, arg0, arg1, arg2, arg3, arg4) ->
//   NR1 = syscall number, NR2..NR6 = arguments; result returned in NR1.
// The kernel trap handler restores LR and skips the TRAP SOFT instruction.

@[code]
@[export]
wdos_syscall:
    TRAP SOFT
    JMP LR
