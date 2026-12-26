#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

struct WindArpEntry {
    bool valid;
    uint32_t ip;
    uint64_t mac;
    uint64_t expiry_ms;
};

static struct WindArpEntry wind_arp_cache[WIND_NET_ARP_CACHE_SIZE];
static uint32_t wind_arp_next_slot;
static bool wind_arp_resolving;

void wind_arp_clear_cache(void) {
    for (uint32_t index = 0; index < WIND_NET_ARP_CACHE_SIZE; index++) {
        wind_arp_cache[index].valid = false;
    }
    wind_arp_next_slot = 0;
    wind_arp_resolving = false;
}

static bool wind_arp_cache_lookup(uint32_t ip, uint64_t *mac_out) {
    uint64_t now = wind_net_now_ms();
    for (uint32_t index = 0; index < WIND_NET_ARP_CACHE_SIZE; index++) {
        struct WindArpEntry *entry = &wind_arp_cache[index];
        if (!entry->valid) {
            continue;
        }
        if (entry->expiry_ms <= now) {
            entry->valid = false;
            continue;
        }
        if (entry->ip == ip) {
            *mac_out = entry->mac;
            return true;
        }
    }
    return false;
}

static void wind_arp_cache_update(uint32_t ip, uint64_t mac) {
    if (ip == 0) {
        return;
    }
    uint64_t now = wind_net_now_ms();
    for (uint32_t index = 0; index < WIND_NET_ARP_CACHE_SIZE; index++) {
        struct WindArpEntry *entry = &wind_arp_cache[index];
        if (entry->valid && entry->ip == ip) {
            entry->mac = mac;
            entry->expiry_ms = now + WIND_NET_ARP_ENTRY_TTL_MS;
            return;
        }
    }
    for (uint32_t index = 0; index < WIND_NET_ARP_CACHE_SIZE; index++) {
        struct WindArpEntry *entry = &wind_arp_cache[index];
        if (!entry->valid || entry->expiry_ms <= now) {
            entry->valid = true;
            entry->ip = ip;
            entry->mac = mac;
            entry->expiry_ms = now + WIND_NET_ARP_ENTRY_TTL_MS;
            return;
        }
    }
    struct WindArpEntry *entry = &wind_arp_cache[wind_arp_next_slot % WIND_NET_ARP_CACHE_SIZE];
    wind_arp_next_slot++;
    entry->valid = true;
    entry->ip = ip;
    entry->mac = mac;
    entry->expiry_ms = now + WIND_NET_ARP_ENTRY_TTL_MS;
}

static int wind_arp_send(uint16_t operation, uint64_t destination_mac, uint64_t target_mac, uint32_t target_ip) {
    uint8_t packet[28];
    wind_memset(packet, 0, sizeof(packet));
    wind_write_be16(packet + 0, 1);
    wind_write_be16(packet + 2, WIND_ETHERTYPE_IPV4);
    packet[4] = 6;
    packet[5] = 4;
    wind_write_be16(packet + 6, operation);
    wind_write_mac(packet + 8, wind_net_local_mac);
    wind_write_be32(packet + 14, wind_net_local_ip);
    wind_write_mac(packet + 18, target_mac);
    wind_write_be32(packet + 24, target_ip);
    return wind_net_eth_send(destination_mac, WIND_ETHERTYPE_ARP, packet, sizeof(packet));
}

void wind_arp_input(const uint8_t *payload, size_t length) {
    if (length < 28) {
        return;
    }
    if (wind_read_be16(payload + 0) != 1 || wind_read_be16(payload + 2) != WIND_ETHERTYPE_IPV4) {
        return;
    }
    if (payload[4] != 6 || payload[5] != 4) {
        return;
    }
    uint16_t operation = wind_read_be16(payload + 6);
    if (operation != 1 && operation != 2) {
        return;
    }
    uint64_t sender_mac = wind_read_mac(payload + 8);
    uint32_t sender_ip = wind_read_be32(payload + 14);
    uint32_t target_ip = wind_read_be32(payload + 24);
    wind_arp_cache_update(sender_ip, sender_mac);
    if (operation == 1 && wind_net_local_ip != 0 && target_ip == wind_net_local_ip) {
        wind_arp_send(2, sender_mac, sender_mac, sender_ip);
    }
}

int wind_arp_resolve(uint32_t ip, uint64_t *mac_out) {
    if (mac_out == NULL || ip == 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (ip == 0xFFFFFFFFU || wind_net_is_broadcast(ip)) {
        *mac_out = 0xFFFFFFFFFFFFULL;
        return WIND_NET_OK;
    }
    if (wind_arp_cache_lookup(ip, mac_out)) {
        return WIND_NET_OK;
    }
    if (wind_net_local_ip == 0 || wind_arp_resolving) {
        return WIND_NET_ERR_NETWORK;
    }
    wind_arp_resolving = true;
    int result = WIND_NET_ERR_TIMEOUT;
    for (uint32_t attempt = 0; attempt < WIND_NET_ARP_RETRIES; attempt++) {
        wind_arp_send(1, 0xFFFFFFFFFFFFULL, 0, ip);
        uint64_t deadline = wind_net_now_ms() + WIND_NET_ARP_TIMEOUT_MS;
        for (;;) {
            if (wind_arp_cache_lookup(ip, mac_out)) {
                result = WIND_NET_OK;
                goto done;
            }
            uint64_t now = wind_net_now_ms();
            if (now >= deadline) {
                break;
            }
            wind_net_poll_once(deadline - now);
        }
    }
done:
    wind_arp_resolving = false;
    return result;
}
