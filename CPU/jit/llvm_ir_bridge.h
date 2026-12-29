// SPDX-License-Identifier: Apache-2.0
#ifndef LLVM_IR_BRIDGE_H
#define LLVM_IR_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct CPU;
typedef struct CPU CPU_t;

typedef uint64_t (*WindJitBlockFn)(CPU_t *cpu, uint64_t chain_budget,void *runtime);

typedef struct WindJitDirectSlot {
    uint64_t target_pc;
    WindJitBlockFn target_fn;
}WindJitDirectSlot_t;

typedef struct WindJitDataPageEntry {
    uint64_t key;
    uint8_t *host;
    uint32_t version;
    uint8_t allow_mask;
    uint8_t _pad[3];
} WindJitDataPageEntry_t;

enum WindJitOpKind {
    WIND_JOP_HALT = 0,
    WIND_JOP_COPY,
    WIND_JOP_ALU,
    WIND_JOP_LOAD,
    WIND_JOP_STR,
    WIND_JOP_ALOAD,
    WIND_JOP_STRA,
    WIND_JOP_ASTR,
    WIND_JOP_STRAI,
    WIND_JOP_JMP,
    WIND_JOP_JZ,
    WIND_JOP_JNZ,
};

enum WindJitAluSubOp {
    WIND_ALU_SADD = 0,
    WIND_ALU_SSUB = 1,
    WIND_ALU_NANDT = 2,
    WIND_ALU_LGR = 3,
    WIND_ALU_LSFT = 4,
    WIND_ALU_LRSFT = 5,
};

typedef struct WindJitDecodedOp {
    uint8_t kind;       // WindJitOpKind
    uint8_t sub_op;     // WindJitAluSubOp
    uint8_t rd;         // destination reg (or STR/ASTR/STRAI addr reg, or JMP target reg)
    uint8_t s1;         // source1 reg (or STR/ASTR/STRA src reg, or JZ/JNZ cond reg)
    uint8_t s2;         // source2 reg (or STRA dst_addr reg)
    uint8_t flags;      // bit0: left_is_imm, bit1: right_is_imm, bit2: target_is_reg
    uint8_t target_reg; // jump target register
    uint8_t _pad;
    uint64_t imm1;      // left immediate (ALU) or jump immediate target
    uint64_t imm2;      // right immediate (ALU) or STRAI immediate value
    uint64_t pc;        // guest PC of this instruction
} WindJitDecodedOp_t;

#define WIND_JIT_MAX_BLOCK_INSTS 64U

typedef struct WindJitBlockDesc {
    uint64_t start_pc;
    uint64_t fallthrough_pc;
    uint64_t block_generation;
    uint32_t block_region_version;
    uint32_t inst_count;
    uint32_t slot_pair_id;
    uint8_t terminated;
    uint8_t _pad[3];
    WindJitDecodedOp_t ops[WIND_JIT_MAX_BLOCK_INSTS];
} WindJitBlockDesc_t;

typedef struct WindCpuLayout {
    uint32_t reg_s_off;
    uint32_t is_halt_off;
    uint32_t is_waiting_off;
    uint32_t is_fault_off;
    uint32_t csr_status_off;
    uint32_t csr_epc_off;
    uint32_t csr_cause_off;
    uint32_t csr_fault_addr_off;
    uint32_t csr_vector_base_off;
    uint32_t csr_scratch_off;
    uint32_t data_page_key_off;
    uint32_t data_page_host_off;
    uint32_t data_page_version_off;
    uint32_t data_page_allow_off;
    uint32_t intc_ptr_off;
    uint32_t mmu_size_off;
    uint32_t mmu_region_version_off;
    uint32_t intc_pending_off;
    uint32_t intc_enable_off;

    uint32_t rt_direct_slots_off;
    uint32_t rt_chain_pc_off;
    uint32_t rt_chain_fn_off;
    uint32_t rt_code_pages_off;
    uint32_t rt_generation_off;
    uint32_t rt_data_cache_off;

    uint32_t chain_entries;
    uint32_t chain_mask;
    uint32_t data_cache_entries;
    uint32_t data_cache_mask;
    uint32_t max_slot_pairs;

    uint64_t page_key_invalid;
    uint64_t status_ie;
    uint64_t status_mode;
    uint64_t page_shift;
    uint64_t page_mask;
    uint8_t perm_read;
    uint8_t perm_write;
    uint8_t reg_nip;
} WindCpuLayout_t;

typedef struct WindOrcJit WindOrcJit_t;

// C runtime helpers callable from JIT-compiled LLVM IR (fixed-width ABI types only!)
int32_t wind_jit_helper_read_u64(CPU_t *cpu, void *runtime, uint64_t address, uint64_t *out_value);
int32_t wind_jit_helper_write_u64(CPU_t *cpu, void *runtime, uint64_t address, uint64_t value);
int32_t wind_jit_helper_aload(CPU_t *cpu, void *runtime, uint64_t address, uint64_t *out_value);
int32_t wind_jit_helper_stra(CPU_t *cpu, void *runtime, uint64_t src_addr, uint64_t dst_addr);
int32_t wind_jit_helper_notify_write(CPU_t *cpu, uint64_t address, uint64_t length);

// C++ LLVM 18 ORC JIT lifecycle & compilation API
WindOrcJit_t *wind_orc_create(const WindCpuLayout_t *layout, bool dump_ir);
void wind_orc_destroy(WindOrcJit_t *orc);
bool wind_orc_begin_generation(WindOrcJit_t *orc, uint64_t generation);
bool wind_orc_compile_block(
    WindOrcJit_t *orc,
    const WindJitBlockDesc_t *desc,
    WindJitBlockFn *fn_out
);
bool wind_orc_verify_ir(const WindOrcJit_t *orc);
void wind_orc_set_verify_ir(WindOrcJit_t *orc, bool enable);

#ifdef __cplusplus
}
#endif

#endif // LLVM_IR_BRIDGE_H