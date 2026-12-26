#ifndef WIND_NET_INTERNAL_H
#define WIND_NET_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_nic.h"
#include "./wind_net.h"

#define WIND_ETHERTYPE_IPV4 0x0800U
#define WIND_ETHERTYPE_ARP 0x0806U

#define WIND_IP_PROTOCOL_ICMP 1U
#define WIND_IP_PROTOCOL_TCP 6U
#define WIND_IP_PROTOCOL_UDP 17U

#define WIND_TCP_FLAG_FIN 0x01U
#define WIND_TCP_FLAG_SYN 0x02U
#define WIND_TCP_FLAG_RST 0x04U
#define WIND_TCP_FLAG_PSH 0x08U
#define WIND_TCP_FLAG_ACK 0x10U

#define WIND_NET_MSS 1460U
#define WIND_NET_DEFAULT_MSS 536U
#define WIND_NET_TCP_BUFFER_SIZE WIND_NET_BUFFER_SIZE
#define WIND_NET_UDP_BUFFER_SIZE WIND_NET_BUFFER_SIZE
#define WIND_NET_TCP_RTO_INITIAL 250U
#define WIND_NET_TCP_RTO_MAX 4000U
#define WIND_NET_TCP_MAX_RETRIES 8U
#define WIND_NET_TCP_TIME_WAIT_MS 500U
#define WIND_NET_TCP_CONNECT_TIMEOUT_MS 10000U
#define WIND_NET_ARP_TIMEOUT_MS 500ULL
#define WIND_NET_ARP_RETRIES 3U
#define WIND_NET_ARP_CACHE_SIZE 16U
#define WIND_NET_ARP_ENTRY_TTL_MS 300000ULL

enum WindTcpState {
    WIND_TCP_CLOSED = 0,
    WIND_TCP_LISTEN,
    WIND_TCP_SYN_SENT,
    WIND_TCP_SYN_RCVD,
    WIND_TCP_ESTABLISHED,
    WIND_TCP_FIN_WAIT_1,
    WIND_TCP_FIN_WAIT_2,
    WIND_TCP_CLOSE_WAIT,
    WIND_TCP_CLOSING,
    WIND_TCP_LAST_ACK,
    WIND_TCP_TIME_WAIT,
};

#define WIND_SOCK_FLAG_FIN_PENDING 0x01U
#define WIND_SOCK_FLAG_FIN_SENT 0x02U
#define WIND_SOCK_FLAG_FIN_ACKED 0x04U
#define WIND_SOCK_FLAG_FIN_RECEIVED 0x08U
#define WIND_SOCK_FLAG_RESET 0x10U

struct WindUdpPacketInfo {
    uint32_t source_ip;
    uint16_t source_port;
    uint16_t length;
};

struct WindSocket {
    bool used;
    bool app_closed;
    uint8_t type;
    uint8_t tcp_state;
    uint8_t tcp_flags;
    uint8_t listener_parent;
    uint8_t backlog;
    uint8_t retry_count;
    uint16_t peer_mss;
    uint16_t last_advertised_window;
    uint32_t local_ip;
    uint16_t local_port;
    uint16_t reserved;
    uint32_t peer_ip;
    uint16_t peer_port;
    int32_t last_error;
    uint32_t iss;
    uint32_t snd_una;
    uint32_t rcv_nxt;
    uint32_t peer_window;
    uint32_t fin_seq;
    uint32_t rto_ms;
    uint64_t retransmit_deadline_ms;
    uint64_t connect_deadline_ms;
    uint64_t time_wait_deadline_ms;
    size_t tx_len;
    size_t tx_sent;
    size_t rx_len;
    uint32_t udp_head;
    uint32_t udp_tail;
    uint32_t udp_used;
    uint32_t udp_packet_head;
    uint32_t udp_packet_tail;
    uint32_t udp_packet_count;
    struct WindUdpPacketInfo udp_packets[WIND_NET_UDP_MAX_PACKETS];
    uint8_t rx_buffer[WIND_NET_BUFFER_SIZE];
    uint8_t tx_buffer[WIND_NET_BUFFER_SIZE];
};

