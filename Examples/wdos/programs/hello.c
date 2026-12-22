extern void wind_puts(const char *text);
extern void wind_putc(int character);
extern void wind_putdec(unsigned long value);

long entry(void) {
    wind_puts("Hello from a wdos program!\n");
    for (unsigned long index = 1; index <= 3; index++) {
        wind_puts("count: ");
        wind_putdec(index);
        wind_putc('\n');
    }
    return 0;
}
