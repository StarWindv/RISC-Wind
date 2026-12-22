#ifndef CPU_H
#define CPU_H


#include <stdint.h>
#include <stdbool.h>
#include <windows.h>

#include "./opcode.h"
#include "./register.h"
#include "./inst.h"
#include "./mmu.h"
#include "./system.h"
#include "../Devices/mmio.h"
#include "../Devices/terminal.h"
#include "../Devices/interrupt_controller.h"


struct CPU;
typedef struct CPU CPU_t;

typedef bool (*CPUDiskSubmitFunction)(
    void *context,
    enum DiskOp operation,
    uint64_t block_address,
    uint64_t block_count,
    uint64_t memory_address,
    uint64_t status_address
);

enum CPUFault {
    CPU_FAULT_NONE = 0,
    CPU_FAULT_INVALID_INSTRUCTION,
    CPU_FAULT_MEMORY_ACCESS,
    CPU_FAULT_MMIO,
    CPU_FAULT_DISK,
    CPU_FAULT_TRAP_VECTOR,
};

struct CPU {
    uint64_t reg_s[16];
    MMU_t    mmu;
    bool     is_halt;
    bool     is_fault;
    enum CPUFault fault;
    uint64_t fault_address;

    uint64_t csr_status;
    uint64_t csr_epc;
    uint64_t csr_cause;
    uint64_t csr_fault_addr;
    uint64_t csr_vector_base;
    uint64_t csr_scratch;

    void *disk_context;
    CPUDiskSubmitFunction disk_submit;

    MMIOBus_t *mmio;
    Terminal_t *terminal;
    InterruptController_t *interrupt_controller;
};


void cpu_init(CPU_t *cpu, uint64_t reset_vector);
bool cpu_init_with_memory(CPU_t *cpu, uint64_t memory_size, uint64_t reset_vector);
void cpu_destroy(CPU_t *cpu);
void reset_cpu(CPU_t *cpu, uint64_t reset_vector);
void step_cpu(CPU_t *cpu);
void run_cpu(CPU_t *cpu);
uint64_t run_cpu_limited(CPU_t *cpu, uint64_t max_steps);
void cpu_attach_disk(CPU_t *cpu, CPUDiskSubmitFunction submit, void *context);
void cpu_attach_mmio(CPU_t *cpu, MMIOBus_t *bus);
bool cpu_mmio_contains(const CPU_t *cpu, uint64_t address, uint64_t length);
void cpu_attach_terminal(CPU_t *cpu, Terminal_t *terminal);
void cpu_attach_interrupt_controller(CPU_t *cpu, InterruptController_t *controller);
bool cpu_memory_read(CPU_t *cpu, uint64_t address, void *destination, uint64_t length);
bool cpu_memory_write(CPU_t *cpu, uint64_t address, const void *source, uint64_t length);

#endif // !CPU_H