extern struct WindSocket wind_sockets[WIND_NET_MAX_SOCKETS];
extern uint64_t wind_net_local_mac;
extern uint32_t wind_net_local_ip;
extern uint32_t wind_net_netmask;
extern uint32_t wind_net_gateway;
extern uint32_t wind_net_dns;
extern uint64_t wind_net_ip_id;
extern bool wind_net_initialized;

uint32_t wind_net_checksum_add(uint32_t sum, const uint8_t *data, size_t length);
uint16_t wind_net_checksum_finish(uint32_t sum);
bool wind_net_checksum_verify(uint32_t sum);
uint32_t wind_net_pseudo_checksum(
    uint32_t source_ip,
    uint32_t destination_ip,
    uint8_t protocol,
    uint16_t length
);

int wind_net_eth_send(uint64_t destination_mac, uint16_t ethertype, const uint8_t *payload, size_t length);
int wind_net_ipv4_send_raw(
    uint64_t ethernet_destination,
    uint32_t source_ip,
    uint32_t destination_ip,
    uint8_t protocol,
    const uint8_t *payload,
    size_t length
);
int wind_net_ipv4_send(uint32_t destination_ip, uint8_t protocol, const uint8_t *payload, size_t length);
bool wind_net_route_mac(uint32_t destination_ip, uint64_t *mac_out);
bool wind_net_is_broadcast(uint32_t ip);
void wind_net_ethernet_input(const uint8_t *frame, size_t length);

int wind_arp_resolve(uint32_t ip, uint64_t *mac_out);
void wind_arp_input(const uint8_t *payload, size_t length);
void wind_arp_clear_cache(void);

void wind_ipv4_input(const uint8_t *packet, size_t length, uint64_t source_mac);
void wind_ipv4_deliver(uint32_t source_ip, uint32_t destination_ip, uint8_t protocol, const uint8_t *payload, size_t length, uint64_t source_mac);

void wind_icmp_input(uint32_t source_ip, uint32_t destination_ip, const uint8_t *payload, size_t length, uint64_t source_mac);
int wind_icmp_send_echo(
    uint32_t destination_ip,
    uint16_t identifier,
    uint16_t sequence,
    const uint8_t *payload,
    size_t length
);

void wind_udp_input(uint32_t source_ip, uint16_t source_port, uint32_t destination_ip, uint16_t destination_port, const uint8_t *payload, size_t length);
int wind_udp_send(
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
);

void wind_tcp_input(uint32_t source_ip, uint32_t destination_ip, const uint8_t *segment, size_t length);
void wind_tcp_timers(uint64_t now_ms);
uint64_t wind_tcp_next_timeout(uint64_t now_ms);
int wind_tcp_connect(struct WindSocket *socket);
int wind_tcp_send(struct WindSocket *socket, const uint8_t *data, size_t length);
int wind_tcp_recv(struct WindSocket *socket, uint8_t *buffer, size_t length);
int wind_tcp_close(struct WindSocket *socket);
int wind_udp_receive(
    struct WindSocket *socket,
    uint8_t *buffer,
    size_t capacity,
    uint32_t *source_ip,
    uint16_t *source_port
);
bool wind_udp_has_data(const struct WindSocket *socket);

void wind_dhcp_input(const uint8_t *payload, size_t length);

struct WindSocket *wind_socket_lookup(int fd);
int wind_socket_index_of(struct WindSocket *socket);
struct WindSocket *wind_socket_allocate(int type);
void wind_socket_reset(struct WindSocket *socket);
void wind_socket_reset_all(void);
struct WindSocket *wind_socket_find_udp(uint32_t destination_ip, uint16_t destination_port);
struct WindSocket *wind_socket_find_listener(uint32_t destination_ip, uint16_t destination_port);
struct WindSocket *wind_socket_find_tcp(uint32_t local_ip, uint16_t local_port, uint32_t peer_ip, uint16_t peer_port);
uint16_t wind_socket_allocate_port(int type);

#endif
