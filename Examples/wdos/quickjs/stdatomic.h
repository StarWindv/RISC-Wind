#ifndef WIND_STDATOMIC_H
#define WIND_STDATOMIC_H

// wdos is single-tasking, so plain accesses are used for the few atomic
// operations in QuickJS's worker support.
#define _Atomic(T) T

static inline unsigned int atomic_fetch_add(unsigned int *p, unsigned int v) {
    unsigned int old = *p;
    *p = old + v;
    return old;
}
#endif
