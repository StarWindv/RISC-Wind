#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "./net_internal.h"

extern void wind_puts(const char *text);
extern void wind_putc(int character);
extern void wind_putdec(unsigned long value);

#define DEMO_DNS_NAME "example.com"
#define DEMO_HTTP_PORT 80U

static void put_ip(uint32_t ip) {
    wind_putdec((ip >> 24) & 0xFFU);
    wind_putc('.');
    wind_putdec((ip >> 16) & 0xFFU);
    wind_putc('.');
    wind_putdec((ip >> 8) & 0xFFU);
    wind_putc('.');
    wind_putdec(ip & 0xFFU);
}

static bool contains_text(const uint8_t *buffer, size_t length, const char *needle) {
    size_t needle_length = wind_strlen(needle);
    if (needle_length == 0 || needle_length > length) {
        return false;
    }
    for (size_t offset = 0; offset + needle_length <= length; offset++) {
        bool match = true;
        for (size_t index = 0; index < needle_length; index++) {
            if (buffer[offset + index] != (uint8_t)needle[index]) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

static size_t build_dns_query(uint8_t *query, uint16_t identifier) {
    static const uint8_t name[] = {
        7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0
    };
    wind_memset(query, 0, 12);
    wind_write_be16(query + 0, identifier);
    wind_write_be16(query + 2, 0x0100);
    wind_write_be16(query + 4, 1);
    wind_memcpy(query + 12, name, sizeof(name));
    size_t length = 12 + sizeof(name);
    wind_write_be16(query + length, 1);
    wind_write_be16(query + length + 2, 1);
    return length + 4;
}

long entry(void) {
    wind_puts("INTERNET DEMO\n");
    if (wind_net_init() != WIND_NET_OK) {
        wind_puts("NET INIT FAIL\n");
        return 1;
    }
    if (wind_dhcp_acquire(8000) != WIND_NET_OK) {
        wind_puts("DHCP FAIL\n");
        return 1;
    }
    uint32_t ip = 0;
    uint32_t mask = 0;
    uint32_t gateway = 0;
    uint32_t dns = 0;
    wind_net_get_config(&ip, &mask, &gateway, &dns);
    wind_puts("DHCP OK ip=");
    put_ip(ip);
    wind_puts(" dns=");
    put_ip(dns);
    wind_putc('\n');

    uint32_t rtt = 0;
    if (wind_ping(0x01010101U, 0x1234, 1, 3000, &rtt) != WIND_NET_OK) {
        wind_puts("ICMP FAIL\n");
        return 1;
    }
    wind_puts("ICMP OK rtt=");
    wind_putdec(rtt);
    wind_putc('\n');

    uint32_t resolved = 0;
    if (wind_dns_resolve(DEMO_DNS_NAME, &resolved) != WIND_NET_OK) {
        wind_puts("DNS FAIL\n");
        return 1;
    }
    wind_puts("DNS OK ip=");
    put_ip(resolved);
    wind_putc('\n');

    int tcp_fd = wind_socket(WIND_NET_SOCK_STREAM);
    if (tcp_fd < 0 || wind_connect(tcp_fd, resolved, DEMO_HTTP_PORT) != WIND_NET_OK) {
        wind_puts("TCP CONNECT FAIL\n");
        return 1;
    }
    const char request[] =
        "GET / HTTP/1.0\r\nHost: example.com\r\nConnection: close\r\n\r\n";
    if (wind_send(tcp_fd, request, sizeof(request) - 1) != (long)(sizeof(request) - 1)) {
        wind_puts("TCP SEND FAIL\n");
        return 1;
    }
    uint8_t response[512];
    bool http_ok = false;
    size_t total = 0;
    for (uint32_t attempt = 0; attempt < 8; attempt++) {
        long received = wind_recv(tcp_fd, response, sizeof(response));
        if (received <= 0) {
            break;
        }
        total += (size_t)received;
        if (contains_text(response, (size_t)received, "HTTP/1.")) {
            http_ok = true;
            break;
        }
    }
    wind_socket_close(tcp_fd);
    if (!http_ok) {
        wind_puts("HTTP FAIL\n");
        return 1;
    }
    wind_puts("HTTP OK bytes=");
    wind_putdec(total);
    wind_putc('\n');

    int udp_fd = wind_socket(WIND_NET_SOCK_DGRAM);
    if (udp_fd < 0 || wind_bind(udp_fd, 0, 0) != WIND_NET_OK) {
        wind_puts("UDP SOCKET FAIL\n");
        return 1;
    }
    uint8_t query[64];
    size_t query_length = build_dns_query(query, 0x4321);
    if (wind_sendto(udp_fd, query, query_length, 0x01010101U, 53) != (long)query_length) {
        wind_puts("UDP SEND FAIL\n");
        return 1;
    }
    struct WindSocket *udp_socket = wind_socket_lookup(udp_fd);
    uint8_t response_udp[256];
    long udp_received = -1;
    uint64_t deadline = wind_net_now_ms() + 3000ULL;
    while (wind_net_now_ms() < deadline) {
        if (wind_udp_has_data(udp_socket)) {
            udp_received = wind_udp_receive(udp_socket, response_udp, sizeof(response_udp), NULL, NULL);
            break;
        }
        wind_net_poll_once(1000);
    }
    wind_socket_close(udp_fd);
    if (udp_received < 12 || wind_read_be16(response_udp) != 0x4321) {
        wind_puts("UDP FAIL\n");
        return 1;
    }
    wind_puts("UDP OK bytes=");
    wind_putdec((unsigned long)udp_received);
    wind_putc('\n');
    wind_puts("INTERNET DEMO DONE\n");
    return 0;
}
