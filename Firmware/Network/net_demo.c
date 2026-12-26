#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "./net_internal.h"

extern void wind_puts(const char *text);
extern void wind_putc(int character);
extern void wind_putdec(unsigned long value);
extern void wind_puthex64(unsigned long value);

#ifndef TEST_DNS_NAME
#define TEST_DNS_NAME "test.wind"
#endif
#ifndef TEST_UDP_PORT
#define TEST_UDP_PORT 41200U
#endif
#ifndef TEST_TCP_PORT
#define TEST_TCP_PORT 41201U
#endif
#ifndef TEST_GUEST_UDP_PORT
#define TEST_GUEST_UDP_PORT 9090U
#endif
#ifndef TEST_GUEST_TCP_PORT
#define TEST_GUEST_TCP_PORT 8080U
#endif

static void put_ip(uint32_t ip) {
    wind_putdec((ip >> 24) & 0xFFU);
    wind_putc('.');
    wind_putdec((ip >> 16) & 0xFFU);
    wind_putc('.');
    wind_putdec((ip >> 8) & 0xFFU);
    wind_putc('.');
    wind_putdec(ip & 0xFFU);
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
    wind_puts("NET DEMO\n");
    if (wind_net_init() != WIND_NET_OK) {
        wind_puts("NET INIT FAIL\n");
        return 1;
    }
    wind_puts("link: ");
    wind_puts(wind_nic_link_up() ? "up\n" : "down\n");

    int result = wind_dhcp_acquire(8000);
    uint32_t ip = 0;
    uint32_t mask = 0;
    uint32_t gateway = 0;
    uint32_t dns = 0;
    wind_net_get_config(&ip, &mask, &gateway, &dns);
    if (result != WIND_NET_OK) {
        wind_puts("DHCP FAIL\n");
        return 1;
    }
    wind_puts("DHCP OK ip=");
    put_ip(ip);
    wind_puts(" gateway=");
    put_ip(gateway);
    wind_puts(" dns=");
    put_ip(dns);
    wind_putc('\n');

    uint64_t gateway_mac = 0;
    result = wind_arp_resolve(gateway, &gateway_mac);
    if (result != WIND_NET_OK) {
        wind_puts("ARP FAIL\n");
        return 1;
    }
    wind_puts("ARP OK mac=");
    wind_puthex64((unsigned long)gateway_mac);
    wind_putc('\n');

    uint32_t rtt = 0;
    result = wind_ping(gateway, 0x1234, 1, 2000, &rtt);
    if (result != WIND_NET_OK) {
        wind_puts("PING FAIL\n");
        return 1;
    }
    wind_puts("PING OK\n");

    uint32_t resolved = 0;
    result = wind_dns_resolve(TEST_DNS_NAME, &resolved);
    if (result != WIND_NET_OK) {
        wind_puts("DNS FAIL\n");
        return 1;
    }
    wind_puts("DNS OK ip=");
    put_ip(resolved);
    wind_putc('\n');

    uint8_t buffer[256];
    int fd = wind_socket(WIND_NET_SOCK_DGRAM);
    if (fd < 0) {
        wind_puts("UDP SOCKET FAIL\n");
        return 1;
    }
    const char udp_out[] = "udp-out";
    long sent = wind_sendto(fd, udp_out, 7, 0x7F000001U, TEST_UDP_PORT);
    uint32_t source_ip = 0;
    uint16_t source_port = 0;
    long received = wind_recvfrom(fd, buffer, sizeof(buffer), &source_ip, &source_port);
    if (sent != 7 || received != 7 || !text_equal((const char *)buffer, udp_out, 7)) {
        wind_puts("UDP OUT FAIL\n");
        return 1;
    }
    wind_puts("UDP OUT OK\n");
    wind_socket_close(fd);

    fd = wind_socket(WIND_NET_SOCK_STREAM);
    if (fd < 0) {
        wind_puts("TCP SOCKET FAIL\n");
        return 1;
    }
    result = wind_connect(fd, 0x7F000001U, TEST_TCP_PORT);
    if (result != WIND_NET_OK) {
        wind_puts("TCP CONNECT FAIL\n");
        return 1;
    }
    const char tcp_out[] = "tcp-out";
    if (wind_send(fd, tcp_out, 7) != 7) {
        wind_puts("TCP SEND FAIL\n");
        return 1;
    }
    received = wind_recv(fd, buffer, sizeof(buffer));
    if (received != 7 || !text_equal((const char *)buffer, tcp_out, 7)) {
        wind_puts("TCP RECV FAIL\n");
        return 1;
    }
    wind_puts("TCP OUT OK\n");
    wind_socket_close(fd);

    fd = wind_socket(WIND_NET_SOCK_DGRAM);
    if (fd < 0 || wind_bind(fd, 0, TEST_GUEST_UDP_PORT) != WIND_NET_OK) {
        wind_puts("UDP SERVER BIND FAIL\n");
        return 1;
    }
    wind_puts("UDP SERVER READY\n");
    received = wind_recvfrom(fd, buffer, sizeof(buffer), &source_ip, &source_port);
    if (received <= 0) {
        wind_puts("UDP IN FAIL\n");
        return 1;
    }
    wind_sendto(fd, buffer, (size_t)received, source_ip, source_port);
    wind_puts("UDP IN OK\n");
    wind_socket_close(fd);

    fd = wind_socket(WIND_NET_SOCK_STREAM);
    if (fd < 0 || wind_bind(fd, 0, TEST_GUEST_TCP_PORT) != WIND_NET_OK
        || wind_listen(fd, 4) != WIND_NET_OK) {
        wind_puts("TCP SERVER SETUP FAIL\n");
        return 1;
    }
    wind_puts("TCP SERVER READY\n");
    for (;;) {
        int child = wind_accept(fd, &source_ip, &source_port);
        if (child < 0) {
            wind_puts("TCP ACCEPT FAIL\n");
            return 1;
        }
        received = wind_recv(child, buffer, sizeof(buffer));
        if (received > 0) {
            if (wind_send(child, buffer, (size_t)received) != received) {
                wind_puts("TCP IN SEND FAIL\n");
                wind_socket_close(child);
                return 1;
            }
            wind_socket_close(child);
            break;
        }
        wind_socket_close(child);
    }
    wind_puts("TCP IN OK\n");
    wind_socket_close(fd);
    wind_puts("NET DONE\n");
    return 0;
}
