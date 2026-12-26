#ifndef WIND_NET_H
#define WIND_NET_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define WIND_NET_AF_INET 2
#define WIND_NET_SOCK_STREAM 1
#define WIND_NET_SOCK_DGRAM 2

#define WIND_NET_MAX_SOCKETS 8
#define WIND_NET_UDP_MAX_PACKETS 16
#define WIND_NET_BUFFER_SIZE 8192
#define WIND_NET_MAX_FRAME 1536

#define WIND_NET_NO_TIMEOUT 0xFFFFFFFFFFFFFFFFULL

#define WIND_NET_OK 0
#define WIND_NET_ERR_INVALID (-1)
#define WIND_NET_ERR_NO_SPACE (-2)
#define WIND_NET_ERR_NOT_FOUND (-3)
#define WIND_NET_ERR_TIMEOUT (-4)
#define WIND_NET_ERR_AGAIN (-5)
#define WIND_NET_ERR_REFUSED (-6)
#define WIND_NET_ERR_RESET (-7)
#define WIND_NET_ERR_NETWORK (-8)
#define WIND_NET_ERR_IN_USE (-9)
#define WIND_NET_ERR_NOT_CONNECTED (-10)

int wind_net_init(void);
void wind_net_set_config(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns);
void wind_net_get_config(uint32_t *ip, uint32_t *netmask, uint32_t *gateway, uint32_t *dns);
uint64_t wind_net_mac_address(void);
void wind_net_reset_sockets(void);
uint64_t wind_net_now_ms(void);
int wind_net_poll_events(void);
bool wind_net_poll_once(uint64_t timeout_ms);

int wind_dhcp_acquire(uint64_t timeout_ms);
int wind_dns_resolve(const char *name, uint32_t *ip_out);
int wind_ping(uint32_t destination, uint16_t identifier, uint16_t sequence, uint64_t timeout_ms, uint32_t *rtt_ms);

int wind_socket(int type);
int wind_bind(int fd, uint32_t ip, uint16_t port);
int wind_listen(int fd, int backlog);
int wind_accept(int fd, uint32_t *peer_ip, uint16_t *peer_port);
int wind_connect(int fd, uint32_t ip, uint16_t port);
long wind_send(int fd, const void *data, size_t length);
long wind_recv(int fd, void *buffer, size_t length);
long wind_sendto(int fd, const void *data, size_t length, uint32_t ip, uint16_t port);
long wind_recvfrom(int fd, void *buffer, size_t length, uint32_t *ip, uint16_t *port);
int wind_socket_close(int fd);

#endif
