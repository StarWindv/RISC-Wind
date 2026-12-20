extern void wind_putc(int c);
extern void wind_puts(const char *text);
extern void wind_puthex64(unsigned long value);
extern void wind_putdec(unsigned long value);

long entry(void) {
    wind_puts("C -> wind_io\n");
    wind_putc('A');
    wind_putc('\n');
    wind_puthex64(0x123456789ABCDEF0UL);
    wind_putc('\n');
    wind_putdec(42UL);
    wind_putc('\n');
    wind_putdec(18446744073709551615UL);
    wind_putc('\n');
    return 0;
}
