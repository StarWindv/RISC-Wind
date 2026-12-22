extern void wind_puts(const char *text);

long entry(void) {
    wind_puts("fault program: triggering an out-of-range access\n");
    volatile unsigned long *invalid = (volatile unsigned long *)0x20000000000UL;
    *invalid = 0x1234UL;
    wind_puts("fault program: should not reach this line\n");
    return 0;
}
