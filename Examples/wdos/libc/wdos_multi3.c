// __multi3 runtime helper for Wind C ABI.
//
// LLVM can lower 128-bit multiplication (for example the overflow checks
// InstCombine creates from picolibc's software mul_overflow) to a call to
// __multi3. The Wind backend does not support i128 operations directly, so the
// hidden result pointer arrives in NR1 and the two 128-bit operands arrive as
// (low, high) pairs in NR2..NR5. Implementing this as a plain C function with
// matching parameters produces exactly that ABI.

typedef unsigned long wdos_u64;

void __multi3(wdos_u64 *out, wdos_u64 alo, wdos_u64 ahi, wdos_u64 blo, wdos_u64 bhi) {
    const wdos_u64 mask = 0xFFFFFFFFUL;
    wdos_u64 a0 = alo & mask;
    wdos_u64 a1 = alo >> 32;
    wdos_u64 b0 = blo & mask;
    wdos_u64 b1 = blo >> 32;

    wdos_u64 p00 = a0 * b0;
    wdos_u64 p01 = a0 * b1;
    wdos_u64 p10 = a1 * b0;
    wdos_u64 p11 = a1 * b1;

    wdos_u64 mid = (p00 >> 32) + (p01 & mask) + (p10 & mask);
    wdos_u64 lo = (p00 & mask) | (mid << 32);
    wdos_u64 hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);

    hi += alo * bhi + ahi * blo;
    out[0] = lo;
    out[1] = hi;
}
