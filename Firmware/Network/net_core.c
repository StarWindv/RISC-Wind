#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_nic.h"
#include "./wind_net.h"
#include "./net_internal.h"

#define WIND_IPV4_HEADER_SIZE 20U
#define WIND_IPV4_MAX_PAYLOAD 65515U
#define WIND_IPV4_FRAGMENT_PAYLOAD 1480U
#define WIND_IPV4_REASSEMBLY_SLOTS 2U
#define WIND_IPV4_REASSEMBLY_TIMEOUT_MS 30000ULL

struct WindIpv4Reassembly {
    bool used;
    uint32_t source_ip;
    uint32_t destination_ip;
    uint16_t identification;
    uint8_t protocol;
    uint32_t expected_length;
    uint32_t received_bytes;
    uint32_t max_end;
    bool has_last;
    uint64_t expiry_ms;
    uint8_t data[65536];
    uint8_t bitmap[65536 / 8];
};

uint64_t wind_net_local_mac;
uint32_t wind_net_local_ip;
uint32_t wind_net_netmask;
uint32_t wind_net_gateway;
uint32_t wind_net_dns;
uint64_t wind_net_ip_id;
bool wind_net_initialized;

static struct WindIpv4Reassembly wind_reassembly[WIND_IPV4_REASSEMBLY_SLOTS];
static uint8_t wind_tx_frame[WIND_NET_MAX_FRAME];

uint32_t wind_net_checksum_add(uint32_t sum, const uint8_t *data, size_t length) {
    size_t index = 0;
    while (index + 1 < length) {
        sum += ((uint32_t)data[index] << 8) | (uint32_t)data[index + 1];
        index += 2;
    }
    if (index < length) {
        sum += (uint32_t)data[index] << 8;
    }
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return sum;
}

uint16_t wind_net_checksum_finish(uint32_t sum) {
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFU);
}

bool wind_net_checksum_verify(uint32_t sum) {
    return wind_net_checksum_finish(sum) == 0;
}

uint32_t wind_net_pseudo_checksum(
    uint32_t source_ip,
    uint32_t destination_ip,
    uint8_t protocol,
    uint16_t length
) {
    uint8_t pseudo[12];
    wind_write_be32(pseudo, source_ip);
    wind_write_be32(pseudo + 4, destination_ip);
    pseudo[8] = 0;
    pseudo[9] = protocol;
    wind_write_be16(pseudo + 10, length);
    return wind_net_checksum_add(0, pseudo, sizeof(pseudo));
}

uint64_t wind_net_now_ms(void) {
    uint64_t base = wind_mmio_base_get();
    uint64_t frequency = *(volatile uint64_t *)(uintptr_t)(base + 0x1000ULL);
    if (frequency == 0) {
        frequency = 1000000ULL;
    }
    uint64_t ticks = *(volatile uint64_t *)(uintptr_t)(base + 0x1010ULL);
    return (ticks / frequency) * 1000ULL + ((ticks % frequency) * 1000ULL) / frequency;
}

int wind_net_init(void) {
    if (wind_net_initialized) {
        return WIND_NET_OK;
    }
    if (wind_nic_init(0) != 0) {
        return WIND_NET_ERR_NETWORK;
    }
    wind_net_local_mac = wind_nic_mac_address();
    wind_net_local_ip = 0;
    wind_net_netmask = 0;
    wind_net_gateway = 0;
    wind_net_dns = 0;
    wind_net_ip_id = 1;
    for (uint32_t index = 0; index < WIND_IPV4_REASSEMBLY_SLOTS; index++) {
        wind_reassembly[index].used = false;
    }
    wind_socket_reset_all();
    wind_arp_clear_cache();
    wind_net_initialized = true;
    return WIND_NET_OK;
}

void wind_net_set_config(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns) {
    wind_net_local_ip = ip;
    wind_net_netmask = netmask;
    wind_net_gateway = gateway;
    wind_net_dns = dns;
}

