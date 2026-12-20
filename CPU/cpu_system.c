#include "./cpu_system.h"

#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>

#include "../Devices/terminal.h"

static void cpu_fatal_report(
    CPU_t *cpu,
    enum CPUFault fault,
    uint64_t address,
    const char *format,
    ...
) {
    cpu->is_fault = true;
    cpu->is_halt = true;
    cpu->fault = fault;
    cpu->fault_address = address;
    if (cpu->terminal == NULL) {
        return;
    }
    char buffer[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (length > 0) {
        size_t output_length = (size_t)length < sizeof(buffer) ? (size_t)length : sizeof(buffer) - 1;
        terminal_write_bytes(cpu->terminal, (const uint8_t *)buffer, output_length);
    }
}

static bool cpu_vector_read(CPU_t *cpu, uint64_t address, uint64_t *handler) {
    if (cpu->mmu.buffer == NULL) {
        return false;
    }
    if (address >= MMIO_BASE && address < MMIO_REGION_END) {
        return false;
    }
    if (address > cpu->mmu.size || 8ULL > cpu->mmu.size - address) {
        return false;
    }
    if (!mmu_check_access(&cpu->mmu, address, 8ULL, MMU_PERM_READ)) {
        return false;
    }
    *handler = read_64(&cpu->mmu, address);
    return true;
}

static bool cpu_handler_is_executable(CPU_t *cpu, uint64_t handler) {
    if (cpu->mmu.buffer == NULL) {
        return false;
    }
    if (handler >= MMIO_BASE && handler < MMIO_REGION_END) {
        return false;
    }
    if (handler > cpu->mmu.size || 8ULL > cpu->mmu.size - handler) {
        return false;
    }
    return mmu_check_access(&cpu->mmu, handler, 8ULL, MMU_PERM_EXECUTE);
}

static void cpu_enter_trap(
    CPU_t *cpu,
    uint64_t vector,
    bool is_interrupt,
    uint64_t epc,
    uint64_t fault_address
) {
    cpu->csr_epc = epc;
    cpu->csr_cause = (is_interrupt ? CPU_CAUSE_INTERRUPT : 0ULL)
        | (vector & CPU_CAUSE_VECTOR_MASK);
    cpu->csr_fault_addr = fault_address;

    uint64_t new_status = CPU_STATUS_MODE;
    if ((cpu->csr_status & CPU_STATUS_IE) != 0) {
        new_status |= CPU_STATUS_PIE;
    }
    if ((cpu->csr_status & CPU_STATUS_MODE) != 0) {
        new_status |= CPU_STATUS_PMODE;
    }
    cpu->csr_status = new_status;

    if (vector > (UINT64_MAX - cpu->csr_vector_base) / 8ULL) {
        cpu_fatal_report(
            cpu,
            CPU_FAULT_TRAP_VECTOR,
            cpu->csr_vector_base,
            "[CPU] double fault: vector %" PRIu64 " address overflow\n",
            vector
        );
        return;
    }
    uint64_t entry_address = cpu->csr_vector_base + vector * 8ULL;
    uint64_t handler = 0;
    if (!cpu_vector_read(cpu, entry_address, &handler) || handler == 0) {
        cpu_fatal_report(
            cpu,
            CPU_FAULT_TRAP_VECTOR,
            entry_address,
            "[CPU] double fault: cannot read vector %" PRIu64 " at %#" PRIx64 "\n",
            vector,
            entry_address
        );
        return;
    }
    if (!cpu_handler_is_executable(cpu, handler)) {
        cpu_fatal_report(
            cpu,
            CPU_FAULT_TRAP_VECTOR,
            handler,
            "[CPU] double fault: handler for vector %" PRIu64 " at %#" PRIx64 " is not executable\n",
            vector,
            handler
        );
        return;
    }
    cpu->reg_s[NIP] = handler;
}

void cpu_raise_exception_at(CPU_t *cpu, uint64_t vector, uint64_t fault_address, uint64_t epc) {
    cpu_enter_trap(cpu, vector, false, epc, fault_address);
}

void cpu_raise_exception(CPU_t *cpu, uint64_t vector, uint64_t fault_address) {
    cpu_raise_exception_at(cpu, vector, fault_address, cpu->reg_s[NIP] - 8ULL);
}

bool cpu_deliver_pending_interrupt(CPU_t *cpu) {
    if ((cpu->csr_status & CPU_STATUS_IE) == 0 || cpu->interrupt_controller == NULL) {
        return false;
    }
    uint32_t line = 0;
    if (!intc_get_pending_line(cpu->interrupt_controller, &line)) {
        return false;
    }
    uint64_t epc = cpu->reg_s[NIP];
    cpu_enter_trap(cpu, CPU_VECTOR_INTERRUPT_BASE + line, true, epc, 0);
    return true;
}

static bool cpu_csr_index_valid(uint64_t csr) {
    return csr < (uint64_t)CPU_CSR_COUNT;
}

bool cpu_csr_read(CPU_t *cpu, uint64_t csr, uint64_t *value) {
    if (!cpu_csr_index_valid(csr) || value == NULL) {
        return false;
    }
    switch (csr) {
        case CPU_CSR_STATUS:
            *value = cpu->csr_status;
            return true;
        case CPU_CSR_EPC:
            *value = cpu->csr_epc;
            return true;
        case CPU_CSR_CAUSE:
            *value = cpu->csr_cause;
            return true;
        case CPU_CSR_FAULT_ADDR:
            *value = cpu->csr_fault_addr;
            return true;
        case CPU_CSR_VECTOR_BASE:
            *value = cpu->csr_vector_base;
            return true;
        case CPU_CSR_SCRATCH:
            *value = cpu->csr_scratch;
            return true;
        default:
            return false;
    }
}

bool cpu_csr_write(CPU_t *cpu, uint64_t csr, uint64_t value) {
    if (!cpu_csr_index_valid(csr)) {
        return false;
    }
    switch (csr) {
        case CPU_CSR_STATUS: {
            uint64_t status = cpu->csr_status & ~CPU_STATUS_WRITABLE_MASK;
            status |= value & CPU_STATUS_WRITABLE_MASK;
            cpu->csr_status = status;
            return true;
        }
        case CPU_CSR_EPC:
            cpu->csr_epc = value;
            return true;
        case CPU_CSR_CAUSE:
            cpu->csr_cause = value;
            return true;
        case CPU_CSR_FAULT_ADDR:
            cpu->csr_fault_addr = value;
            return true;
        case CPU_CSR_VECTOR_BASE:
            cpu->csr_vector_base = value;
            return true;
        case CPU_CSR_SCRATCH:
            cpu->csr_scratch = value;
            return true;
        default:
            return false;
    }
}

bool cpu_csr_exchange(CPU_t *cpu, uint64_t csr, uint64_t *register_value) {
    if (!cpu_csr_index_valid(csr) || register_value == NULL) {
        return false;
    }
    uint64_t old_value = 0;
    if (!cpu_csr_read(cpu, csr, &old_value)) {
        return false;
    }
    if (!cpu_csr_write(cpu, csr, *register_value)) {
        return false;
    }
    *register_value = old_value;
    return true;
}

bool cpu_exception_return(CPU_t *cpu) {
    if (cpu_is_user_mode(cpu)) {
        return false;
    }
    uint64_t status = cpu->csr_status;
    uint64_t new_status = status & ~(CPU_STATUS_IE | CPU_STATUS_MODE);
    if ((status & CPU_STATUS_PIE) != 0) {
        new_status |= CPU_STATUS_IE;
    }
    if ((status & CPU_STATUS_PMODE) != 0) {
        new_status |= CPU_STATUS_MODE;
    }
    cpu->csr_status = new_status;
    cpu->reg_s[NIP] = cpu->csr_epc;
    return true;
}
