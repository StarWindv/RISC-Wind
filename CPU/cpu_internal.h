// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef CPU_INTERNAL_H
#define CPU_INTERNAL_H

#if defined(__clang__) || defined(__GNUC__)
#define CPU_ALWAYS_INLINE static inline __attribute__((always_inline))
#define CPU_NOINLINE static __attribute__((noinline))
#define CPU_NOINLINE_EXTERN __attribute__((noinline))
#define CPU_LIKELY(value) __builtin_expect(!!(value), 1)
#define CPU_UNLIKELY(value) __builtin_expect(!!(value), 0)
#else
#define CPU_ALWAYS_INLINE static inline
#define CPU_NOINLINE static
#define CPU_NOINLINE_EXTERN
#define CPU_LIKELY(value) (value)
#define CPU_UNLIKELY(value) (value)
#endif

#endif