void wind_net_get_config(uint32_t *ip, uint32_t *netmask, uint32_t *gateway, uint32_t *dns) {
    if (ip != NULL) {
        *ip = wind_net_local_ip;
    }
    if (netmask != NULL) {
        *netmask = wind_net_netmask;
    }
    if (gateway != NULL) {
        *gateway = wind_net_gateway;
    }
    if (dns != NULL) {
        *dns = wind_net_dns;
    }
}

uint64_t wind_net_mac_address(void) {
    return wind_net_local_mac;
}

bool wind_net_is_broadcast(uint32_t ip) {
    if (ip == 0xFFFFFFFFU) {
        return true;
    }
    if (wind_net_netmask != 0 && wind_net_local_ip != 0) {
        uint32_t broadcast = (wind_net_local_ip & wind_net_netmask) | ~wind_net_netmask;
        if (ip == broadcast) {
            return true;
        }
    }
    return false;
}

int wind_net_eth_send(uint64_t destination_mac, uint16_t ethertype, const uint8_t *payload, size_t length) {
    if (!wind_net_initialized || length > 1518 - 14) {
        return WIND_NET_ERR_INVALID;
    }
    wind_write_mac(wind_tx_frame, destination_mac);
    wind_write_mac(wind_tx_frame + 6, wind_net_local_mac);
    wind_write_be16(wind_tx_frame + 12, ethertype);
    if (length > 0) {
        wind_memcpy(wind_tx_frame + 14, payload, length);
    }
    int result = wind_nic_send(wind_tx_frame, 14 + length);
    return result == 0 ? WIND_NET_OK : WIND_NET_ERR_NETWORK;
}

int wind_net_ipv4_send_raw(
    uint64_t ethernet_destination,
    uint32_t source_ip,
    uint32_t destination_ip,
    uint8_t protocol,
    const uint8_t *payload,
    size_t length
) {
    if (length > WIND_IPV4_MAX_PAYLOAD) {
        return WIND_NET_ERR_INVALID;
    }
    uint16_t identification = (uint16_t)(wind_net_ip_id++);
    size_t offset = 0;
    while (offset < length || (length == 0 && offset == 0)) {
        size_t chunk = length - offset;
        bool more = false;
        if (chunk > WIND_IPV4_FRAGMENT_PAYLOAD) {
            chunk = WIND_IPV4_FRAGMENT_PAYLOAD;
            more = true;
        }
        uint8_t header[WIND_IPV4_HEADER_SIZE];
        wind_memset(header, 0, sizeof(header));
        header[0] = 0x45;
        wind_write_be16(header + 2, (uint16_t)(WIND_IPV4_HEADER_SIZE + chunk));
        wind_write_be16(header + 4, identification);
        uint16_t fragment = (uint16_t)((offset / 8U) & 0x1FFFU);
        if (more) {
            fragment |= 0x2000U;
        } else if (offset == 0) {
            fragment |= 0x4000U;
        }
        wind_write_be16(header + 6, fragment);
        header[8] = 64;
        header[9] = protocol;
        wind_write_be32(header + 12, source_ip);
        wind_write_be32(header + 16, destination_ip);
        wind_write_be16(header + 10, wind_net_checksum_finish(wind_net_checksum_add(0, header, sizeof(header))));
        if (length > 0 && offset + chunk > length) {
            chunk = length - offset;
        }
        wind_memcpy(wind_tx_frame + 14, header, sizeof(header));
        if (chunk > 0 && payload != NULL) {
            wind_memcpy(wind_tx_frame + 14 + sizeof(header), payload + offset, chunk);
        }
        wind_write_be16(wind_tx_frame + 12, WIND_ETHERTYPE_IPV4);
        wind_write_mac(wind_tx_frame, ethernet_destination);
        wind_write_mac(wind_tx_frame + 6, wind_net_local_mac);
        int result = wind_nic_send(wind_tx_frame, 14 + sizeof(header) + chunk);
        if (result != 0) {
            return WIND_NET_ERR_NETWORK;
        }
        offset += chunk;
        if (length == 0) {
            break;
        }
    }
    return WIND_NET_OK;
}

