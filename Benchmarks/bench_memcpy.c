// SPDX-License-Identifier: Apache-2.0
// Simple memory throughput benchmark for Wind CPU evaluation.
extern void wind_puts(const char *text);
extern void wind_putdec(unsigned long value);

#define BUF_WORDS 512
static unsigned long buf_a[BUF_WORDS];
static unsigned long buf_b[BUF_WORDS];

long entry(void) {
    for (unsigned long iter = 0; iter < 2000; iter++) {
        for (unsigned long i = 0; i < BUF_WORDS; i++) {
            buf_a[i] = i + iter;
        }
        for (unsigned long i = 0; i < BUF_WORDS; i++) {
            buf_b[i] = buf_a[i];
        }
    }
    wind_puts("checksum=");
    wind_putdec(buf_b[BUF_WORDS - 1]);
    wind_puts("\n");
    return 0;
}
