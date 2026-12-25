struct Pair {
    long a;
    int b;
    char c;
};

static long global_arr[4] = {10, 20, 30, 40};
static struct Pair pair_value = {7, 8, 9};
static char message[] = "Hi!";

long fib(long n) {
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

static long (*function_pointer)(long) = fib;

long read_array(long index) {
    return global_arr[index];
}

__attribute__((noinline))
long sum8(long a, long b, long c, long d, long e, long f, long g, long h) {
    return a + b + c + d + e + f + g + h;
}

long calc(long a, long b) {
    return (a * b) + (a << 3) + ((unsigned long)b >> 2) + (a ^ b) + (a & b) + (a | b);
}

__attribute__((noinline))
static long alloca_stack_mix(long count) {
    volatile long *values = (volatile long *)__builtin_alloca(
        sizeof(long) * (unsigned long)count);
    long sum = sum8(count, count + 1, count + 2, count + 3,
                    count + 4, count + 5, count + 6, count + 7);
    for (long i = 0; i < count; i++)
        values[i] = i + 1;
    for (long i = 0; i < count; i++)
        sum += values[i];
    return sum;
}

__attribute__((noinline))
static long stack_then_call(long x) {
    long a = sum8(x, x + 1, x + 2, x + 3,
                  x + 4, x + 5, x + 6, x + 7);
    long b = fib(10);
    return a + b + x;
}

long entry(void) {
    volatile long twenty = 20;
    volatile long seven = -7;
    volatile long two = 2;
    volatile long six = 6;
    volatile long three = 3;
    long f = fib(twenty);
    long sum = sum8(1, 2, 3, 4, 5, 6, 7, 8);
    pair_value.a += read_array(2);
    pair_value.b += 1;
    message[1] = 'X';
    long pointer_result = function_pointer(10);
    long division_result = seven / two;
    long calc_result = calc(7, 3);
    volatile unsigned long *out = (volatile unsigned long *)0xE000ULL;
    out[0] = (unsigned long)f;
    out[1] = (unsigned long)sum;
    out[2] = (unsigned long)pair_value.a;
    out[3] = (unsigned long)pair_value.b;
    out[4] = (unsigned char)message[1];
    out[5] = (unsigned long)pointer_result;
    out[6] = (unsigned long)division_result;
    out[7] = (unsigned long)calc_result;
    out[8] = (unsigned long)alloca_stack_mix(six);
    out[9] = (unsigned long)stack_then_call(three);
    return 0;
}