bool wind_net_route_mac(uint32_t destination_ip, uint64_t *mac_out) {
    if (wind_net_is_broadcast(destination_ip)) {
        *mac_out = 0xFFFFFFFFFFFFULL;
        return true;
    }
    uint32_t next_hop = destination_ip;
    if (wind_net_netmask != 0
        && (destination_ip & wind_net_netmask) != (wind_net_local_ip & wind_net_netmask)) {
        next_hop = wind_net_gateway;
    }
    if (next_hop == 0) {
        return false;
    }
    return wind_arp_resolve(next_hop, mac_out) == WIND_NET_OK;
}

int wind_net_ipv4_send(uint32_t destination_ip, uint8_t protocol, const uint8_t *payload, size_t length) {
    if (wind_net_local_ip == 0) {
        return WIND_NET_ERR_NETWORK;
    }
    uint64_t destination_mac = 0;
    if (!wind_net_route_mac(destination_ip, &destination_mac)) {
        return WIND_NET_ERR_NETWORK;
    }
    return wind_net_ipv4_send_raw(
        destination_mac,
        wind_net_local_ip,
        destination_ip,
        protocol,
        payload,
        length
    );
}

static void wind_ipv4_reassembly_timers(uint64_t now_ms) {
    for (uint32_t index = 0; index < WIND_IPV4_REASSEMBLY_SLOTS; index++) {
        if (wind_reassembly[index].used && wind_reassembly[index].expiry_ms <= now_ms) {
            wind_reassembly[index].used = false;
        }
    }
}

static void wind_ipv4_reassembly_handle(
    uint32_t source_ip,
    uint32_t destination_ip,
    uint8_t protocol,
    uint16_t identification,
    uint16_t fragment_field,
    const uint8_t *payload,
    size_t length
) {
    uint32_t offset = (uint32_t)(fragment_field & 0x1FFFU) * 8U;
    bool more = (fragment_field & 0x2000U) != 0;
    if (length == 0 || offset > WIND_IPV4_MAX_PAYLOAD || length > WIND_IPV4_MAX_PAYLOAD - offset) {
        return;
    }
    uint64_t now = wind_net_now_ms();
    wind_ipv4_reassembly_timers(now);
    struct WindIpv4Reassembly *slot = NULL;
    for (uint32_t index = 0; index < WIND_IPV4_REASSEMBLY_SLOTS; index++) {
        struct WindIpv4Reassembly *candidate = &wind_reassembly[index];
        if (candidate->used
            && candidate->source_ip == source_ip
            && candidate->destination_ip == destination_ip
            && candidate->protocol == protocol
            && candidate->identification == identification) {
            slot = candidate;
            break;
        }
    }
    if (slot == NULL) {
        for (uint32_t index = 0; index < WIND_IPV4_REASSEMBLY_SLOTS; index++) {
            if (!wind_reassembly[index].used) {
                slot = &wind_reassembly[index];
                break;
            }
        }
        if (slot == NULL) {
            slot = &wind_reassembly[0];
        }
        wind_memset(slot, 0, sizeof(*slot));
        slot->used = true;
        slot->source_ip = source_ip;
        slot->destination_ip = destination_ip;
        slot->protocol = protocol;
        slot->identification = identification;
        slot->expiry_ms = now + WIND_IPV4_REASSEMBLY_TIMEOUT_MS;
    }
    if (slot->has_last && offset + length > slot->expected_length) {
        slot->used = false;
        return;
    }
    if (!more) {
        uint32_t expected = offset + (uint32_t)length;
        if (slot->max_end > expected) {
            slot->used = false;
            return;
        }
        slot->expected_length = expected;
        slot->has_last = true;
    }
    if (offset + length > WIND_IPV4_MAX_PAYLOAD) {
        slot->used = false;
        return;
    }
    wind_memcpy(slot->data + offset, payload, length);
    for (uint32_t byte = offset; byte < offset + (uint32_t)length; byte++) {
        uint32_t bit = byte / 8U;
        uint8_t mask = (uint8_t)(1U << (byte % 8U));
        if ((slot->bitmap[bit] & mask) == 0) {
            slot->bitmap[bit] |= mask;
            slot->received_bytes++;
        }
    }
    if (offset + (uint32_t)length > slot->max_end) {
        slot->max_end = offset + (uint32_t)length;
    }
    if (slot->has_last && slot->received_bytes >= slot->expected_length) {
        uint32_t complete_length = slot->expected_length;
        slot->used = false;
        wind_ipv4_deliver(source_ip, destination_ip, protocol, slot->data, complete_length, 0);
    }
}

