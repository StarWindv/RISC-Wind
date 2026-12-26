#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

struct WindPingState {
    bool active;
    bool received;
    uint32_t destination_ip;
    uint16_t identifier;
    uint16_t sequence;
    uint64_t start_ms;
    uint64_t rtt_ms;
};

static struct WindPingState wind_ping_state;

static void wind_icmp_send_reply(
    uint32_t destination_ip,
    const uint8_t *request,
    size_t length
) {
    static uint8_t reply[1500];
    if (length > sizeof(reply)) {
        length = sizeof(reply);
    }
    wind_memcpy(reply, request, length);
    reply[0] = 0;
    reply[1] = 0;
    reply[2] = 0;
    reply[3] = 0;
    wind_write_be16(reply + 2, wind_net_checksum_finish(wind_net_checksum_add(0, reply, length)));
    wind_net_ipv4_send(destination_ip, WIND_IP_PROTOCOL_ICMP, reply, length);
}

void wind_icmp_input(
    uint32_t source_ip,
    uint32_t destination_ip,
    const uint8_t *payload,
    size_t length,
    uint64_t source_mac
) {
    (void)source_mac;
    if (length < 8) {
        return;
    }
    if (!wind_net_checksum_verify(wind_net_checksum_add(0, payload, length))) {
        return;
    }
    uint8_t type = payload[0];
    uint8_t code = payload[1];
    if (type == 8 && code == 0) {
        if (destination_ip == wind_net_local_ip) {
            wind_icmp_send_reply(source_ip, payload, length);
        }
        return;
    }
    if (type == 0 && code == 0 && wind_ping_state.active && !wind_ping_state.received) {
        if (source_ip == wind_ping_state.destination_ip
            && wind_read_be16(payload + 4) == wind_ping_state.identifier
            && wind_read_be16(payload + 6) == wind_ping_state.sequence) {
            wind_ping_state.received = true;
            wind_ping_state.rtt_ms = wind_net_now_ms() - wind_ping_state.start_ms;
        }
    }
}

int wind_icmp_send_echo(
    uint32_t destination_ip,
    uint16_t identifier,
    uint16_t sequence,
    const uint8_t *payload,
    size_t length
) {
    if (length > 1472) {
        return WIND_NET_ERR_INVALID;
    }
    static uint8_t message[1500];
    message[0] = 8;
    message[1] = 0;
    message[2] = 0;
    message[3] = 0;
    wind_write_be16(message + 4, identifier);
    wind_write_be16(message + 6, sequence);
    if (length > 0 && payload != NULL) {
        wind_memcpy(message + 8, payload, length);
    }
    wind_write_be16(message + 2, wind_net_checksum_finish(wind_net_checksum_add(0, message, 8 + length)));
    return wind_net_ipv4_send(destination_ip, WIND_IP_PROTOCOL_ICMP, message, 8 + length);
}

int wind_ping(
    uint32_t destination,
    uint16_t identifier,
    uint16_t sequence,
    uint64_t timeout_ms,
    uint32_t *rtt_ms
) {
    if (wind_net_init() != WIND_NET_OK || wind_net_local_ip == 0) {
        return WIND_NET_ERR_NETWORK;
    }
    static const uint8_t payload[16] = {
        'W', 'I', 'N', 'D', '-', 'P', 'I', 'N', 'G', '-', 'D', 'A', 'T', 'A', '!', '!'
    };
    wind_ping_state.active = true;
    wind_ping_state.received = false;
    wind_ping_state.destination_ip = destination;
    wind_ping_state.identifier = identifier;
    wind_ping_state.sequence = sequence;
    wind_ping_state.start_ms = wind_net_now_ms();
    wind_ping_state.rtt_ms = 0;
    int result = wind_icmp_send_echo(destination, identifier, sequence, payload, sizeof(payload));
    if (result != WIND_NET_OK) {
        wind_ping_state.active = false;
        return result;
    }
    uint64_t deadline = wind_ping_state.start_ms + timeout_ms;
    while (!wind_ping_state.received) {
        uint64_t now = wind_net_now_ms();
        if (now >= deadline) {
            wind_ping_state.active = false;
            return WIND_NET_ERR_TIMEOUT;
        }
        wind_net_poll_once(deadline - now);
    }
    wind_ping_state.active = false;
    if (rtt_ms != NULL) {
        *rtt_ms = (uint32_t)wind_ping_state.rtt_ms;
    }
    return WIND_NET_OK;
}
