#ifndef CPU_SYSTEM_H
#define CPU_SYSTEM_H

#include "./cpu.h"
#include "./system.h"

static inline bool cpu_is_user_mode(const CPU_t *cpu) {
    return (cpu->csr_status & CPU_STATUS_MODE) == 0;
}

void cpu_raise_exception(CPU_t *cpu, uint64_t vector, uint64_t fault_address);
void cpu_raise_exception_at(CPU_t *cpu, uint64_t vector, uint64_t fault_address, uint64_t epc);
bool cpu_deliver_pending_interrupt(CPU_t *cpu);
bool cpu_csr_read(CPU_t *cpu, uint64_t csr, uint64_t *value);
bool cpu_csr_write(CPU_t *cpu, uint64_t csr, uint64_t value);
bool cpu_csr_exchange(CPU_t *cpu, uint64_t csr, uint64_t *register_value);
bool cpu_exception_return(CPU_t *cpu);

#endif
