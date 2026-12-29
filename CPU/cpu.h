// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef CPU_H
#define CPU_H


#include <stdint.h>
#include <stdbool.h>

#include "./opcode.h"
#include "./register.h"
#include "./inst.h"
#include "./mmu.h"
#include "./system.h"
#include "./cpu_jit.h"
#include "../Devices/mmio.h"
#include "../Devices/terminal.h"
#include "../Devices/interrupt_controller.h"


struct CPU;
typedef struct CPU CPU_t;

#define CPU_PAGE_CACHE_ENTRIES 256U
#define CPU_PERM_CACHE_ENTRIES 64U
#define CPU_PAGE_KEY_INVALID UINT64_MAX
#define CPU_DECODED_PAGE_ENTRIES 512U
#define CPU_DECODED_CACHE_SLOTS 8U

#define DECODED_OP_MASK         0x001FU
#define DECODED_OP_VALID        0x0020U

#define DECODED_FLAG_IMM_VALID  0x0040U
#define DECODED_FLAG_IMM_S2     0x0080U
#define DECODED_FLAG_JUMP_VALID 0x0100U
#define DECODED_FLAG_JUMP_REG   0x0200U
#define DECODED_FLAG_JUMP_BACK  0x0400U
#define DECODED_FLAG_ALU_REG    0x0800U
#define DECODED_FLAG_ALU_IMM_S1 0x1000U
#define DECODED_FLAG_USES_NIP   0x2000U

typedef struct CPUPageCacheEntry {
    uint64_t key;
    uint8_t *host;
    uint32_t perm_version;
    uint8_t allow_mask;
    uint8_t deny_mask;
} CPUPageCacheEntry_t;

typedef struct CPUPermCacheEntry {
    uint64_t key;
    uint32_t version;
    uint8_t allow_mask;
    uint8_t deny_mask;
    uint8_t user_allow_mask;
    uint8_t user_deny_mask;
} CPUPermCacheEntry_t;

typedef struct DecodedInst {
    uint64_t raw_word;
    uint32_t imm_val;
    uint16_t op_flags;
    uint8_t regs_pair; // bits 0..3 = s1, bits 4..7 = s2
    uint8_t rd_tag;    // bits 0..3 = rd, bits 4..7 = imm_tag
} DecodedInst_t;

typedef struct CPUDecodedPage {
    uint64_t page_number;
    uint32_t perm_version;
    uint8_t *host;
    DecodedInst_t *entries;
} CPUDecodedPage_t;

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
    uint64_t exec_page_key;
    uint8_t *exec_page_host;
    uint32_t exec_page_version;
    uint64_t data_page_key;
    uint8_t *data_page_host;
    uint32_t data_page_version;
    uint8_t  data_page_allow;
    MMU_t    mmu;
    CPUPageCacheEntry_t page_cache[CPU_PAGE_CACHE_ENTRIES];
    CPUPermCacheEntry_t perm_cache[CPU_PERM_CACHE_ENTRIES];
    CPUDecodedPage_t decoded_cache[CPU_DECODED_CACHE_SLOTS];
    bool     is_halt;
    bool     is_waiting;
    bool     is_fault;
    enum CPUFault fault;
    uint64_t fault_address;

    uint64_t csr_status;
    uint64_t csr_epc;
    uint64_t csr_cause;
    uint64_t csr_fault_addr;
    uint64_t csr_vector_base;
    uint64_t csr_scratch;

    const CPUJitOps_t *jit_ops;
    void *jit_state;

    void *disk_context;
    CPUDiskSubmitFunction disk_submit;

    MMIOBus_t *mmio;
    uint64_t mmio_base;
    uint64_t mmio_size;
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
uint64_t run_cpu_slice(CPU_t *cpu, uint64_t max_steps);
void cpu_attach_disk(CPU_t *cpu, CPUDiskSubmitFunction submit, void *context);
void cpu_attach_mmio(CPU_t *cpu, MMIOBus_t *bus);
bool cpu_mmio_contains(const CPU_t *cpu, uint64_t address, uint64_t length);
void cpu_attach_terminal(CPU_t *cpu, Terminal_t *terminal);
void cpu_attach_interrupt_controller(CPU_t *cpu, InterruptController_t *controller);
bool cpu_has_pending_interrupt(const CPU_t *cpu);
bool cpu_memory_read(CPU_t *cpu, uint64_t address, void *destination, uint64_t length);
bool cpu_memory_write(CPU_t *cpu, uint64_t address, const void *source, uint64_t length);
bool cpu_guest_read_u64(CPU_t *cpu, uint64_t address, uint64_t *value);
bool cpu_guest_write_u64(CPU_t *cpu, uint64_t address, uint64_t value);
bool cpu_guest_probe_fetch(CPU_t *cpu, uint64_t address, uint64_t *value);

#endif // !CPU_H