void wind_ipv4_input(const uint8_t *packet, size_t length, uint64_t source_mac) {
    if (length < WIND_IPV4_HEADER_SIZE || (packet[0] >> 4) != 4) {
        return;
    }
    size_t header_length = (size_t)(packet[0] & 0x0FU) * 4U;
    if (header_length < WIND_IPV4_HEADER_SIZE || header_length > length) {
        return;
    }
    size_t total_length = wind_read_be16(packet + 2);
    if (total_length < header_length || total_length > length) {
        return;
    }
    if (!wind_net_checksum_verify(wind_net_checksum_add(0, packet, header_length))) {
        return;
    }
    uint32_t source_ip = wind_read_be32(packet + 12);
    uint32_t destination_ip = wind_read_be32(packet + 16);
    uint8_t protocol = packet[9];
    uint16_t identification = wind_read_be16(packet + 4);
    uint16_t fragment_field = wind_read_be16(packet + 6);
    const uint8_t *payload = packet + header_length;
    size_t payload_length = total_length - header_length;
    if ((fragment_field & 0x3FFFU) != 0) {
        wind_ipv4_reassembly_handle(
            source_ip,
            destination_ip,
            protocol,
            identification,
            fragment_field,
            payload,
            payload_length
        );
        return;
    }
    wind_ipv4_deliver(source_ip, destination_ip, protocol, payload, payload_length, source_mac);
}

void wind_ipv4_deliver(
    uint32_t source_ip,
    uint32_t destination_ip,
    uint8_t protocol,
    const uint8_t *payload,
    size_t length,
    uint64_t source_mac
) {
    bool for_us = destination_ip == wind_net_local_ip
        || wind_net_is_broadcast(destination_ip)
        || destination_ip == 0xFFFFFFFFU;
    if (!for_us) {
        return;
    }
    if (protocol == WIND_IP_PROTOCOL_ICMP) {
        wind_icmp_input(source_ip, destination_ip, payload, length, source_mac);
    } else if (protocol == WIND_IP_PROTOCOL_UDP) {
        if (length < 8) {
            return;
        }
        uint16_t source_port = wind_read_be16(payload);
        uint16_t destination_port = wind_read_be16(payload + 2);
        uint16_t udp_length = wind_read_be16(payload + 4);
        if (udp_length < 8 || udp_length > length) {
            return;
        }
        uint16_t checksum = wind_read_be16(payload + 6);
        if (checksum != 0) {
            uint32_t sum = wind_net_pseudo_checksum(source_ip, destination_ip, WIND_IP_PROTOCOL_UDP, udp_length);
            sum = wind_net_checksum_add(sum, payload, udp_length);
            if (!wind_net_checksum_verify(sum)) {
                return;
            }
        }
        if (destination_port == 68) {
            wind_dhcp_input(payload + 8, udp_length - 8);
        }
        wind_udp_input(source_ip, source_port, destination_ip, destination_port, payload + 8, udp_length - 8);
    } else if (protocol == WIND_IP_PROTOCOL_TCP) {
        if (length < 20) {
            return;
        }
        size_t header_length = (size_t)(payload[12] >> 4) * 4U;
        if (header_length < 20 || header_length > length) {
            return;
        }
        uint32_t sum = wind_net_pseudo_checksum(source_ip, destination_ip, WIND_IP_PROTOCOL_TCP, (uint16_t)length);
        sum = wind_net_checksum_add(sum, payload, length);
        if (!wind_net_checksum_verify(sum)) {
            return;
        }
        wind_tcp_input(source_ip, destination_ip, payload, length);
    }
}

