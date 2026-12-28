// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef NIC_NAT_TEST_SUPPORT_H
#define NIC_NAT_TEST_SUPPORT_H

#include "./nic_nat_internal.h"
#include "./nic_test_support.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAT_GUEST_IP 0xC0A84C02U
#define NAT_GATEWAY_IP 0xC0A84C01U
#define NAT_NETMASK 0xFFFFFF00U
#define NAT_LOOPBACK_IP 0x7F000001U
#define NAT_TEST_RX_COUNT 32U
#define NAT_TEST_BUF_SIZE 1600U
#define NAT_TEST_TX_COUNT 32U
#define NAT_TEST_PAYLOAD_LIMIT 4096U

extern int nic_nat_test_failures;
void nic_nat_test_check(bool condition, const char *description);
int nic_nat_run_tcp_test(void);

struct NatTestState {
    Fixture_t fixture;
    uint64_t rx_consumed;
};
typedef struct NatTestState NatTestState_t;

static inline NicNatConfig_t make_nat_config(uint32_t dns_ip, uint16_t dns_port) {
    NicNatConfig_t config;
    memset(&config, 0, sizeof(config));
    config.mac_address = TEST_NIC_MAC;
    config.guest_ip = NAT_GUEST_IP;
    config.gateway_ip = NAT_GATEWAY_IP;
    config.netmask = NAT_NETMASK;
    config.dns_ip = dns_ip;
    config.dns_port = dns_port;
    return config;
}

static inline uint16_t find_free_port(int socket_type) {
    SOCKET handle = socket(AF_INET, socket_type, socket_type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP);
    if (handle == INVALID_SOCKET) {
        return 0;
    }
    struct sockaddr_in address = nat_sockaddr(0, 0);
    uint16_t port = 0;
    if (bind(handle, (const struct sockaddr *)&address, (host_socklen_t)sizeof(address)) == 0) {
        host_socklen_t length = (host_socklen_t)sizeof(address);
        if (getsockname(handle, (struct sockaddr *)&address, &length) == 0) {
            port = nat_sockaddr_port(&address);
        }
    }
    closesocket(handle);
    return port;
}

static inline bool start_nat_state(NatTestState_t *state, const NicNatConfig_t *config) {
    memset(state, 0, sizeof(*state));
    if (!fixture_setup(&state->fixture)) {
        return false;
    }
    if (!nic_backend_nat_init(&state->fixture.backend, config)) {
        fixture_teardown(&state->fixture);
        return false;
    }
    state->fixture.backend_initialized = true;
    nic_device_attach_backend(&state->fixture.nic, &state->fixture.backend);
    reset_and_configure(
        &state->fixture,
        NAT_TEST_RX_COUNT,
        NAT_TEST_BUF_SIZE,
        NAT_TEST_TX_COUNT,
        NIC_CTRL_BROADCAST
    );
    post_rx_descriptors(&state->fixture, 0, NAT_TEST_RX_COUNT, NAT_TEST_RX_COUNT, NAT_TEST_BUF_SIZE);
    state->rx_consumed = 0;
    return true;
}

static inline void repost_one_rx(NatTestState_t *state) {
    uint64_t tail = 0;
    nic_queue_read(&state->fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, &tail);
    uint32_t slot = (uint32_t)(tail % NAT_TEST_RX_COUNT);
    uint64_t address = TEST_RX_RING_BASE + (uint64_t)slot * NIC_DESCRIPTOR_SIZE;
    uint64_t buffer = TEST_RX_BUFFER_BASE + (uint64_t)slot * NAT_TEST_BUF_SIZE;
    write_descriptor(&state->fixture, address, buffer, 0);
    nic_queue_write(&state->fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, tail + 1);
}

