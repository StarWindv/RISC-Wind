#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <wdos_abi.h>

extern long wdos_syscall(long number, long a0, long a1, long a2, long a3, long a4);
extern void wind_puts(const char *text);
extern void wind_putc(int character);
extern void wind_putdec(unsigned long value);

#ifndef TEST_UDP_PORT
#define TEST_UDP_PORT 42300
#endif
#ifndef TEST_TCP_PORT
#define TEST_TCP_PORT 42301
#endif
#ifndef TEST_GUEST_UDP_PORT
#define TEST_GUEST_UDP_PORT 9090
#endif
#ifndef TEST_GUEST_TCP_PORT
#define TEST_GUEST_TCP_PORT 8080
#endif

static long sys5(long number, long a0, long a1, long a2, long a3, long a4) {
    return wdos_syscall(number, a0, a1, a2, a3, a4);
}

static bool text_equal(const char *left, const char *right, size_t length) {
    for (size_t index = 0; index < length; index++) {
        if (left[index] != right[index]) {
            return false;
        }
    }
    return true;
}

long entry(void) {
    wind_puts("WDOS NET TEST\n");
    WdosTime time_value;
    long result = sys5(WDOS_SYSCALL_TIME, (long)&time_value, 0, 0, 0, 0);
    if (result != 0 || time_value.seconds < 1000000000ULL || time_value.nanoseconds >= 1000000000ULL) {
        wind_puts("TIME FAIL\n");
        return 1;
    }
    wind_puts("TIME OK\n");

    long fd = sys5(WDOS_SYSCALL_SOCKET, WDOS_SOCK_DGRAM, 0, 0, 0, 0);
    if (fd < 0) {
        wind_puts("SOCKET FAIL\n");
        return 1;
    }
    const char udp_message[8] = { 'w', 'd', 'o', 's', '-', 'u', 'd', 'p' };
    if (sys5(WDOS_SYSCALL_SENDTO, fd, (long)udp_message, 8, 0x7F000001LL, TEST_UDP_PORT) != 8) {
        wind_puts("UDP SEND FAIL\n");
        return 1;
    }
    uint8_t buffer[256];
    uint64_t source_ip = 0;
    uint64_t source_port = 0;
    long received = sys5(
        WDOS_SYSCALL_RECVFROM,
        fd,
        (long)buffer,
        (long)sizeof(buffer),
        (long)&source_ip,
        (long)&source_port
    );
    if (received != 8 || !text_equal((const char *)buffer, udp_message, 8)) {
        wind_puts("UDP RECV FAIL\n");
        return 1;
    }
    wind_puts("UDP OUT OK\n");
    sys5(WDOS_SYSCALL_CLOSE, fd, 0, 0, 0, 0);

    fd = sys5(WDOS_SYSCALL_SOCKET, WDOS_SOCK_STREAM, 0, 0, 0, 0);
    if (fd < 0 || sys5(WDOS_SYSCALL_CONNECT, fd, 0x7F000001LL, TEST_TCP_PORT, 0, 0) != 0) {
        wind_puts("TCP CONNECT FAIL\n");
        return 1;
    }
    const char tcp_message[8] = { 'w', 'd', 'o', 's', '-', 't', 'c', 'p' };
    if (sys5(WDOS_SYSCALL_SEND, fd, (long)tcp_message, 8, 0, 0) != 8) {
        wind_puts("TCP SEND FAIL\n");
        return 1;
    }
    received = sys5(WDOS_SYSCALL_RECV, fd, (long)buffer, (long)sizeof(buffer), 0, 0);
    if (received != 8 || !text_equal((const char *)buffer, tcp_message, 8)) {
        wind_puts("TCP RECV FAIL\n");
        return 1;
    }
    wind_puts("TCP OUT OK\n");
    sys5(WDOS_SYSCALL_CLOSE, fd, 0, 0, 0, 0);

    fd = sys5(WDOS_SYSCALL_SOCKET, WDOS_SOCK_DGRAM, 0, 0, 0, 0);
    if (fd < 0 || sys5(WDOS_SYSCALL_BIND, fd, 0, TEST_GUEST_UDP_PORT, 0, 0) != 0) {
        wind_puts("UDP BIND FAIL\n");
        return 1;
    }
    wind_puts("UDP SERVER READY\n");
    received = sys5(
        WDOS_SYSCALL_RECVFROM,
        fd,
        (long)buffer,
        (long)sizeof(buffer),
        (long)&source_ip,
        (long)&source_port
    );
    if (received <= 0
        || sys5(WDOS_SYSCALL_SENDTO, fd, (long)buffer, received, (long)source_ip, (long)source_port) != received) {
        wind_puts("UDP IN FAIL\n");
        return 1;
    }
    wind_puts("UDP IN OK\n");
    sys5(WDOS_SYSCALL_CLOSE, fd, 0, 0, 0, 0);

    fd = sys5(WDOS_SYSCALL_SOCKET, WDOS_SOCK_STREAM, 0, 0, 0, 0);
    if (fd < 0 || sys5(WDOS_SYSCALL_BIND, fd, 0, TEST_GUEST_TCP_PORT, 0, 0) != 0
        || sys5(WDOS_SYSCALL_LISTEN, fd, 4, 0, 0, 0) != 0) {
        wind_puts("TCP SERVER SETUP FAIL\n");
        return 1;
    }
    wind_puts("TCP SERVER READY\n");
    for (;;) {
        long child = sys5(WDOS_SYSCALL_ACCEPT, fd, (long)&source_ip, (long)&source_port, 0, 0);
        if (child < 0) {
            wind_puts("TCP ACCEPT FAIL\n");
            return 1;
        }
        received = sys5(WDOS_SYSCALL_RECV, child, (long)buffer, (long)sizeof(buffer), 0, 0);
        if (received > 0) {
            if (sys5(WDOS_SYSCALL_SEND, child, (long)buffer, received, 0, 0) != received) {
                wind_puts("TCP IN SEND FAIL\n");
                sys5(WDOS_SYSCALL_CLOSE, child, 0, 0, 0, 0);
                return 1;
            }
            sys5(WDOS_SYSCALL_CLOSE, child, 0, 0, 0, 0);
            break;
        }
        sys5(WDOS_SYSCALL_CLOSE, child, 0, 0, 0, 0);
    }
    wind_puts("TCP IN OK\n");
    sys5(WDOS_SYSCALL_CLOSE, fd, 0, 0, 0, 0);
    wind_puts("WDOS NET DONE\n");
    return 0;
}
