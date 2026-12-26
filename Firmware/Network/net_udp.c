#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

bool wind_udp_has_data(const struct WindSocket *socket) {
    return socket != NULL && socket->udp_packet_count > 0;
}

int wind_udp_send(
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
) {
    if (length > 1472 || destination_port == 0) {
        return WIND_NET_ERR_INVALID;
    }
    if (source_ip == 0) {
        source_ip = wind_net_local_ip;
    }
    if (source_ip == 0) {
        return WIND_NET_ERR_NETWORK;
    }
    uint16_t udp_length = (uint16_t)(8 + length);
    static uint8_t packet[1500];
    wind_write_be16(packet + 0, source_port);
    wind_write_be16(packet + 2, destination_port);
    wind_write_be16(packet + 4, udp_length);
    wind_write_be16(packet + 6, 0);
    if (length > 0 && payload != NULL) {
        wind_memcpy(packet + 8, payload, length);
    }
    uint32_t sum = wind_net_pseudo_checksum(source_ip, destination_ip, WIND_IP_PROTOCOL_UDP, udp_length);
    sum = wind_net_checksum_add(sum, packet, udp_length);
    uint16_t checksum = wind_net_checksum_finish(sum);
    if (checksum == 0) {
        checksum = 0xFFFF;
    }
    wind_write_be16(packet + 6, checksum);
    return wind_net_ipv4_send(destination_ip, WIND_IP_PROTOCOL_UDP, packet, udp_length);
}

void wind_udp_input(
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
) {
    struct WindSocket *socket = wind_socket_find_udp(destination_ip, destination_port);
    if (socket == NULL || length > 65535) {
        return;
    }
    if (socket->udp_packet_count >= WIND_NET_UDP_MAX_PACKETS
        || length > WIND_NET_UDP_BUFFER_SIZE - socket->udp_used) {
        return;
    }
    struct WindUdpPacketInfo *info = &socket->udp_packets[socket->udp_packet_tail];
    info->source_ip = source_ip;
    info->source_port = source_port;
    info->length = (uint16_t)length;
    socket->udp_packet_tail = (socket->udp_packet_tail + 1U) % WIND_NET_UDP_MAX_PACKETS;
    socket->udp_packet_count++;
    for (size_t index = 0; index < length; index++) {
        socket->rx_buffer[socket->udp_tail] = payload[index];
        socket->udp_tail = (socket->udp_tail + 1U) % WIND_NET_UDP_BUFFER_SIZE;
    }
    socket->udp_used += (uint32_t)length;
}

int wind_udp_receive(
    struct WindSocket *socket,
    uint8_t *buffer,
    size_t capacity,
    uint32_t *source_ip,
    uint16_t *source_port
) {
    if (socket == NULL || socket->udp_packet_count == 0) {
        return WIND_NET_ERR_AGAIN;
    }
    struct WindUdpPacketInfo *info = &socket->udp_packets[socket->udp_packet_head];
    uint16_t length = info->length;
    size_t copied = length < capacity ? length : capacity;
    for (size_t index = 0; index < copied; index++) {
        buffer[index] = socket->rx_buffer[socket->udp_head];
        socket->udp_head = (socket->udp_head + 1U) % WIND_NET_UDP_BUFFER_SIZE;
    }
    for (size_t index = copied; index < length; index++) {
        socket->udp_head = (socket->udp_head + 1U) % WIND_NET_UDP_BUFFER_SIZE;
    }
    socket->udp_used -= length;
    if (source_ip != NULL) {
        *source_ip = info->source_ip;
    }
    if (source_port != NULL) {
        *source_port = info->source_port;
    }
    socket->udp_packet_head = (socket->udp_packet_head + 1U) % WIND_NET_UDP_MAX_PACKETS;
    socket->udp_packet_count--;
    return (int)copied;
}