static inline bool wait_nat_frame(
    NatTestState_t *state,
    uint8_t *frame,
    size_t capacity,
    size_t *frame_length,
    int timeout_ms
) {
    uint64_t deadline = nat_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uint64_t head = 0;
        nic_queue_read(&state->fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &head);
        if (head > state->rx_consumed) {
            uint64_t position = state->rx_consumed;
            uint32_t slot = (uint32_t)(position % NAT_TEST_RX_COUNT);
            uint64_t word0 = 0;
            uint64_t word1 = 0;
            read_descriptor(
                &state->fixture,
                TEST_RX_RING_BASE + (uint64_t)slot * NIC_DESCRIPTOR_SIZE,
                &word0,
                &word1
            );
            size_t length = (size_t)(word1 & NIC_DESC_W1_LEN_MASK);
            if (length > capacity) {
                length = capacity;
            }
            read_memory(&state->fixture, word0, frame, length);
            *frame_length = length;
            state->rx_consumed++;
            repost_one_rx(state);
            return true;
        }
        if (nat_now_ms() >= deadline) {
            return false;
        }
        host_sleep_ms(1);
    }
}

static inline void send_guest_frame(NatTestState_t *state, const uint8_t *frame, size_t length) {
    tx_submit_single(
        &state->fixture,
        NAT_TEST_TX_COUNT,
        NAT_TEST_BUF_SIZE,
        frame,
        length,
        NIC_DESC_W1_EOP
    );
}

struct ParsedEthernet {
    uint64_t destination_mac;
    uint64_t source_mac;
    uint16_t ethertype;
    const uint8_t *payload;
    size_t payload_length;
};

static inline bool parse_eth_no_fcs(const uint8_t *frame, size_t length, struct ParsedEthernet *view) {
    if (length < 14) {
        return false;
    }
    view->destination_mac = read_mac(frame);
    view->source_mac = read_mac(frame + 6);
    view->ethertype = nic_read_be16(frame + 12);
    view->payload = frame + 14;
    view->payload_length = length - 14;
    return true;
}

static inline size_t build_guest_udp(
    uint8_t *frame,
    uint64_t eth_dst,
    uint32_t src_ip,
    uint16_t src_port,
    uint32_t dst_ip,
    uint16_t dst_port,
    const uint8_t *payload,
    size_t payload_length
) {
    size_t total = 14 + 20 + 8 + payload_length;
    build_eth_frame(frame, eth_dst, TEST_NIC_MAC, NIC_ETHER_TYPE_IPV4, NULL, 0);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, (uint16_t)(20 + 8 + payload_length));
    nic_write_be16(ip + 4, 0x1001);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 17;
    nic_write_be32(ip + 12, src_ip);
    nic_write_be32(ip + 16, dst_ip);
    uint8_t *udp = ip + 20;
    nic_write_be16(udp + 0, src_port);
    nic_write_be16(udp + 2, dst_port);
    nic_write_be16(udp + 4, (uint16_t)(8 + payload_length));
    nic_write_be16(udp + 6, 0);
    if (payload_length > 0) {
        memcpy(udp + 8, payload, payload_length);
    }
    nic_frame_insert_checksum(frame, total, NIC_CHECKSUM_UDP, 14, 14 + 20 + 6);
    return total;
}

static inline size_t build_guest_icmp(
    uint8_t *frame,
    uint32_t src_ip,
    uint32_t dst_ip,
    uint8_t type,
    uint16_t identifier,
    uint16_t sequence,
    const uint8_t *payload,
    size_t payload_length
) {
    size_t total = 14 + 20 + 8 + payload_length;
    build_eth_frame(frame, NAT_GATEWAY_MAC, TEST_NIC_MAC, NIC_ETHER_TYPE_IPV4, NULL, 0);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, (uint16_t)(20 + 8 + payload_length));
    nic_write_be16(ip + 4, 0x2002);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 1;
    nic_write_be32(ip + 12, src_ip);
    nic_write_be32(ip + 16, dst_ip);
    uint8_t *icmp = ip + 20;
    icmp[0] = type;
    icmp[1] = 0;
    nic_write_be16(icmp + 2, 0);
    nic_write_be16(icmp + 4, identifier);
    nic_write_be16(icmp + 6, sequence);
    if (payload_length > 0) {
        memcpy(icmp + 8, payload, payload_length);
    }
    nic_write_be16(icmp + 2, nic_icmp_checksum(icmp, 8 + payload_length));
    nic_write_be16(ip + 10, nic_ipv4_checksum(ip, 20));
    return total;
}

