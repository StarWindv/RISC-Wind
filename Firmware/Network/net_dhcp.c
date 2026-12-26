#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

#define WIND_DHCP_MAGIC_OFFSET 236U
#define WIND_DHCP_OPTIONS_OFFSET 240U
#define WIND_DHCP_MESSAGE_SIZE 300U

static bool wind_dhcp_active;
static uint32_t wind_dhcp_xid;
static bool wind_dhcp_has_offer;
static bool wind_dhcp_has_ack;
static bool wind_dhcp_has_nak;
static uint32_t wind_dhcp_offer_ip;
static uint32_t wind_dhcp_offer_server;
static uint32_t wind_dhcp_offer_mask;
static uint32_t wind_dhcp_offer_gateway;
static uint32_t wind_dhcp_offer_dns;
static uint32_t wind_dhcp_ack_ip;
static uint32_t wind_dhcp_ack_mask;
static uint32_t wind_dhcp_ack_gateway;
static uint32_t wind_dhcp_ack_dns;

static const uint8_t *wind_dhcp_option(const uint8_t *payload, size_t length, uint8_t code, uint8_t *option_length) {
    size_t offset = WIND_DHCP_OPTIONS_OFFSET;
    while (offset < length) {
        uint8_t current = payload[offset++];
        if (current == 0) {
            continue;
        }
        if (current == 255) {
            return NULL;
        }
        if (offset >= length) {
            return NULL;
        }
        uint8_t size = payload[offset++];
        if (offset + size > length) {
            return NULL;
        }
        if (current == code) {
            *option_length = size;
            return payload + offset;
        }
        offset += size;
    }
    return NULL;
}

void wind_dhcp_input(const uint8_t *payload, size_t length) {
    if (!wind_dhcp_active || length < WIND_DHCP_OPTIONS_OFFSET + 4) {
        return;
    }
    if (payload[0] != 2 || payload[1] != 1 || payload[2] != 6) {
        return;
    }
    if (wind_read_be32(payload + 4) != wind_dhcp_xid) {
        return;
    }
    if (!(payload[236] == 99 && payload[237] == 130 && payload[238] == 83 && payload[239] == 99)) {
        return;
    }
    uint8_t option_length = 0;
    const uint8_t *type_option = wind_dhcp_option(payload, length, 53, &option_length);
    if (type_option == NULL || option_length < 1) {
        return;
    }
    uint8_t message_type = type_option[0];
    uint32_t offered_ip = wind_read_be32(payload + 16);
    uint32_t server = wind_read_be32(payload + 20);
    const uint8_t *option = wind_dhcp_option(payload, length, 54, &option_length);
    if (option != NULL && option_length == 4) {
        server = wind_read_be32(option);
    }
    uint32_t mask = 0;
    uint32_t gateway = 0;
    uint32_t dns = 0;
    option = wind_dhcp_option(payload, length, 1, &option_length);
    if (option != NULL && option_length == 4) {
        mask = wind_read_be32(option);
    }
    option = wind_dhcp_option(payload, length, 3, &option_length);
    if (option != NULL && option_length == 4) {
        gateway = wind_read_be32(option);
    }
    option = wind_dhcp_option(payload, length, 6, &option_length);
    if (option != NULL && option_length >= 4) {
        dns = wind_read_be32(option);
    }
    if (message_type == 2) {
        wind_dhcp_offer_ip = offered_ip;
        wind_dhcp_offer_server = server;
        wind_dhcp_offer_mask = mask;
        wind_dhcp_offer_gateway = gateway;
        wind_dhcp_offer_dns = dns;
        wind_dhcp_has_offer = true;
    } else if (message_type == 5) {
        wind_dhcp_ack_ip = offered_ip;
        wind_dhcp_ack_mask = mask;
        wind_dhcp_ack_gateway = gateway;
        wind_dhcp_ack_dns = dns;
        wind_dhcp_has_ack = true;
    } else if (message_type == 6) {
        wind_dhcp_has_nak = true;
    }
}

static size_t wind_dhcp_build(
    uint8_t *message,
    uint8_t message_type,
    uint32_t requested_ip,
    uint32_t server_ip
) {
    wind_memset(message, 0, WIND_DHCP_MESSAGE_SIZE);
    message[0] = 1;
    message[1] = 1;
    message[2] = 6;
    wind_write_be32(message + 4, wind_dhcp_xid);
    wind_write_be16(message + 10, 0x8000);
    wind_write_mac(message + 28, wind_net_local_mac);
    message[236] = 99;
    message[237] = 130;
    message[238] = 83;
    message[239] = 99;
    size_t offset = WIND_DHCP_OPTIONS_OFFSET;
    message[offset++] = 53;
    message[offset++] = 1;
    message[offset++] = message_type;
    if (message_type == 3) {
        message[offset++] = 50;
        message[offset++] = 4;
        wind_write_be32(message + offset, requested_ip);
        offset += 4;
        message[offset++] = 54;
        message[offset++] = 4;
        wind_write_be32(message + offset, server_ip);
        offset += 4;
    }
    message[offset++] = 55;
    message[offset++] = 4;
    message[offset++] = 1;
    message[offset++] = 3;
    message[offset++] = 6;
    message[offset++] = 28;
    message[offset++] = 255;
    return WIND_DHCP_MESSAGE_SIZE;
}

