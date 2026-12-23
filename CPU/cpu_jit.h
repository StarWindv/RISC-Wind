#ifndef CPU_JIT_H
#define CPU_JIT_H

#include <stdbool.h>
#include <stdint.h>

struct CPU;
typedef struct CPUJitOps CPUJitOps_t;

struct CPUJitOps {
    bool (*try_run)(struct CPU *cpu, uint64_t max_steps, bool allow_overshoot, uint64_t *steps_out);
    void (*invalidate)(struct CPU *cpu);
    void (*notify_write)(struct CPU *cpu, uint64_t address, uint64_t length);
    void (*detach)(struct CPU *cpu);
};

#endif