static inline size_t build_guest_tcp(
    uint8_t *frame,
    uint32_t src_ip,
    uint16_t src_port,
    uint32_t dst_ip,
    uint16_t dst_port,
    uint32_t sequence,
    uint32_t acknowledgement,
    uint8_t flags,
    uint16_t window,
    const uint8_t *options,
    size_t option_length,
    const uint8_t *payload,
    size_t payload_length
) {
    size_t header_length = 20 + option_length;
    size_t total = 14 + 20 + header_length + payload_length;
    build_eth_frame(frame, NAT_GATEWAY_MAC, TEST_NIC_MAC, NIC_ETHER_TYPE_IPV4, NULL, 0);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, (uint16_t)(20 + header_length + payload_length));
    nic_write_be16(ip + 4, 0x3003);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 6;
    nic_write_be32(ip + 12, src_ip);
    nic_write_be32(ip + 16, dst_ip);
    uint8_t *tcp = ip + 20;
    memset(tcp, 0, header_length);
    nic_write_be16(tcp + 0, src_port);
    nic_write_be16(tcp + 2, dst_port);
    nic_write_be32(tcp + 4, sequence);
    nic_write_be32(tcp + 8, acknowledgement);
    tcp[12] = (uint8_t)((header_length / 4U) << 4);
    tcp[13] = flags;
    nic_write_be16(tcp + 14, window);
    if (option_length > 0) {
        memcpy(tcp + 20, options, option_length);
    }
    if (payload_length > 0) {
        memcpy(tcp + header_length, payload, payload_length);
    }
    nic_frame_insert_checksum(frame, total, NIC_CHECKSUM_TCP, 14, 14 + 20 + 16);
    return total;
}

static inline size_t build_dhcp_payload(
    uint8_t *dhcp,
    uint8_t message_type,
    bool has_requested_ip,
    uint32_t requested_ip
) {
    memset(dhcp, 0, 300);
    dhcp[0] = 1;
    dhcp[1] = 1;
    dhcp[2] = 6;
    nic_write_be32(dhcp + 4, 0x11223344U);
    uint8_t client_mac[6] = {
        (uint8_t)(TEST_NIC_MAC >> 40), (uint8_t)(TEST_NIC_MAC >> 32), (uint8_t)(TEST_NIC_MAC >> 24),
        (uint8_t)(TEST_NIC_MAC >> 16), (uint8_t)(TEST_NIC_MAC >> 8), (uint8_t)TEST_NIC_MAC
    };
    memcpy(dhcp + 28, client_mac, sizeof(client_mac));
    dhcp[236] = 99;
    dhcp[237] = 130;
    dhcp[238] = 83;
    dhcp[239] = 99;
    size_t offset = 240;
    dhcp[offset++] = 53;
    dhcp[offset++] = 1;
    dhcp[offset++] = message_type;
    if (has_requested_ip) {
        dhcp[offset++] = 50;
        dhcp[offset++] = 4;
        nic_write_be32(dhcp + offset, requested_ip);
        offset += 4;
        dhcp[offset++] = 54;
        dhcp[offset++] = 4;
        nic_write_be32(dhcp + offset, NAT_GATEWAY_IP);
        offset += 4;
    }
    dhcp[offset++] = 255;
    return offset;
}

static inline bool dhcp_find_option(const uint8_t *payload, size_t length, uint8_t code, const uint8_t **value, uint8_t *value_length) {
    size_t offset = 240;
    while (offset < length) {
        uint8_t current = payload[offset++];
        if (current == 0) {
            continue;
        }
        if (current == 255) {
            return false;
        }
        if (offset >= length) {
            return false;
        }
        uint8_t option_length = payload[offset++];
        if (offset + option_length > length) {
            return false;
        }
        if (current == code) {
            *value = payload + offset;
            *value_length = option_length;
            return true;
        }
        offset += option_length;
    }
    return false;
}

#endif
