// RISC-Wind guest interrupt wait helper.
// TRAP WAIT suspends the CPU until an enabled INTC pending line appears.
// With STATUS.IE clear the CPU resumes at the next instruction without a trap.

@[code]

@[export]
wind_wait_for_interrupt:
    TRAP WAIT
    JMP LR
