#ifndef WIND_JIT_H
#define WIND_JIT_H

#include <stdbool.h>

struct CPU;

bool wind_jit_attach(struct CPU *cpu);
void wind_jit_detach(struct CPU *cpu);

#endif
