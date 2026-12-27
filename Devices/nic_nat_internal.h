#ifndef NIC_NAT_INTERNAL_H
#define NIC_NAT_INTERNAL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef FD_SETSIZE
#define FD_SETSIZE 512
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "./nic_backend.h"
#include "./nic_proto.h"

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define NAT_GATEWAY_MAC 0x0200000000FEULL
#define NAT_TX_QUEUE_CAPACITY 64U
#define NAT_TX_FRAME_CAPACITY 1600U
#define NAT_MAX_UDP_FLOWS 32U
#define NAT_MAX_TCP_FLOWS 16U
#define NAT_MAX_TCP_LISTENERS 16U
#define NAT_MAX_UDP_LISTENERS 16U
#define NAT_ICMP_QUEUE_CAPACITY 8U
#define NAT_ICMP_MAX_DATA 1024U

#define NAT_TCP_BUFFER_SIZE 65536U
#define NAT_TCP_MSS 1460U
#define NAT_TCP_WINDOW 65535U
#define NAT_UDP_FLOW_TIMEOUT_MS 60000ULL
#define NAT_DNS_TIMEOUT_MS 5000ULL
#define NAT_TCP_IDLE_TIMEOUT_MS 120000ULL
#define NAT_TCP_CONNECT_TIMEOUT_MS 10000ULL
#define NAT_TCP_RTO_INITIAL_MS 200ULL
#define NAT_TCP_RTO_MAX_MS 4000ULL
#define NAT_TCP_FIN_WAIT_MS 15000ULL

#define NAT_TCP_FLAG_FIN 0x01U
#define NAT_TCP_FLAG_SYN 0x02U
#define NAT_TCP_FLAG_RST 0x04U
#define NAT_TCP_FLAG_PSH 0x08U
#define NAT_TCP_FLAG_ACK 0x10U

struct NatFrameView {
    uint64_t destination_mac;
    uint64_t source_mac;
    uint16_t ethertype;
    const uint8_t *payload;
    size_t payload_length;
};

struct NatIpv4View {
    uint32_t source_ip;
    uint32_t destination_ip;
    uint8_t protocol;
    uint8_t ttl;
    uint16_t identification;
    uint16_t fragment_field;
    bool fragmented;
    const uint8_t *payload;
    size_t payload_length;
};

struct NatUdpView {
    uint16_t source_port;
    uint16_t destination_port;
    const uint8_t *payload;
    size_t payload_length;
};

struct NatTcpView {
    uint16_t source_port;
    uint16_t destination_port;
    uint32_t sequence;
    uint32_t acknowledgement;
    uint8_t flags;
    uint16_t window;
    size_t header_length;
    const uint8_t *payload;
    size_t payload_length;
};

typedef struct NatIcmpRequest {
    uint32_t remote_ip;
    uint32_t guest_ip;
    uint16_t identifier;
    uint16_t sequence;
    uint16_t data_length;
    uint8_t data[NAT_ICMP_MAX_DATA];
} NatIcmpRequest;

struct NatUdpFlow {
    bool used;
    bool shared_listener;
    bool dns_proxy;
    SOCKET socket;
    uint32_t guest_ip;
    uint16_t guest_port;
    uint32_t remote_ip;
    uint16_t remote_port;
    struct sockaddr_in host_peer;
    bool has_host_peer;
    uint64_t last_activity_ms;
    uint64_t expiry_ms;
};
typedef struct NatUdpFlow NatUdpFlow_t;

struct NatUdpListener {
    bool used;
    SOCKET socket;
    uint32_t guest_ip;
    uint16_t guest_port;
    uint16_t host_port;
};
typedef struct NatUdpListener NatUdpListener_t;

struct NatTcpListener {
    bool used;
    SOCKET socket;
    uint32_t guest_ip;
    uint16_t guest_port;
    uint16_t host_port;
};
typedef struct NatTcpListener NatTcpListener_t;

struct NatTcpFlow {
    bool used;
    bool guest_initiated;
    bool established;
    bool syn_acked;
    bool host_connected;
    bool host_connecting;
    bool host_eof;
    bool guest_fin_received;
    bool host_shutdown_send;
    bool fin_sent;
    bool fin_acked;
    SOCKET host_socket;
    uint32_t guest_ip;
    uint16_t guest_port;
    uint32_t remote_ip;
    uint16_t remote_port;
    uint32_t guest_expected_seq;
    uint32_t guest_window;
    uint32_t last_advertised_window;
    uint32_t proxy_isn;
    uint32_t send_una;
    uint8_t send_data[NAT_TCP_BUFFER_SIZE];
    size_t send_length;
    size_t send_sent;
    uint32_t fin_seq;
    uint8_t to_host[NAT_TCP_BUFFER_SIZE];
    size_t to_host_length;
    uint64_t retransmit_deadline_ms;
    uint32_t rto_ms;
    uint64_t last_activity_ms;
    uint64_t connect_start_ms;
    uint64_t idle_deadline_ms;
};
typedef struct NatTcpFlow NatTcpFlow_t;

struct NatContext {
    NicBackend_t *backend;
    NicNatConfig_t config;
    uint64_t guest_mac;
    uint64_t gateway_mac;
    uint32_t upstream_dns_ip;
    uint16_t upstream_dns_port;

