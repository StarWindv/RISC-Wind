#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#ifndef TEST_UDP_PORT
#define TEST_UDP_PORT 42300
#endif
#ifndef TEST_TCP_PORT
#define TEST_TCP_PORT 42301
#endif
#define TEST_GUEST_UDP_PORT 9090
#define TEST_GUEST_TCP_PORT 8080

static int check_ipv4(const struct sockaddr *address, socklen_t length) {
    if (address == NULL || length < sizeof(struct sockaddr_in)) {
        return 0;
    }
    const struct sockaddr_in *ipv4 = (const struct sockaddr_in *)address;
    return ipv4->sin_family == AF_INET && ipv4->sin_addr.s_addr == htonl(0x7F000001U);
}

static int wait_for_bytes(int fd, void *buffer, size_t length) {
    size_t total = 0;
    while (total < length) {
        ssize_t received = recv(fd, (char *)buffer + total, length - total, 0);
        if (received <= 0) {
            return -1;
        }
        total += (size_t)received;
    }
    return 0;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("PICO NET DEMO\n");

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *addresses = NULL;
    int lookup = getaddrinfo("test.wind", NULL, &hints, &addresses);
    if (lookup != 0 || addresses == NULL || addresses->ai_addr == NULL
        || !check_ipv4(addresses->ai_addr, addresses->ai_addrlen)) {
        printf("DNS FAIL %d\n", lookup);
        return 1;
    }
    struct hostent *host = gethostbyname("test.wind");
    if (host == NULL || host->h_addr_list == NULL || host->h_addr_list[0] == NULL
        || memcmp(
            host->h_addr_list[0],
            &((struct sockaddr_in *)addresses->ai_addr)->sin_addr,
            sizeof(struct in_addr)
        ) != 0) {
        printf("HOSTENT FAIL\n");
        return 1;
    }
    printf("DNS OK ip=%s\n", inet_ntoa(((struct sockaddr_in *)addresses->ai_addr)->sin_addr));

    int tcp = socket(AF_INET, SOCK_STREAM, 0);
    if (tcp < 0) {
        printf("TCP SOCKET FAIL\n");
        return 1;
    }
    struct sockaddr_in target;
    memcpy(&target, addresses->ai_addr, sizeof(target));
    target.sin_port = htons(TEST_TCP_PORT);
    if (connect(tcp, (const struct sockaddr *)&target, sizeof(target)) != 0) {
        printf("TCP CONNECT FAIL\n");
        return 1;
    }
    if (send(tcp, "pico-tcp", 8, 0) != 8) {
        printf("TCP SEND FAIL\n");
        return 1;
    }
    char tcp_reply[16];
    if (wait_for_bytes(tcp, tcp_reply, 8) != 0 || memcmp(tcp_reply, "pico-tcp", 8) != 0) {
        printf("TCP RECV FAIL\n");
        return 1;
    }
    close(tcp);
    freeaddrinfo(addresses);
    printf("TCP OUT OK\n");

    int udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp < 0) {
        printf("UDP SOCKET FAIL\n");
        return 1;
    }
    memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(TEST_UDP_PORT);
    target.sin_addr.s_addr = htonl(0x7F000001U);
    if (sendto(udp, "pico-udp", 8, 0, (const struct sockaddr *)&target, sizeof(target)) != 8) {
        printf("UDP SEND FAIL\n");
        return 1;
    }
    struct sockaddr_in source;
    socklen_t source_length = sizeof(source);
    char udp_reply[64];
    ssize_t udp_count = recvfrom(
        udp,
        udp_reply,
        sizeof(udp_reply),
        0,
        (struct sockaddr *)&source,
        &source_length
    );
    if (udp_count != 8 || memcmp(udp_reply, "pico-udp", 8) != 0) {
        printf("UDP RECV FAIL\n");
        return 1;
    }
    close(udp);
    printf("UDP OUT OK\n");

    int udp_server = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_server < 0) {
        printf("UDP SERVER SOCKET FAIL\n");
        return 1;
    }
    memset(&source, 0, sizeof(source));
    source.sin_family = AF_INET;
    source.sin_port = htons(TEST_GUEST_UDP_PORT);
    source.sin_addr.s_addr = htonl(0);
    if (bind(udp_server, (const struct sockaddr *)&source, sizeof(source)) != 0) {
        printf("UDP SERVER BIND FAIL\n");
        return 1;
    }
    printf("UDP SERVER READY\n");
    source_length = sizeof(source);
    udp_count = recvfrom(
        udp_server,
        udp_reply,
        sizeof(udp_reply),
        0,
        (struct sockaddr *)&source,
        &source_length
    );
    if (udp_count <= 0
        || sendto(udp_server, udp_reply, (size_t)udp_count, 0,
            (const struct sockaddr *)&source, source_length) != udp_count) {
        printf("UDP IN FAIL\n");
        return 1;
    }
    close(udp_server);
    printf("UDP IN OK\n");

    int tcp_server = socket(AF_INET, SOCK_STREAM, 0);
    if (tcp_server < 0) {
        printf("TCP SERVER SOCKET FAIL\n");
        return 1;
    }
    memset(&source, 0, sizeof(source));
    source.sin_family = AF_INET;
    source.sin_port = htons(TEST_GUEST_TCP_PORT);
    source.sin_addr.s_addr = htonl(0);
    if (bind(tcp_server, (const struct sockaddr *)&source, sizeof(source)) != 0
        || listen(tcp_server, 4) != 0) {
        printf("TCP SERVER SETUP FAIL\n");
        return 1;
    }
    printf("TCP SERVER READY\n");
    char buffer[128];
    ssize_t count = 0;
    for (;;) {
        source_length = sizeof(source);
        int client = accept(tcp_server, (struct sockaddr *)&source, &source_length);
        if (client < 0) {
            printf("TCP ACCEPT FAIL errno=%d\n", errno);
            return 1;
        }
        count = recv(client, buffer, sizeof(buffer), 0);
        if (count > 0) {
            if (send(client, buffer, (size_t)count, 0) != count) {
                printf("TCP IN SEND FAIL errno=%d\n", errno);
                close(client);
                return 1;
            }
            close(client);
            break;
        }
        close(client);
    }
    close(tcp_server);
    printf("TCP IN OK\n");
    printf("PICO NET DONE\n");
    return 0;
}