void wind_net_ethernet_input(const uint8_t *frame, size_t length) {
    if (length < 14) {
        return;
    }
    uint16_t ethertype = wind_read_be16(frame + 12);
    const uint8_t *payload = frame + 14;
    size_t payload_length = length - 14;
    if (ethertype == WIND_ETHERTYPE_ARP) {
        wind_arp_input(payload, payload_length);
    } else if (ethertype == WIND_ETHERTYPE_IPV4) {
        wind_ipv4_input(payload, payload_length, 0);
    }
}

int wind_net_poll_events(void) {
    wind_nic_irq_ack();
    int processed = 0;
    static uint8_t frame[WIND_NET_MAX_FRAME];
    for (;;) {
        size_t length = 0;
        int result = wind_nic_receive(frame, sizeof(frame), &length);
        if (result != 1) {
            break;
        }
        processed++;
        wind_net_ethernet_input(frame, length);
    }
    uint64_t now = wind_net_now_ms();
    wind_tcp_timers(now);
    wind_ipv4_reassembly_timers(now);
    return processed;
}

static uint64_t wind_net_arm_timer(uint64_t timeout_ms, uint64_t *saved_enable) {
    uint64_t base = wind_mmio_base_get();
    volatile uint64_t *clock_frequency = (volatile uint64_t *)(uintptr_t)(base + 0x1000ULL);
    volatile uint64_t *clock_control = (volatile uint64_t *)(uintptr_t)(base + 0x1008ULL);
    volatile uint64_t *clock_ticks = (volatile uint64_t *)(uintptr_t)(base + 0x1010ULL);
    volatile uint64_t *clock_compare = (volatile uint64_t *)(uintptr_t)(base + 0x1018ULL);
    volatile uint64_t *intc_enable = (volatile uint64_t *)(uintptr_t)(base + 0x3008ULL);
    volatile uint64_t *intc_clear = (volatile uint64_t *)(uintptr_t)(base + 0x3010ULL);
    uint64_t frequency = *clock_frequency;
    if (frequency == 0) {
        frequency = 1000000ULL;
    }
    *clock_control = (*clock_control | 4ULL);
    *saved_enable = *intc_enable;
    *intc_enable = (1ULL << 0) | (1ULL << 5);
    *intc_clear = 1ULL;
    uint64_t delta = (timeout_ms * frequency + 999ULL) / 1000ULL;
    if (delta == 0) {
        delta = 1;
    }
    *clock_compare = *clock_ticks + delta;
    return 0;
}

static void wind_net_disarm_timer(uint64_t saved_enable) {
    uint64_t base = wind_mmio_base_get();
    volatile uint64_t *clock_compare = (volatile uint64_t *)(uintptr_t)(base + 0x1018ULL);
    volatile uint64_t *intc_enable = (volatile uint64_t *)(uintptr_t)(base + 0x3008ULL);
    volatile uint64_t *intc_clear = (volatile uint64_t *)(uintptr_t)(base + 0x3010ULL);
    *clock_compare = 0xFFFFFFFFFFFFFFFFULL;
    *intc_clear = 1ULL;
    *intc_enable = saved_enable;
}

bool wind_net_poll_once(uint64_t timeout_ms) {
    if (wind_net_poll_events() > 0) {
        return true;
    }
    if (timeout_ms == 0) {
        return false;
    }
    uint64_t wait = timeout_ms;
    uint64_t next = wind_tcp_next_timeout(wind_net_now_ms());
    if (next < wait) {
        wait = next;
    }
    if (wait == 0) {
        wind_tcp_timers(wind_net_now_ms());
        return true;
    }
    if (wait == WIND_NET_NO_TIMEOUT) {
        uint64_t base = wind_mmio_base_get();
        volatile uint64_t *intc_enable = (volatile uint64_t *)(uintptr_t)(base + 0x3008ULL);
        uint64_t saved = *intc_enable;
        *intc_enable = (1ULL << 5);
        wind_nic_wait_interrupt();
        *intc_enable = saved;
        return wind_net_poll_events() > 0;
    }
    uint64_t saved_enable = 0;
    wind_net_arm_timer(wait, &saved_enable);
    wind_nic_wait_interrupt();
    wind_net_disarm_timer(saved_enable);
    wind_net_poll_events();
    return true;
}
