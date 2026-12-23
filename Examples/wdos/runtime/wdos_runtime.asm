// wdos kernel runtime helpers.
//
// Provides the trap vector entry used by wdos program syscalls and exits,
// the program invocation helper, and a few privileged instruction wrappers.
// C globals referenced here are defined in wdos_main.c / wdos_syscall.c.

@[code]

// NR1 = trap vector table address.
@[export]
wdos_set_vector_base:
    CSR SET, VECTOR_BASE NR1
    JMP LR

// Wait for an enabled INTC pending interrupt without entering a trap handler.
@[export]
wdos_trap_wait:
    TRAP WAIT
    JMP LR

// Stop the CPU permanently (HALT instruction).
@[export]
wdos_halt:
    HALT
    JMP LR

// C ABI: wdos_invoke_program(entry=NR1, stack_top=NR2, argc=NR3, argv=NR4).
// Saves the shell context, switches to the program stack with argc/argv in
// NR1/NR2 and jumps to the entry. Programs return through wdos_trap_entry.
@[export]
wdos_invoke_program:
    SSUB TPR, 8 TPR
    STR NR4 TPR          // argv
    SSUB TPR, 8 TPR
    STR NR3 TPR          // argc
    SSUB TPR, 8 TPR
    STR NR2 TPR          // stack top
    SSUB TPR, 8 TPR
    STR NR1 TPR          // entry

    ADDR wdos_shell_context NR5
    STR NR8 NR5
    SADD 8, NR5 NR5
    STR NR9 NR5
    SADD 8, NR5 NR5
    STR NRA NR5
    SADD 8, NR5 NR5
    STR BPR NR5

    ADDR wdos_shell_lr NR5
    STR LR NR5

    SADD 32, TPR NR5
    ADDR wdos_shell_tpr NR6
    STR NR5 NR6

    SSUB NR5, NR5 NR5
    ADDR wdos_trap_cause NR6
    STR NR5 NR6
    ADDR wdos_trap_epc NR6
    STR NR5 NR6
    ADDR wdos_trap_fault NR6
    STR NR5 NR6
    ADDR wdos_program_result NR6
    STR NR5 NR6
    SADD 1, NR5 NR5
    ADDR wdos_program_active NR6
    STR NR5 NR6

    COPY TPR NR5
    LOAD NR5 NR7         // entry
    SADD 8, NR5 NR5
    LOAD NR5 NR6         // stack top
    SADD 8, NR5 NR5
    LOAD NR5 NR1         // argc
    SADD 8, NR5 NR5
    LOAD NR5 NR2         // argv

    SADD 32, TPR TPR
    CSR SET, SCRATCH TPR
    COPY NR6 TPR
    JMP NR7

// Trap handler installed for every vector.
//
// Frame on the kernel stack (final TPR points at slot 0):
//   +0  NR1 (syscall number / return value)
//   +8  NR2 (arg0)       +16 NR3 (arg1)      +24 NR4 (arg2)
//   +32 NR5 (arg3)       +40 NR6 (arg4)      +48 NR7
//   +56 FPR              +64 MR              +72 LR
//   total 80 bytes.
//
// The full register set that programs may rely on (including FPR, used as
// the frame pointer by M2-Planet code) is preserved across syscalls; only
// NR1 carries the result back.
@[export]
wdos_trap_entry:
    CSR XCHG, SCRATCH TPR

    SSUB TPR, 8 TPR
    STR LR TPR
    SSUB TPR, 8 TPR
    STR MR TPR
    SSUB TPR, 8 TPR
    STR FPR TPR
    SSUB TPR, 8 TPR
    STR NR7 TPR
    SSUB TPR, 8 TPR
    STR NR6 TPR
    SSUB TPR, 8 TPR
    STR NR5 TPR
    SSUB TPR, 8 TPR
    STR NR4 TPR
    SSUB TPR, 8 TPR
    STR NR3 TPR
    SSUB TPR, 8 TPR
    STR NR2 TPR
    SSUB TPR, 8 TPR
    STR NR1 TPR

    CSR GET, CAUSE NR7
    SSUB 5, NR7 NR7
    JZ NR7 wdos_trap_soft_path
    JMP wdos_trap_fault_path

wdos_trap_soft_path:
    // Load syscall number (NR1) and arguments (NR2..NR6) from the frame.
    COPY TPR NR7
    LOAD NR7 NR1
    SADD 8, NR7 NR7
    LOAD NR7 NR2
    SADD 8, NR7 NR7
    LOAD NR7 NR3
    SADD 8, NR7 NR7
    LOAD NR7 NR4
    SADD 8, NR7 NR7
    LOAD NR7 NR5
    SADD 8, NR7 NR7
    LOAD NR7 NR6
    JZ NR1 wdos_trap_exit_path

    SADD 8, NIP LR
    JMP wdos_syscall_dispatch

    // Return to the instruction after TRAP SOFT, restoring all registers
    // except NR1 (the syscall result).
    CSR GET, EPC MR
    SADD 8, MR MR
    CSR SET, EPC MR

    SADD 8, TPR TPR
    LOAD TPR NR2
    SADD 8, TPR TPR
    LOAD TPR NR3
    SADD 8, TPR TPR
    LOAD TPR NR4
    SADD 8, TPR TPR
    LOAD TPR NR5
    SADD 8, TPR TPR
    LOAD TPR NR6
    SADD 8, TPR TPR
    LOAD TPR NR7
    SADD 8, TPR TPR
    LOAD TPR FPR
    SADD 8, TPR TPR
    LOAD TPR MR
    SADD 8, TPR TPR
    LOAD TPR LR
    SADD 8, TPR TPR

    CSR XCHG, SCRATCH TPR
    ERET

wdos_trap_exit_path:
    ADDR wdos_program_result NR7
    STR NR2 NR7
    SSUB NR7, NR7 NR7
    SADD 5, NR7 NR7
    ADDR wdos_trap_cause NR6
    STR NR7 NR6
    JMP wdos_trap_shell_return

wdos_trap_fault_path:
    CSR GET, CAUSE NR4
    ADDR wdos_trap_cause NR5
    STR NR4 NR5
    CSR GET, EPC NR4
    ADDR wdos_trap_epc NR5
    STR NR4 NR5
    CSR GET, FAULT_ADDR NR4
    ADDR wdos_trap_fault NR5
    STR NR4 NR5
    COPY TPR NR5
    LOAD NR5 NR4
    ADDR wdos_program_result NR6
    STR NR4 NR6
    JMP wdos_trap_shell_return

wdos_trap_shell_return:
    SSUB NR7, NR7 NR7
    ADDR wdos_program_active NR6
    STR NR7 NR6

    ADDR wdos_shell_context NR7
    LOAD NR7 NR8
    SADD 8, NR7 NR7
    LOAD NR7 NR9
    SADD 8, NR7 NR7
    LOAD NR7 NRA
    SADD 8, NR7 NR7
    LOAD NR7 BPR

    ADDR wdos_shell_lr NR7
    LOAD NR7 LR
    ADDR wdos_shell_tpr NR7
    LOAD NR7 TPR
    JMP LR
