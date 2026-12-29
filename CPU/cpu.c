// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./cpu.h"
#include "./cpu_system.h"

#include <stdlib.h>
#include <string.h>

bool cpu_init_with_memory(CPU_t *cpu, uint64_t memory_size, uint64_t reset_vector) {
    if (cpu == NULL) {
        return false;
    }
    memset(cpu, 0, sizeof(CPU_t));
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
    for (size_t index = 0; index < CPU_DECODED_CACHE_SLOTS; index++) {
        cpu->decoded_cache[index].page_number = CPU_PAGE_KEY_INVALID;
    }
    if (!mmu_init(&cpu->mmu, memory_size)) {
        return false;
    }
    cpu->disk_context = NULL;
    cpu->disk_submit = NULL;
    cpu->mmio = NULL;
    cpu->mmio_base = MMIO_BASE;
    cpu->mmio_size = MMIO_REGION_SIZE;
    cpu->terminal = NULL;
    reset_cpu(cpu, reset_vector);
    return true;
}

void cpu_init(CPU_t *cpu, uint64_t reset_vector) {
    if (!cpu_init_with_memory(cpu, DEFAULT_MEMORY_SIZE, reset_vector)) {
        abort();
    }
}

void cpu_destroy(CPU_t *cpu) {
    if (cpu == NULL) {
        return;
    }
    if (cpu->jit_ops != NULL && cpu->jit_ops->detach != NULL) {
        cpu->jit_ops->detach(cpu);
    }
    mmu_destroy(&cpu->mmu);
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->exec_page_host = NULL;
    cpu->exec_page_version = 0;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_host = NULL;
    cpu->data_page_version = 0;
    cpu->data_page_allow = 0;
    memset(cpu->page_cache, 0, sizeof(cpu->page_cache));
    memset(cpu->perm_cache, 0, sizeof(cpu->perm_cache));
    for (size_t index = 0; index < CPU_DECODED_CACHE_SLOTS; index++) {
        free(cpu->decoded_cache[index].entries);
        cpu->decoded_cache[index].entries = NULL;
        cpu->decoded_cache[index].page_number = CPU_PAGE_KEY_INVALID;
        cpu->decoded_cache[index].perm_version = 0;
        cpu->decoded_cache[index].host = NULL;
    }
}

void reset_cpu(CPU_t *cpu, uint64_t reset_vector) {
    for (unsigned int index = 0; index < 16; index++) {
        cpu->reg_s[index] = 0;
    }
    cpu->reg_s[NIP] = reset_vector;
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->exec_page_host = NULL;
    cpu->exec_page_version = 0;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_host = NULL;
    cpu->data_page_version = 0;
    cpu->data_page_allow = 0;
    for (size_t index = 0; index < CPU_DECODED_CACHE_SLOTS; index++) {
        cpu->decoded_cache[index].page_number = CPU_PAGE_KEY_INVALID;
        cpu->decoded_cache[index].perm_version = 0;
        cpu->decoded_cache[index].host = NULL;
    }
    cpu->is_halt = false;
    cpu->is_waiting = false;
    cpu->is_fault = false;
    cpu->fault = CPU_FAULT_NONE;
    cpu->fault_address = 0;
    cpu->csr_status = CPU_STATUS_MODE | CPU_STATUS_PMODE;
    cpu->csr_epc = 0;
    cpu->csr_cause = 0;
    cpu->csr_fault_addr = 0;
    cpu->csr_vector_base = 0;
    cpu->csr_scratch = 0;
    if (cpu->jit_ops != NULL && cpu->jit_ops->invalidate != NULL) {
        cpu->jit_ops->invalidate(cpu);
    }
}

void cpu_attach_disk(CPU_t *cpu, CPUDiskSubmitFunction submit, void *context) {
    cpu->disk_submit = submit;
    cpu->disk_context = context;
}

void cpu_attach_mmio(CPU_t *cpu, MMIOBus_t *bus) {
    cpu->mmio = bus;
    if (bus != NULL) {
        cpu->mmio_base = bus->base;
        cpu->mmio_size = bus->size;
    } else {
        cpu->mmio_base = MMIO_BASE;
        cpu->mmio_size = MMIO_REGION_SIZE;
    }
    cpu->exec_page_key = CPU_PAGE_KEY_INVALID;
    cpu->data_page_key = CPU_PAGE_KEY_INVALID;
}

bool cpu_mmio_contains(const CPU_t *cpu, uint64_t address, uint64_t length) {
    if (cpu == NULL) {
        return false;
    }
    if (cpu->mmio != NULL) {
        return mmio_bus_contains(cpu->mmio, address, length);
    }
    if (address < MMIO_BASE) {
        return false;
    }
    uint64_t relative = address - MMIO_BASE;
    return relative < MMIO_REGION_SIZE && length <= MMIO_REGION_SIZE - relative;
}

void cpu_attach_terminal(CPU_t *cpu, Terminal_t *terminal) {
    cpu->terminal = terminal;
}

void cpu_attach_interrupt_controller(CPU_t *cpu, InterruptController_t *controller) {
    cpu->interrupt_controller = controller;
}

bool cpu_has_pending_interrupt(const CPU_t *cpu) {
    if (cpu == NULL || cpu->interrupt_controller == NULL) {
        return false;
    }
    uint32_t line = 0;
    return intc_get_pending_line(cpu->interrupt_controller, &line);
}