    CRITICAL_SECTION queue_lock;
    uint8_t tx_frames[NAT_TX_QUEUE_CAPACITY][NAT_TX_FRAME_CAPACITY];
    size_t tx_lengths[NAT_TX_QUEUE_CAPACITY];
    size_t tx_head;
    size_t tx_tail;
    size_t tx_count;
    volatile LONG stopping;

    SOCKET wake_receiver;
    SOCKET wake_sender;
    struct sockaddr_in wake_address;
    uint16_t wake_port;

    HANDLE worker_thread;

    NatUdpFlow_t udp_flows[NAT_MAX_UDP_FLOWS];
    NatUdpListener_t udp_listeners[NAT_MAX_UDP_LISTENERS];
    NatTcpFlow_t tcp_flows[NAT_MAX_TCP_FLOWS];
    NatTcpListener_t tcp_listeners[NAT_MAX_TCP_LISTENERS];

    volatile LONG ip_id_counter;
    volatile LONG tcp_isn_counter;

    CRITICAL_SECTION icmp_lock;
    CONDITION_VARIABLE icmp_condition;
    NatIcmpRequest icmp_requests[NAT_ICMP_QUEUE_CAPACITY];
    size_t icmp_head;
    size_t icmp_tail;
    size_t icmp_count;
    volatile LONG icmp_stopping;
    HANDLE icmp_thread;
};
typedef struct NatContext NatContext_t;

bool nat_validate_config(const NicNatConfig_t *config);
bool nat_dns_upstream_shadowed(const NicNatConfig_t *config);
bool nat_resolve_upstream_dns(NatContext_t *context);
struct sockaddr_in nat_sockaddr(uint32_t ip_host_order, uint16_t port);
uint32_t nat_sockaddr_ip(const struct sockaddr_in *address);
uint16_t nat_sockaddr_port(const struct sockaddr_in *address);
bool nat_set_nonblocking(SOCKET socket_handle);
uint64_t nat_now_ms(void);

void nat_emit_ethernet(
    NatContext_t *context,
    uint64_t destination_mac,
    uint64_t source_mac,
    uint16_t ethertype,
    const uint8_t *payload,
    size_t length
);
void nat_emit_arp_reply(
    NatContext_t *context,
    const uint8_t *request_payload,
    size_t request_length,
    uint64_t requester_mac
);
bool nat_emit_ipv4_udp(
    NatContext_t *context,
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
);
bool nat_emit_ipv4_udp_ethernet(
    NatContext_t *context,
    uint64_t destination_mac,
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
);
bool nat_emit_ipv4_tcp(
    NatContext_t *context,
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    uint32_t sequence,
    uint32_t acknowledgement,
    uint8_t flags,
    uint16_t window,
    const uint8_t *options,
    size_t option_length,
    const uint8_t *payload,
    size_t length
);
bool nat_emit_ipv4_icmp(
    NatContext_t *context,
    uint32_t source_ip,
    uint32_t destination_ip,
    const uint8_t *icmp_message,
    size_t length
);

bool nat_parse_ethernet(const uint8_t *frame, size_t length, struct NatFrameView *view);
bool nat_parse_ipv4(const uint8_t *packet, size_t length, struct NatIpv4View *view);
bool nat_parse_udp(const uint8_t *packet, size_t length, struct NatUdpView *view);
bool nat_parse_tcp(const uint8_t *packet, size_t length, struct NatTcpView *view);

bool nat_send_wire_frame(NatContext_t *context, uint8_t *frame, size_t payload_length);

bool nat_handle_arp(NatContext_t *context, const struct NatFrameView *frame);
void nat_handle_dhcp(NatContext_t *context, const struct NatIpv4View *ip, const struct NatUdpView *udp);

void nat_handle_udp_guest(NatContext_t *context, const struct NatIpv4View *ip, const struct NatUdpView *udp);
void nat_handle_dns_query(NatContext_t *context, const struct NatIpv4View *ip, const struct NatUdpView *udp);
void nat_process_udp_sockets(
    NatContext_t *context,
    fd_set *read_set
);
uint64_t nat_udp_next_timeout(const NatContext_t *context, uint64_t now_ms);
void nat_process_udp_timers(NatContext_t *context, uint64_t now_ms);
void nat_close_all_udp(NatContext_t *context);
bool nat_open_udp_listener(
    NatContext_t *context,
    const NicPortMapping_t *mapping,
    size_t *listener_index,
    int *last_error
);

void nat_handle_tcp_guest(NatContext_t *context, const struct NatIpv4View *ip, const struct NatTcpView *tcp);
void nat_process_tcp_sockets(
    NatContext_t *context,
    fd_set *read_set,
    fd_set *write_set,
    fd_set *except_set
);
void nat_add_tcp_select_sets(NatContext_t *context, fd_set *read_set, fd_set *write_set, fd_set *except_set);
uint64_t nat_tcp_next_timeout(const NatContext_t *context, uint64_t now_ms);
void nat_process_tcp_timers(NatContext_t *context, uint64_t now_ms);
void nat_close_all_tcp(NatContext_t *context);
bool nat_open_tcp_listener(
    NatContext_t *context,
    const NicPortMapping_t *mapping,
    size_t *listener_index,
    int *last_error
);

void nat_handle_local_icmp(NatContext_t *context, const struct NatIpv4View *ip);
void nat_send_external_icmp(NatContext_t *context, const struct NatIpv4View *ip);
bool nat_icmp_worker_init(NatContext_t *context);
void nat_icmp_worker_shutdown(NatContext_t *context);

#endif