static int wind_dhcp_send(uint8_t message_type, uint32_t requested_ip, uint32_t server_ip) {
    static uint8_t message[WIND_DHCP_MESSAGE_SIZE];
    static uint8_t datagram[8 + WIND_DHCP_MESSAGE_SIZE];
    size_t message_length = wind_dhcp_build(message, message_type, requested_ip, server_ip);
    wind_write_be16(datagram + 0, 68);
    wind_write_be16(datagram + 2, 67);
    wind_write_be16(datagram + 4, (uint16_t)(8 + message_length));
    wind_write_be16(datagram + 6, 0);
    wind_memcpy(datagram + 8, message, message_length);
    uint32_t sum = wind_net_pseudo_checksum(0, 0xFFFFFFFFU, WIND_IP_PROTOCOL_UDP, (uint16_t)(8 + message_length));
    sum = wind_net_checksum_add(sum, datagram, 8 + message_length);
    uint16_t checksum = wind_net_checksum_finish(sum);
    if (checksum == 0) {
        checksum = 0xFFFF;
    }
    wind_write_be16(datagram + 6, checksum);
    return wind_net_ipv4_send_raw(
        0xFFFFFFFFFFFFULL,
        0,
        0xFFFFFFFFU,
        WIND_IP_PROTOCOL_UDP,
        datagram,
        8 + message_length
    );
}

static void wind_dhcp_wait(bool *flag, uint64_t deadline) {
    while (!*flag && !wind_dhcp_has_nak) {
        uint64_t now = wind_net_now_ms();
        if (now >= deadline) {
            break;
        }
        wind_net_poll_once(deadline - now);
    }
}

int wind_dhcp_acquire(uint64_t timeout_ms) {
    if (wind_net_init() != WIND_NET_OK) {
        return WIND_NET_ERR_NETWORK;
    }
    if (timeout_ms == 0 || timeout_ms == WIND_NET_NO_TIMEOUT) {
        timeout_ms = 8000;
    }
    uint64_t deadline = wind_net_now_ms() + timeout_ms;
    wind_dhcp_active = true;
    wind_dhcp_has_nak = false;
    for (uint32_t round = 0; round < 2; round++) {
        wind_dhcp_xid = (uint32_t)(wind_net_now_ms() ^ (wind_net_local_mac >> 16)) + round * 7919U + 1U;
        wind_dhcp_has_offer = false;
        wind_dhcp_has_ack = false;
        while (!wind_dhcp_has_offer) {
            if (wind_net_now_ms() >= deadline) {
                wind_dhcp_active = false;
                return WIND_NET_ERR_TIMEOUT;
            }
            wind_dhcp_send(1, 0, 0);
            uint64_t step = wind_net_now_ms() + 750ULL;
            if (step > deadline) {
                step = deadline;
            }
            wind_dhcp_wait(&wind_dhcp_has_offer, step);
        }
        for (uint32_t attempt = 0; attempt < 2; attempt++) {
            wind_dhcp_has_ack = false;
            wind_dhcp_has_nak = false;
            wind_dhcp_send(3, wind_dhcp_offer_ip, wind_dhcp_offer_server);
            uint64_t step = wind_net_now_ms() + 750ULL;
            if (step > deadline) {
                step = deadline;
            }
            wind_dhcp_wait(&wind_dhcp_has_ack, step);
            if (wind_dhcp_has_ack) {
                uint32_t mask = wind_dhcp_ack_mask != 0 ? wind_dhcp_ack_mask : wind_dhcp_offer_mask;
                uint32_t gateway = wind_dhcp_ack_gateway != 0 ? wind_dhcp_ack_gateway : wind_dhcp_offer_gateway;
                uint32_t dns = wind_dhcp_ack_dns != 0 ? wind_dhcp_ack_dns : wind_dhcp_offer_dns;
                if (dns == 0) {
                    dns = gateway;
                }
                wind_net_set_config(wind_dhcp_ack_ip, mask, gateway, dns);
                wind_dhcp_active = false;
                return WIND_NET_OK;
            }
            if (wind_dhcp_has_nak) {
                break;
            }
        }
    }
    wind_dhcp_active = false;
    return WIND_NET_ERR_TIMEOUT;
}
