#ifndef WIND_JIT_INTERNAL_H
#define WIND_JIT_INTERNAL_H

#include "./wind_jit.h"
#include "../cpu.h"
#include "../cpu_jit.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__clang__) || defined(__GNUC__)
#define JIT_NOINLINE static __attribute__((noinline))
#define JIT_ALWAYS_INLINE static inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define JIT_NOINLINE static __declspec(noinline)
#define JIT_ALWAYS_INLINE static __forceinline
#else
#define JIT_NOINLINE static
#define JIT_ALWAYS_INLINE static inline
#endif

#define JIT_BLOCK_ENTRIES 4096U
#define JIT_BLOCK_PROBE 4U
#define JIT_CODE_CAPACITY (8U * 1024U * 1024U)
#define JIT_BLOCK_BUFFER_SIZE 16384U
#define JIT_MAX_BLOCK_INSTRUCTIONS 64U
#define JIT_EXIT_PATCH_CAPACITY 512U
#define JIT_MAX_TRACKED_PAGES (1ULL << 22)
#define JIT_CHAIN_ENTRIES 1024U
#define JIT_CHAIN_MASK (JIT_CHAIN_ENTRIES - 1U)
#define JIT_PENDING_BUCKETS 1024U
#define JIT_PENDING_CAPACITY 32768U
#define JIT_CHAIN_PATCH_CAPACITY 8U

typedef uint64_t (*JitBlockFn)(CPU_t *cpu, uint64_t chain_limit);

void wind_jit_notify_write(CPU_t *cpu, uint64_t address, uint64_t length);

typedef struct JitBlock {
    uint64_t guest_pc;
    uint64_t generation;
    JitBlockFn code;
    uint32_t instruction_count;
    uint32_t body_offset;
} JitBlock;

typedef struct JitPendingPatch {
    uint64_t target_pc;
    uint8_t *disp_location;
    int32_t next;
} JitPendingPatch;

typedef struct WindJitState {
    JitBlock blocks[JIT_BLOCK_ENTRIES];
    uint64_t chain_pc[JIT_CHAIN_ENTRIES];
    uint8_t *chain_body[JIT_CHAIN_ENTRIES];
    int32_t pending_heads[JIT_PENDING_BUCKETS];
    JitPendingPatch *pending;
    size_t pending_count;
    uint64_t generation;
    uint8_t *code;
    size_t code_capacity;
    size_t code_used;
    uint8_t *code_pages;
    size_t page_count;
    uint32_t region_version;
    uint8_t scratch[JIT_BLOCK_BUFFER_SIZE];
} WindJitState;

typedef struct JitChainPatch {
    size_t disp_offset;
    uint64_t target_pc;
} JitChainPatch;

typedef struct JitBuilder {
    uint8_t *data;
    size_t length;
    size_t capacity;
    bool overflow;
    size_t exit_patches[JIT_EXIT_PATCH_CAPACITY];
    size_t exit_patch_count;
    JitChainPatch chain_patches[JIT_CHAIN_PATCH_CAPACITY];
    size_t chain_patch_count;
    size_t body_offset;
    uint32_t region_version;
    uint64_t generation;
} JitBuilder;

#define JIT_GUEST_REG_OFFSET(index) ((uint32_t)(offsetof(CPU_t, reg_s) + (size_t)(index) * sizeof(uint64_t)))
#define JIT_NIP_OFFSET JIT_GUEST_REG_OFFSET(NIP)
#define JIT_IS_HALT_OFFSET ((uint32_t)offsetof(CPU_t, is_halt))
#define JIT_CSR_STATUS_OFFSET ((uint32_t)offsetof(CPU_t, csr_status))
#define JIT_DATA_PAGE_KEY_OFFSET ((uint32_t)offsetof(CPU_t, data_page_key))
#define JIT_DATA_PAGE_HOST_OFFSET ((uint32_t)offsetof(CPU_t, data_page_host))
#define JIT_DATA_PAGE_ALLOW_OFFSET ((uint32_t)offsetof(CPU_t, data_page_allow))
#define JIT_MMU_REGION_VERSION_OFFSET \
    ((uint32_t)(offsetof(CPU_t, mmu) + offsetof(MMU_t, region_version)))
#define JIT_JIT_STATE_OFFSET ((uint32_t)offsetof(CPU_t, jit_state))
#define JIT_GENERATION_OFFSET ((uint32_t)offsetof(WindJitState, generation))
#define JIT_CODE_PAGES_OFFSET ((uint32_t)offsetof(WindJitState, code_pages))
#define JIT_CHAIN_PC_OFFSET ((uint32_t)offsetof(WindJitState, chain_pc))
#define JIT_CHAIN_BODY_OFFSET ((uint32_t)offsetof(WindJitState, chain_body))

#endif
